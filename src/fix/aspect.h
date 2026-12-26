#pragma once
// Pure model of the game's aspect-ratio filter (FUN_14036e390 / FUN_14036ddf0), used to compute the value
// written into the game's third aspect slot (originally 4:3) so the monitor's own aspect becomes "supported".
#include <cstdint>
#include <optional>

namespace opwsfix {

constexpr int32_t kKey16x9 = 56250;   // (int)(0.5625 * 100000)
constexpr int32_t kKey16x10 = 62500;  // (int)(0.625  * 100000)

// The engine's aspect key for a resolution: (uint32)(h * 100000) / w (32-bit imul + unsigned div).
int32_t EngineAspectKey(uint32_t w, uint32_t h);

// Height the engine derives for a width in borderless/windowed mode: (int)(w * d) (cvttsd2si).
uint32_t EngineHeightFor(uint32_t w, double d);

// True if the engine's borderless/windowed list would contain w x EngineHeightFor(w, d)
// (height in [480, maxH] and the same aspect key as `key`).
bool EngineListAccepts(uint32_t w, double d, int32_t key, uint32_t maxH);

struct AspectPlan {
    bool needed = false;  // false: the monitor is 16:9 or 16:10, which the game already supports
    double value = 0.0;   // h/w double for the slot
    int32_t key = 0;      // (int)(value * 100000), the integer slot
};

// Plan for a w x h monitor. nullopt if no value satisfies the engine's checks (or the input is invalid).
std::optional<AspectPlan> PlanAspect(uint32_t w, uint32_t h);

// UI canvas (FUN_14034E7F0). The game lays its 2D UI out on a virtual canvas: at 16:9 and wider it is 1920x1080
// units scaled by H/1080 and centred, so on a 21:9 screen the whole UI is a centred 16:9 block. The canvas is the
// layer's root ui node; nodes referenced to its edges (set_reference) follow its size. Widening the canvas to the
// screen's aspect (W*1080/H units, scale unchanged) moves edge-anchored UI to the real screen edges.
constexpr float kUiCanvasHeight = 1080.f;
constexpr float kUiCanvasWidth = 1920.f;
constexpr float kUiWideThreshold = 16.f / 9.f;  // the game's branch: (float)W/(float)H >= 1.7777778f (0x140683A2C)

// Width of the widened canvas for a W x H layer, or nullopt when the game's own canvas is kept (narrower than
// 16:9, no wider than 1920 units, or invalid). maxAspect > 0 caps the canvas aspect (e.g. 2.39 keeps a 32:9 UI at
// 21:9 width); 0 = the screen's aspect.
std::optional<float> WideCanvasWidth(uint32_t w, uint32_t h, float maxAspect);

// Parses "3440x1440" (also 'X' or '*'); nullopt for anything else or sizes outside [640x480, 16384x16384].
std::optional<std::pair<uint32_t, uint32_t>> ParseResolution(const wchar_t* text);

}  // namespace opwsfix
