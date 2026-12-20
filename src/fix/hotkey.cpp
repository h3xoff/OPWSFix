#include "hotkey.h"

#include <windows.h>

namespace opwsfix {

bool GameHasFocus() {
    DWORD pid = 0;
    if (HWND w = GetForegroundWindow()) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

bool Hotkey::Pressed() {
    const int vk = this->vk();
    if (!vk) return false;
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool wasDown = down_.exchange(down);
    return down && !wasDown && GameHasFocus();
}

}  // namespace opwsfix
