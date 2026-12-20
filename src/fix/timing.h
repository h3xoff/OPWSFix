#pragma once
// Pure frame-timing math (no Win32), shared by the limiter and the unit tests.
#include <cstdint>

namespace opwsfix {

// Microseconds for a QueryPerformanceCounter value, without the int64 overflow of ticks*1e6.
int64_t TicksToUs(int64_t ticks, int64_t freq);

// Frame period in microseconds, computed exactly like the engine: (int64)(1e6f / fps). 0 if fps <= 0/NaN.
int64_t TargetFrameUs(float fps);

// Limiter base after a wait, with the engine's semantics: base = now - min(now - base - target, 4000).
// Up to 4 ms of overshoot is carried into the next frame so the average period stays on target.
int64_t NextLimiterBase(int64_t nowUs, int64_t baseUs, int64_t targetUs);

// Part of the remaining wait to hand to the OS timer; the last `spinUs` are spun for precision.
int64_t SleepPortionUs(int64_t remainingUs, int64_t spinUs);

constexpr int64_t kMinSpinUs = 150;
constexpr int64_t kSpinPadUs = 50;           // constant part of the spin margin
constexpr int kDefaultSpinPermille = 990;    // p99.0
constexpr int kMinSpinPermille = 990;        // lower percentiles would trip the panic rule on the body tail alone

// Timer lateness histogram: 25-us bins over [0, 2 ms) + one overflow bin; exact count and maximum.
class LatenessHistogram {
public:
    static constexpr int64_t kBinUs = 25;
    static constexpr int kBins = 80;
    static constexpr int64_t kOverflowUs = kBins * kBinUs;  // 2000
    void Add(int64_t lateUs);  // < 0 counts as 0; >= kOverflowUs goes to the overflow bin
    void Merge(const LatenessHistogram& o);
    uint32_t count() const { return n_; }
    uint32_t overflow() const { return bins_[kBins]; }
    int64_t maxUs() const { return max_; }
    // Upper edge of the first bin whose cumulative count reaches rank = ceil(n * permille / 1000) (permille 1..1000);
    // kOverflowUs when that rank is in the overflow bin; 0 when empty. Conservative by up to one bin (25 us).
    int64_t QuantileUs(int permille) const;

private:
    uint32_t bins_[kBins + 1] = {};
    uint32_t n_ = 0;
    int64_t max_ = 0;
};

// Spin for a lateness quantile: q + q/8 + kSpinPadUs within [kMinSpinUs, maxUs]; maxUs when q reaches the overflow
// bin; max(maxUs, 0) when maxUs <= kMinSpinUs.
int64_t SpinForQuantile(int64_t quantileUs, int64_t maxUs);
// SpinPercentile from the ini (percent) -> permille: non-finite -> kDefaultSpinPermille; clamped to [99, 100].
int SanitizeSpinPermille(float percent);

// Adaptive spin for the limiter. The last part of each wait is spun because the OS timer wakes late; the spin needed
// is that lateness, measured on every sleep. spin = the `permille` quantile of the lateness over the last 10 s
// (1-second buckets: time-based, the same at any frame rate) x 1.125 + 50 us, within [kMinSpinUs, max]. The rare
// 1-2 ms timer spikes no spin <= 1 ms can catch no longer pin the spin at the maximum (as the worst-case rule did).
// The maximum is used until kMinSamples sleeps are measured and the expected tail count n * (1 - p) is at least
// kMinTail, and for kPanicHoldUs after kPanicMisses wakes past the deadline within one bucket (a regime shift).
// Sleeps later than 4x max (at least kMinStallUs) are stalls (alt-tab, hitch) and are ignored.
class SpinEstimator {
public:
    static constexpr int kBuckets = 10;
    static constexpr int64_t kBucketUs = 1'000'000;
    static constexpr uint32_t kMinSamples = 300;
    static constexpr uint32_t kMinTail = 3;
    static constexpr uint32_t kPanicMisses = 6;
    static constexpr int64_t kPanicHoldUs = 2'000'000;
    static constexpr int64_t kMinStallUs = 4000;
    // Sleeps needed in the window before the percentile is used (kMinSamples, more above p99: n * (1 - p) >= kMinTail).
    static constexpr uint32_t RequiredSamples(int permille) {
        if (permille >= 1000) return kMinSamples;
        const uint32_t tail = (kMinTail * 1000 + static_cast<uint32_t>(1000 - permille) - 1) / static_cast<uint32_t>(1000 - permille);
        return tail > kMinSamples ? tail : kMinSamples;
    }
    explicit SpinEstimator(int64_t maxUs = 1000, int permille = kDefaultSpinPermille);
    int64_t SpinUs(int64_t nowUs) const;
    // One timer sleep: asked/actual duration, the time it ended, and the spin the frame used. A lateness above that
    // spin is a wake after the frame's deadline. Returns false when not recorded (invalid input or a stall).
    bool Slept(int64_t askedUs, int64_t actualUs, int64_t nowUs, int64_t spinUsedUs);
    LatenessHistogram Window(int64_t nowUs) const;  // the last kBuckets seconds merged
    uint32_t panics() const { return panics_; }      // panic holds started so far

private:
    struct Bucket {
        int64_t id = -1;  // second (nowUs / kBucketUs) the bucket holds, -1 = empty
        LatenessHistogram h;
        uint32_t misses = 0;
    };
    int64_t max_;
    int permille_;
    Bucket b_[kBuckets];
    int64_t panicUntil_ = -1;
    uint32_t panics_ = 0;
};

// Frame cap for TargetFPS=0 (auto). 60 for monitors at <= 60 Hz or an unknown refresh rate. Otherwise
// refresh - 3 when VRR can engage (stays inside the FreeSync window), or exactly the refresh rate when it
// cannot (a cap slightly below a fixed refresh repeats frames, which judders with the fixed update step).
float AutoTargetFps(unsigned refreshHz, bool vrrPossible);

// Achieved-rate bookkeeping for the diagnostics: game speed relative to real time is fps / target,
// because the engine advances a fixed 1/target per frame. Returns 0 for an empty window.
double AchievedFps(uint64_t frames, int64_t elapsedUs);

// TargetFPS from the ini: 0 = auto; otherwise clamped to [30, 500]; non-finite/negative -> 0 (auto).
float SanitizeTargetFps(float fps);

// ---- variable update step ----
// Hard ceiling for a measured step: the end of a cutscene (0x1402b91a0) triggers its fade-out and camera restore in
// a window 2/60 s wide, so one update must never advance more than that (1/30 in float times 60 can exceed 2.0).
constexpr float kMaxSafeDt = 0.033f;
// The engine advances the game by Engine+0x28 (fixedDt = 1/cap) every frame, so game speed = FPS / cap.
// Writing the measured duration of the frame that just ended there instead makes game speed independent of
// the frame rate (frame N's period is the step of frame N+1, as in any variable-step game).
struct DtParams {
    float fixedDt = 0.f;        // the engine's own step (1/cap), read from the engine before the first write
    float maxDt = kMaxSafeDt;   // longest step; slower frames make the game run slow (as below 30 FPS originally)
    int64_t hitchUs = 250'000;  // longer frames (loading, alt-tab, a stall) advance by fixedDt only
    int64_t snapUs = 250;       // periods this close to fixedDt use fixedDt exactly: at the cap, nothing changes
};

enum class DtKind {
    Fixed,     // no measurement yet (first frame), or variable step off
    Snapped,   // within snapUs of the cap: exactly fixedDt
    Measured,  // the measured period
    Clamped,   // measured, limited to [1 ms, maxDt]
    Hitch,     // longer than hitchUs: fixedDt
};

struct DtResult {
    float dt = 0.f;
    DtKind kind = DtKind::Fixed;
};

// Step for the next frame from the real period of the frame that just ended (0 or less = unknown).
DtResult VariableDt(int64_t periodUs, const DtParams& p);

// Per-interval statistics of the steps the game advanced by (for the speed log).
class DtWindow {
public:
    void Add(const DtResult& r);
    uint64_t frames() const { return frames_; }
    double minSec() const { return frames_ ? min_ : 0.0; }
    double maxSec() const { return max_; }
    double avgSec() const { return frames_ ? sum_ / frames_ : 0.0; }
    uint64_t clamped() const { return clamped_; }
    uint64_t hitches() const { return hitches_; }
    // Game time advanced per second of real time over `wallUs` (1.0 = real time). 0 for an empty window.
    double SpeedRatio(int64_t wallUs) const { return wallUs > 0 ? sum_ * 1e6 / static_cast<double>(wallUs) : 0.0; }

private:
    uint64_t frames_ = 0, clamped_ = 0, hitches_ = 0;
    double sum_ = 0.0, min_ = 0.0, max_ = 0.0;
};

}  // namespace opwsfix
