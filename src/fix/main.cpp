// OPWSFix.asi - high frame rate + ultrawide/high resolution fix for ONE PIECE WORLD SEEKER.
// Loaded by Ultimate ASI Loader (winmm.dll, a static import of OPWS.exe). UAL loads plugins from the exe's
// patched kernel32 IAT before the CRT runs its static initializers, so everything that must precede the
// game's own startup (DPI awareness, fps getter, limiter, aspect table) is applied synchronously here; only
// diagnostics run on a worker thread. Patches touch the running process only; the exe on disk is never
// modified. All locations come from AOB signatures; each feature is skipped if its signature fails.
#include <windows.h>

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "advice.h"
#include "config.h"
#include "crashlog.h"
#include "display.h"
#include "joyguard.h"
#include "mousecam.h"
#include "framerate.h"
#include "hudexport.h"
#include "log.h"
#include "pe_image.h"
#include "timing.h"
#include "version.h"
#include "wideui.h"
#include "win.h"

namespace {

constexpr const char* kVersion = OPWSFIX_VERSION_STR;
constexpr uint32_t kSupportedTimestamp = 0x5DD2F17E;  // OPWS.exe of Steam build 4402468
constexpr DWORD kSpeedLogPeriodMs = 10'000;

opwsfix::Config g_cfg;
opwsfix::Framerate g_framerate;
opwsfix::Display g_display;
opws::ImageInfo g_img;

// "1 frame", "2 frames"
std::string Count(unsigned long long n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

// A lateness percentile for the log: the overflow bin has no upper edge.
std::string LatenessText(int64_t us) {
    char buf[24];
    if (us >= opwsfix::LatenessHistogram::kOverflowUs)
        std::snprintf(buf, sizeof(buf), ">=%lld", static_cast<long long>(opwsfix::LatenessHistogram::kOverflowUs));
    else
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(us));
    return buf;
}

// Limiter spin of the last period (only when frames waited): what was budgeted and actually spun, the adaptive
// estimate (also in fixed mode, for an A/B), the timer lateness distribution and the frames it made late.
void LogSpinStats(const opwsfix::Framerate::SpinStats& sp) {
    if (!sp.pacedFrames) return;
    char mode[32];
    if (sp.mixed)
        std::snprintf(mode, sizeof(mode), "mixed (toggled)");
    else if (sp.adaptive)
        std::snprintf(mode, sizeof(mode), "adaptive p%.1f", sp.permille / 10.0);
    else
        std::snprintf(mode, sizeof(mode), "fixed");
    OPWS_LOG("framerate: limiter spin %s: %.0f us budget, %.0f us spun per waiting frame (%s); adaptive estimate now "
             "%lld us, %s",
             mode, sp.avgSpinUs, sp.avgSpunUs, Count(sp.pacedFrames, "waiting frame", "waiting frames").c_str(),
             static_cast<long long>(sp.estimateUs), Count(sp.panics, "panic hold", "panic holds").c_str());
    const auto& h = sp.lateness;
    if (h.count() == 0) {  // every wait was shorter than the spin (frame rate below or near the cap)
        OPWS_LOG("framerate: no timer sleeps in this period (every wait was shorter than the spin)%s",
                 sp.timerFailures ? " - the timer failed, frames spun instead" : "");
        return;
    }
    OPWS_LOG("framerate: timer lateness p50/p90/p99/p99.9/max %s/%s/%s/%s/%lld us over %s (%u over 2 ms, %s ignored, "
             "%s); %s after the deadline, %s more than %lld us late (worst +%lld us)",
             LatenessText(h.QuantileUs(500)).c_str(), LatenessText(h.QuantileUs(900)).c_str(),
             LatenessText(h.QuantileUs(990)).c_str(), LatenessText(h.QuantileUs(999)).c_str(),
             static_cast<long long>(h.maxUs()), Count(h.count(), "sleep", "sleeps").c_str(), h.overflow(),
             Count(sp.stalls, "stall", "stalls").c_str(),
             Count(sp.timerFailures, "timer failure", "timer failures").c_str(),
             Count(sp.lateWakes, "wake", "wakes").c_str(), Count(sp.overSnap, "frame", "frames").c_str(),
             static_cast<long long>(sp.snapUs), static_cast<long long>(sp.worstOverUs));
}

// Real frame rate and game speed during play. Game speed = game time advanced (sum of the engine's steps) per
// second of real time: FPS / cap with the fixed step, ~100% with the variable step. The statistics are written only
// with PerfLog=1; a speed warning is always written, backing off while it stays due: the first line, again after 1
// minute, then after 10 minutes, then not again until the speed recovers or the step mode is toggled.
void LogSpeedForever() {
    opwsfix::SpeedWarningBackoff backoff(static_cast<int>(60'000 / kSpeedLogPeriodMs),
                                         static_cast<int>(600'000 / kSpeedLogPeriodMs),
                                         static_cast<int>(60'000 / kSpeedLogPeriodMs));
    uint64_t lastFrames = opwsfix::Framerate::FrameCount();
    uint64_t lastSlow = opwsfix::Framerate::SlowFrameCount();
    int64_t lastUs = opwsfix::Framerate::NowUs();
    opwsfix::Framerate::TakeWorstFrameUs();
    opwsfix::Framerate::TakeDtWindow();
    opwsfix::Framerate::TakeVariableStepToggled();
    for (;;) {
        Sleep(kSpeedLogPeriodMs);
        const uint64_t frames = opwsfix::Framerate::FrameCount();
        const uint64_t slow = opwsfix::Framerate::SlowFrameCount();
        const int64_t now = opwsfix::Framerate::NowUs();
        const opwsfix::DtWindow dt = opwsfix::Framerate::TakeDtWindow();
        const bool variable = opwsfix::Framerate::VariableStepOn();
        const bool toggled = opwsfix::Framerate::TakeVariableStepToggled();
        const int64_t worstUs = opwsfix::Framerate::TakeWorstFrameUs();
        const opwsfix::Framerate::SpinStats spin = opwsfix::Framerate::TakeSpinStats();
        const double fps = opwsfix::AchievedFps(frames - lastFrames, now - lastUs);
        const double speed = dt.SpeedRatio(now - lastUs);
        if (g_cfg.perfLog) {
            OPWS_LOG("framerate: %.1f FPS avg over %.0f s (cap %.0f), game speed %.0f%%, worst frame %.1f ms, %s over "
                     "budget | %s step %.2f/%.2f/%.2f ms (min/avg/max), %llu clamped, %s",
                     fps, (now - lastUs) / 1e6, g_framerate.cap(), 100.0 * speed, worstUs / 1000.0,
                     Count(slow - lastSlow, "frame", "frames").c_str(),
                     toggled ? "mixed (toggled)" : (variable ? "variable" : "fixed"), dt.minSec() * 1000.0,
                     dt.avgSec() * 1000.0, dt.maxSec() * 1000.0, static_cast<unsigned long long>(dt.clamped()),
                     Count(dt.hitches(), "hitch", "hitches").c_str());
            LogSpinStats(spin);
        }
        const auto w = opwsfix::SpeedWarning(speed, fps, g_framerate.cap(), variable, dt.hitches(), toggled,
                                             opwsfix::Framerate::VariableStepArmed() ? g_cfg.toggleVk : 0);
        if (const char* suffix = backoff.Next(w.has_value(), speed >= opwsfix::kRecoveredSpeedRatio, toggled))
            OPWS_LOG("WARNING %s%s", w->c_str(), suffix);
        lastFrames = frames;
        lastSlow = slow;
        lastUs = now;
    }
}

// Startup advice from the settings the game adopted (when its settings object is found), then the speed log.
DWORD WINAPI DiagnosticsThread(LPVOID) {
    opwsfix::AdviceInput in;
    in.fpsFixEnabled = g_cfg.fpsEnabled;
    if (g_cfg.fpsEnabled) in.engineFps = g_framerate.WaitEngineFps(g_img).value_or(0.f);
    const auto settings = g_display.WaitSettings(g_img);
    opwsfix::EnsureCrashFilter();  // the game's CRT replaced it during its startup
    if (settings) {
        in.s = *settings;
        in.refreshHz = g_framerate.refreshHz();
        in.aspectPatched = g_display.aspectPatched();
        in.aspectW = g_display.aspectW();
        in.aspectH = g_display.aspectH();
        in.aspectFromIni = g_cfg.aspectW != 0;
        for (const auto& a : opwsfix::SettingsAdvice(in)) OPWS_LOG("WARNING %s", a.c_str());
    }
    if (g_framerate.limiterActive()) LogSpeedForever();  // the speed data comes from the replacement limiter
    return 0;
}

// One line with the hotkeys that work in this session, and why a bound key does not.
void LogHotkeys() {
    std::string on, off;
    const auto add = [&](int vk, const char* what, bool works, const char* why) {
        if (!vk) return;
        std::string& out = works ? on : off;
        out += (out.empty() ? "" : ", ") + opwsfix::KeyName(vk) + " " + what;
        if (!works) out += std::string(" (") + why + ")";
    };
    add(g_cfg.toggleVk, opwsfix::Framerate::VariableStepOn() ? "variable step (now ON)" : "variable step (now OFF)",
        opwsfix::Framerate::VariableStepArmed(), "needs Enabled=1 and PreciseLimiter=1, see the framerate lines");
    add(g_cfg.mouseToggleVk, "direct mouse camera", opwsfix::MouseCameraActive(),
        g_cfg.directMouse ? "the direct camera is not installed, see the mouse lines" : "needs DirectCamera=1");
    add(g_cfg.spinToggleVk, "limiter spin adaptive/fixed", g_framerate.limiterActive(),
        "needs Enabled=1 and PreciseLimiter=1");
    OPWS_LOG("hotkeys: %s%s%s", on.empty() ? "none active" : on.c_str(), off.empty() ? "" : " | inactive: ",
             off.c_str());
}

void Startup(HMODULE self) {
    const std::wstring dir = opws::ModuleDir(self);
    opws::log::Open(dir + L"OPWSFix.log");
    opwsfix::InstallCrashLog();
    std::vector<std::string> warnings;
    g_cfg = opwsfix::LoadConfig(dir + L"OPWSFix.ini", &warnings);
    // only when OPWSUpscale is installed next to us: its uninstall keeps OPWSUpscale.ini, which alone means nothing
    if (opws::FileExists(dir + L"OPWSUpscale.asi"))
        for (auto& w : opwsfix::OtherModKeyClashes(g_cfg, dir + L"OPWSUpscale.ini")) warnings.push_back(std::move(w));
    for (const auto& w : warnings) OPWS_LOG("WARNING %s", w.c_str());
    char spinMode[32];
    if (g_cfg.adaptiveSpin)
        std::snprintf(spinMode, sizeof(spinMode), "adaptive max, p%.1f", g_cfg.spinPermille / 10.0);
    else
        std::snprintf(spinMode, sizeof(spinMode), "fixed");
    char aspectFrom[32] = "auto";
    if (g_cfg.aspectW) std::snprintf(aspectFrom, sizeof(aspectFrom), "%ux%u", g_cfg.aspectW, g_cfg.aspectH);
    OPWS_LOG("OPWSFix %s | fps enabled=%d target=%.0f precise=%d spin=%d (%s) variableStep=%d maxDt=%.1fms hitch=%dms "
             "| dpi=%d monitorAspect=%d aspectFrom=%s wideUI=%d uiMaxAspect=%.3g movieFill=%d | joystickGuard=%d "
             "| directCamera=%d | perfLog=%d",
             kVersion, g_cfg.fpsEnabled, g_cfg.targetFps, g_cfg.preciseLimiter, g_cfg.spinUs, spinMode,
             g_cfg.variableTimestep, g_cfg.maxDtMs, g_cfg.hitchMs, g_cfg.dpiAware, g_cfg.monitorAspect, aspectFrom,
             g_cfg.wideUi, g_cfg.uiMaxAspect, g_cfg.movieFill, g_cfg.joystickGuard, g_cfg.directMouse, g_cfg.perfLog);

    auto img = opws::DescribeImage(reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr)));
    if (!img) {
        OPWS_LOG("cannot parse main module headers - nothing applied");
        return;
    }
    g_img = *img;
    if (g_img.timeDateStamp == kSupportedTimestamp)
        OPWS_LOG("game image at %p: Steam build 4402468 (PE timestamp %#x)", static_cast<void*>(g_img.base),
             g_img.timeDateStamp);
    else
        OPWS_LOG("game image at %p: PE timestamp %#x is not the supported build (%#x) - each feature applies only if "
             "its signatures still match",
             static_cast<void*>(g_img.base), g_img.timeDateStamp, kSupportedTimestamp);

    if (g_cfg.dpiAware) g_display.ApplyDpiAwareness();  // first: monitor queries below must see real pixels
    if (g_cfg.fpsEnabled) g_framerate.Init(g_img, g_cfg);
    if (g_cfg.monitorAspect) g_display.PatchAspect(g_img, g_cfg);
    if (g_cfg.wideUi) opwsfix::InstallWideUi(g_img, g_cfg);
    if (g_cfg.movieFill) g_display.PatchMovieFill(g_img);
    if (g_cfg.joystickGuard) opwsfix::InstallJoystickGuard(g_img);
    opwsfix::InstallMouseCamera(g_img, g_cfg);
    opwsfix::InitHudExport(g_cfg, g_framerate.limiterActive());
    LogHotkeys();

    if (HANDLE t = CreateThread(nullptr, 0, DiagnosticsThread, nullptr, 0, nullptr)) CloseHandle(t);
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        Startup(module);
    } else if (reason == DLL_PROCESS_DETACH) {
        opwsfix::LogProcessExit(reserved != nullptr);
    }
    return TRUE;
}
