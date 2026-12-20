#pragma once
// OPWSFix_GetHudState (opws_hud_api.h): the state OPWSUpscale's HUD shows for this mod.
#include "config.h"

namespace opwsfix {

// From Startup, after every feature was installed: the hotkeys in effect and whether the replacement limiter (which
// polls SpinToggleKey) runs. Before this call the export reports the mod with every entry hidden.
void InitHudExport(const Config& cfg, bool limiterActive);

}  // namespace opwsfix
