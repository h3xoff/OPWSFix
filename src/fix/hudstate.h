#pragma once
// State that OPWSFix reports to the OPWSUpscale HUD (opws_hud_api.h). Pure logic, unit-tested; the export lives in
// hudexport.cpp.
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "opws_hud_api.h"

namespace opwsfix {

// A hotkey-switched on/off state with the change counter the HUD reads (OpwsHudEntry::changeSeq). Lock-free; one
// thread flips it (the Hotkey reports each press to one poll), any thread reads it.
class ToggleState {
public:
    struct Snapshot {
        bool on = false;
        uint32_t changeSeq = 0;
    };

    // Start state, or a state forced by the mod (feature disabled): not a change the HUD reports.
    void Set(bool on) { on_.store(on); }
    // A user toggle: flips the state, then counts the change. Returns the new state.
    bool Flip() {
        const bool on = !on_.load();
        on_.store(on);
        seq_.fetch_add(1);
        return on;
    }
    bool on() const { return on_.load(); }
    // The counter is read first: a reader that sees a new count also sees the state that came with it.
    Snapshot Read() const {
        Snapshot s;
        s.changeSeq = seq_.load();
        s.on = on_.load();
        return s;
    }

private:
    std::atomic<bool> on_{false};
    std::atomic<uint32_t> seq_{0};
};

// One OPWSFix feature as the HUD sees it.
struct HudFeature {
    int vk = 0;              // its hotkey (0 = unbound: the entry is hidden)
    bool available = false;  // the feature is installed and the key works (false: hidden)
    ToggleState::Snapshot state;
};

struct HudSnapshot {
    HudFeature variableStep;  // [Framerate] ToggleKey
    HudFeature mouseCamera;   // [Mouse] ToggleKey
    HudFeature limiterSpin;   // [Framerate] SpinToggleKey; on = adaptive
};

// Entry order in OpwsHudState::entries (fixed, so an index always names the same feature).
constexpr uint32_t kHudVariableStep = 0, kHudMouseCamera = 1, kHudLimiterSpin = 2, kHudEntryCount = 3;

// Fills *out for OPWSFix_GetHudState: 0 (nothing written) when out is null, out->size < sizeof(OpwsHudState) or
// out->version != kOpwsHudApiVersion; otherwise every field after size/version is written and 1 is returned.
// No allocation, no lock, no logging: called on another mod's render thread every frame.
int FillHudState(OpwsHudState* out, const HudSnapshot& s);

}  // namespace opwsfix
