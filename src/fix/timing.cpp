#include "timing.h"

#include <cmath>
#include <cstdlib>

namespace opwsfix {

int64_t TicksToUs(int64_t ticks, int64_t freq) {
    if (freq <= 0) return 0;
    return (ticks / freq) * 1'000'000 + (ticks % freq) * 1'000'000 / freq;
}

int64_t TargetFrameUs(float fps) {
    if (!(fps > 0.f)) return 0;
    return static_cast<int64_t>(1'000'000.f / fps);
}

int64_t NextLimiterBase(int64_t nowUs, int64_t baseUs, int64_t targetUs) {
    const int64_t over = nowUs - baseUs - targetUs;
    return nowUs - (over < 4000 ? over : 4000);
}

int64_t SleepPortionUs(int64_t remainingUs, int64_t spinUs) {
    const int64_t s = remainingUs - spinUs;
    return s > 0 ? s : 0;
}

void LatenessHistogram::Add(int64_t lateUs) {
    if (lateUs < 0) lateUs = 0;
    ++bins_[lateUs >= kOverflowUs ? kBins : static_cast<int>(lateUs / kBinUs)];
    ++n_;
    if (lateUs > max_) max_ = lateUs;
}

void LatenessHistogram::Merge(const LatenessHistogram& o) {
    for (int i = 0; i <= kBins; ++i) bins_[i] += o.bins_[i];
    n_ += o.n_;
    if (o.max_ > max_) max_ = o.max_;
}

int64_t LatenessHistogram::QuantileUs(int permille) const {
    if (n_ == 0) return 0;
    const uint64_t p = static_cast<uint64_t>(permille < 1 ? 1 : (permille > 1000 ? 1000 : permille));
    const uint64_t rank = (static_cast<uint64_t>(n_) * p + 999) / 1000;
    uint64_t cum = 0;
    for (int i = 0; i < kBins; ++i) {
        cum += bins_[i];
        if (cum >= rank) return (i + 1) * kBinUs;
    }
    return kOverflowUs;
}

int64_t SpinForQuantile(int64_t quantileUs, int64_t maxUs) {
    if (maxUs <= kMinSpinUs) return maxUs > 0 ? maxUs : 0;
    if (quantileUs >= LatenessHistogram::kOverflowUs) return maxUs;
    const int64_t s = quantileUs + quantileUs / 8 + kSpinPadUs;
    return s < kMinSpinUs ? kMinSpinUs : (s > maxUs ? maxUs : s);
}

int SanitizeSpinPermille(float percent) {
    if (!std::isfinite(percent)) return kDefaultSpinPermille;
    const float lo = kMinSpinPermille / 10.f;
    const float p = percent < lo ? lo : (percent > 100.f ? 100.f : percent);
    return static_cast<int>(std::lround(p * 10.f));
}

SpinEstimator::SpinEstimator(int64_t maxUs, int permille)
    : max_(maxUs > 0 ? maxUs : 0), permille_(permille < 1 ? 1 : (permille > 1000 ? 1000 : permille)) {}

LatenessHistogram SpinEstimator::Window(int64_t nowUs) const {
    const int64_t cur = nowUs / kBucketUs;
    LatenessHistogram w;
    for (const Bucket& b : b_)
        if (b.id >= 0 && b.id <= cur && cur - b.id < kBuckets) w.Merge(b.h);
    return w;
}

int64_t SpinEstimator::SpinUs(int64_t nowUs) const {
    if (max_ <= kMinSpinUs) return max_;
    if (nowUs < panicUntil_) return max_;
    const LatenessHistogram w = Window(nowUs);
    const uint64_t n = w.count();
    if (n < kMinSamples) return max_;
    if (permille_ < 1000 && n * static_cast<uint64_t>(1000 - permille_) < uint64_t{kMinTail} * 1000) return max_;
    return SpinForQuantile(w.QuantileUs(permille_), max_);
}

bool SpinEstimator::Slept(int64_t askedUs, int64_t actualUs, int64_t nowUs, int64_t spinUsedUs) {
    if (askedUs <= 0 || actualUs < 0 || nowUs < 0) return false;
    const int64_t late = actualUs > askedUs ? actualUs - askedUs : 0;
    const int64_t stallUs = 4 * max_ > kMinStallUs ? 4 * max_ : kMinStallUs;
    if (late > stallUs) return false;  // a stall (alt-tab, loading hitch), not timer lateness
    const int64_t id = nowUs / kBucketUs;
    Bucket& b = b_[id % kBuckets];
    if (b.id != id) b = Bucket{id};
    b.h.Add(late);  // not clamped: a lateness of 2 ms or more lands in the overflow bin
    if (late > spinUsedUs && ++b.misses == kPanicMisses) {  // once per bucket
        panicUntil_ = nowUs + kPanicHoldUs;
        ++panics_;
    }
    return true;
}

float AutoTargetFps(unsigned refreshHz, bool vrrPossible) {
    if (refreshHz <= 61) return 60.f;
    return static_cast<float>(vrrPossible ? refreshHz - 3 : refreshHz);
}

double AchievedFps(uint64_t frames, int64_t elapsedUs) {
    if (elapsedUs <= 0) return 0.0;
    return static_cast<double>(frames) * 1e6 / static_cast<double>(elapsedUs);
}

DtResult VariableDt(int64_t periodUs, const DtParams& p) {
    if (!(p.fixedDt > 0.f) || periodUs <= 0) return {p.fixedDt, DtKind::Fixed};
    if (periodUs > p.hitchUs) return {p.fixedDt, DtKind::Hitch};
    const auto fixedUs = static_cast<int64_t>(std::llround(p.fixedDt * 1e6));
    if (std::llabs(periodUs - fixedUs) <= p.snapUs) return {p.fixedDt, DtKind::Snapped};
    constexpr float kMinDt = 0.001f;
    // never above the cutscene-safe ceiling, never below the engine's own step (the 30 FPS option is 1/30)
    const float cappedMax = p.maxDt < kMaxSafeDt ? p.maxDt : kMaxSafeDt;
    const float maxDt = cappedMax > p.fixedDt ? cappedMax : p.fixedDt;
    const float dt = static_cast<float>(periodUs) / 1e6f;
    if (dt > maxDt) return {maxDt, DtKind::Clamped};
    if (dt < kMinDt) return {kMinDt, DtKind::Clamped};
    return {dt, DtKind::Measured};
}

void DtWindow::Add(const DtResult& r) {
    const double dt = r.dt;
    if (frames_ == 0 || dt < min_) min_ = dt;
    if (dt > max_) max_ = dt;
    ++frames_;
    sum_ += dt;
    if (r.kind == DtKind::Clamped) ++clamped_;
    if (r.kind == DtKind::Hitch) ++hitches_;
}

float SanitizeTargetFps(float fps) {
    if (!std::isfinite(fps) || fps <= 0.f) return 0.f;
    if (fps < 30.f) return 30.f;
    return fps > 500.f ? 500.f : fps;
}

}  // namespace opwsfix
