// Offline tests.
//   opws_tests --unit            : scanner, timing, aspect, DirectX prefs, advice, joystick filter, config, HUD
//   opws_tests --exe <OPWS.exe>  : every signature resolves to exactly one match at its documented RVA in the
//                                  on-disk exe, and the bytes/values the fix expects are there. Run after
//                                  every game update. Exit code 77 (skipped) when the exe does not exist or no
//                                  path follows --exe (OPWS_GAME_EXE not configured).
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "advice.h"
#include "aspect.h"
#include "config.h"
#include "dxprefs.h"
#include "hudstate.h"
#include "joyfilter.h"
#include "log.h"
#include "mouselogic.h"
#include "pattern.h"
#include "pe_image.h"
#include "signatures.h"
#include "timing.h"
#include "version.h"

using namespace opws;
using namespace opwsfix;

namespace {
int g_failures = 0;
bool g_skipped = false;
constexpr int kSkipExitCode = 77;  // ctest SKIP_RETURN_CODE

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

void PatternTests() {
    auto p = ParsePattern("48 8B ?? 05");
    CHECK(p.has_value());
    CHECK(p->size() == 4);
    CHECK(p->mask[0] && p->mask[1] && !p->mask[2] && p->mask[3]);
    CHECK(!ParsePattern("").has_value());
    CHECK(!ParsePattern("?? ??").has_value());
    CHECK(!ParsePattern("4G").has_value());
    CHECK(!ParsePattern("123").has_value());
    const uint8_t buf[] = {0x00, 0x48, 0x8B, 0x11, 0x05, 0x48, 0x8B, 0x22, 0x05, 0x48};
    auto hits = Scan(buf, sizeof(buf), *ParsePattern("48 8B ?? 05"), 10);
    CHECK(hits.size() == 2 && hits[0] == buf + 1 && hits[1] == buf + 5);
    CHECK(Scan(buf, sizeof(buf), *ParsePattern("48 8B ?? 05"), 1).size() == 1);
    CHECK(Scan(buf, 3, *ParsePattern("48 8B ?? 05"), 10).empty());
}

static_assert(kMaxSafeDt * 60.f <= 2.0f, "cutscene end window: 2 frames at 60 FPS");

void VariableDtTests() {
    DtParams p;
    p.fixedDt = 1.f / 165.f;  // 6061 us
    p.maxDt = 0.0333f;
    p.hitchUs = 250'000;
    p.snapUs = 250;
    // first frame / unknown period: the engine's step
    CHECK(VariableDt(0, p).kind == DtKind::Fixed && VariableDt(0, p).dt == p.fixedDt);
    CHECK(VariableDt(-5, p).kind == DtKind::Fixed);
    // at the cap (limiter paced, a few us of jitter): exactly the fixed step, as before the mod
    CHECK(VariableDt(6061, p).kind == DtKind::Snapped && VariableDt(6061, p).dt == p.fixedDt);
    CHECK(VariableDt(6061 + 250, p).kind == DtKind::Snapped);
    CHECK(VariableDt(6061 - 250, p).kind == DtKind::Snapped);
    // below the cap: the real period (100 FPS city -> 10 ms per frame instead of 6.06 ms)
    auto r = VariableDt(10'000, p);
    CHECK(r.kind == DtKind::Measured && std::fabs(r.dt - 0.010f) < 1e-6f);
    // the limiter's carried overshoot makes the next frame shorter than the cap: measured, so time still adds up
    r = VariableDt(4'000, p);
    CHECK(r.kind == DtKind::Measured && std::fabs(r.dt - 0.004f) < 1e-6f);
    // limits: [1 ms, maxDt]
    r = VariableDt(50'000, p);
    CHECK(r.kind == DtKind::Clamped && r.dt == kMaxSafeDt);  // 33.3 ms asked, 33 ms ceiling
    DtParams loose = p;
    loose.maxDt = 0.05f;
    CHECK(VariableDt(45'000, loose).dt == kMaxSafeDt);
    p.maxDt = 0.020f;
    CHECK(VariableDt(25'000, p).dt == 0.020f);
    p.maxDt = 0.0333f;
    r = VariableDt(500, p);
    CHECK(r.kind == DtKind::Clamped && r.dt == 0.001f);
    // hitch (loading, alt-tab): only the fixed step, the game does not jump ahead
    CHECK(VariableDt(250'001, p).kind == DtKind::Hitch && VariableDt(250'001, p).dt == p.fixedDt);
    CHECK(VariableDt(250'000, p).kind == DtKind::Clamped && VariableDt(250'000, p).dt == kMaxSafeDt);
    // maxDt never below the fixed step (30 FPS option: fixedDt 33.3 ms)
    DtParams p30 = p;
    p30.fixedDt = 1.f / 30.f;
    p30.maxDt = 0.0167f;
    r = VariableDt(40'000, p30);
    CHECK(r.kind == DtKind::Clamped && r.dt == p30.fixedDt);
    // no engine step known: never invent one
    DtParams none;
    CHECK(VariableDt(10'000, none).kind == DtKind::Fixed && VariableDt(10'000, none).dt == 0.f);

    // window: speed = game time / real time
    DtWindow w;
    CHECK(w.frames() == 0 && w.minSec() == 0.0 && w.SpeedRatio(1'000'000) == 0.0);
    for (int i = 0; i < 100; ++i) w.Add({0.010f, DtKind::Measured});  // 100 frames of 10 ms in 1 s
    CHECK(std::fabs(w.SpeedRatio(1'000'000) - 1.0) < 1e-4);
    CHECK(std::fabs(w.avgSec() - 0.010) < 1e-6 && std::fabs(w.minSec() - 0.010) < 1e-6);
    w.Add({0.0333f, DtKind::Clamped});
    w.Add({1.f / 165.f, DtKind::Hitch});
    CHECK(w.frames() == 102 && w.clamped() == 1 && w.hitches() == 1);
    CHECK(std::fabs(w.maxSec() - 0.0333) < 1e-6 && std::fabs(w.minSec() - 1.0 / 165.0) < 1e-6);
    // fixed step at 100 FPS with a 165 cap: 61% speed
    DtWindow f;
    for (int i = 0; i < 100; ++i) f.Add({1.f / 165.f, DtKind::Fixed});
    CHECK(std::fabs(f.SpeedRatio(1'000'000) - 100.0 / 165.0) < 1e-4);

    // simulation: a city frame-time sequence; game time must track real time within 1%
    DtWindow sim;
    int64_t wall = 0;
    const int64_t periods[] = {9'800, 10'300, 6'061, 4'000, 12'000, 8'500, 6'100, 9'900};
    for (int k = 0; k < 125; ++k)
        for (int64_t per : periods) {
            sim.Add(VariableDt(per, p));
            wall += per;
        }
    CHECK(std::fabs(sim.SpeedRatio(wall) - 1.0) < 0.01);
}

// Feeds `count` sleeps `lateUs` late, `stepUs` apart from `t`, each against the spin the estimator gives at that
// moment (as the limiter does). Returns the time after the last one.
int64_t Feed(SpinEstimator& e, int64_t t, int count, int64_t stepUs, int64_t lateUs) {
    for (int i = 0; i < count; ++i, t += stepUs) e.Slept(3000, 3000 + lateUs, t, e.SpinUs(t));
    return t;
}

// The same, with a fixed spin (the fixed mode, or just no misses).
int64_t FeedFixed(SpinEstimator& e, int64_t t, int count, int64_t stepUs, int64_t lateUs, int64_t spinUs = 1000) {
    for (int i = 0; i < count; ++i, t += stepUs) e.Slept(3000, 3000 + lateUs, t, spinUs);
    return t;
}

// Pure model of the limiter at a 165 cap (PreciseWaitFrame): the frame's work, one timer sleep that wakes `lateUs`
// after the asked time, then the spin up to the deadline; the carry is NextLimiterBase. Times are absolute (us).
struct PaceModel {
    int64_t T = TargetFrameUs(165.f);  // 6060 (truncated, as the engine does)
    int64_t base, end;
    explicit PaceModel(int64_t t0) : base(t0), end(t0) {}
    int64_t SleepFor(int64_t start, int64_t spinUs) const { return SleepPortionUs(T - (start - base), spinUs); }
    // Returns the frame period (end to end), which is the variable step of the next frame.
    int64_t Frame(int64_t workUs, int64_t spinUs, int64_t lateUs) {
        const int64_t start = end + workUs;
        int64_t now = start;
        if (start - base < T) {
            const int64_t sleep = SleepFor(start, spinUs);
            if (sleep > 0) now = start + sleep + lateUs;
            if (now - base < T) now = base + T;  // the spin ends exactly at the deadline
        }
        base = NextLimiterBase(now, base, T);
        const int64_t period = now - end;
        end = now;
        return period;
    }
};

void SpinTests() {
    constexpr int64_t S = SpinEstimator::kBucketUs;
    const int64_t t0 = 50 * S;
    using H = LatenessHistogram;

    // histogram: 25-us bins up to 2 ms, then one overflow bin
    {
        H h;
        for (int64_t v : {0, 24, 25, 1999, 2000, 3500, -5}) h.Add(v);
        CHECK(h.count() == 7 && h.overflow() == 2 && h.maxUs() == 3500);
        CHECK(h.QuantileUs(1) == 25 && h.QuantileUs(428) == 25);    // 0, 24, -5 -> bin 0 (rank 3 of 7)
        CHECK(h.QuantileUs(429) == 50 && h.QuantileUs(571) == 50);  // 25 -> bin 1 (rank 4)
        CHECK(h.QuantileUs(572) == 2000);  // 1999 -> bin 79 (rank 5; upper edge 2000), not the overflow bin
        CHECK(h.QuantileUs(1000) == H::kOverflowUs);
    }
    {
        H h;
        CHECK(h.QuantileUs(990) == 0 && h.count() == 0);
        for (int i = 0; i < 100; ++i) h.Add(300);
        CHECK(h.QuantileUs(990) == 325 && h.QuantileUs(500) == 325);
        H a, b, all;
        for (int i = 0; i < 99; ++i) (i % 2 ? a : b).Add(100), all.Add(100);
        a.Add(900);
        all.Add(900);
        CHECK(all.QuantileUs(990) == 125 && all.QuantileUs(1000) == 925);
        a.Merge(b);
        CHECK(a.count() == all.count() && a.maxUs() == all.maxUs() && a.QuantileUs(990) == all.QuantileUs(990) &&
              a.QuantileUs(1000) == all.QuantileUs(1000));
        H o;
        for (int i = 0; i < 98; ++i) o.Add(100);
        o.Add(2500);
        o.Add(2500);
        CHECK(o.QuantileUs(990) == H::kOverflowUs);
    }

    // spin for a quantile: q x 1.125 + 50, within [150, max]; the maximum when the quantile overflows
    CHECK(SpinForQuantile(325, 1000) == 415);
    CHECK(SpinForQuantile(825, 1000) == 978);
    CHECK(SpinForQuantile(25, 1000) == kMinSpinUs);
    CHECK(SpinForQuantile(900, 1000) == 1000);
    CHECK(SpinForQuantile(H::kOverflowUs, 1000) == 1000);
    CHECK(SpinForQuantile(500, 100) == 100 && SpinForQuantile(500, 0) == 0 && SpinForQuantile(500, -5) == 0);

    // SpinPercentile: [99, 100] (lower ones would trip the panic rule on the body tail alone)
    CHECK(SanitizeSpinPermille(99.f) == 990 && SanitizeSpinPermille(99.5f) == 995 && SanitizeSpinPermille(99.9f) == 999);
    CHECK(SpinEstimator::RequiredSamples(990) == 300 && SpinEstimator::RequiredSamples(995) == 600 &&
          SpinEstimator::RequiredSamples(999) == 3000 && SpinEstimator::RequiredSamples(1000) == 300);
    CHECK(SanitizeSpinPermille(80.f) == 990 && SanitizeSpinPermille(101.f) == 1000 && SanitizeSpinPermille(100.f) == 1000);
    CHECK(SanitizeSpinPermille(std::nanf("")) == 990 && SanitizeSpinPermille(INFINITY) == 990);

    // warm-up: the maximum until 300 sleeps (p99) / 600 sleeps (p99.5: 3 expected above the quantile)
    {
        SpinEstimator e(1000, 990);
        CHECK(e.SpinUs(t0) == 1000);
        int64_t t = FeedFixed(e, t0, 299, 6000, 300);
        CHECK(e.SpinUs(t) == 1000);
        t = FeedFixed(e, t, 1, 6000, 300);
        CHECK(e.SpinUs(t) == 415);  // p99 = 325 (bin edge) x 1.125 + 50
        SpinEstimator h(1000, 995);
        t = FeedFixed(h, t0, 300, 6000, 300);
        CHECK(h.SpinUs(t) == 1000);
        t = FeedFixed(h, t, 300, 6000, 300);
        CHECK(h.SpinUs(t) == 415);
    }
    // the 0.4.0 pinning case: rare 1.5 ms spikes no longer hold the spin at the maximum; p100 still does
    {
        SpinEstimator e(1000, 990), all(1000, 1000);
        int64_t t = t0;
        for (int i = 0; i < 1980; ++i, t += 6060) {  // 12 s at 165 FPS
            const int64_t late = i % 1000 == 999 ? 1500 : 300;
            e.Slept(3000, 3000 + late, t, e.SpinUs(t));
            all.Slept(3000, 3000 + late, t, all.SpinUs(t));
        }
        CHECK(e.SpinUs(t) == 415 && all.SpinUs(t) == 1000);
        CHECK(e.panics() == 0 && all.panics() == 0);
    }
    // percentile semantics: a 2% tail is covered, a 0.5% tail is not
    {
        SpinEstimator e(1000), f(1000);
        int64_t te = t0, tf = t0;
        for (int i = 0; i < 1000; ++i) {
            te = Feed(e, te, 1, 6060, i % 50 == 0 ? 800 : 300);
            tf = Feed(f, tf, 1, 6060, i % 200 == 0 ? 800 : 300);
        }
        CHECK(e.SpinUs(te) == 978 && f.SpinUs(tf) == 415);
        CHECK(e.panics() == 0 && f.panics() == 0);
    }
    // window: 10 one-second buckets; a bucket expires 10 s after its second, and a future bucket is ignored
    {
        SpinEstimator e(1000);
        for (int64_t sec = 50; sec <= 60; ++sec) FeedFixed(e, sec * S, 165, 6000, sec <= 51 ? 700 : 300);
        CHECK(e.SpinUs(60 * S + S / 2) == 865);  // bucket 50 expired, 51 (10% at 700) still in: 725 x 1.125 + 50
        FeedFixed(e, 61 * S, 165, 6000, 300);    // takes bucket 51's slot
        CHECK(e.SpinUs(62 * S + S / 2) == 415);
        SpinEstimator f(1000);
        FeedFixed(f, 70 * S, 400, 1000, 300);
        CHECK(f.SpinUs(65 * S) == 1000 && f.Window(65 * S).count() == 0);  // clock going backwards: future ignored
        CHECK(f.SpinUs(70 * S + S / 2) == 415);
        FeedFixed(f, 60 * S, 400, 1000, 300);  // same slot as second 70: overwrites it
        CHECK(f.SpinUs(60 * S + S / 2) == 415 && f.SpinUs(70 * S + S / 2) == 1000);
    }
    // stalls (late > 4x max, at least 4 ms) are not recorded; 2 ms or more goes to the overflow bin
    {
        SpinEstimator e(1000);
        CHECK(!e.Slept(3000, 7001, t0, 1000) && e.Window(t0).count() == 0);
        CHECK(e.Slept(3000, 6999, t0, 4000) && e.Window(t0).overflow() == 1);
        FeedFixed(e, t0, 299, 1000, 3999, 4000);
        CHECK(e.panics() == 0 && e.Window(t0 + S / 2).QuantileUs(990) == H::kOverflowUs);
        CHECK(e.SpinUs(t0 + S / 2) == 1000);
        SpinEstimator small(500);  // stall threshold never below 4 ms
        CHECK(small.Slept(3000, 6999, t0, 500) && !small.Slept(3000, 7001, t0, 500));
    }
    // invalid input, early wakes (count as 0 late -> the minimum spin)
    {
        SpinEstimator e(1000);
        CHECK(!e.Slept(0, 50'000, t0, 1000) && !e.Slept(3000, -1, t0, 1000) && !e.Slept(3000, 3100, -1, 1000));
        CHECK(e.Window(t0).count() == 0);
        const int64_t t = FeedFixed(e, t0, 300, 6000, -10);
        CHECK(e.SpinUs(t) == kMinSpinUs);
    }
    // panic: 6 wakes after the deadline within one second -> the maximum for 2 s (armed once per bucket)
    {
        SpinEstimator e(1000);
        for (int64_t sec = 50; sec <= 59; ++sec) FeedFixed(e, sec * S, 165, 3000, 300);
        const int64_t t = 59 * S + 600'000;
        CHECK(e.SpinUs(t) == 415);
        for (int i = 0; i < 5; ++i) e.Slept(3000, 3500, t, e.SpinUs(t));
        CHECK(e.SpinUs(t) == 415 && e.panics() == 0);
        e.Slept(3000, 3500, t, e.SpinUs(t));
        CHECK(e.panics() == 1 && e.SpinUs(t) == 1000 && e.SpinUs(t + 1'999'999) == 1000);
        CHECK(e.SpinUs(t + 2'000'000) == 415);
        e.Slept(3000, 3500, t, 415);  // a 7th miss in the same second does not re-arm
        CHECK(e.panics() == 1);
        for (int i = 0; i < 6; ++i) e.Slept(3000, 3500, 60 * S + 100'000, 415);
        CHECK(e.panics() == 2);
        // a late wake judged against the spin used: 500 us late with a 1000 us spin is on time
        SpinEstimator f(1000);
        FeedFixed(f, t0, 50, 1000, 500, 1000);
        CHECK(f.panics() == 0);
    }
    // a 1% tail at 500 sleeps/s (5 misses a second at most) never trips the panic at p99
    {
        SpinEstimator e(1000, 990);
        int64_t t = t0;
        for (int i = 0; i < 6000; ++i) t = Feed(e, t, 1, 2000, i % 100 == 99 ? 800 : 300);
        CHECK(e.panics() == 0 && e.SpinUs(t) == 415);
    }
    // low frame rate: 60 sleeps/s. p99 after 5 s; p99.5 needs the whole 10-s window (600 sleeps)
    {
        SpinEstimator e(1000, 990), h(1000, 995);
        int64_t t = FeedFixed(e, t0, 240, 16'666, 300);
        CHECK(e.SpinUs(t) == 1000);
        t = FeedFixed(e, t, 120, 16'666, 300);
        CHECK(e.SpinUs(t) == 415);
        t = FeedFixed(h, t0, 599, 16'666, 300);
        CHECK(h.SpinUs(t - 16'666) == 1000);
        t = FeedFixed(h, t, 1, 16'666, 300);
        CHECK(h.SpinUs(t - 16'666) == 415);
    }
    // maximum at or below the minimum: always the maximum
    CHECK(SpinEstimator(100).SpinUs(t0) == 100 && SpinEstimator(0).SpinUs(t0) == 0 && SpinEstimator(-5).SpinUs(t0) == 0);

    // pacing + variable step: a wake o us past the deadline gives periods T+o then T-o (the carry), which snap to
    // fixedDt while o stays within snapUs; beyond it the two measured steps still add up to the real time
    DtParams p;
    p.fixedDt = 1.f / 165.f;  // 6061 us after rounding; the limiter period is 6060 (truncated)
    p.snapUs = 250;
    const auto pair = [&](int64_t o, DtKind& k1, DtKind& k2, int64_t& p1, int64_t& p2) {
        PaceModel m(t0);
        for (int i = 0; i < 5; ++i) m.Frame(2500, 415, 300);  // steady
        p1 = m.Frame(2500, 415, 415 + o);
        p2 = m.Frame(2500, 415, 300);
        k1 = VariableDt(p1, p).kind;
        k2 = VariableDt(p2, p).kind;
    };
    {
        DtKind k1, k2;
        int64_t p1, p2;
        pair(0, k1, k2, p1, p2);
        CHECK(p1 == 6060 && p2 == 6060 && k1 == DtKind::Snapped && k2 == DtKind::Snapped);
        pair(200, k1, k2, p1, p2);
        CHECK(p1 == 6260 && p2 == 5860 && k1 == DtKind::Snapped && k2 == DtKind::Snapped);
        pair(249, k1, k2, p1, p2);  // 6309 / 5811: |x - 6061| = 248 / 250
        CHECK(k1 == DtKind::Snapped && k2 == DtKind::Snapped);
        pair(250, k1, k2, p1, p2);  // 5810 is 251 from 6061: the short frame no longer snaps
        CHECK(k1 == DtKind::Snapped && k2 == DtKind::Measured);
        pair(600, k1, k2, p1, p2);
        CHECK(p1 == 6660 && p2 == 5460 && k1 == DtKind::Measured && k2 == DtKind::Measured);
        const double sum = VariableDt(p1, p).dt + static_cast<double>(VariableDt(p2, p).dt);
        CHECK(std::fabs(sum - (p1 + p2) / 1e6) < 1e-6);
    }
    // 20 s at the cap with a live estimator and 1.5 ms spikes: game time tracks real time, and only the frames
    // around a spike leave the fixed step
    {
        SpinEstimator e(1000, 990);
        PaceModel m(t0);
        DtWindow w;
        int spikes = 0, unsnapped = 0;
        for (int i = 0; i < 3300; ++i) {
            const int64_t late = i % 1000 == 999 ? 1500 : 300;
            const int64_t start = m.end + 2500;
            const int64_t spin = e.SpinUs(start);
            const int64_t sleep = m.SleepFor(start, spin);
            const DtResult r = VariableDt(m.Frame(2500, spin, late), p);
            e.Slept(sleep, sleep + late, start + sleep + late, spin);
            if (late > spin) ++spikes;
            if (r.kind != DtKind::Snapped) ++unsnapped;
            w.Add(r);
        }
        CHECK(spikes == 3 && unsnapped <= 2 * spikes && e.SpinUs(m.end) == 415 && e.panics() == 0);
        CHECK(std::fabs(w.SpeedRatio(m.end - t0) - 1.0) < 0.001);
    }
}

void TimingTests() {
    // QPC -> us without overflow (10 MHz counter after ~29 years would overflow ticks*1e6 in int64)
    CHECK(TicksToUs(10'000'000, 10'000'000) == 1'000'000);
    CHECK(TicksToUs(15, 10'000'000) == 1);
    CHECK(TicksToUs(9'000'000'000'000'000'000LL / 1000, 10'000'000) == 900'000'000'000'000LL);
    CHECK(TicksToUs(5, 0) == 0);

    // engine target period: (int64)(1e6f / fps)
    CHECK(TargetFrameUs(60.f) == 16666);
    CHECK(TargetFrameUs(144.f) == 6944);
    CHECK(TargetFrameUs(172.f) == 5813);
    CHECK(TargetFrameUs(0.f) == 0);
    CHECK(TargetFrameUs(std::nanf("")) == 0);

    // limiter base: overshoot up to 4 ms carried over
    CHECK(NextLimiterBase(10'000, 0, 9'000) == 9'000);       // 1000 us late -> base = now - 1000
    CHECK(NextLimiterBase(20'000, 0, 9'000) == 16'000);      // 11 ms late -> carry capped at 4000
    CHECK(NextLimiterBase(1'000'000, 0, 6'944) == 996'000);  // first frame (base 0) -> now - 4000

    CHECK(SleepPortionUs(5000, 1000) == 4000);
    CHECK(SleepPortionUs(800, 1000) == 0);
    CHECK(SleepPortionUs(5000, 0) == 5000);
    SpinTests();

    CHECK(AutoTargetFps(0, true) == 60.f);
    CHECK(AutoTargetFps(60, true) == 60.f);
    CHECK(AutoTargetFps(60, false) == 60.f);
    CHECK(AutoTargetFps(144, true) == 141.f);
    CHECK(AutoTargetFps(175, true) == 172.f);
    CHECK(AutoTargetFps(144, false) == 144.f);  // no VRR: match the fixed refresh, never sit just below it

    CHECK(AchievedFps(0, 0) == 0.0);
    CHECK(AchievedFps(141, 1'000'000) == 141.0);
    CHECK(std::fabs(AchievedFps(6000, 60'000'000) - 100.0) < 1e-9);
    CHECK(SanitizeTargetFps(0.f) == 0.f);
    CHECK(SanitizeTargetFps(-1.f) == 0.f);
    CHECK(SanitizeTargetFps(std::nanf("")) == 0.f);
    CHECK(SanitizeTargetFps(10.f) == 30.f);
    CHECK(SanitizeTargetFps(144.f) == 144.f);
    CHECK(SanitizeTargetFps(9999.f) == 500.f);
    VariableDtTests();
}

void AspectTests() {
    // the game's own table: 16:9 / 16:10 need no change
    CHECK(EngineAspectKey(1920, 1080) == kKey16x9);
    CHECK(EngineAspectKey(2560, 1600) == kKey16x10);
    auto p = PlanAspect(2560, 1440);
    CHECK(p && !p->needed);
    p = PlanAspect(1920, 1200);
    CHECK(p && !p->needed);

    // ultrawide / super-ultrawide / odd monitors: the patched slot must make the engine (a) detect the
    // monitor (same integer key) and (b) list the monitor's own resolution in borderless/windowed mode.
    const uint32_t monitors[][2] = {{3440, 1440}, {2560, 1080}, {3840, 1600}, {5120, 1440}, {5120, 2160},
                                    {3840, 1080}, {2752, 1152}, {1280, 1024}, {1024, 768},  {2560, 1440 - 1}};
    for (const auto& m : monitors) {
        p = PlanAspect(m[0], m[1]);
        CHECK(p.has_value());
        if (!p) continue;
        const int32_t key = EngineAspectKey(m[0], m[1]);
        CHECK(p->needed);
        CHECK(p->key == key);
        CHECK(static_cast<int32_t>(p->value * 100000.0) == key);  // what the static initializer computes
        CHECK(EngineHeightFor(m[0], p->value) == m[1]);
        CHECK(EngineListAccepts(m[0], p->value, key, m[1]));
    }
    // engine semantics pinned: the list height is TRUNCATED (cvttsd2si), and plain h/w can land just below h
    CHECK(EngineHeightFor(3024, 1964.0 / 3024) == 1963);
    p = PlanAspect(3024, 1964);
    CHECK(p && EngineHeightFor(3024, p->value) == 1964 &&
          EngineListAccepts(3024, p->value, EngineAspectKey(3024, 1964), 1964));
    // exhaustive property over every supported monitor size (640..16384 x 480..w, ~126M pairs)
    uint64_t bad = 0;
    for (uint32_t w = 640; w <= 16384; ++w) {
        for (uint32_t h = 480; h <= w; ++h) {
            const int32_t key = EngineAspectKey(w, h);
            if (key == kKey16x9 || key == kKey16x10) continue;
            const auto q = PlanAspect(w, h);
            if (!q || static_cast<int32_t>(q->value * 100000.0) != key || EngineHeightFor(w, q->value) != h) ++bad;
        }
    }
    CHECK(bad == 0);

    // 3440x1440 concretely: key 41860, half size 1720x720 is listed too
    p = PlanAspect(3440, 1440);
    CHECK(p && p->key == 41860 && EngineListAccepts(1720, p->value, 41860, 1440));
    // invalid input
    CHECK(!PlanAspect(0, 0));
    CHECK(!PlanAspect(1080, 1920));  // portrait
    CHECK(!PlanAspect(320, 240));

    auto r = ParseResolution(L"3440x1440");
    CHECK(r && r->first == 3440 && r->second == 1440);
    r = ParseResolution(L" 2560 X 1080 ");
    CHECK(r && r->first == 2560 && r->second == 1080);
    CHECK(!ParseResolution(L"auto"));
    CHECK(!ParseResolution(L"3440x1440x2"));
    CHECK(!ParseResolution(L"3440-1440"));
    CHECK(!ParseResolution(L"100x100"));
    CHECK(!ParseResolution(L""));
    CHECK(!ParseResolution(nullptr));

    // wide UI canvas: the game keeps 1920x1080 at <= 16:9; wider screens get W*1080/H units
    CHECK(!WideCanvasWidth(1920, 1080, 0.f));
    CHECK(!WideCanvasWidth(2560, 1440, 0.f));
    CHECK(!WideCanvasWidth(3840, 2160, 0.f));
    CHECK(!WideCanvasWidth(1920, 1200, 0.f));  // 16:10: the game's own path (taller canvas)
    CHECK(!WideCanvasWidth(1024, 768, 0.f));
    CHECK(!WideCanvasWidth(0, 1440, 0.f));
    CHECK(!WideCanvasWidth(3440, 0, 0.f));
    auto cw = WideCanvasWidth(3440, 1440, 0.f);
    CHECK(cw && std::fabs(*cw - 2580.f) < 0.01f);
    cw = WideCanvasWidth(2560, 1080, 0.f);
    CHECK(cw && std::fabs(*cw - 2560.f) < 0.01f);
    cw = WideCanvasWidth(5120, 1440, 0.f);  // 32:9
    CHECK(cw && std::fabs(*cw - 3840.f) < 0.01f);
    cw = WideCanvasWidth(5120, 1440, 2.39f);  // capped at 21:9-ish
    CHECK(cw && std::fabs(*cw - 2.39f * 1080.f) < 0.01f);
    cw = WideCanvasWidth(3440, 1440, 10.f);  // a cap wider than the screen changes nothing
    CHECK(cw && std::fabs(*cw - 2580.f) < 0.01f);
    CHECK(!WideCanvasWidth(3440, 1440, 1.5f));  // a cap at or below 16:9 keeps the game's canvas
    CHECK(!WideCanvasWidth(3440, 1440, 16.f / 9.f));
    // never widens where the game's own float test chose a narrower branch
    for (uint32_t h = 480; h <= 4320; ++h) {
        for (uint32_t w = (h * 16) / 9 - 2; w <= (h * 16) / 9 + 2; ++w) {
            const bool gameWide = static_cast<float>(w) / static_cast<float>(h) >= 16.f / 9.f;
            const auto c = WideCanvasWidth(w, h, 0.f);
            if (c) CHECK(gameWide && *c > 1920.5f);
        }
    }
}

void DxPrefsTests() {
    const std::wstring global = L"VRROptimizeEnable=0;SwapEffectUpgradeEnable=0;";
    CHECK(ParseDxPref(global, L"SwapEffectUpgradeEnable") == std::optional<bool>(false));
    CHECK(ParseDxPref(global, L"VRROptimizeEnable") == std::optional<bool>(false));
    CHECK(!ParseDxPref(global, L"AutoHDREnable").has_value());
    CHECK(!ParseDxPref(L"", L"SwapEffectUpgradeEnable").has_value());
    CHECK(!ParseDxPref(L"SwapEffectUpgradeEnable=2;", L"SwapEffectUpgradeEnable").has_value());
    CHECK(ParseDxPref(L"GpuPreference=2;SwapEffectUpgradeEnable=1", L"SwapEffectUpgradeEnable") ==
          std::optional<bool>(true));
    CHECK(!ParseDxPref(L"XSwapEffectUpgradeEnable=1;", L"SwapEffectUpgradeEnable").has_value());
    // per-app wins over global; global used when the per-app string lacks the key
    CHECK(EffectiveDxPref(L"SwapEffectUpgradeEnable=1;", global, L"SwapEffectUpgradeEnable") ==
          std::optional<bool>(true));
    CHECK(EffectiveDxPref(L"GpuPreference=2;", global, L"SwapEffectUpgradeEnable") == std::optional<bool>(false));
    CHECK(!EffectiveDxPref(L"", L"", L"SwapEffectUpgradeEnable").has_value());
}

bool HasAdvice(const std::vector<std::string>& v, const char* needle) {
    for (const auto& s : v)
        if (s.find(needle) != std::string::npos) return true;
    return false;
}

void AdviceTests() {
    AdviceInput in;
    in.s.width = 3440;
    in.s.height = 1440;
    in.s.windowMode = 1;
    in.s.frameRate = 1;
    in.s.scalePercent = 100;
    in.s.monitorW = 3440;
    in.s.monitorH = 1440;
    in.engineFps = 141.f;
    in.refreshHz = 144;
    in.aspectPatched = true;
    in.aspectW = 3440;
    in.aspectH = 1440;
    CHECK(SettingsAdvice(in).empty());  // the recommended setup produces no warnings

    auto t = in;
    t.s.dynamicRes = true;
    CHECK(HasAdvice(SettingsAdvice(t), "dynamic resolution"));
    t = in;
    t.s.scalePercent = 125;
    CHECK(HasAdvice(SettingsAdvice(t), "4300x1800"));
    t = in;
    t.s.vsync = true;  // 141 <= 144: fine
    CHECK(SettingsAdvice(t).empty());
    t.engineFps = 165.f;
    CHECK(HasAdvice(SettingsAdvice(t), "permanently slow"));
    t = in;
    t.s.frameRate = 0;
    CHECK(HasAdvice(SettingsAdvice(t), "30 FPS"));
    t = in;
    t.s.windowMode = 2;
    CHECK(HasAdvice(SettingsAdvice(t), "exclusive"));
    t = in;
    t.s.windowMode = 0;
    CHECK(HasAdvice(SettingsAdvice(t), "windowed"));
    t = in;
    t.s.monitorW = 2560;
    t.s.monitorH = 1440;
    CHECK(HasAdvice(SettingsAdvice(t), "AspectFrom=2560x1440"));
    // at 60 FPS the dynamic-resolution / scale budget is the game's own: no warning
    t = in;
    t.engineFps = 60.f;
    t.s.dynamicRes = true;
    t.s.scalePercent = 125;
    CHECK(SettingsAdvice(t).empty());

    CHECK(!SpeedWarning(1.0, 141.0, 141.f, false, 0, false, 0).has_value());
    CHECK(!SpeedWarning(137.0 / 141.0, 137.0, 141.f, false, 0, false, 0).has_value());  // 97.2%
    CHECK(HasAdvice({*SpeedWarning(100.0 / 141.0, 100.0, 141.f, false, 0, false, 0)}, "VariableTimestep"));
    CHECK(!HasAdvice({*SpeedWarning(100.0 / 141.0, 100.0, 141.f, false, 0, false, 0)}, "press"));
    // with a working step key the advice names it first (live, no restart), then the ini option
    CHECK(HasAdvice({*SpeedWarning(100.0 / 141.0, 100.0, 141.f, false, 0, false, VK_F7)}, "press F7 (variable step)"));
    CHECK(HasAdvice({*SpeedWarning(100.0 / 141.0, 100.0, 141.f, false, 0, false, VK_F7)}, "VariableTimestep=1"));
    CHECK(!SpeedWarning(0.0, 141.0, 141.f, false, 0, false, 0).has_value());
    CHECK(!SpeedWarning(0.99, 100.0, 141.f, true, 0, false, 0).has_value());  // variable step below the cap: real time
    CHECK(HasAdvice({*SpeedWarning(0.8, 24.0, 141.f, true, 0, false, 0)}, "MaxDtMs"));
    // a loading screen / alt-tab in the window (the live log: 1 hitch of 838 ms, 88%) or a toggled step: no warning
    CHECK(!SpeedWarning(0.88, 143.9, 165.f, true, 1, false, 0).has_value());
    CHECK(!SpeedWarning(0.70, 100.0, 141.f, false, 2, false, 0).has_value());
    CHECK(!SpeedWarning(0.70, 100.0, 141.f, false, 0, true, 0).has_value());
    // a warning that stays due: first line, again after 1 min (6 periods), after 10 min (60), then never
    {
        SpeedWarningBackoff b(6, 60, 6);
        std::vector<int> at;
        int last = -1;
        for (int p = 0; p < 1000; ++p) {
            if (const char* sfx = b.Next(true, false, false)) {
                at.push_back(p);
                CHECK(std::string(sfx) == (at.size() == 3 ? " (not logged again)" : ""));
                last = p;
            }
        }
        CHECK((at == std::vector<int>{0, 6, 66}));
        CHECK(last == 66);
        // a toggle restarts the sequence at once, but lines stay at least 1 min apart
        SpeedWarningBackoff r(6, 60, 6);
        CHECK(r.Next(true, false, false) != nullptr);
        CHECK(r.Next(false, false, true) == nullptr);
        for (int p = 0; p < 4; ++p) CHECK(r.Next(true, false, false) == nullptr);
        const char* again = r.Next(true, false, false);
        CHECK(again != nullptr && std::string(again).empty());
        // after the final line only a restart lets the warning through again: a toggle, or 6 recovered periods in a
        // row (fewer, broken by a slow period, do not count)
        SpeedWarningBackoff f(6, 60, 6);
        int lines = 0;
        for (int p = 0; p < 200; ++p) lines += f.Next(true, false, false) ? 1 : 0;
        CHECK(lines == 3);
        for (int p = 0; p < 5; ++p) CHECK(f.Next(false, true, false) == nullptr);
        CHECK(f.Next(true, false, false) == nullptr);
        for (int p = 0; p < 5; ++p) CHECK(f.Next(false, true, false) == nullptr);
        CHECK(f.Next(true, false, false) == nullptr);
        for (int p = 0; p < 6; ++p) CHECK(f.Next(false, true, false) == nullptr);
        CHECK(f.Next(true, false, false) != nullptr);
        for (int p = 0; p < 200; ++p) f.Next(true, false, false);
        f.Next(false, false, true);
        CHECK(f.Next(true, false, false) != nullptr);
        // a speed that alternates between due and recovered every period still ends the sequence
        SpeedWarningBackoff a(6, 60, 6);
        std::vector<int> alt;
        for (int p = 0; p < 1000; ++p)
            if (a.Next(p % 2 == 0, p % 2 == 1, false)) alt.push_back(p);
        CHECK(alt.size() == 3);
        // windows without a due warning (hitches) neither log nor restart
        SpeedWarningBackoff h(6, 60, 6);
        CHECK(h.Next(true, false, false) != nullptr);
        for (int p = 0; p < 5; ++p) CHECK(h.Next(false, false, false) == nullptr);
        CHECK(h.Next(true, false, false) != nullptr);
        CHECK(h.Next(true, false, false) == nullptr);
    }
    // advice wording follows the configuration
    t = in;
    t.s.frameRate = 0;
    t.fpsFixEnabled = false;  // the 30 FPS option is the user's choice: the mod has no cap to offer
    CHECK(!HasAdvice(SettingsAdvice(t), "30 FPS"));
    t = in;
    t.s.monitorW = 2560;
    t.s.monitorH = 1440;
    CHECK(HasAdvice(SettingsAdvice(t), "(primary monitor)"));
    t.aspectFromIni = true;
    CHECK(HasAdvice(SettingsAdvice(t), "(AspectFrom in OPWSFix.ini)") && !HasAdvice(SettingsAdvice(t), "primary"));
}

void JoyFilterTests() {
    // the crash case observed: GameSir consumer-control collection bound to id 0 (DI8 type 0x1021c, 0 axes)
    CHECK(ClassifyJoyBinding(true, true, 0x0001021c, 0) == JoyBinding::NotAJoystick);
    CHECK(ShouldBlock(ClassifyJoyBinding(true, true, 0x0001021c, 0)));
    // the real pad on id 2 (gamepad 0x15, 5 axes) and other joystick classes pass
    CHECK(ClassifyJoyBinding(true, true, 0x00010215, 5) == JoyBinding::Usable);
    CHECK(ClassifyJoyBinding(true, true, 0x00010214, 2) == JoyBinding::Usable);
    CHECK(ClassifyJoyBinding(true, true, 0x00010216, 3) == JoyBinding::Usable);
    CHECK(ClassifyJoyBinding(true, true, 0x00010218, 4) == JoyBinding::Usable);
    // joystick class without axes, mouse/keyboard/generic/supplemental devices: blocked
    CHECK(ClassifyJoyBinding(true, true, 0x00010215, 0) == JoyBinding::NotAJoystick);
    CHECK(ClassifyJoyBinding(true, true, 0x00000112, 2) == JoyBinding::NotAJoystick);
    CHECK(ClassifyJoyBinding(true, true, 0x00000113, 0) == JoyBinding::NotAJoystick);
    CHECK(ClassifyJoyBinding(true, true, 0x00010211, 3) == JoyBinding::NotAJoystick);
    CHECK(ClassifyJoyBinding(true, true, 0x00010219, 3) == JoyBinding::NotAJoystick);
    // nothing bound / device unplugged: WinMM handles those safely, keep the original behavior
    CHECK(ClassifyJoyBinding(false, false, 0, 0) == JoyBinding::Unbound && !ShouldBlock(JoyBinding::Unbound));
    CHECK(ClassifyJoyBinding(true, false, 0x0001021c, 0) == JoyBinding::Absent && !ShouldBlock(JoyBinding::Absent));
    CHECK(!ShouldBlock(JoyBinding::Usable));

    // id map presented to the game (it only probes ids 0 and 1)
    std::array<JoyBinding, kJoyIds> b;
    b.fill(JoyBinding::Unbound);
    JoyMap m = BuildJoyMap(b);
    bool allNone = true;
    for (auto v : m) allNone = allNone && v == -1;
    CHECK(allNone);
    b[0] = JoyBinding::NotAJoystick;  // this PC: stale binding on 0, real pad on 2
    b[2] = JoyBinding::Usable;
    m = BuildJoyMap(b);
    CHECK(m[0] == 2 && m[1] == -1 && m[2] == -1 && m[15] == -1);
    b.fill(JoyBinding::Unbound);  // healthy setup: identity
    b[0] = JoyBinding::Usable;
    b[1] = JoyBinding::Usable;
    m = BuildJoyMap(b);
    CHECK(m[0] == 0 && m[1] == 1 && m[2] == -1);
    b.fill(JoyBinding::Unbound);  // absent / non-joystick entries are skipped, order kept
    b[1] = JoyBinding::Absent;
    b[3] = JoyBinding::Usable;
    b[5] = JoyBinding::NotAJoystick;
    b[9] = JoyBinding::Usable;
    b[15] = JoyBinding::Usable;
    m = BuildJoyMap(b);
    CHECK(m[0] == 3 && m[1] == 9 && m[2] == 15 && m[3] == -1);
}

bool HasWarning(const std::vector<std::string>& w, const char* needle) {
    for (const auto& s : w)
        if (s.find(needle) != std::string::npos) return true;
    return false;
}

struct TempIni {
    wchar_t path[MAX_PATH] = {};
    TempIni() {
        wchar_t dir[MAX_PATH];
        GetTempPathW(MAX_PATH, dir);
        GetTempFileNameW(dir, L"opw", 0, path);
    }
    ~TempIni() { DeleteFileW(path); }
    void Set(const wchar_t* sec, const wchar_t* key, const wchar_t* value) const {
        WritePrivateProfileStringW(sec, key, value, path);
    }
    Config Load(std::vector<std::string>* w = nullptr) const {
        if (w) w->clear();
        Config c = LoadConfig(path, w);
        if (w && std::getenv("OPWS_TEST_VERBOSE"))
            for (const auto& s : *w) std::printf("  ini warning: %s\n", s.c_str());
        return c;
    }
};

void LogTests() {
    CHECK(log::PreviousLogPath(L"C:\\g\\scripts\\OPWSFix.log") == L"C:\\g\\scripts\\OPWSFix.prev.log");
    CHECK(log::PreviousLogPath(L"C:\\a.b\\log") == L"C:\\a.b\\log.prev");
}

void KeyTests() {
    CHECK(ParseKey(L"F7") == VK_F7 && ParseKey(L" f24 ") == VK_F24 && ParseKey(L"0x76") == 0x76);
    CHECK(ParseKey(L"none") == 0 && ParseKey(L"NONE") == 0 && ParseKey(L"") == 0 && ParseKey(L"  ") == 0);
    CHECK(ParseKey(L"Home") == VK_HOME && ParseKey(L"home") == VK_HOME && ParseKey(L"END") == VK_END);
    CHECK(ParseKey(L"Insert") == VK_INSERT && ParseKey(L"Delete") == VK_DELETE && ParseKey(L"pageup") == VK_PRIOR &&
          ParseKey(L"PageDown") == VK_NEXT && ParseKey(L"Pause") == VK_PAUSE && ParseKey(L"ScrollLock") == VK_SCROLL);
    CHECK(ParseKey(L"a") == 'A' && ParseKey(L"Z") == 'Z' && ParseKey(L"F") == 'F');
    CHECK(ParseKey(L"0") == '0' && ParseKey(L"9") == '9');  // digit keys, not "none"
    CHECK(ParseKey(L"Numpad0") == VK_NUMPAD0 && ParseKey(L"numpad9") == VK_NUMPAD9);
    CHECK(ParseKey(L"0x01") == 1 && ParseKey(L"0XFE") == 0xFE && ParseKey(L"0x2a") == 0x2A);
    // inline comments and whitespace
    CHECK(ParseKey(L"F7 ; compare") == VK_F7 && ParseKey(L"F4#x") == VK_F4 && ParseKey(L" ; nothing") == 0);
    // rejected
    CHECK(!ParseKey(L"F25") && !ParseKey(L"F0") && !ParseKey(L"F7x") && !ParseKey(L"F100"));
    CHECK(!ParseKey(L"0xZZ") && !ParseKey(L"0x1FF") && !ParseKey(L"0x00") && !ParseKey(L"0xFF") && !ParseKey(L"0x"));
    CHECK(!ParseKey(L"banana") && !ParseKey(L"Numpad10") && !ParseKey(L"Page Up") && !ParseKey(L"-") &&
          !ParseKey(L"AB"));
    // canonical names; every code round-trips
    CHECK(KeyName(VK_F7) == "F7" && KeyName(VK_F10) == "F10" && KeyName(0) == "none" && KeyName(VK_HOME) == "Home");
    CHECK(KeyName(VK_PRIOR) == "PageUp" && KeyName(VK_NEXT) == "PageDown" && KeyName(VK_SCROLL) == "ScrollLock");
    CHECK(KeyName('A') == "A" && KeyName('5') == "5" && KeyName(VK_NUMPAD5) == "Numpad5" && KeyName(0x2A) == "0x2A");
    bool roundTrip = true;
    for (int vk = 0; vk <= 0xFE; ++vk) {
        const std::string name = KeyName(vk);
        if (ParseKey(std::wstring(name.begin(), name.end())) != vk) {
            std::printf("  key 0x%02X -> '%s' does not parse back\n", vk, name.c_str());
            roundTrip = false;
        }
    }
    CHECK(roundTrip);
    // FormatKeyName (no allocation, for the HUD export): the same text, truncated safely
    char key[kKeyNameSize];
    bool same = true;
    for (int vk = 0; vk <= 0xFE; ++vk) {
        FormatKeyName(vk, key, sizeof(key));
        same = same && KeyName(vk) == key;
    }
    CHECK(same);
    char tiny[4];
    FormatKeyName(VK_SCROLL, tiny, sizeof(tiny));
    CHECK(std::strcmp(tiny, "Scr") == 0);

    // clashes: the later key in the priority order is unbound, with one warning each
    int a = VK_F7, b = VK_F7, c = VK_F7;
    std::vector<std::string> w;
    DropKeyClashes({{"[A] K", &a}, {"[B] K", &b}, {"[C] K", &c}}, &w);
    CHECK(a == VK_F7 && b == 0 && c == 0 && w.size() == 2 && HasWarning(w, "[B] K=F7: the same key as [A] K"));
    a = 0, b = 0, c = VK_F4;
    w.clear();
    DropKeyClashes({{"[A] K", &a}, {"[B] K", &b}, {"[C] K", &c}}, &w);  // unbound keys never clash
    CHECK(a == 0 && b == 0 && c == VK_F4 && w.empty());
    a = VK_F4, b = VK_F7, c = VK_F4;
    DropKeyClashes({{"[A] K", &a}, {"[B] K", &b}, {"[C] K", &c}}, nullptr);
    CHECK(a == VK_F4 && b == VK_F7 && c == 0);
}

void ValueTests() {
    CHECK(CleanValue(L"  F7 ; compare ") == L"F7" && CleanValue(L"1#x") == L"1" && CleanValue(L"; all") == L"");
    for (const wchar_t* t : {L"1", L"true", L"TRUE", L"yes", L"On", L" on ; c"}) CHECK(ParseBool(t) == true);
    for (const wchar_t* t : {L"0", L"false", L"No", L"OFF", L"0 # c"}) CHECK(ParseBool(t) == false);
    for (const wchar_t* t : {L"", L"2", L"maybe", L"1x", L"y"}) CHECK(!ParseBool(t).has_value());
    CHECK(ParseInt(L"250") == 250L && ParseInt(L" -3 ; c") == -3L && ParseInt(L"+7") == 7L);
    CHECK(!ParseInt(L"") && !ParseInt(L"abc") && !ParseInt(L"12ms") && !ParseInt(L"1.5"));
    CHECK(ParseFloat(L"0,5") == 0.5f && ParseFloat(L"99.5 ; c") == 99.5f && ParseFloat(L"144") == 144.f);
    CHECK(!ParseFloat(L"") && !ParseFloat(L"abc") && !ParseFloat(L"1.0x") && !ParseFloat(L"inf") &&
          !ParseFloat(L"nan"));
}

void ConfigTests() {
    std::vector<std::string> w;
    // missing file: the defaults, one warning
    const Config missing = LoadConfig(L"Z:\\no\\such\\dir\\OPWSFix.ini", &w);
    CHECK(missing == Config{} && w.size() == 1 && HasWarning(w, "not found"));

    // the code defaults are the shipped ini (no line can be dropped or added without the other)
    {
        const Config d;
        CHECK(d.fpsEnabled && d.targetFps == 0.f && d.preciseLimiter && d.spinUs == 1000 && d.adaptiveSpin);
        CHECK(d.spinPermille == 990 && d.spinToggleVk == 0 && !d.variableTimestep && d.maxDtMs == 33.f &&
              d.hitchMs == 250 && d.toggleVk == VK_F7);
        CHECK(d.dpiAware && d.monitorAspect && d.aspectW == 0 && d.aspectH == 0 && d.joystickGuard);
        CHECK(d.wideUi && d.uiMaxAspect == 0.f && !d.movieFill && d.bgFill == BgFill::Slice && d.uiDumpVk == 0);
        CHECK(d.directMouse && d.mouseSensitivity == 1.f && d.mouseVerticalScale == 1.f && d.mouseSnipeScale == 1.f &&
              d.mouseUseGameSens && d.mouseToggleVk == VK_F4 && !d.perfLog);
        w.clear();
        const Config shipped = LoadConfig(OPWS_DIST_INI, &w);
        for (const auto& s : w) std::printf("  shipped ini warning: %s\n", s.c_str());
        CHECK(w.empty());
        CHECK(shipped == d);
        // its header names this version
        char first[256] = {};
        if (FILE* f = _wfopen(OPWS_DIST_INI, L"r")) {
            std::fgets(first, sizeof(first), f);
            std::fclose(f);
        }
        CHECK(std::strstr(first, "OPWSFix " OPWSFIX_VERSION_STR " ") != nullptr);
    }

    TempIni ini;
    Config c = ini.Load(&w);  // empty file: the defaults, no warnings
    CHECK(c == Config{} && w.empty());
    ini.Set(L"Mouse", L"DirectCamera", L"0");
    ini.Set(L"Mouse", L"Sensitivity", L"0,5");  // decimal comma accepted
    ini.Set(L"Mouse", L"VerticalScale", L"9");
    ini.Set(L"Mouse", L"AimingScale", L"0.5");
    ini.Set(L"Mouse", L"UseGameSensitivity", L"0");
    ini.Set(L"Mouse", L"ToggleKey", L"Insert");
    {
        const Config m = ini.Load(&w);
        CHECK(!m.directMouse && m.mouseVerticalScale == 4.f && m.mouseSnipeScale == 0.5f && !m.mouseUseGameSens &&
              m.mouseToggleVk == VK_INSERT);
        CHECK(std::fabs(m.mouseSensitivity - 0.5f) < 1e-6f);
        CHECK(w.size() == 1 && HasWarning(w, "[Mouse] VerticalScale=9: outside 0.25 to 4 - using 4"));
    }
    ini.Set(L"Framerate", L"AdaptiveSpin", L"off");
    CHECK(!ini.Load().adaptiveSpin);
    // wide UI keys
    ini.Set(L"Display", L"WideUI", L"off");
    ini.Set(L"Display", L"UIMaxAspect", L"2,39");
    ini.Set(L"Display", L"MovieFill", L"yes");
    {
        const Config m = ini.Load(&w);
        CHECK(!m.wideUi && m.movieFill && std::fabs(m.uiMaxAspect - 2.39f) < 1e-6f && !HasWarning(w, "[Display]"));
    }
    ini.Set(L"Display", L"UIMaxAspect", L"11");
    CHECK(ini.Load(&w).uiMaxAspect == 10.f && HasWarning(w, "[Display] UIMaxAspect=11: outside 0 to 10 - using 10"));
    ini.Set(L"Display", L"UIMaxAspect", L"1.5");  // never wider than 16:9: the cap would keep the game's UI
    CHECK(ini.Load(&w).uiMaxAspect == 0.f && HasWarning(w, "[Display] UIMaxAspect=1.5: a cap at or below 16:9"));
    ini.Set(L"Display", L"BackgroundFill", L"Cover");
    ini.Set(L"Diagnostics", L"UIDumpKey", L"F9");
    {
        const Config m = ini.Load(&w);
        CHECK(m.bgFill == BgFill::Cover && m.uiDumpVk == VK_F9);
    }
    ini.Set(L"Display", L"BackgroundFill", L"stretch");
    CHECK(ini.Load().bgFill == BgFill::Stretch);
    ini.Set(L"Display", L"BackgroundFill", L"off");
    CHECK(ini.Load().bgFill == BgFill::Off);
    ini.Set(L"Display", L"BackgroundFill", L"wobble");
    CHECK(ini.Load(&w).bgFill == BgFill::Slice && HasWarning(w, "[Display] BackgroundFill=wobble"));
    ini.Set(L"Display", L"BackgroundFill", L"slice");
    ini.Set(L"Diagnostics", L"UIDumpKey", L"none");
    ini.Set(L"Display", L"UIMaxAspect", L"0");
    ini.Set(L"Display", L"WideUI", L"1");
    ini.Set(L"Display", L"MovieFill", L"0");
    ini.Set(L"Mouse", L"Sensitivity", L"0.35");
    ini.Set(L"Mouse", L"VerticalScale", L"1");
    CHECK(std::fabs(ini.Load().mouseSensitivity - 0.35f) < 1e-6f);
    // explicit values + clamping (each clamp is logged)
    ini.Set(L"Framerate", L"TargetFPS", L"144 ; my monitor");
    ini.Set(L"Framerate", L"SpinMicroseconds", L"99999");
    ini.Set(L"Framerate", L"PreciseLimiter", L"false");
    ini.Set(L"Display", L"AspectFrom", L"2560x1080");
    ini.Set(L"Display", L"DpiAware", L"no");
    ini.Set(L"Input", L"JoystickGuard", L"0");
    ini.Set(L"Framerate", L"VariableTimestep", L"yes");
    ini.Set(L"Framerate", L"MaxDtMs", L"5");
    ini.Set(L"Framerate", L"HitchMs", L"99999");
    ini.Set(L"Framerate", L"ToggleKey", L"F8");
    ini.Set(L"Diagnostics", L"PerfLog", L"1");
    c = ini.Load(&w);
    CHECK(c.variableTimestep && c.maxDtMs == 16.7f && c.hitchMs == 2000 && c.toggleVk == VK_F8);
    CHECK(!c.joystickGuard && c.perfLog);
    CHECK(c.targetFps == 144.f && c.spinUs == 4000 && !c.preciseLimiter);
    CHECK(c.aspectW == 2560 && c.aspectH == 1080 && !c.dpiAware);
    CHECK(w.size() == 3 && HasWarning(w, "SpinMicroseconds=99999: outside 0 to 4000 - using 4000") &&
          HasWarning(w, "MaxDtMs=5: outside 16.7 to 33 - using 16.7") && HasWarning(w, "HitchMs=99999"));
    ini.Set(L"Framerate", L"SpinMicroseconds", L"1000");
    // unusable values: a warning each, and the DEFAULT (not 0 / off)
    ini.Set(L"Framerate", L"TargetFPS", L"abc");
    ini.Set(L"Display", L"AspectFrom", L"21:9");
    ini.Set(L"Framerate", L"MaxDtMs", L"99");
    ini.Set(L"Framerate", L"ToggleKey", L"banana");
    ini.Set(L"Framerate", L"Enabled", L"maybe");
    ini.Set(L"Framerate", L"HitchMs", L"300ms");
    c = ini.Load(&w);
    CHECK(c.targetFps == 0.f && c.aspectW == 0 && c.fpsEnabled && c.hitchMs == 250);
    CHECK(c.maxDtMs == 33.f && c.toggleVk == VK_F7);
    CHECK(w.size() == 6 && HasWarning(w, "[Framerate] ToggleKey=banana: not a key name") &&
          HasWarning(w, "using F7") && HasWarning(w, "[Framerate] Enabled=maybe") &&
          HasWarning(w, "AspectFrom=21:9") && HasWarning(w, "TargetFPS=abc") && HasWarning(w, "HitchMs=300ms"));
    ini.Set(L"Framerate", L"TargetFPS", L"10");
    ini.Set(L"Framerate", L"Enabled", L"1");
    ini.Set(L"Framerate", L"HitchMs", L"250");
    ini.Set(L"Framerate", L"MaxDtMs", L"33");
    ini.Set(L"Display", L"AspectFrom", L"Auto");
    ini.Set(L"Framerate", L"ToggleKey", L"");  // empty = none
    c = ini.Load(&w);
    CHECK(c.targetFps == 30.f && c.toggleVk == 0 && w.size() == 1 && HasWarning(w, "TargetFPS=10: outside 30"));
    ini.Set(L"Framerate", L"TargetFPS", L"0");
    ini.Set(L"Framerate", L"ToggleKey", L"F7");
    // adaptive spin percentile ([99, 100], decimal comma) and its toggle key
    CHECK(ini.Load().spinPermille == 990 && ini.Load().spinToggleVk == 0);
    ini.Set(L"Framerate", L"SpinPercentile", L"99,5");
    ini.Set(L"Framerate", L"SpinToggleKey", L"F2");
    c = ini.Load(&w);
    CHECK(c.spinPermille == 995 && c.spinToggleVk == VK_F2 && w.empty());
    ini.Set(L"Framerate", L"SpinPercentile", L"80");
    ini.Set(L"Framerate", L"SpinToggleKey", L"0x200");
    c = ini.Load(&w);
    CHECK(c.spinPermille == 990 && c.spinToggleVk == 0 && w.size() == 2);
    ini.Set(L"Framerate", L"SpinPercentile", L"101");
    CHECK(ini.Load().spinPermille == 1000);
    ini.Set(L"Framerate", L"SpinPercentile", L"abc");
    CHECK(ini.Load().spinPermille == 990);
    ini.Set(L"Framerate", L"SpinPercentile", L"99");
    // hotkey clashes: [Framerate] ToggleKey > [Mouse] ToggleKey > [Framerate] SpinToggleKey
    ini.Set(L"Framerate", L"SpinToggleKey", L"Insert");  // = [Mouse] ToggleKey
    c = ini.Load(&w);
    CHECK(c.spinToggleVk == 0 && c.mouseToggleVk == VK_INSERT && w.size() == 1 &&
          HasWarning(w, "[Framerate] SpinToggleKey=Insert: the same key as [Mouse] ToggleKey"));
    ini.Set(L"Mouse", L"ToggleKey", L"f7");  // = [Framerate] ToggleKey
    ini.Set(L"Framerate", L"SpinToggleKey", L"F7");
    c = ini.Load(&w);
    CHECK(c.toggleVk == VK_F7 && c.mouseToggleVk == 0 && c.spinToggleVk == 0 && w.size() == 2);
    ini.Set(L"Mouse", L"ToggleKey", L"F4");
    ini.Set(L"Framerate", L"SpinToggleKey", L"none");
    // typos are reported, not silently ignored
    ini.Set(L"Framerate", L"ToggleKye", L"F9");
    ini.Set(L"Mosue", L"DirectCamera", L"1");
    c = ini.Load(&w);
    CHECK(w.size() == 2 && HasWarning(w, "[Framerate] ToggleKye: unknown key") && HasWarning(w, "[Mosue]"));

    // keys of the other mod (OPWSUpscale.ini): release defaults when absent, the file's values otherwise
    TempIni up;
    Config k;
    CHECK(OtherModKeyClashes(k, up.path).empty());  // F7/F4 vs F10/F11/Home
    k.mouseToggleVk = VK_F10;
    k.spinToggleVk = VK_HOME;
    auto x = OtherModKeyClashes(k, up.path);
    CHECK(x.size() == 2 && HasWarning(x, "[Mouse] ToggleKey=F10 is also OPWSUpscale's [Upscaler] ToggleKey") &&
          HasWarning(x, "[HUD] ShowKey"));
    up.Set(L"Upscaler", L"ToggleKey", L"F9");
    up.Set(L"HUD", L"ShowKey", L"none");
    up.Set(L"GpuQueue", L"ToggleKey", L"F7 ; dev");
    x = OtherModKeyClashes(k, up.path);
    CHECK(x.size() == 1 && HasWarning(x, "[Framerate] ToggleKey=F7 is also OPWSUpscale's [GpuQueue] ToggleKey"));
}

void MouseTests() {
    const float d960 = 1.f / 960.f;
    MouseParams p;
    MouseInput in;
    in.mx = 10.f;
    in.my = -4.f;
    in.table = 2.f;
    in.gainPitch = 0.5f;
    in.gainYaw = 1.5f;
    // the game's 60 FPS yaw per count (table x gain / 960); pitch uses its own gain at the same base
    MouseDelta d = MouseStep(p, in);
    CHECK(std::fabs(d.yaw - 10.f * 2.f * 1.5f * d960) < 1e-7f && std::fabs(d.pitch - (-4.f * 2.f * 0.5f * d960)) < 1e-7f);
    // reverse bits: bit1 horizontal, bit0 vertical
    in.reverse = 2;
    CHECK(MouseStep(p, in).yaw == -d.yaw && MouseStep(p, in).pitch == d.pitch);
    in.reverse = 1;
    CHECK(MouseStep(p, in).yaw == d.yaw && MouseStep(p, in).pitch == -d.pitch);
    in.reverse = 0;
    // sensitivity / vertical / aiming factors, game level ignored
    p.sensitivity = 0.5f;
    p.verticalScale = 2.f;
    p.useGameSens = false;
    d = MouseStep(p, in);
    CHECK(std::fabs(d.yaw - 10.f * 0.5f * d960) < 1e-7f && std::fabs(d.pitch - (-4.f * 0.5f * 2.f * d960)) < 1e-7f);
    in.snipe = true;
    p.snipeScale = 0.25f;
    CHECK(std::fabs(MouseStep(p, in).yaw - d.yaw * 0.25f) < 1e-8f);
    // no frame time anywhere: the same input always gives the same angle; zero in, zero out; NaN-safe
    in.mx = in.my = 0.f;
    CHECK(MouseStep(p, in).yaw == 0.f && MouseStep(p, in).pitch == 0.f);
    in.mx = std::nanf("");
    CHECK(MouseStep(p, in).yaw == 0.f);
    // wrap
    const float pi = 3.14159265f;
    CHECK(std::fabs(WrapAngle(pi + 0.5f) - (-pi + 0.5f)) < 1e-5f && std::fabs(WrapAngle(-pi - 0.5f) - (pi - 0.5f)) < 1e-5f);
    CHECK(std::fabs(WrapAngle(7.f * 2.f * pi + 0.25f) - 0.25f) < 1e-4f && WrapAngle(0.3f) == 0.3f);
    CHECK(WrapAngle(std::nanf("")) == 0.f && WrapAngle(-pi) > 0.f);
}

uint64_t ReadU64(const uint8_t* p) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    return v;
}

OpwsHudState HudRequest() {
    OpwsHudState st;
    std::memset(&st, 0xCD, sizeof(st));  // garbage: FillHudState must write every field
    st.size = sizeof(OpwsHudState);
    st.version = kOpwsHudApiVersion;
    return st;
}

void HudTests() {
    // the shipped config: F7 and F4 bound, no spin key
    const Config def;
    HudSnapshot s;
    s.variableStep = {def.toggleVk, true, {false, 0}};
    s.mouseCamera = {def.mouseToggleVk, true, {true, 0}};
    s.limiterSpin = {def.spinToggleVk, true, {true, 0}};

    // size and version are checked before anything is written
    OpwsHudState st = HudRequest();
    CHECK(FillHudState(nullptr, s) == 0);
    st.size = sizeof(OpwsHudState) - 1;
    CHECK(FillHudState(&st, s) == 0 && static_cast<uint8_t>(st.mod[0]) == 0xCD);
    st = HudRequest();
    st.version = kOpwsHudApiVersion + 1;
    CHECK(FillHudState(&st, s) == 0 && static_cast<uint8_t>(st.mod[0]) == 0xCD);
    st = HudRequest();
    st.version = 0;
    CHECK(FillHudState(&st, s) == 0);
    st = HudRequest();
    st.size = sizeof(OpwsHudState) + 64;  // a newer caller with a larger buffer: accepted, size left as set
    CHECK(FillHudState(&st, s) == 1 && st.size == sizeof(OpwsHudState) + 64);

    st = HudRequest();
    CHECK(FillHudState(&st, s) == 1);
    CHECK(st.size == sizeof(OpwsHudState) && st.version == kOpwsHudApiVersion);
    CHECK(std::strcmp(st.mod, "OPWSFix") == 0 && std::strcmp(st.modVersion, OPWSFIX_VERSION_STR) == 0);
    CHECK(st.count == kHudEntryCount);
    const OpwsHudEntry& vs = st.entries[kHudVariableStep];
    const OpwsHudEntry& mc = st.entries[kHudMouseCamera];
    const OpwsHudEntry& sp = st.entries[kHudLimiterSpin];
    CHECK(std::strcmp(vs.label, "Variable timestep") == 0 && std::strcmp(vs.key, "F7") == 0 && vs.state == kOpwsHudOff);
    CHECK(std::strcmp(mc.label, "Direct mouse camera") == 0 && std::strcmp(mc.key, "F4") == 0 &&
          mc.state == kOpwsHudOn);
    CHECK(std::strcmp(sp.label, "Limiter spin") == 0 && sp.state == kOpwsHudHidden);  // SpinToggleKey=none
    CHECK(vs.value[0] == 0 && mc.value[0] == 0 && sp.value[0] == 0);
    for (uint32_t i = kHudEntryCount; i < kOpwsHudMaxEntries; ++i)
        CHECK(st.entries[i].state == kOpwsHudHidden && st.entries[i].label[0] == 0 && st.entries[i].changeSeq == 0);

    // spin key bound and the limiter running: a value entry
    s.limiterSpin.vk = VK_F8;
    st = HudRequest();
    CHECK(FillHudState(&st, s) == 1 && sp.state == kOpwsHudValue && std::strcmp(sp.value, "adaptive") == 0 &&
          std::strcmp(sp.key, "F8") == 0);
    s.limiterSpin.state.on = false;
    st = HudRequest();
    CHECK(FillHudState(&st, s) == 1 && sp.state == kOpwsHudValue && std::strcmp(sp.value, "fixed") == 0);

    // unbound key, or feature unavailable: hidden
    s.limiterSpin.available = false;     // no replacement limiter
    s.variableStep.vk = 0;               // [Framerate] ToggleKey=none
    s.mouseCamera.available = false;     // camera hook not installed
    st = HudRequest();
    CHECK(FillHudState(&st, s) == 1 && st.count == kHudEntryCount);
    CHECK(vs.state == kOpwsHudHidden && mc.state == kOpwsHudHidden && sp.state == kOpwsHudHidden);
    CHECK(sp.value[0] == 0 && std::strcmp(mc.key, "F4") == 0);
    s.variableStep = {VK_F7, false, {true, 0}};  // armed failed (engine step check)
    st = HudRequest();
    CHECK(FillHudState(&st, s) == 1 && vs.state == kOpwsHudHidden);

    // toggles: the start state is not a change; each flip counts one and is seen with its state
    ToggleState t;
    t.Set(true);
    CHECK(t.on() && t.Read().changeSeq == 0);
    CHECK(!t.Flip() && !t.on() && t.Read().changeSeq == 1 && !t.Read().on);
    CHECK(t.Flip() && t.Read().changeSeq == 2 && t.Read().on);
    t.Set(false);  // forced by the mod (feature disabled): not counted
    CHECK(!t.on() && t.Read().changeSeq == 2);
    s.mouseCamera = {VK_F4, true, t.Read()};
    st = HudRequest();
    CHECK(FillHudState(&st, s) == 1 && mc.changeSeq == 2 && mc.state == kOpwsHudOff);
    t.Flip();
    s.mouseCamera.state = t.Read();
    st = HudRequest();
    CHECK(FillHudState(&st, s) == 1 && mc.changeSeq == 3 && mc.state == kOpwsHudOn);
}

void ExeTests(const std::wstring& path) {
    if (path.empty()) {  // no exe configured (CMake OPWS_GAME_EXE): nothing to check
        std::printf("SKIP no game exe configured: set OPWS_GAME_EXE to <game folder>\\OPWS.exe\n");
        g_skipped = true;
        return;
    }
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {  // no game on this machine: nothing to check
        std::printf("SKIP game exe not found: %ls\n", path.c_str());
        g_skipped = true;
        return;
    }
    std::string err;
    auto img = LoadImageFromDisk(path, &err);
    if (!img) {
        std::printf("FAIL cannot load exe: %s\n", err.c_str());
        ++g_failures;
        return;
    }
    std::printf("code rva %#llx size %#zx, PE timestamp %#x\n",
                static_cast<unsigned long long>(img->code.begin - img->base), img->code.size, img->timeDateStamp);
    for (const auto& def : AllSignatures()) {
        const auto r = Resolve(*img, def);
        const bool rvaOk = r.rva() == def.knownRva;
        std::printf("%s %-18s matches=%zu rva=%#x known=%#x\n", (r.ok() && rvaOk) ? "ok  " : "FAIL", def.name,
                    r.matches, r.rva(), def.knownRva);
        CHECK(r.ok());
        CHECK(rvaOk);
    }

    // fps getter branch: movss xmm0,[rip+disp] -> 60.0f; ret; int3
    if (auto r = Resolve(*img, *FindSigDef("fps.getter_60")); r.ok()) {
        const uint8_t* a = r.address;
        CHECK(a[0] == 0xF3 && a[1] == 0x0F && a[2] == 0x10 && a[3] == 0x05 && a[8] == 0xC3 && a[9] == 0xCC);
        int32_t disp;
        std::memcpy(&disp, a + 4, 4);
        float sixty;
        std::memcpy(&sixty, a + 8 + disp, 4);
        CHECK(sixty == 60.f);
    }
    // aspect slot: 0.75 double, and the three doubles 16:9/16:10/4:3 in a row
    if (auto r = Resolve(*img, *FindSigDef("aspect.double_43")); r.ok()) {
        double d[3];
        std::memcpy(d, r.address - 16, sizeof(d));
        CHECK(d[0] == 0.5625 && d[1] == 0.625 && d[2] == 0.75);
    }
    // the integer table is filled at runtime (zero in the file), 8 bytes after the 16:9 entry
    if (auto r = Resolve(*img, *FindSigDef("aspect.int_43")); r.ok()) {
        int32_t k[3];
        std::memcpy(k, r.address - 8, sizeof(k));
        CHECK(k[0] == 0 && k[1] == 0 && k[2] == 0);
    }
    // limiter: referenced by vtable slots in .rdata (app::Engine and vw::EngineProxy)
    if (auto r = Resolve(*img, *FindSigDef("fps.limiter")); r.ok()) {
        const auto rdata = SectionRange(*img, ".rdata");
        CHECK(rdata.has_value());
        int refs = 0;
        const uint64_t va = img->preferredBase + r.rva();
        for (size_t off = 0; rdata && off + 8 <= rdata->size; off += 8)
            if (ReadU64(rdata->begin + off) == va) ++refs;
        std::printf("limiter vtable references in .rdata: %d\n", refs);
        CHECK(refs == 2);  // app::Engine and vw::EngineProxy
        // the replacement owns Engine+0x88: the limiter body must read and write it
        CHECK(!Scan(r.address, 0xCD, *ParsePattern("48 2B ?? 88 00 00 00"), 1).empty());
        CHECK(!Scan(r.address, 0xCD, *ParsePattern("48 89 ?? 88 00 00 00"), 1).empty());
        // the carry NextLimiterBase reproduces (base = now - min(over, 4000)), which the spin's late-frame analysis
        // relies on: mov eax,4000; cmp rbx,rax; cmovl rax,rbx
        const uint8_t carry[] = {0xB8, 0xA0, 0x0F, 0x00, 0x00, 0x48, 0x3B, 0xD8, 0x48, 0x0F, 0x4C, 0xC3};
        CHECK(std::memcmp(r.address + 0xA7, carry, sizeof(carry)) == 0);
    }
    // audio pin: the CRI server frequency site is call [rax+50h]; mulss xmm0,[2.0f]
    {
        const auto r = Resolve(*img, *FindSigDef("audio.server_freq"));
        CHECK(r.ok());
        if (r.ok()) {
            CHECK(r.address[0] == 0xFF && r.address[1] == 0x50 && r.address[2] == 0x50);
            CHECK(r.address[3] == 0xF3 && r.address[4] == 0x0F && r.address[5] == 0x59 && r.address[6] == 0x05);
            int32_t disp;
            std::memcpy(&disp, r.address + 7, 4);
            float two;
            std::memcpy(&two, r.address + 11 + disp, 4);
            CHECK(two == 2.0f);
        }
    }
    // variable step: the frame step reads Engine+0x28 exactly three times, all before the limiter call
    if (auto r = Resolve(*img, *FindSigDef("engine.dt_read")); r.ok()) {
        const uint8_t* step = r.address - (0x51EE26 - 0x51EDB0);  // frame step function start
        CHECK(step[0] == 0x48 && step[1] == 0x8B && step[2] == 0xC4);  // mov rax,rsp
        const auto reads = Scan(step, 0x480, *ParsePattern("F3 0F 10 ?? 28"), 8);
        int dtReads = 0;
        for (const uint8_t* p : reads)
            if ((p[3] & 0xC7) == 0x43) ++dtReads;  // modrm [rbx+disp8], any xmm
        std::printf("Engine+0x28 reads in the frame step: %d\n", dtReads);
        CHECK(dtReads == 3);
        // the dt goes by value to the movie-fade call right after the first read
        CHECK(r.address[5] == 0x48 && r.address[6] == 0x8B && r.address[7] == 0xCB && r.address[8] == 0xE8);
    }
    CHECK(FindImportSlot(*img, "WINMM.dll", "timeBeginPeriod") != nullptr);
    // joystick guard: the game calls WinMM's joystick API through its import table
    uint64_t* caps = FindImportSlot(*img, "WINMM.dll", "joyGetDevCapsW");
    uint64_t* pos = FindImportSlot(*img, "winmm.dll", "joyGetPosEx");
    std::printf("WinMM joystick IAT slots: joyGetDevCapsW rva %#llx, joyGetPosEx rva %#llx\n",
                caps ? static_cast<unsigned long long>(reinterpret_cast<uint8_t*>(caps) - img->base) : 0ull,
                pos ? static_cast<unsigned long long>(reinterpret_cast<uint8_t*>(pos) - img->base) : 0ull);
    CHECK(caps && pos && caps != pos);
    CHECK(FindImportSlot(*img, "WINMM.dll", "joyGetPos") == nullptr);
    CHECK(FindImportSlot(*img, "DINPUT.dll", "joyGetPosEx") == nullptr);
    // mouse camera: the update's layout, its two vtable slots (follow + aiming camera, found by RTTI)
    {
        const auto fn = Resolve(*img, *FindSigDef("camera.behavior_update"));
        const auto term = Resolve(*img, *FindSigDef("camera.mouse_term"));
        const auto eng = Resolve(*img, *FindSigDef("engine.ptr"));
        CHECK(fn.ok() && term.ok() && eng.ok() && term.address == fn.address + 0x290);
        CHECK(BehaviorLayoutMatches(*img, fn.address, eng.address));
        CHECK(!BehaviorLayoutMatches(*img, fn.address + 1, eng.address));
        const auto slots = FindMethodSlots(*img, fn.address);
        CHECK(slots.size() == 2);
        if (slots.size() == 2) {
            CHECK(slots[0].slot - img->base == 0x5D69E8 && slots[1].slot - img->base == 0x5D6A08);
            CHECK(slots[0].className == ".?AVGameCameraBehaviorForControl@system@app@@");
            CHECK(slots[1].className == ".?AVGameCameraBehaviorForSnipe@system@app@@");
            std::printf("camera update vtable slots: %s %#llx, %s %#llx\n", slots[0].className.c_str(),
                        static_cast<unsigned long long>(slots[0].slot - img->base), slots[1].className.c_str(),
                        static_cast<unsigned long long>(slots[1].slot - img->base));
        }
    }
    FreeLoadedImage(*img);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    bool ran = false;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--unit") == 0) {
            PatternTests();
            TimingTests();
            AspectTests();
            DxPrefsTests();
            AdviceTests();
            JoyFilterTests();
            LogTests();
            KeyTests();
            ValueTests();
            ConfigTests();
            MouseTests();
            HudTests();
            ran = true;
        } else if (std::wcscmp(argv[i], L"--exe") == 0) {
            ExeTests(i + 1 < argc ? argv[++i] : L"");
            ran = true;
        }
    }
    if (!ran) {
        std::printf("usage: opws_tests --unit | --exe <OPWS.exe>\n");
        return 2;
    }
    if (g_failures) {
        std::printf("%d FAILURE(S)\n", g_failures);
        return 1;
    }
    if (g_skipped) return kSkipExitCode;
    std::printf("all tests passed\n");
    return 0;
}
