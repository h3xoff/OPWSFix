#include "display.h"

#include <windows.h>

#include "aspect.h"
#include "log.h"
#include "memory.h"
#include "signatures.h"

namespace opwsfix {

namespace {

// Graphics settings object (docs/feasibility-and-architecture.md, 2(b)).
#pragma pack(push, 1)
struct SettingsView {
    uint16_t width;        // +0x40
    uint16_t height;       // +0x42
    uint32_t windowMode;   // +0x44: 0 windowed, 1 borderless, 2 exclusive
    uint32_t frameRate;    // +0x48: 0 = 30, 1 = 60 (cap)
    uint32_t scaleIndex;   // +0x4c: 100/125/150/175/200 %
    uint8_t dynamicRes;    // +0x50
    uint8_t vsync;         // +0x51
};
#pragma pack(pop)
constexpr size_t kSetView = 0x40;
constexpr size_t kSetListCount = 0x08;
constexpr size_t kSetAspectIndex = 0x74;
constexpr size_t kSetAspectSupported = 0x78;
constexpr size_t kSetMonitorW = 0x7A;  // cached by the startup apply (monitor of the game window)
constexpr size_t kSetMonitorH = 0x7C;

bool PrimaryMonitorSize(uint32_t& w, uint32_t& h) {
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) return false;
    w = static_cast<uint32_t>(mi.rcMonitor.right - mi.rcMonitor.left);
    h = static_cast<uint32_t>(mi.rcMonitor.bottom - mi.rcMonitor.top);
    return true;
}

const char* AwarenessName(DPI_AWARENESS a) {
    switch (a) {
        case DPI_AWARENESS_UNAWARE: return "unaware (virtualized)";
        case DPI_AWARENESS_SYSTEM_AWARE: return "system aware";
        case DPI_AWARENESS_PER_MONITOR_AWARE: return "per-monitor aware";
        default: return "unknown";
    }
}

}  // namespace

void Display::ApplyDpiAwareness() {
    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        OPWS_LOG("display: requested per-monitor DPI awareness (v2)");
    else
        OPWS_LOG("display: SetProcessDpiAwarenessContext failed (error %lu; already set by a compatibility option?)",
             GetLastError());
    // What is actually in effect decides whether the game sees real pixels.
    const DPI_AWARENESS a = GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext());
    uint32_t w = 0, h = 0;
    PrimaryMonitorSize(w, h);
    OPWS_LOG("display: DPI awareness in effect: %s; primary monitor as seen by the game: %ux%u", AwarenessName(a), w, h);
    if (a == DPI_AWARENESS_UNAWARE)
        OPWS_LOG("display: WARNING the game still sees a DPI-virtualized desktop: resolutions above it stay hidden. "
             "Clear 'Override high DPI scaling' in OPWS.exe Properties > Compatibility");
}

bool Display::PatchAspect(const opws::ImageInfo& img, const Config& cfg) {
    uint32_t w = cfg.aspectW, h = cfg.aspectH;
    if (!w && !PrimaryMonitorSize(w, h)) {
        OPWS_LOG("display: cannot read the monitor size - aspect not changed");
        return false;
    }
    const auto plan = PlanAspect(w, h);
    if (!plan) {
        OPWS_LOG("display: no engine-compatible aspect value for %ux%u - aspect not changed", w, h);
        return false;
    }
    if (!plan->needed) {
        OPWS_LOG("display: %ux%u is 16:9/16:10 (key %d), already supported - aspect not changed", w, h, plan->key);
        return true;
    }
    const auto rd = opws::Resolve(img, *opws::FindSigDef("aspect.double_43"));
    const auto ri = opws::Resolve(img, *opws::FindSigDef("aspect.int_43"));
    if (!rd.ok() || !ri.ok()) {
        OPWS_LOG("display: aspect table not found (matches=%zu/%zu) - aspect not changed", rd.matches, ri.matches);
        return false;
    }
    double cur = 0.0;
    int32_t curKey = 0;
    opws::SafeCopy(&cur, rd.address, sizeof(cur));
    opws::SafeCopy(&curKey, ri.address, sizeof(curKey));
    if (cur != 0.75) {
        OPWS_LOG("display: aspect slot holds %.6f, expected 0.75 (4:3) - aspect not changed", cur);
        return false;
    }
    // The integer copy is filled by a static initializer from the double. The plugin normally runs before it
    // (curKey == 0) and the initializer then derives the same key; writing it too covers a late load.
    if (!opws::SafeWrite(reinterpret_cast<double*>(rd.address), plan->value)) {
        OPWS_LOG("display: write to the aspect table failed - aspect not changed");
        return false;
    }
    if (!opws::SafeWrite(reinterpret_cast<int32_t*>(ri.address), plan->key)) {
        opws::SafeWrite(reinterpret_cast<double*>(rd.address), cur);  // all or nothing
        OPWS_LOG("display: write to the aspect table's integer copy failed - aspect not changed");
        return false;
    }
    patched_ = true;
    aspectW_ = w;
    aspectH_ = h;
    OPWS_LOG("display: aspect slot 4:3 -> %ux%u (h/w %.9f, key %d; integer copy was %d)", w, h, plan->value, plan->key,
         curKey);
    return true;
}

bool Display::PatchMovieFill(const opws::ImageInfo& img) {
    const auto r = opws::Resolve(img, *opws::FindSigDef("movie.fit_branch"));
    if (!r.ok()) {
        OPWS_LOG("display: movie fit code not found (matches=%zu) - movie fill not applied", r.matches);
        return false;
    }
    if (!opws::PatchBytes(r.address, {0x90, 0x90}, {0x76, 0x19})) {
        OPWS_LOG("display: patch of the movie fit (rva %#x) failed - movie fill not applied", r.rva());
        return false;
    }
    OPWS_LOG("display: movie fill on: movies fill the screen width (top and bottom cropped on wide screens)");
    return true;
}

std::optional<GameSettings> Display::WaitSettings(const opws::ImageInfo& img) const {
    const auto r = opws::Resolve(img, *opws::FindSigDef("settings.ptr"));
    if (!r.ok()) {
        OPWS_LOG("display: settings pointer not found (matches=%zu)", r.matches);
        return std::nullopt;
    }
    static const uint32_t kScale[] = {100, 125, 150, 175, 200};
    for (int i = 0; i < 1200; ++i) {  // up to 5 minutes: wait until the startup apply cached the monitor size
        uint8_t* s = nullptr;
        uint16_t monW = 0;
        if (opws::SafeCopy(&s, r.address, sizeof(s)) && s && opws::SafeCopy(&monW, s + kSetMonitorW, 2) && monW) {
            SettingsView v{};
            GameSettings g;
            uint8_t supported = 0;
            opws::SafeCopy(&v, s + kSetView, sizeof(v));
            opws::SafeCopy(&g.monitorH, s + kSetMonitorH, 2);
            opws::SafeCopy(&g.listCount, s + kSetListCount, 4);
            opws::SafeCopy(&g.aspectIndex, s + kSetAspectIndex, 4);
            opws::SafeCopy(&supported, s + kSetAspectSupported, 1);
            g.width = v.width;
            g.height = v.height;
            g.windowMode = v.windowMode;
            g.frameRate = v.frameRate;
            g.scalePercent = v.scaleIndex < 5 ? kScale[v.scaleIndex] : 0;
            g.dynamicRes = v.dynamicRes != 0;
            g.vsync = v.vsync != 0;
            g.monitorW = monW;
            g.aspectSupported = supported != 0;
            OPWS_LOG("display: game settings: resolution %ux%u scale %u%% window=%u frameRate=%u vsync=%u dynamicRes=%u",
                 g.width, g.height, g.scalePercent, g.windowMode, g.frameRate, g.vsync, g.dynamicRes);
            OPWS_LOG("display: game sees monitor %ux%u, aspect index %u (2 = monitor aspect), supported=%u, %u selectable "
                 "resolutions",
                 g.monitorW, g.monitorH, g.aspectIndex, g.aspectSupported, g.listCount);
            return g;
        }
        Sleep(250);
    }
    OPWS_LOG("display: settings did not initialise within 5 minutes (diagnostics only)");
    return std::nullopt;
}

}  // namespace opwsfix
