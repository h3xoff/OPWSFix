#pragma once
// In-game hotkeys (GetAsyncKeyState polling, no window hook).
#include <atomic>

namespace opwsfix {

// True while a window of this process is the foreground window.
bool GameHasFocus();

// Edge-triggered key: Pressed() is true once per press, and only while the game has the focus. It may be polled from
// more than one place (and thread): the press is reported to the first poll that sees it.
class Hotkey {
public:
    void Set(int vk) { vk_.store(vk, std::memory_order_relaxed); }
    int vk() const { return vk_.load(std::memory_order_relaxed); }
    bool Pressed();

private:
    std::atomic<int> vk_{0};
    std::atomic<bool> down_{false};
};

}  // namespace opwsfix
