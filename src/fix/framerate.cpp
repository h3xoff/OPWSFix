#include "framerate.h"

#include <windows.h>

#include <intrin.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#include "config.h"
#include "dxprefs.h"
#include "hotkey.h"
#include "log.h"
#include "memory.h"
#include "mousecam.h"
#include "pattern.h"
#include "signatures.h"
#include "timing.h"

namespace opwsfix {

namespace {

// app::Engine fields (docs/feasibility-and-architecture.md, 2(a)).
constexpr size_t kEngFps = 0x20;          // float: scheme fps
constexpr size_t kEngLimiterFps = 0x24;   // float: limiter target fps
constexpr size_t kEngDt = 0x28;           // float: fixed update step (1/fps)
constexpr size_t kEngLimiterBase = 0x88;  // int64: limiter clock (us); zeroed by the Engine constructor
                                          // (0 on the first limiter call), otherwise only touched by the limiter
constexpr size_t kEngNoLimit = 0xF9;      // byte: limiter disabled
constexpr size_t kLimiterSize = 0xCD;     // 0x14051bd00..0x14051bdcc

// ---- precise limiter (runs on the game's main thread, called through Engine vtable slot 28) ----
int64_t g_qpcFreq = 1;
int64_t g_spinUs = 1000;                  // fixed spin, and the adaptive maximum
int g_spinPermille = kDefaultSpinPermille;
ToggleState g_adaptiveSpin;               // current mode (SpinToggleKey flips it; on = adaptive)
std::atomic<bool> g_spinToggled{false};   // the mode changed since the last log line
Hotkey g_spinKey;                         // SpinToggleKey
SpinEstimator g_spinEst;                  // main thread only; fed in both modes
std::atomic<int64_t> g_estSpinUs{0};      // the adaptive estimate of the last frame, for the log
std::atomic<int64_t> g_spinSumUs{0};      // spin budget per paced frame, for the log
std::atomic<int64_t> g_spunSumUs{0};      // time actually spun (= CPU burnt by the spin)
std::atomic<uint64_t> g_pacedFrames{0};
std::atomic<uint64_t> g_lateWakes{0};      // the timer woke after the frame's deadline
std::atomic<uint64_t> g_overSnap{0};       // frames that ended more than DtParams::snapUs late
std::atomic<int64_t> g_worstOverUs{0};
std::atomic<uint64_t> g_stalls{0};         // sleeps far too late to be timer lateness (not recorded)
std::atomic<uint64_t> g_timerFailures{0};  // the timer could not be armed/waited: that frame spun instead
std::atomic<uint32_t> g_panicTotal{0};     // SpinEstimator::panics(), published for the log
uint32_t g_panicsLogged = 0;               // worker thread only
std::mutex g_spinLogLock;
LatenessHistogram g_lateLog;               // every recorded sleep since the last log line
std::atomic<uint64_t> g_frames{0};
std::atomic<uint64_t> g_slowFrames{0};
std::atomic<int64_t> g_worstFrameUs{0};
int64_t g_lastFrameEndUs = 0;  // main thread only
thread_local HANDLE t_timer = nullptr;

HANDLE CreateHighResTimer() {
    return CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
}

// False when the timer could not be used (InstallLimiter verified the timer type exists): the caller spins instead,
// and must not take the immediate return as a measured sleep.
bool SleepUs(int64_t us) {
    if (!t_timer) t_timer = CreateHighResTimer();  // once per thread (only the main thread calls this)
    LARGE_INTEGER due;
    due.QuadPart = -us * 10;  // relative, 100 ns units
    return t_timer && SetWaitableTimerEx(t_timer, &due, 0, nullptr, nullptr, nullptr, 0) &&
           WaitForSingleObject(t_timer, INFINITE) == WAIT_OBJECT_0;
}

// Frame-time statistics, measured end of one limiter call to the end of the next (= the real frame period).
void NoteFrameEnd(int64_t now, int64_t target) {
    if (g_lastFrameEndUs) {
        const int64_t frame = now - g_lastFrameEndUs;
        if (frame > g_worstFrameUs.load(std::memory_order_relaxed))
            g_worstFrameUs.store(frame, std::memory_order_relaxed);
        if (target > 0 && frame * 4 > target * 5) g_slowFrames.fetch_add(1, std::memory_order_relaxed);
    }
    g_lastFrameEndUs = now;
}

// ---- variable update step (timing.h): the limiter is the last thing of a frame, after the engine's three reads
// of Engine+0x28 (frame step 0x14051edb0), so a value written here is the step of the next frame ----
// Armed = the dt site was verified and the limiter is ours; the ToggleKey then switches the step in both directions,
// whatever VariableTimestep chose as the start state. Armed but off behaves exactly like the fixed step (Engine+0x28
// is not written).
std::atomic<bool> g_dtArmed{false};
ToggleState g_dtOn;                    // current mode (ToggleKey flips it)
std::atomic<bool> g_dtToggled{false};  // the mode changed since the last TakeDtWindow
DtParams g_dtParams;                   // fixedDt is read from the engine on the first limiter call
Hotkey g_dtKey;                        // [Framerate] ToggleKey
bool g_dtChecked = false;              // main thread only
std::mutex g_dtLock;
DtWindow g_dtWindow;

// Reads the engine's own step once, before the first write. It must be 1/fps: anything else means the field moved
// (game update). A zero means the engine is not initialised yet: try again on the next frame (nothing is written).
void CaptureFixedDt(const uint8_t* engine) {
    float fps, dt;
    std::memcpy(&fps, engine + kEngFps, sizeof(fps));
    std::memcpy(&dt, engine + kEngDt, sizeof(dt));
    if (dt == 0.f || fps == 0.f) return;
    g_dtChecked = true;
    if (!(dt > 0.f) || !(fps > 0.f) || std::fabs(dt * fps - 1.f) > 0.01f) {
        const bool wasArmed = g_dtArmed.exchange(false);
        g_dtOn.Set(false);
        OPWS_LOG("framerate: Engine dt %.6f is not 1/fps (fps %.1f): the engine layout changed (game update?)%s", dt,
                 fps, wasArmed ? " - variable step and its toggle key disabled, fixed step kept" : "");
        return;
    }
    g_dtParams.fixedDt = dt;
    if (g_dtArmed)
        OPWS_LOG("framerate: variable step %s - the engine's fixed step is %.3f ms (1/%.1f)",
                 g_dtOn.on() ? "ON" : "OFF until the toggle key is pressed", dt * 1000.f, fps);
}

void StepDt(uint8_t* engine, int64_t periodUs) {
    if (!g_dtChecked) CaptureFixedDt(engine);
    DtResult r;
    if (g_dtParams.fixedDt > 0.f) {
        if (g_dtArmed.load(std::memory_order_relaxed) && g_dtKey.Pressed()) {
            const bool on = g_dtOn.Flip();  // counts the change for the HUD
            g_dtToggled = true;
            if (!on) std::memcpy(engine + kEngDt, &g_dtParams.fixedDt, sizeof(float));
            OPWS_LOG("framerate: variable step %s (toggle key)", on ? "ON" : "OFF - fixed step, speed = FPS / cap");
        }
        // the fixed step advances a long frame (loading, alt-tab) by one step as well: counted, for the speed log
        r = {g_dtParams.fixedDt, periodUs > g_dtParams.hitchUs ? DtKind::Hitch : DtKind::Fixed};
        if (g_dtOn.on()) {
            r = VariableDt(periodUs, g_dtParams);
            std::memcpy(engine + kEngDt, &r.dt, sizeof(r.dt));
        }
    } else {
        if (!g_dtChecked) return;  // engine not initialised yet
        // Engine+0x28 did not hold 1/fps and is never written: record what it holds while it looks like a step,
        // so the game speed in the log still means something
        std::memcpy(&r.dt, engine + kEngDt, sizeof(r.dt));
        if (!(r.dt > 0.f && r.dt < 1.f)) return;
    }
    std::lock_guard<std::mutex> lock(g_dtLock);
    g_dtWindow.Add(r);
}

void PreciseWaitFrame(uint8_t* engine) {
    g_frames.fetch_add(1, std::memory_order_relaxed);
    PollMouseToggle();  // every frame, also in menus and cutscenes where the camera hook does not run
    float fps;
    std::memcpy(&fps, engine + kEngLimiterFps, sizeof(fps));
    const int64_t target = TargetFrameUs(fps);
    const int64_t prevEnd = g_lastFrameEndUs;
    if (engine[kEngNoLimit]) {
        const int64_t now = Framerate::NowUs();
        NoteFrameEnd(now, target);
        StepDt(engine, prevEnd ? now - prevEnd : 0);
        return;
    }
    int64_t base;
    std::memcpy(&base, engine + kEngLimiterBase, sizeof(base));
    int64_t now = Framerate::NowUs();
    if (g_spinKey.Pressed()) {
        const bool on = g_adaptiveSpin.Flip();  // counts the change for the HUD
        if (on)
            OPWS_LOG("framerate: limiter spin ADAPTIVE (p%.1f of the timer lateness) (spin toggle key)",
                     g_spinPermille / 10.0);
        else
            OPWS_LOG("framerate: limiter spin FIXED %lld us (spin toggle key)", static_cast<long long>(g_spinUs));
        g_spinToggled.store(true, std::memory_order_relaxed);
        now = Framerate::NowUs();  // the log I/O must not count as timer lateness
    }
    const int64_t est = g_spinEst.SpinUs(now);  // also in fixed mode: the log compares it with the fixed spin
    g_estSpinUs.store(est, std::memory_order_relaxed);
    const int64_t spin = g_adaptiveSpin.on() ? est : g_spinUs;
    const bool waits = now - base < target;
    if (waits) {
        g_spinSumUs.fetch_add(spin, std::memory_order_relaxed);
        g_pacedFrames.fetch_add(1, std::memory_order_relaxed);
    }
    int64_t spinStart = -1;
    bool timerOk = true;
    while (now - base < target) {
        const int64_t sleep = timerOk ? SleepPortionUs(target - (now - base), spin) : 0;
        if (sleep > 0) {
            if (!SleepUs(sleep)) {  // returned at once: spin the rest of this frame, record nothing
                timerOk = false;
                g_timerFailures.fetch_add(1, std::memory_order_relaxed);
                now = Framerate::NowUs();
                continue;
            }
            const int64_t after = Framerate::NowUs();
            if (g_spinEst.Slept(sleep, after - now, after, spin)) {
                std::lock_guard<std::mutex> lock(g_spinLogLock);
                g_lateLog.Add(after - now - sleep);
            } else {
                g_stalls.fetch_add(1, std::memory_order_relaxed);
            }
            g_panicTotal.store(g_spinEst.panics(), std::memory_order_relaxed);
            if (after - base > target) g_lateWakes.fetch_add(1, std::memory_order_relaxed);
            now = after;
            continue;
        }
        if (spinStart < 0) spinStart = now;
        _mm_pause();
        now = Framerate::NowUs();
    }
    if (spinStart >= 0) g_spunSumUs.fetch_add(now - spinStart, std::memory_order_relaxed);
    if (waits) {
        const int64_t over = now - base - target;  // > 0 only after a late wake
        if (over > g_dtParams.snapUs) g_overSnap.fetch_add(1, std::memory_order_relaxed);
        if (over > g_worstOverUs.load(std::memory_order_relaxed))
            g_worstOverUs.store(over, std::memory_order_relaxed);
    }
    base = NextLimiterBase(now, base, target);
    std::memcpy(engine + kEngLimiterBase, &base, sizeof(base));
    NoteFrameEnd(now, target);
    StepDt(engine, prevEnd ? now - prevEnd : 0);
}

unsigned PrimaryRefreshHz() {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    return EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) ? dm.dmDisplayFrequency : 0;
}

std::wstring ReadDxPrefs(const wchar_t* valueName) {
    wchar_t buf[512] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", valueName,
                     RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return {};
    return buf;
}

const char* PrefText(std::optional<bool> v) { return !v ? "default" : (*v ? "on" : "off"); }

// Borderless VRR needs a flip-model swapchain; the game creates a legacy blt one, so it depends on
// Windows upgrading it ("Optimizations for windowed games" = SwapEffectUpgradeEnable).
bool WindowedVrrPossible() {
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring perApp = n ? ReadDxPrefs(exe) : std::wstring();
    const std::wstring global = ReadDxPrefs(L"DirectXUserGlobalSettings");
    const auto upgrade = EffectiveDxPref(perApp, global, L"SwapEffectUpgradeEnable");
    const auto vrr = EffectiveDxPref(perApp, global, L"VRROptimizeEnable");
    OPWS_LOG("framerate: Windows 'Optimizations for windowed games' = %s, 'Variable refresh rate' = %s (%s)",
         PrefText(upgrade), PrefText(vrr), ParseDxPref(perApp, L"SwapEffectUpgradeEnable") ? "per-app" : "global");
    if (upgrade == false)
        OPWS_LOG("framerate: windowed-game optimizations are OFF: FreeSync cannot engage in borderless for this "
             "legacy swapchain. Turn them on for OPWS.exe in Settings > System > Display > Graphics, or use "
             "VSync in the game.");
    return upgrade != false;
}

}  // namespace

uint64_t Framerate::FrameCount() { return g_frames.load(std::memory_order_relaxed); }
int64_t Framerate::TakeWorstFrameUs() { return g_worstFrameUs.exchange(0, std::memory_order_relaxed); }
uint64_t Framerate::SlowFrameCount() { return g_slowFrames.load(std::memory_order_relaxed); }

Framerate::SpinStats Framerate::TakeSpinStats() {
    SpinStats s;
    const uint64_t n = g_pacedFrames.exchange(0, std::memory_order_relaxed);
    const int64_t sum = g_spinSumUs.exchange(0, std::memory_order_relaxed);
    const int64_t spun = g_spunSumUs.exchange(0, std::memory_order_relaxed);
    s.adaptive = g_adaptiveSpin.on();
    s.mixed = g_spinToggled.exchange(false, std::memory_order_relaxed);
    s.permille = g_spinPermille;
    s.avgSpinUs = n ? static_cast<double>(sum) / static_cast<double>(n) : 0.0;
    s.avgSpunUs = n ? static_cast<double>(spun) / static_cast<double>(n) : 0.0;
    s.estimateUs = g_estSpinUs.load(std::memory_order_relaxed);
    s.pacedFrames = n;
    s.lateWakes = g_lateWakes.exchange(0, std::memory_order_relaxed);
    s.overSnap = g_overSnap.exchange(0, std::memory_order_relaxed);
    s.stalls = g_stalls.exchange(0, std::memory_order_relaxed);
    s.timerFailures = g_timerFailures.exchange(0, std::memory_order_relaxed);
    s.snapUs = g_dtParams.snapUs;  // never written after startup
    s.worstOverUs = g_worstOverUs.exchange(0, std::memory_order_relaxed);
    const uint32_t panics = g_panicTotal.load(std::memory_order_relaxed);
    s.panics = panics - g_panicsLogged;
    g_panicsLogged = panics;
    std::lock_guard<std::mutex> lock(g_spinLogLock);
    s.lateness = std::exchange(g_lateLog, LatenessHistogram{});
    return s;
}
bool Framerate::VariableStepOn() { return g_dtOn.on(); }
ToggleState::Snapshot Framerate::VariableStepState() { return g_dtOn.Read(); }
ToggleState::Snapshot Framerate::AdaptiveSpinState() { return g_adaptiveSpin.Read(); }
bool Framerate::VariableStepArmed() { return g_dtArmed.load(); }
bool Framerate::TakeVariableStepToggled() { return g_dtToggled.exchange(false); }

DtWindow Framerate::TakeDtWindow() {
    std::lock_guard<std::mutex> lock(g_dtLock);
    return std::exchange(g_dtWindow, DtWindow{});
}

int64_t Framerate::NowUs() {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return TicksToUs(c.QuadPart, g_qpcFreq);
}

void Framerate::Init(const opws::ImageInfo& img, const Config& cfg) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcFreq = f.QuadPart;

    refreshHz_ = PrimaryRefreshHz();
    const bool vrr = WindowedVrrPossible();
    cap_ = cfg.targetFps > 0.f ? cfg.targetFps : AutoTargetFps(refreshHz_, vrr);
    OPWS_LOG("framerate: primary monitor %u Hz, TargetFPS=%.0f -> cap %.1f FPS%s", refreshHz_, cfg.targetFps, cap_,
         cfg.targetFps > 0.f ? "" : (vrr ? " (auto: refresh - 3 for VRR)" : " (auto: refresh, VRR unavailable)"));

    const bool getterOk = PatchGetter(img);
    if (getterOk) PinAudioServerFrequency(img);
    if (cfg.preciseLimiter) limiterActive_ = InstallLimiter(img, cfg);
    if (limiterActive_) RaiseTimerResolution(img);
    ConfigureVariableStep(img, cfg);
}

void Framerate::ConfigureVariableStep(const opws::ImageInfo& img, const Config& cfg) {
    g_dtParams.maxDt = cfg.maxDtMs / 1000.f;
    g_dtParams.hitchUs = static_cast<int64_t>(cfg.hitchMs) * 1000;
    if (!cfg.variableTimestep && !cfg.toggleVk) {
        OPWS_LOG("framerate: VariableTimestep=0 and no ToggleKey - fixed step (game speed = FPS / cap)");
        return;
    }
    if (!limiterActive_) {
        const std::string key = cfg.toggleVk ? " (and its ToggleKey " + KeyName(cfg.toggleVk) + ")" : "";
        OPWS_LOG("framerate: the variable step%s needs the precise limiter (PreciseLimiter=1) - fixed step kept",
                 key.c_str());
        return;
    }
    // The step is written where the engine keeps it; confirm the frame step still reads it from Engine+0x28.
    const auto r = opws::Resolve(img, *opws::FindSigDef("engine.dt_read"));
    if (!r.ok()) {
        OPWS_LOG("framerate: frame-step read of Engine+0x28 not found (matches=%zu) - fixed step kept, ToggleKey "
                 "inactive",
                 r.matches);
        return;
    }
    g_dtKey.Set(cfg.toggleVk);
    g_dtOn.Set(cfg.variableTimestep);
    g_dtArmed = true;
    OPWS_LOG("framerate: variable step available, starts %s (VariableTimestep=%d), toggle key %s: max step %.1f ms "
             "(the game slows down only below %.0f FPS), hitches over %d ms skipped",
             cfg.variableTimestep ? "ON" : "OFF", cfg.variableTimestep ? 1 : 0, KeyName(cfg.toggleVk).c_str(),
             cfg.maxDtMs, 1000.0 / cfg.maxDtMs, cfg.hitchMs);
}

bool Framerate::PatchGetter(const opws::ImageInfo& img) {
    const auto r = opws::Resolve(img, *opws::FindSigDef("fps.getter_60"));
    if (!r.ok()) {
        OPWS_LOG("framerate: fps getter not found (matches=%zu) - cap stays at 60", r.matches);
        return false;
    }
    // Current: movss xmm0,[rip+disp] (F3 0F 10 05 xx xx xx xx); ret (C3); int3 (CC) padding.
    std::vector<uint8_t> cur(10);
    if (!opws::SafeCopy(cur.data(), r.address, cur.size()) || cur[0] != 0xF3 || cur[1] != 0x0F || cur[2] != 0x10 ||
        cur[3] != 0x05 || cur[8] != 0xC3 || cur[9] != 0xCC) {
        OPWS_LOG("framerate: unexpected bytes at fps getter (rva %#x) - not patched", r.rva());
        return false;
    }
    // mov eax, <float bits>; movd xmm0, eax; ret   (10 bytes, uses the int3 padding byte)
    uint32_t bits;
    std::memcpy(&bits, &cap_, sizeof(bits));
    const std::vector<uint8_t> code = {0xB8, static_cast<uint8_t>(bits), static_cast<uint8_t>(bits >> 8),
                                       static_cast<uint8_t>(bits >> 16), static_cast<uint8_t>(bits >> 24),
                                       0x66, 0x0F, 0x6E, 0xC0, 0xC3};
    if (!opws::PatchBytes(r.address, code, cur)) {
        OPWS_LOG("framerate: patch of fps getter failed (rva %#x)", r.rva());
        return false;
    }
    OPWS_LOG("framerate: fps getter (rva %#x) now returns %.1f for the in-game '60 FPS' option", r.rva(), cap_);
    return true;
}

bool Framerate::PinAudioServerFrequency(const opws::ImageInfo& img) {
    const auto r = opws::Resolve(img, *opws::FindSigDef("audio.server_freq"));
    if (!r.ok()) {
        OPWS_LOG("audio: CRI server frequency site not found (matches=%zu) - audio follows the cap (may crackle)",
                 r.matches);
        return false;
    }
    // Current: call [rax+50h] (FF 50 50); mulss xmm0,[rip+disp] (F3 0F 59 05 disp32), where [disp] must be 2.0f.
    std::vector<uint8_t> cur(11);
    float two = 0.f;
    int32_t disp = 0;
    if (!opws::SafeCopy(cur.data(), r.address, cur.size()) || !opws::SafeCopy(&disp, r.address + 7, 4) ||
        !opws::SafeCopy(&two, r.address + 11 + disp, 4) || two != 2.0f) {
        OPWS_LOG("audio: unexpected code at the CRI server frequency site (rva %#x) - not patched", r.rva());
        return false;
    }
    // mov eax,120.0f (B8 00 00 F0 42); movd xmm0,eax (66 0F 6E C0); xchg ax,ax (66 90). The next instruction
    // stores xmm0 into the config unchanged; rax/rcx were clobbered by the replaced call anyway.
    const std::vector<uint8_t> code = {0xB8, 0x00, 0x00, 0xF0, 0x42, 0x66, 0x0F, 0x6E, 0xC0, 0x66, 0x90};
    if (!opws::PatchBytes(r.address, code, cur)) {
        OPWS_LOG("audio: patch of the CRI server frequency failed (rva %#x)", r.rva());
        return false;
    }
    OPWS_LOG("audio: CRI server frequency pinned to 120 Hz (rva %#x; the game used fps*2 = %.0f Hz)", r.rva(),
             cap_ * 2.f);
    return true;
}

void Framerate::RaiseTimerResolution(const opws::ImageInfo& img) {
    // Through the game's own import, exactly as its original limiter did around each wait.
    using TimeBeginPeriodFn = UINT(WINAPI*)(UINT);
    uint64_t* slot = opws::FindImportSlot(img, "WINMM.dll", "timeBeginPeriod");
    const auto fn = slot ? reinterpret_cast<TimeBeginPeriodFn>(*slot) : nullptr;
    const UINT rc = fn ? fn(1) : static_cast<UINT>(-1);
    if (rc == 0)
        OPWS_LOG("framerate: 1 ms timer resolution requested (the original limiter did this; CRI audio needs it)");
    else
        OPWS_LOG("framerate: timeBeginPeriod(1) failed (%u) - audio may crackle", rc);
}

bool Framerate::InstallLimiter(const opws::ImageInfo& img, const Config& cfg) {
    const auto r = opws::Resolve(img, *opws::FindSigDef("fps.limiter"));
    const auto rdata = opws::SectionRange(img, ".rdata");
    if (!r.ok() || !rdata) {
        OPWS_LOG("framerate: limiter not found (matches=%zu) - engine limiter kept", r.matches);
        return false;
    }
    // The replacement owns Engine+0x88: make sure this limiter is the one that reads and writes it.
    const auto readBase = opws::ParsePattern("48 2B ?? 88 00 00 00");   // sub reg,[reg+88h]
    const auto writeBase = opws::ParsePattern("48 89 ?? 88 00 00 00");  // mov [reg+88h],reg
    if (opws::Scan(r.address, kLimiterSize, *readBase, 1).empty() ||
        opws::Scan(r.address, kLimiterSize, *writeBase, 1).empty()) {
        OPWS_LOG("framerate: limiter body does not use Engine+0x88 as expected - engine limiter kept");
        return false;
    }
    if (HANDLE probe = CreateHighResTimer()) {
        CloseHandle(probe);
    } else {
        OPWS_LOG("framerate: high-resolution timers unavailable (error %lu) - engine limiter kept", GetLastError());
        return false;
    }
    g_spinUs = cfg.spinUs;
    g_spinPermille = cfg.spinPermille;
    g_adaptiveSpin.Set(cfg.adaptiveSpin);
    g_spinKey.Set(cfg.spinToggleVk);
    g_spinEst = SpinEstimator(cfg.spinUs, cfg.spinPermille);

    const auto target = reinterpret_cast<uint64_t>(r.address);
    const auto repl = reinterpret_cast<uint64_t>(&PreciseWaitFrame);
    std::vector<uint8_t> from(8), to(8);
    std::memcpy(from.data(), &target, 8);
    std::memcpy(to.data(), &repl, 8);
    int slots = 0;
    for (size_t off = 0; off + 8 <= rdata->size; off += 8) {
        uint8_t* p = rdata->begin + off;
        if (std::memcmp(p, from.data(), 8) != 0) continue;
        if (opws::PatchBytes(p, to, from)) {
            ++slots;
            OPWS_LOG("framerate: limiter vtable slot at rva %#x redirected", static_cast<unsigned>(p - img.base));
        }
    }
    if (slots == 0) {
        OPWS_LOG("framerate: no vtable slot references the limiter (rva %#x) - engine limiter kept", r.rva());
        return false;
    }
    if (cfg.adaptiveSpin)
        OPWS_LOG("framerate: precise limiter active (high-resolution timer; adaptive spin = p%.1f of the timer lateness "
                 "over %d s x1.125 + %lld us, within [%lld, %d] us; %d us until %u sleeps are in the window (needs at "
                 "least %u FPS) and for %lld s after %u late wakes in a second; spin toggle key %s)",
                 cfg.spinPermille / 10.0, SpinEstimator::kBuckets, static_cast<long long>(kSpinPadUs),
                 static_cast<long long>(kMinSpinUs), cfg.spinUs, cfg.spinUs,
                 SpinEstimator::RequiredSamples(cfg.spinPermille),
                 (SpinEstimator::RequiredSamples(cfg.spinPermille) + SpinEstimator::kBuckets - 2) /
                     (SpinEstimator::kBuckets - 1),
                 static_cast<long long>(SpinEstimator::kPanicHoldUs / 1'000'000), SpinEstimator::kPanicMisses,
                 KeyName(cfg.spinToggleVk).c_str());
    else
        OPWS_LOG("framerate: precise limiter active (high-resolution timer, fixed spin %d us; adaptive estimate logged "
                 "for comparison; spin toggle key %s)",
                 cfg.spinUs, KeyName(cfg.spinToggleVk).c_str());
    return true;
}

std::optional<float> Framerate::WaitEngineFps(const opws::ImageInfo& img) const {
    const auto r = opws::Resolve(img, *opws::FindSigDef("engine.ptr"));
    if (!r.ok()) {
        OPWS_LOG("framerate: engine pointer not found (matches=%zu)", r.matches);
        return std::nullopt;
    }
    for (int i = 0; i < 1200; ++i) {  // up to 5 minutes
        uint8_t* engine = nullptr;
        float fps = 0.f, lim = 0.f, dt = 0.f;
        if (opws::SafeCopy(&engine, r.address, sizeof(engine)) && engine &&
            opws::SafeCopy(&fps, engine + kEngFps, sizeof(fps)) && fps > 0.f) {
            opws::SafeCopy(&lim, engine + kEngLimiterFps, sizeof(lim));
            opws::SafeCopy(&dt, engine + kEngDt, sizeof(dt));
            OPWS_LOG("framerate: engine adopted fps=%.1f limiter=%.1f dt=%.6f s", fps, lim, dt);
            return fps;
        }
        Sleep(250);
    }
    OPWS_LOG("framerate: engine did not initialise within 5 minutes (diagnostics only)");
    return std::nullopt;
}

}  // namespace opwsfix
