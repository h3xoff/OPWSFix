#include "aspect.h"

#include <cwchar>
#include <utility>

namespace opwsfix {

int32_t EngineAspectKey(uint32_t w, uint32_t h) {
    if (w == 0) return 0;
    return static_cast<int32_t>(static_cast<uint32_t>(h * 100000u) / w);
}

uint32_t EngineHeightFor(uint32_t w, double d) { return static_cast<uint32_t>(static_cast<int64_t>(w * d)); }

bool EngineListAccepts(uint32_t w, double d, int32_t key, uint32_t maxH) {
    const uint32_t h = EngineHeightFor(w, d);
    return h >= 480 && h <= maxH && EngineAspectKey(w, h) == key;
}

std::optional<AspectPlan> PlanAspect(uint32_t w, uint32_t h) {
    if (w < 640 || h < 480 || h > w || w > 16384) return std::nullopt;
    const int32_t key = EngineAspectKey(w, h);
    if (key == kKey16x9 || key == kKey16x10) return AspectPlan{false, 0.0, key};

    // h/w nudged up by a tiny epsilon: (int)(w*d) must give exactly h (plain h/w can land on h-0.0000001),
    // and the nudge is far smaller than the 1/w gap to the next integer key, so (int)(d*1e5) stays `key`.
    AspectPlan p;
    p.needed = true;
    p.value = (static_cast<double>(h) + 1e-6) / static_cast<double>(w);
    p.key = static_cast<int32_t>(p.value * 100000.0);
    if (p.key != key || EngineHeightFor(w, p.value) != h) return std::nullopt;
    return p;
}

std::optional<float> WideCanvasWidth(uint32_t w, uint32_t h, float maxAspect) {
    if (w == 0 || h == 0) return std::nullopt;
    // The same float test as the game (cvtsi2ss of both, divss, comiss), so both agree on which branch ran.
    float aspect = static_cast<float>(w) / static_cast<float>(h);
    if (!(aspect >= kUiWideThreshold)) return std::nullopt;
    if (maxAspect > 0.f && aspect > maxAspect) aspect = maxAspect;
    const float width = aspect * kUiCanvasHeight;
    // Rounding at exactly 16:9 lands within a hair of 1920: keep the game's canvas unless it really is wider.
    if (!(width > kUiCanvasWidth + 0.5f)) return std::nullopt;
    return width;
}

std::optional<std::pair<uint32_t, uint32_t>> ParseResolution(const wchar_t* text) {
    if (!text) return std::nullopt;
    unsigned w = 0, h = 0;
    wchar_t sep = 0, extra = 0;
    if (std::swscanf(text, L" %u %lc %u %lc", &w, &sep, &h, &extra) != 3) return std::nullopt;
    if (sep != L'x' && sep != L'X' && sep != L'*') return std::nullopt;
    if (w < 640 || h < 480 || w > 16384 || h > 16384) return std::nullopt;
    return std::make_pair(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
}

}  // namespace opwsfix
