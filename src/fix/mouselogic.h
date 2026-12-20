#pragma once
// Direct mouse camera (pure logic, unit-tested; the hook lives in mousecam.cpp).
//
// The game's follow camera (GameCameraBehaviorForControl / ForSnipe, update method 0x14032B540) treats the mouse
// delta of a frame as an angular VELOCITY: angle += (delta / div) * table[level] * gain * frames * timeScale, with
// frames = dt * 60. Above 60 FPS the same hand motion turns the camera less (0.35x at 171 FPS) and the turn
// jitters with every frame-time change. The direct mode turns the delta into an ANGLE (radians per count), the way
// modern games do: no dt, no time scale, so the same motion always gives the same turn.
#include <cstdint>
#include <string>
#include <vector>

#include "pe_image.h"

namespace opwsfix {

constexpr float kMouseYawDiv = 960.f;    // the game's per-axis divisors (.data 0x140723B10 / 0x140723B14)
constexpr float kMousePitchDiv = 540.f;

struct MouseParams {
    float sensitivity = 1.f;     // x the game's speed at 60 FPS (with useGameSens)
    float verticalScale = 1.f;   // pitch per count / yaw per count (1 = same angle per count; game bias = 960/540)
    float snipeScale = 1.f;      // extra factor in the aiming camera
    bool useGameSens = true;     // apply the in-game sensitivity level and the camera's own gains
};

struct MouseInput {
    float mx = 0, my = 0;        // behaviour +0x44 / +0x48 (already -dx / -dy, in the game's mouse units)
    uint32_t reverse = 0;        // config +0x54: bit0 = vertical reverse, bit1 = horizontal reverse
    float table = 1.f;           // behaviour +0x9C[level] (mouse sensitivity table of the current level)
    float gainPitch = 1.f;       // behaviour +0x6C
    float gainYaw = 1.f;         // behaviour +0x70
    bool snipe = false;          // the aiming camera's behaviour
};

struct MouseDelta {
    float pitch = 0, yaw = 0;    // radians to add to +0x58 / +0x5C
};

// Angle change for one frame's mouse delta (independent of frame time).
MouseDelta MouseStep(const MouseParams& p, const MouseInput& in);

// Yaw into (-pi, pi] (the game wraps only once per frame, which is enough for its own speeds).
float WrapAngle(float a);

// Checks the instructions of the behaviour update the hook depends on (layout of the behaviour and config fields,
// per-axis divisors, the Engine pointer). `f` = the function, `enginePtr` = address of the Engine* global.
bool BehaviorLayoutMatches(const opws::ImageInfo& img, const uint8_t* f, const uint8_t* enginePtr);

// .rdata slots holding a pointer to `fn` (an address in `img`), and the RTTI class name of the vtable each one is
// slot 1 of ("" if unknown). Works on the live image and on LoadImageFromDisk copies.
struct VtableSlot {
    uint8_t* slot = nullptr;
    std::string className;
};
std::vector<VtableSlot> FindMethodSlots(const opws::ImageInfo& img, const uint8_t* fn);

}  // namespace opwsfix
