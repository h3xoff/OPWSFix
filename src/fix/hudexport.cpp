// OPWSFix_GetHudState: the export OPWSUpscale calls once per frame on its render thread (opws_hud_api.h). It reads
// atomics only: no lock, no allocation, no logging.
#include "hudexport.h"

#include <atomic>

#include "framerate.h"
#include "hudstate.h"
#include "mousecam.h"
#include "opws_hud_api.h"

namespace opwsfix {

namespace {

std::atomic<int> g_toggleVk{0}, g_mouseToggleVk{0}, g_spinToggleVk{0};
std::atomic<bool> g_limiterActive{false};

}  // namespace

void InitHudExport(const Config& cfg, bool limiterActive) {
    g_toggleVk = cfg.toggleVk;
    g_mouseToggleVk = cfg.mouseToggleVk;
    g_spinToggleVk = cfg.spinToggleVk;
    g_limiterActive = limiterActive;
}

}  // namespace opwsfix

extern "C" __declspec(dllexport) int __cdecl OPWSFix_GetHudState(OpwsHudState* out) {
    using namespace opwsfix;
    HudSnapshot s;
    s.variableStep.vk = g_toggleVk.load();
    s.variableStep.available = Framerate::VariableStepArmed();
    s.variableStep.state = Framerate::VariableStepState();
    s.mouseCamera.vk = g_mouseToggleVk.load();
    s.mouseCamera.available = MouseCameraActive();
    s.mouseCamera.state = MouseCameraState();
    s.limiterSpin.vk = g_spinToggleVk.load();
    s.limiterSpin.available = g_limiterActive.load();
    s.limiterSpin.state = Framerate::AdaptiveSpinState();
    return FillHudState(out, s);
}

namespace {

constexpr bool SameName(const char* a, const char* b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

// The caller finds the export by name (GetProcAddress) and calls it through OpwsGetHudStateFn.
static_assert(SameName(OPWS_HUD_EXPORT_NAME, "OPWSFix_GetHudState"), "OPWS_HUD_EXPORT_NAME must name the export");
[[maybe_unused]] constexpr OpwsGetHudStateFn kExportSignature = &OPWSFix_GetHudState;

}  // namespace
