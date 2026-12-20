#pragma once
// Pure decision for the joystick guard: may a WinMM joystick id be passed to the system?
//
// WinMM's joystick API (joyGetDevCapsW / joyGetPosEx, used by the game for non-XInput pads) reads the id -> device
// binding that DirectInput keeps in HKCU. That binding can go stale and point at an HID collection that is not a
// joystick (seen: a GameSir pad's "consumer control" media-key collection, 0 axes). The legacy dinput.dll then
// applies the joystick data format to it, reads past its object table and crashes the process on startup.
#include <array>
#include <cstdint>

namespace opwsfix {

constexpr unsigned kJoyIds = 16;  // WinMM joystick ids 0..15

enum class JoyBinding {
    Unbound,       // no device bound to the id: WinMM answers "unplugged" by itself, safely
    Absent,        // bound to a device that is not connected: same
    Usable,        // bound to a joystick-class device with at least one axis
    NotAJoystick,  // bound to a connected device that is not a joystick: the crash case
};

// di8DevType: DIDEVICEINSTANCE::dwDevType as reported by DirectInput 8; axes: DIDEVCAPS::dwAxes.
JoyBinding ClassifyJoyBinding(bool bound, bool present, uint32_t di8DevType, uint32_t axes);

// Only NotAJoystick is withheld from WinMM; everything else keeps the original behavior.
inline bool ShouldBlock(JoyBinding b) { return b == JoyBinding::NotAJoystick; }

// The game only probes WinMM ids 0 and 1 (table {0,1} at 0x1405fbb50) and, when neither answers, also stops
// polling XInput for its pads. So the guard presents a compacted list: game id k -> the k-th Usable real id
// (-1 = none, answered with JOYERR_PARMS). With healthy bindings (pad on id 0) this is the identity.
using JoyMap = std::array<int8_t, kJoyIds>;
JoyMap BuildJoyMap(const std::array<JoyBinding, kJoyIds>& bindings);

}  // namespace opwsfix
