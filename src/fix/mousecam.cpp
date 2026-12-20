#include "mousecam.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <vector>

#include "hotkey.h"
#include "log.h"
#include "memory.h"
#include "mouselogic.h"
#include "signatures.h"

namespace opwsfix {

namespace {

constexpr const char* kControlClass = ".?AVGameCameraBehaviorForControl@system@app@@";
constexpr const char* kSnipeClass = ".?AVGameCameraBehaviorForSnipe@system@app@@";
constexpr uint32_t kMouseTermOffset = 0x290;  // camera.mouse_term relative to the update method

// Behaviour fields (this = rcx of the update method)
constexpr size_t kMouseX = 0x44, kMouseY = 0x48, kPitch = 0x58, kYaw = 0x5C, kGainPitch = 0x6C, kGainYaw = 0x70,
                 kTable = 0x9C, kFlags = 0xB0;
// Engine -> +0x148 -> +0x698 = camera config (+0x54 reverse bits, +0x58 sensitivity level); Engine+0x150 -> +0x40
// = time scale (0 while the game is frozen)
constexpr size_t kEngInput = 0x148, kInputCfg = 0x698, kCfgReverse = 0x54, kCfgLevel = 0x58, kEngTime = 0x150,
                 kTimeScale = 0x40;

using UpdateFn = void (*)(uint8_t* behavior, float frames);
UpdateFn g_orig = nullptr;
uint8_t* const* g_enginePtr = nullptr;
const void* g_snipeVtbl = nullptr;
MouseParams g_params;
std::atomic<bool> g_installed{false};
ToggleState g_on;  // direct (on) or the game's mouse camera; the [Mouse] ToggleKey flips it
Hotkey g_toggleKey;
std::atomic<bool> g_loggedControl{false}, g_loggedSnipe{false};

float F32(const uint8_t* p) {
    float v;
    std::memcpy(&v, p, 4);
    return v;
}
void SetF32(uint8_t* p, float v) { std::memcpy(p, &v, 4); }

void LogOnce(const MouseInput& in, int level) {
    std::atomic<bool>& flag = in.snipe ? g_loggedSnipe : g_loggedControl;
    if (flag.exchange(true)) return;
    MouseInput one = in;
    one.mx = one.my = 1.f;
    one.reverse = 0;
    const MouseDelta d = MouseStep(g_params, one);
    OPWS_LOG("mouse: %s camera: level %d, table %.3f, gain pitch/yaw %.3f/%.3f -> %.4f/%.4f deg per count "
             "(pitch/yaw)",
             in.snipe ? "aiming" : "follow", level, in.table, in.gainPitch, in.gainYaw, d.pitch * 57.29578f,
             d.yaw * 57.29578f);
}

// Replaces vtable slot 1 of both behaviours. Runs on the thread that ticks the camera; writes only *b.
void HookUpdate(uint8_t* b, float frames) {
    PollMouseToggle();
    if (g_on.on() && (b[kFlags] & 1)) {
        const float mx = F32(b + kMouseX), my = F32(b + kMouseY);
        if (mx != 0.f || my != 0.f) {
            // the same pointer chain the original dereferences unconditionally on this path
            const uint8_t* eng = *g_enginePtr;
            const uint8_t* cfg = *reinterpret_cast<uint8_t* const*>(
                *reinterpret_cast<uint8_t* const*>(eng + kEngInput) + kInputCfg);
            const float ts = F32(*reinterpret_cast<uint8_t* const*>(eng + kEngTime) + kTimeScale);
            if (frames > 0.f && ts > 0.f) {  // a frozen camera does not turn (as in the game)
                MouseInput in;
                in.mx = mx;
                in.my = my;
                std::memcpy(&in.reverse, cfg + kCfgReverse, 4);
                int32_t level;
                std::memcpy(&level, cfg + kCfgLevel, 4);
                in.table = level >= 0 && level < 5 ? F32(b + kTable + 4 * level) : 1.f;
                in.gainPitch = F32(b + kGainPitch);
                in.gainYaw = F32(b + kGainYaw);
                in.snipe = *reinterpret_cast<void* const*>(b) == g_snipeVtbl;
                LogOnce(in, level);
                const MouseDelta d = MouseStep(g_params, in);
                SetF32(b + kYaw, WrapAngle(F32(b + kYaw) + d.yaw));
                SetF32(b + kPitch, F32(b + kPitch) + d.pitch);  // clamped by the original right after
            }
            // the original's mouse term becomes exactly 0: the pad path runs unchanged
            SetF32(b + kMouseX, 0.f);
            SetF32(b + kMouseY, 0.f);
        }
    }
    g_orig(b, frames);
}

}  // namespace

bool MouseCameraActive() { return g_installed.load(); }
ToggleState::Snapshot MouseCameraState() { return g_on.Read(); }

void PollMouseToggle() {
    if (!g_installed.load(std::memory_order_relaxed) || !g_toggleKey.Pressed()) return;
    const bool on = g_on.Flip();  // counts the change for the HUD
    OPWS_LOG("mouse: direct camera %s (toggle key)", on ? "ON" : "OFF - the game's own mouse camera");
}

bool InstallMouseCamera(const opws::ImageInfo& img, const Config& cfg) {
    if (!cfg.directMouse) {
        OPWS_LOG("mouse: DirectCamera=0 - the game's mouse camera");
        return false;
    }
    const auto fn = opws::Resolve(img, *opws::FindSigDef("camera.behavior_update"));
    const auto term = opws::Resolve(img, *opws::FindSigDef("camera.mouse_term"));
    const auto eng = opws::Resolve(img, *opws::FindSigDef("engine.ptr"));
    if (!fn.ok() || !term.ok() || !eng.ok() || term.address != fn.address + kMouseTermOffset ||
        !BehaviorLayoutMatches(img, fn.address, eng.address)) {
        OPWS_LOG("mouse: camera update not found or changed (matches %zu/%zu) - the game's mouse camera kept",
                 fn.matches, term.matches);
        return false;
    }
    const auto slots = FindMethodSlots(img, fn.address);
    const VtableSlot* control = nullptr;
    const VtableSlot* snipe = nullptr;
    for (const auto& s : slots) {
        if (s.className == kControlClass) control = &s;
        if (s.className == kSnipeClass) snipe = &s;
    }
    if (slots.size() != 2 || !control || !snipe) {
        OPWS_LOG("mouse: %zu vtable slots reference the camera update (expected the follow and aiming cameras) - "
                 "the game's mouse camera kept",
                 slots.size());
        return false;
    }
    g_orig = reinterpret_cast<UpdateFn>(fn.address);
    g_enginePtr = reinterpret_cast<uint8_t* const*>(eng.address);
    g_snipeVtbl = snipe->slot - 8;
    g_params.sensitivity = cfg.mouseSensitivity;
    g_params.verticalScale = cfg.mouseVerticalScale;
    g_params.snipeScale = cfg.mouseSnipeScale;
    g_params.useGameSens = cfg.mouseUseGameSens;
    g_toggleKey.Set(cfg.mouseToggleVk);  // clashes with the other hotkeys were resolved by LoadConfig
    g_on.Set(true);

    const auto target = reinterpret_cast<uint64_t>(fn.address);
    const auto repl = reinterpret_cast<uint64_t>(&HookUpdate);
    std::vector<uint8_t> from(8), to(8);
    std::memcpy(from.data(), &target, 8);
    std::memcpy(to.data(), &repl, 8);
    if (!opws::PatchBytes(control->slot, to, from)) {
        OPWS_LOG("mouse: cannot write the follow camera's vtable slot - the game's mouse camera kept");
        return false;
    }
    if (!opws::PatchBytes(snipe->slot, to, from)) {
        opws::PatchBytes(control->slot, from, to);
        OPWS_LOG("mouse: cannot write the aiming camera's vtable slot - the game's mouse camera kept");
        return false;
    }
    g_installed = true;
    OPWS_LOG("mouse: direct camera ON (vtable slots rva %#x/%#x): the mouse turns the camera by a fixed angle per "
             "count at any FPS | sensitivity %.2f (x the game's 60 FPS speed), vertical %.2f, aiming %.2f, game "
             "level %s, toggle key %s",
             static_cast<unsigned>(control->slot - img.base), static_cast<unsigned>(snipe->slot - img.base),
             g_params.sensitivity, g_params.verticalScale, g_params.snipeScale,
             g_params.useGameSens ? "applied" : "ignored", KeyName(cfg.mouseToggleVk).c_str());
    return true;
}

}  // namespace opwsfix
