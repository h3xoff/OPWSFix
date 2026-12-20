#pragma once
// Direct mouse camera: hooks the follow camera's update (vtable slot 1 of GameCameraBehaviorForControl and
// GameCameraBehaviorForSnipe) so the frame's mouse delta becomes an angle instead of a frame-time-scaled velocity.
// The gamepad path is left exactly as the game runs it. See mouselogic.h.
#include "config.h"
#include "hudstate.h"
#include "pe_image.h"

namespace opwsfix {

// From Startup (before the game runs). All-or-nothing; logs the outcome.
bool InstallMouseCamera(const opws::ImageInfo& img, const Config& cfg);

// True when the direct camera is installed (the [Mouse] ToggleKey then works).
bool MouseCameraActive();
// For the HUD (hudexport.cpp): direct camera on/off and its change count.
ToggleState::Snapshot MouseCameraState();
// Polls the [Mouse] ToggleKey (no-op when not installed). Called by the camera hook and by the limiter every frame.
void PollMouseToggle();

}  // namespace opwsfix
