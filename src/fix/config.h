#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "timing.h"

namespace opwsfix {

// Virtual-key codes of the shipped hotkeys (winuser.h values; this header does not include windows.h).
constexpr int kVkF4 = 0x73;
constexpr int kVkF7 = 0x76;

// How full-screen background pictures of the UI fill a canvas wider than 16:9 (WideUI).
enum class BgFill {
    Off,      // keep the game's centred 1920-unit-wide picture
    Stretch,  // stretch it horizontally to the canvas width
    Slice,    // stretch only its middle: the left/right edge strips keep their shape, pinned to the screen edges
    Cover,    // scale it uniformly until it covers the width (top and bottom cropped)
};

// Code defaults. They are the values of the shipped dist/OPWSFix.ini (a test checks this), so a missing ini or a
// missing line behaves exactly like the shipped file.
struct Config {
    // [Framerate]
    bool fpsEnabled = true;
    float targetFps = 0.f;        // 0 = auto (monitor refresh - 3, or 60 on 60 Hz monitors)
    bool preciseLimiter = true;   // replace the engine's Sleep(1) limiter with a high-resolution timer + spin
    int spinUs = 1000;            // last part of each wait that is spun instead of slept (the maximum when adaptive)
    bool adaptiveSpin = true;     // spin only the measured lateness of the OS timer (+ margin), up to spinUs
    int spinPermille = kDefaultSpinPermille;  // percentile of that lateness the adaptive spin covers, x10 ([990, 1000])
    int spinToggleVk = 0;         // virtual key that switches adaptive <-> fixed spin in game (0 = none)
    bool variableTimestep = false;  // start state of the variable step (game speed independent of the frame rate)
    float maxDtMs = 33.0f;        // longest step per frame, [16.7, 33]; below 1000/maxDtMs FPS the game slows down
    int hitchMs = 250;            // longer frames (loading, alt-tab) advance by the fixed step only
    int toggleVk = kVkF7;         // switches variable <-> fixed step in game (0 = none); needs the precise limiter

    // [Display]
    bool dpiAware = true;         // declare per-monitor DPI awareness (Windows scaling hid the real resolution)
    bool monitorAspect = true;    // make the monitor's aspect ratio (e.g. 21:9) a supported game aspect
    uint32_t aspectW = 0;         // optional override of the resolution used for that aspect (0 = monitor)
    uint32_t aspectH = 0;
    bool wideUi = true;           // HUD and menus use the full width of screens wider than 16:9 (not a 16:9 block)
    float uiMaxAspect = 0.f;      // cap of the UI aspect for wide UI, [0, 10]; 0 = the screen's aspect
    bool movieFill = false;       // story/title movies fill the width of wide screens (top and bottom cropped)
    BgFill bgFill = BgFill::Slice;  // full-screen UI backgrounds with WideUI

    // [Input]
    bool joystickGuard = true;    // hide WinMM joystick ids bound to non-joystick devices (startup crash)

    // [Mouse]
    bool directMouse = true;        // mouse delta -> camera angle (fixed per count, any FPS); pad untouched
    float mouseSensitivity = 1.f;   // x the game's mouse speed at 60 FPS, [0.05, 10]
    float mouseVerticalScale = 1.f; // vertical / horizontal angle per count, [0.25, 4] (game bias 1.78)
    float mouseSnipeScale = 1.f;    // extra factor while aiming, [0.1, 4]
    bool mouseUseGameSens = true;   // keep the in-game sensitivity level (and the camera's own gains)
    int mouseToggleVk = kVkF4;      // switches direct <-> the game's mouse camera in game (0 = none)

    // [Diagnostics]
    bool perfLog = false;           // frame rate, game speed and limiter statistics in the log every 10 s
    int uiDumpVk = 0;               // writes the UI layers and nodes on screen to the log (0 = none)

    bool operator==(const Config&) const = default;
};

// Reads the ini. Every value that cannot be used as written adds one line to *warnings (when given) and the
// setting keeps its default (or, for a number out of range, the nearest allowed value):
//  * a missing file (one line; all settings are the defaults above),
//  * a boolean that is not 1/0, true/false, yes/no, on/off; a non-numeric number; a number out of range,
//  * a key name ParseKey does not know; an AspectFrom that is neither auto nor WxH,
//  * a key or section the mod does not know (typo),
//  * two hotkeys on the same key: the later one in the priority order below is unbound.
// Inline comments (anything from ';' or '#') and surrounding whitespace are ignored in every value.
//
// Hotkey clash priority (highest first): [Framerate] ToggleKey, [Mouse] ToggleKey, [Framerate] SpinToggleKey.
Config LoadConfig(const std::wstring& iniPath, std::vector<std::string>* warnings = nullptr);

struct HotkeyRef {
    const char* name;  // "[Framerate] ToggleKey"
    int* vk;
};
// Unbinds (sets to 0) every key equal to an earlier bound key in `keys` (priority order), one warning line each.
void DropKeyClashes(const std::vector<HotkeyRef>& keys, std::vector<std::string>* warnings);

// Keys in another mod's ini (OPWSUpscale.ini in the same folder) equal to one of this mod's hotkeys: one warning line
// per clash. Nothing is unbound: the user decides which one to change. Keys missing from that ini count with
// OPWSUpscale's release defaults ([Upscaler] ToggleKey F10, [Upscaler] ModeKey F11, [HUD] ShowKey Home, the rest
// none).
std::vector<std::string> OtherModKeyClashes(const Config& c, const std::wstring& upscaleIniPath);

// Value text as the parser sees it: everything from the first ';' or '#' removed, then whitespace trimmed.
std::wstring CleanValue(const std::wstring& raw);
// 1/0, true/false, yes/no, on/off (case-insensitive, inline comment ignored); nullopt otherwise.
std::optional<bool> ParseBool(const std::wstring& text);
// Whole decimal integer (inline comment ignored); nullopt for anything else.
std::optional<long> ParseInt(const std::wstring& text);
// Whole finite decimal number, '.' or ',' as the decimal mark (inline comment ignored); nullopt otherwise.
std::optional<float> ParseFloat(const std::wstring& text);

// Case-insensitive, whitespace trimmed, inline comment ignored: none or empty (= 0), F1-F24, Home, End, Insert,
// Delete, PageUp, PageDown, Pause, ScrollLock, A-Z, 0-9, Numpad0-Numpad9, or a hex virtual-key code 0x01-0xFE.
// nullopt when not recognized.
std::optional<int> ParseKey(const std::wstring& text);
// Canonical name of a key: "F7", "Home", "PageUp", "A", "5", "Numpad5", "0x2A" for other codes, "none" for 0.
// ParseKey(KeyName(vk)) == vk for every code 0-0xFE.
std::string KeyName(int vk);
// KeyName without allocation (safe on any thread, in a hot path): writes at most `size` bytes, always NUL-terminated
// (truncated if needed). kKeyNameSize holds every name.
constexpr size_t kKeyNameSize = 16;
void FormatKeyName(int vk, char* buf, size_t size);

}  // namespace opwsfix
