#include "advice.h"

#include "config.h"

#include <cstdio>

namespace opwsfix {

namespace {
template <typename... A>
std::string Fmt(const char* fmt, A... args) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), fmt, args...);
    return buf;
}
}  // namespace

std::vector<std::string> SettingsAdvice(const AdviceInput& in) {
    std::vector<std::string> out;
    const auto& s = in.s;
    const bool highFps = in.engineFps > 60.5f;

    if (s.frameRate == 0 && in.fpsFixEnabled)
        out.push_back("the in-game frame rate option is 30 FPS: choose 60 FPS in the menu (it becomes the mod's cap) "
                      "and restart the game");
    if (s.dynamicRes && highFps)
        out.push_back(Fmt("dynamic resolution is ON: it now aims for %.1f ms of GPU time per frame (%.0f FPS) and may "
                          "lower the internal render scale down to 65%%. Turn it off for full sharpness (then a GPU "
                          "that cannot hold the cap makes the game run slow), or lower TargetFPS",
                          1000.0 / in.engineFps, in.engineFps));
    if (s.scalePercent > 100 && highFps)
        out.push_back(Fmt("render scale is %u%%: the game renders %ux%u internally at a %.0f FPS target; the game "
                          "runs slow whenever that rate is not reached. Choose 100%% in the menu",
                          s.scalePercent, s.width * s.scalePercent / 100, s.height * s.scalePercent / 100,
                          in.engineFps));
    if (s.vsync && in.refreshHz > 0 && in.engineFps > static_cast<float>(in.refreshHz) + 0.5f)
        out.push_back(Fmt("VSync is ON with a %.0f FPS cap above the %u Hz refresh rate: the game will run "
                          "permanently slow. Turn VSync off or set TargetFPS <= %u",
                          in.engineFps, in.refreshHz, in.refreshHz));
    if (s.windowMode == 2)
        out.push_back("exclusive fullscreen is untested with the mod and the game requests 60 Hz for it: "
                      "borderless (Window=1) is recommended");
    if (s.windowMode == 0 && in.aspectPatched)
        out.push_back("windowed mode: the game only lists 16:9 sizes in a window, so the monitor-aspect patch has "
                      "no effect there; use borderless for the native resolution");
    if (in.aspectPatched && s.windowMode != 0 && s.monitorW && (s.monitorW != in.aspectW || s.monitorH != in.aspectH))
        out.push_back(Fmt("the game window is on a %ux%u monitor but the aspect was computed from %ux%u (%s): set "
                          "AspectFrom=%ux%u in OPWSFix.ini",
                          s.monitorW, s.monitorH, in.aspectW, in.aspectH,
                          in.aspectFromIni ? "AspectFrom in OPWSFix.ini" : "primary monitor", s.monitorW,
                          s.monitorH));
    return out;
}

std::optional<std::string> SpeedWarning(double speedRatio, double achievedFps, float cap, bool variableStep,
                                        uint64_t hitches, bool stepToggled, int stepToggleVk) {
    if (!(cap > 0.f) || speedRatio <= 0.0 || achievedFps <= 0.0 || speedRatio >= kSlowSpeedRatio) return std::nullopt;
    if (hitches > 0 || stepToggled) return std::nullopt;
    if (variableStep)
        return Fmt("the game is running at %.0f%% of real time even with the variable step (%.1f FPS): frames "
                   "slower than MaxDtMs; lower the graphics settings",
                   speedRatio * 100.0, achievedFps);
    if (stepToggleVk) {
        char key[kKeyNameSize];
        FormatKeyName(stepToggleVk, key, sizeof(key));
        return Fmt("the game is running at %.0f%% of real time (%.1f of %.0f FPS): press %s (variable step) or set "
                   "VariableTimestep=1, or lower TargetFPS, the render scale or graphics settings",
                   speedRatio * 100.0, achievedFps, cap, key);
    }
    return Fmt("the game is running at %.0f%% of real time (%.1f of %.0f FPS): turn on VariableTimestep, or lower "
               "TargetFPS, the render scale or graphics settings",
               speedRatio * 100.0, achievedFps, cap);
}

const char* SpeedWarningBackoff::Next(bool due, bool recovered, bool toggled) {
    recoveredFor_ = recovered ? (recoveredFor_ < recoverPeriods_ ? recoveredFor_ + 1 : recoverPeriods_) : 0;
    if (toggled || recoveredFor_ >= recoverPeriods_) lines_ = 0;
    if (since_ < 0x3fffffff) ++since_;
    if (!due || lines_ > 2) return nullptr;
    if (since_ < gaps_[lines_ == 2 ? 1 : 0]) return nullptr;
    since_ = 0;
    return ++lines_ == 3 ? " (not logged again)" : "";
}

}  // namespace opwsfix
