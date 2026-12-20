#pragma once
// Joystick guard: hooks the game's WinMM imports joyGetDevCapsW / joyGetPosEx and presents only working joysticks
// to the game, compacted onto the ids it probes (0 and 1): ids DirectInput has bound to a non-joystick device are
// never passed to WinMM (the legacy dinput.dll crashes on them, see joyfilter.h). This matters for XInput pads
// too: the game polls XInputGetState(slot) only after WinMM id 0/1 answered. The map is refreshed every second
// on a worker thread (the game re-probes after WM_DEVICECHANGE).
#include "pe_image.h"

namespace opwsfix {

// Patches the two IAT slots of the main module. Returns false (and changes nothing) if they are not found.
bool InstallJoystickGuard(const opws::ImageInfo& img);

}  // namespace opwsfix
