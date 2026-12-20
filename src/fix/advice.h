#pragma once
// Pure checks that turn the settings the game adopted into actionable log warnings (no Win32).
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace opwsfix {

// Snapshot of the game's graphics settings object (see display.cpp for the offsets).
struct GameSettings {
    uint16_t width = 0, height = 0;
    uint32_t windowMode = 0;    // 0 windowed, 1 borderless, 2 exclusive
    uint32_t frameRate = 0;     // 0 = 30 FPS option, 1 = 60 FPS option (= the mod's cap)
    uint32_t scalePercent = 100;
    bool dynamicRes = false;
    bool vsync = false;
    uint16_t monitorW = 0, monitorH = 0;  // monitor the game window is on, as the game measured it
    uint32_t aspectIndex = 0;
    bool aspectSupported = false;
    uint32_t listCount = 0;
};

struct AdviceInput {
    GameSettings s;
    bool fpsFixEnabled = true;    // [Framerate] Enabled: the "60 FPS" option is the mod's cap
    float engineFps = 0.f;        // fps the engine adopted (0 = unknown)
    unsigned refreshHz = 0;       // primary monitor refresh (0 = unknown)
    bool aspectPatched = false;   // the mod replaced the 4:3 slot
    uint32_t aspectW = 0, aspectH = 0;  // resolution that aspect was computed from
    bool aspectFromIni = false;   // that resolution is AspectFrom (else the primary monitor)
};

std::vector<std::string> SettingsAdvice(const AdviceInput& in);

// Warning when the game advanced noticeably slower than real time (speedRatio = game seconds per real second
// < 0.97). With the fixed step that happens below the cap; with the variable step only below 1000/MaxDtMs FPS.
// None for a window with hitches (loading screens, alt-tab, stalls advance one fixed step: not a performance
// problem) or in which the step mode was switched. stepToggleVk = the key that switches to the variable step in
// game (0 when none or it does not work): the fixed-step advice names it before VariableTimestep (ini + restart).
std::optional<std::string> SpeedWarning(double speedRatio, double achievedFps, float cap, bool variableStep,
                                        uint64_t hitches, bool stepToggled, int stepToggleVk);

// Game speed below which SpeedWarning warns.
constexpr double kSlowSpeedRatio = 0.97;
// Game speed at or above which a period counts as recovered for SpeedWarningBackoff. Kept above kSlowSpeedRatio so
// a game hovering around the warning threshold does not restart the back-off.
constexpr double kRecoveredSpeedRatio = 0.99;

// Back-off for a speed warning that stays due: the first line, again after firstGap periods, then after secondGap
// periods with " (not logged again)", then silence. The sequence starts again when the speed has stayed recovered
// for recoverPeriods consecutive periods or the step mode is toggled, but two lines are always at least firstGap
// periods apart.
class SpeedWarningBackoff {
public:
    SpeedWarningBackoff(int firstGapPeriods, int secondGapPeriods, int recoverPeriods)
        : gaps_{firstGapPeriods, secondGapPeriods}, recoverPeriods_(recoverPeriods) {}
    // Once per log period. recovered: the speed of this period was at least kRecoveredSpeedRatio; toggled: the step
    // mode was switched in this period (immediate restart). Returns nullptr to stay quiet, else the suffix of the
    // line to write ("" or " (not logged again)").
    const char* Next(bool due, bool recovered, bool toggled);

private:
    int gaps_[2];
    int recoverPeriods_;
    int lines_ = 0;           // lines written since the last restart
    int recoveredFor_ = 0;    // consecutive recovered periods (capped at recoverPeriods_)
    int since_ = 0x3fffffff;  // periods since the last line (large: none yet)
};

}  // namespace opwsfix
