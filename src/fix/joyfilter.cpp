#include "joyfilter.h"

namespace opwsfix {

namespace {
// DirectInput 8 device types (low byte of dwDevType) that WinMM can treat as a joystick:
// DI8DEVTYPE_JOYSTICK 0x14, GAMEPAD 0x15, DRIVING 0x16, FLIGHT 0x17, 1STPERSON 0x18.
constexpr uint32_t kFirstJoystickType = 0x14;
constexpr uint32_t kLastJoystickType = 0x18;
}  // namespace

JoyBinding ClassifyJoyBinding(bool bound, bool present, uint32_t di8DevType, uint32_t axes) {
    if (!bound) return JoyBinding::Unbound;
    if (!present) return JoyBinding::Absent;
    const uint32_t type = di8DevType & 0xFF;
    if (type >= kFirstJoystickType && type <= kLastJoystickType && axes > 0) return JoyBinding::Usable;
    return JoyBinding::NotAJoystick;
}

JoyMap BuildJoyMap(const std::array<JoyBinding, kJoyIds>& bindings) {
    JoyMap map;
    map.fill(-1);
    unsigned next = 0;
    for (unsigned id = 0; id < kJoyIds; ++id)
        if (bindings[id] == JoyBinding::Usable) map[next++] = static_cast<int8_t>(id);
    return map;
}

}  // namespace opwsfix
