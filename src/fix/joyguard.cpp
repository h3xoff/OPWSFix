#include "joyguard.h"

#include <windows.h>
#include <mmsystem.h>

#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <dinputd.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "crashlog.h"
#include "joyfilter.h"
#include "log.h"
#include "memory.h"

#pragma comment(lib, "dxguid.lib")

namespace opwsfix {

namespace {

using JoyGetDevCapsWFn = MMRESULT(WINAPI*)(UINT_PTR, LPJOYCAPSW, UINT);
using JoyGetPosExFn = MMRESULT(WINAPI*)(UINT, LPJOYINFOEX);
using DirectInput8CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);

// The game re-probes 1 s after each WM_DEVICECHANGE, so a device change must reach the map within that time. The
// refresher checks the (cheap) list of input devices every kRefreshMs and probes the bindings only when it changed,
// or every kFullRefreshMs (a binding changed in the Game Controllers panel without a device change).
constexpr DWORD kRefreshMs = 1000;
constexpr DWORD kFullRefreshMs = 30'000;
constexpr int kMaxDiAttempts = 5;  // DirectInput 8 initialisation attempts before the guard gives up for the session

JoyGetDevCapsWFn g_origCaps = nullptr;
JoyGetPosExFn g_origPos = nullptr;

// DirectInput 8 (not the legacy dinput.dll that crashes) reads the id bindings. Used under g_diLock only.
SRWLOCK g_diLock = SRWLOCK_INIT;
int g_diAttempts = 0;
IDirectInput8W* g_di = nullptr;
IDirectInputJoyConfig8* g_joyCfg = nullptr;

// The map the hooks read (game id -> real id, -1 = none). Identity until the first build succeeds.
SRWLOCK g_mapLock = SRWLOCK_INIT;
JoyMap g_map;
bool g_mapReady = false;
bool g_passthrough = false;  // DirectInput 8 unavailable: behave exactly like the game without the guard
INIT_ONCE g_refresherOnce = INIT_ONCE_STATIC_INIT;

struct Probe {
    IDirectInputDevice8W* dev = nullptr;  // set only while the probe holds the device (released after a fault)
    bool bound = false;
    bool present = false;
    bool faulted = false;
    DWORD devType = 0;
    DWORD axes = 0;
    WCHAR name[MAX_PATH] = {};
};

// Tried again on later refreshes until it works or kMaxDiAttempts were made (a failure may be transient).
void InitDirectInputLocked() {
    if (g_joyCfg || g_diAttempts >= kMaxDiAttempts) return;
    ++g_diAttempts;
    if (!g_di) {
        HMODULE m = LoadLibraryW(L"dinput8.dll");
        auto create = m ? reinterpret_cast<DirectInput8CreateFn>(GetProcAddress(m, "DirectInput8Create")) : nullptr;
        if (!create || FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
                                     reinterpret_cast<void**>(&g_di), nullptr))) {
            g_di = nullptr;
            return;
        }
    }
    if (FAILED(g_di->QueryInterface(IID_IDirectInputJoyConfig8, reinterpret_cast<void**>(&g_joyCfg))))
        g_joyCfg = nullptr;
}

// Reads which device the id is bound to. SEH-guarded: a fault means the binding is broken enough that WinMM must
// not touch it either (POD-only function, required by __try).
void ProbeId(UINT id, Probe* out) {
    __try {
        DIJOYCONFIG cfg{};
        cfg.dwSize = sizeof(cfg);
        const HRESULT hr = g_joyCfg->GetConfig(id, &cfg, DIJC_GUIDINSTANCE);
        if (FAILED(hr) || hr == S_FALSE) return;
        out->bound = true;
        if (FAILED(g_di->CreateDevice(cfg.guidInstance, &out->dev, nullptr)) || !out->dev) {
            out->dev = nullptr;
            return;
        }
        IDirectInputDevice8W* dev = out->dev;
        out->present = true;
        DIDEVICEINSTANCEW info{};
        info.dwSize = sizeof(info);
        if (SUCCEEDED(dev->GetDeviceInfo(&info))) {
            out->devType = info.dwDevType;
            std::memcpy(out->name, info.tszProductName, sizeof(out->name));
            out->name[MAX_PATH - 1] = 0;
        }
        DIDEVCAPS caps{};
        caps.dwSize = sizeof(caps);
        if (SUCCEEDED(dev->GetCapabilities(&caps))) out->axes = caps.dwAxes;
        out->dev = nullptr;
        dev->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out->faulted = true;
    }
}

// The device a faulted probe still holds (it would leak on every refresh otherwise).
void ReleaseProbeDevice(Probe* p) {
    IDirectInputDevice8W* dev = p->dev;
    p->dev = nullptr;
    if (!dev) return;
    __try {
        dev->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

std::string Narrow(const WCHAR* w) {
    char buf[MAX_PATH * 2] = {};
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
    return buf;
}

// Probes all ids and publishes the new map; logs whenever what the game sees changes. Returns false once DirectInput 8
// is given up on (the guard then stays a passthrough and needs no more refreshes).
bool RebuildMap() {
    AcquireSRWLockExclusive(&g_diLock);
    InitDirectInputLocked();
    if (!g_joyCfg) {
        const bool gaveUp = g_diAttempts >= kMaxDiAttempts;
        ReleaseSRWLockExclusive(&g_diLock);
        AcquireSRWLockExclusive(&g_mapLock);
        const bool first = !g_passthrough;
        g_passthrough = true;
        g_mapReady = true;
        ReleaseSRWLockExclusive(&g_mapLock);
        if (first)
            OPWS_LOG("joystick guard: DirectInput 8 joystick configuration unavailable - WinMM calls pass through "
                     "(will retry)");
        if (gaveUp)
            OPWS_LOG("joystick guard: DirectInput 8 still unavailable after %d attempts - the guard stays off for this "
                     "session",
                     kMaxDiAttempts);
        return !gaveUp;
    }
    std::array<JoyBinding, kJoyIds> bindings;
    std::array<Probe, kJoyIds> probes;
    ExpectFaultsOnThisThread(true);  // a broken binding faults inside DirectInput: guarded, not a crash
    for (UINT id = 0; id < kJoyIds; ++id) {
        ProbeId(id, &probes[id]);
        ReleaseProbeDevice(&probes[id]);
        const Probe& p = probes[id];
        bindings[id] = p.faulted ? JoyBinding::NotAJoystick : ClassifyJoyBinding(p.bound, p.present, p.devType, p.axes);
    }
    ExpectFaultsOnThisThread(false);
    ReleaseSRWLockExclusive(&g_diLock);

    const JoyMap map = BuildJoyMap(bindings);
    AcquireSRWLockExclusive(&g_mapLock);
    const bool resumed = g_passthrough;
    const bool changed = !g_mapReady || resumed || map != g_map;
    g_map = map;
    g_mapReady = true;
    g_passthrough = false;
    ReleaseSRWLockExclusive(&g_mapLock);
    if (resumed) OPWS_LOG("joystick guard: DirectInput 8 available now - the guard is active");
    if (!changed) return true;

    std::string text;
    for (unsigned k = 0; k < 2; ++k) {  // the game only looks at ids 0 and 1
        char line[MAX_PATH * 2 + 64];
        if (map[k] >= 0)
            std::snprintf(line, sizeof(line), "%sgame id %u -> id %d ('%s')", k ? ", " : "", k, map[k],
                          Narrow(probes[map[k]].name).c_str());
        else
            std::snprintf(line, sizeof(line), "%sgame id %u -> none", k ? ", " : "", k);
        text += line;
    }
    OPWS_LOG("joystick guard: %s", text.c_str());
    for (UINT id = 0; id < kJoyIds; ++id)
        if (ShouldBlock(bindings[id]))
            OPWS_LOG("joystick guard: id %u hidden: '%s' is NOT a joystick (type %#lx, %lu axes)%s", id,
                     Narrow(probes[id].name).c_str(), probes[id].devType, probes[id].axes,
                     probes[id].faulted ? " [probe faulted]" : " - the legacy DirectInput would crash on it");
    return true;
}

// The input devices present (raw input handles, sorted); nothing is opened. nullopt when the list cannot be read.
std::optional<std::vector<HANDLE>> InputDevices() {
    UINT n = 0;
    if (GetRawInputDeviceList(nullptr, &n, sizeof(RAWINPUTDEVICELIST)) != 0) return std::nullopt;
    std::vector<RAWINPUTDEVICELIST> list(n + 8);  // room for a device plugged in between the two calls
    UINT size = static_cast<UINT>(list.size());
    const UINT got = GetRawInputDeviceList(list.data(), &size, sizeof(RAWINPUTDEVICELIST));
    if (got == static_cast<UINT>(-1)) return std::nullopt;
    std::vector<HANDLE> out;
    for (UINT i = 0; i < got; ++i) out.push_back(list[i].hDevice);
    std::sort(out.begin(), out.end());
    return out;
}

DWORD WINAPI RefresherThread(LPVOID) {
    auto devices = InputDevices();
    DWORD sinceFull = 0;
    for (;;) {
        Sleep(kRefreshMs);
        sinceFull += kRefreshMs;
        auto now = InputDevices();
        if (now && devices && *now == *devices && sinceFull < kFullRefreshMs) continue;
        devices = std::move(now);
        sinceFull = 0;
        if (!RebuildMap()) return 0;
    }
}

BOOL CALLBACK StartRefresher(PINIT_ONCE, PVOID, PVOID*) {
    RebuildMap();  // first map synchronously: the game is waiting for an answer
    if (HANDLE t = CreateThread(nullptr, 0, RefresherThread, nullptr, 0, nullptr)) CloseHandle(t);
    return TRUE;
}

// Real WinMM id for the id the game asked about; -1 = answer "no such joystick".
int RealId(UINT_PTR gameId) {
    if (gameId >= kJoyIds) return static_cast<int>(gameId);  // out-of-range / special ids: untouched
    InitOnceExecuteOnce(&g_refresherOnce, StartRefresher, nullptr, nullptr);
    AcquireSRWLockShared(&g_mapLock);
    const int real = g_passthrough ? static_cast<int>(gameId) : g_map[gameId];
    ReleaseSRWLockShared(&g_mapLock);
    return real;
}

MMRESULT WINAPI HookJoyGetDevCapsW(UINT_PTR id, LPJOYCAPSW caps, UINT size) {
    const int real = RealId(id);
    if (real < 0) return JOYERR_PARMS;
    return g_origCaps(static_cast<UINT_PTR>(real), caps, size);
}

MMRESULT WINAPI HookJoyGetPosEx(UINT id, LPJOYINFOEX info) {
    const int real = RealId(id);
    if (real < 0) return JOYERR_PARMS;
    return g_origPos(static_cast<UINT>(real), info);
}

bool Redirect(uint64_t* slot, void* hook) {
    uint8_t bytes[8];
    const uint64_t v = reinterpret_cast<uint64_t>(hook);
    std::memcpy(bytes, &v, 8);
    return opws::PatchBytes(reinterpret_cast<uint8_t*>(slot), {bytes, bytes + 8});
}

}  // namespace

bool InstallJoystickGuard(const opws::ImageInfo& img) {
    uint64_t* capsSlot = opws::FindImportSlot(img, "WINMM.dll", "joyGetDevCapsW");
    uint64_t* posSlot = opws::FindImportSlot(img, "WINMM.dll", "joyGetPosEx");
    if (!capsSlot || !posSlot || !*capsSlot || !*posSlot) {
        OPWS_LOG("joystick guard: WinMM joystick imports not found - not installed");
        return false;
    }
    g_origCaps = reinterpret_cast<JoyGetDevCapsWFn>(*capsSlot);
    g_origPos = reinterpret_cast<JoyGetPosExFn>(*posSlot);
    for (auto& v : g_map) v = -1;
    if (!Redirect(capsSlot, reinterpret_cast<void*>(&HookJoyGetDevCapsW))) {
        OPWS_LOG("joystick guard: cannot patch the import table - not installed");
        return false;
    }
    if (!Redirect(posSlot, reinterpret_cast<void*>(&HookJoyGetPosEx))) {
        Redirect(capsSlot, reinterpret_cast<void*>(g_origCaps));  // all or nothing
        OPWS_LOG("joystick guard: cannot patch the import table - not installed");
        return false;
    }
    OPWS_LOG("joystick guard: installed (the game's WinMM joystick ids 0/1 are mapped to working joysticks only)");
    return true;
}

}  // namespace opwsfix
