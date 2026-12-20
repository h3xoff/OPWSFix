#include "hudstate.h"

#include <cstdio>
#include <cstring>

#include "config.h"
#include "version.h"

namespace opwsfix {

namespace {

static_assert(kHudEntryCount <= kOpwsHudMaxEntries, "OPWSFix HUD entries must fit the ABI");
static_assert(sizeof(OpwsHudEntry{}.key) >= kKeyNameSize, "every key name must fit an entry");

void Copy(char* dst, size_t size, const char* src) { std::snprintf(dst, size, "%s", src); }

void FillToggle(OpwsHudEntry& e, const char* label, const HudFeature& f) {
    Copy(e.label, sizeof(e.label), label);
    FormatKeyName(f.vk, e.key, sizeof(e.key));
    e.changeSeq = f.state.changeSeq;
    e.state = !f.vk || !f.available ? kOpwsHudHidden : (f.state.on ? kOpwsHudOn : kOpwsHudOff);
}

}  // namespace

int FillHudState(OpwsHudState* out, const HudSnapshot& s) {
    if (!out || out->size < sizeof(OpwsHudState) || out->version != kOpwsHudApiVersion) return 0;
    constexpr size_t kHead = offsetof(OpwsHudState, mod);  // size and version stay as the caller set them
    std::memset(reinterpret_cast<char*>(out) + kHead, 0, sizeof(OpwsHudState) - kHead);
    Copy(out->mod, sizeof(out->mod), "OPWSFix");
    Copy(out->modVersion, sizeof(out->modVersion), OPWSFIX_VERSION_STR);
    out->count = kHudEntryCount;
    FillToggle(out->entries[kHudVariableStep], "Variable timestep", s.variableStep);
    FillToggle(out->entries[kHudMouseCamera], "Direct mouse camera", s.mouseCamera);
    OpwsHudEntry& spin = out->entries[kHudLimiterSpin];
    FillToggle(spin, "Limiter spin", s.limiterSpin);
    if (spin.state != kOpwsHudHidden) {
        spin.state = kOpwsHudValue;
        Copy(spin.value, sizeof(spin.value), s.limiterSpin.state.on ? "adaptive" : "fixed");
    }
    return 1;
}

}  // namespace opwsfix
