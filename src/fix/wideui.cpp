#include "wideui.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "aspect.h"
#include "hotkey.h"
#include "log.h"
#include "memory.h"
#include "nearcode.h"
#include "signatures.h"

namespace opwsfix {

namespace {

// ---------------- game structures (static analysis of Steam build 4402468; docs/technical.md) ----------------
// UI layer (0x140 bytes; three UI managers own arrays of them).
constexpr size_t kLayerName = 0x14;        // char[0x20], copied with strncpy (may lack the NUL)
constexpr size_t kLayerRoot = 0x40;        // root node (ui::ext::NullControl named "root"), replaced on every build
constexpr size_t kLayerTexCount = 0xE8;    // u32
constexpr size_t kLayerTexArray = 0xF0;    // entries of 0x18 bytes: +0 texture object, +8 crc32(lower-case name)
constexpr size_t kLayerTexStride = 0x18;
// ui::ext::BaseControl (every node). jet::util::TreeNode {parent, first child, next sibling} sits at node+8, so a
// node is its TreeNode pointer - 8.
constexpr size_t kNodeTree = 0x08;
constexpr size_t kNodeParentTn = 0x08;
constexpr size_t kNodeChildTn = 0x10;
constexpr size_t kNodeNextTn = 0x18;
constexpr size_t kNodeType = 0x20;         // u32 factory type id (kTypeClass)
constexpr size_t kNodeName = 0x30;         // char[0x40]
constexpr size_t kNodeTrans = 0x8C;        // float x,y (canvas units, relative to the parent anchor)
constexpr size_t kNodeSize = 0x94;         // float w,h
constexpr size_t kNodeScale = 0x9C;        // float x,y
constexpr size_t kNodeAlpha = 0xB8;
constexpr size_t kNodeRef = 0xBC;          // int x,y: anchor point in the parent (0 centre, 1 left/top, 2 right/bottom)
constexpr size_t kNodePivot = 0xC4;        // int x,y: own pivot (same codes)
constexpr size_t kNodeFlags = 0x350;       // bit2/bit3: width/height follow the parent (set_succeed_size)
constexpr uint32_t kSucceedBits = 0x0C;
constexpr size_t kNodeDraw = 0x354;        // u8 set_draw
constexpr size_t kNodeWorldPos = 0x358;    // float x,y screen pixels (node centre)
constexpr size_t kNodeWorldScale = 0x360;
constexpr size_t kNodeVisible = 0x390;     // bit0: effective visibility
constexpr size_t kPictureTexture = 0x3C0;  // PictureControl: texture object (u32 width +0x30, height +0x34)
constexpr size_t kTextureW = 0x30;
constexpr size_t kTextureH = 0x34;
constexpr size_t kSetSizeSlot = 0x88 / sizeof(void*);  // vtable: set_size(const float[2]) (subclasses re-layout)

// Factory type id -> class (ui::ext, RTTI ".?AV<name>@ui@ext@@").
constexpr const char* kTypeClass[] = {
    "NullControl",        "ButtonControl",          "TabButtonControl",          "ToggleButtonControl",
    "TouchControl",       "PictureControl",         "HorizontalBarControl",      "HorizontalBar5Control",
    "VerticalBarControl", "VerticalBar5Control",    "Window4Control",            "Window9Control",
    "ListControl",        "HugeListControl",        "TextControl",               "ScissorControl",
    "HorizontalScrollBarControl", "VerticalScrollBarControl", "ModelControl",   "OptionButtonControl",
    "OptionSingleButtonControl",  "PadMoveControl",  "MovieControl",
};
constexpr uint32_t kTypeCount = sizeof(kTypeClass) / sizeof(kTypeClass[0]);
constexpr uint32_t kTypeNull = 0, kTypePicture = 5, kTypeList = 12, kTypeHugeList = 13, kTypeText = 14,
                   kTypeModel = 18, kTypeMovie = 22;

opws::ImageInfo g_img;
opws::Range g_text, g_rdata, g_data;
uintptr_t g_vtable[kTypeCount] = {};  // live vtable of each node class

bool In(const opws::Range& r, uintptr_t a, size_t n = 1) {
    const auto b = reinterpret_cast<uintptr_t>(r.begin);
    return a >= b && a + n <= b + r.size;
}

template <typename T>
T Get(const uint8_t* p, size_t off) {  // node fields the game itself is about to use: plain reads
    T v;
    std::memcpy(&v, p + off, sizeof(T));
    return v;
}

template <typename T>
bool Peek(const void* p, size_t off, T& v) {  // dump / validation reads: SEH-guarded
    return opws::SafeCopy(&v, static_cast<const uint8_t*>(p) + off, sizeof(T));
}

// Finds the vtable of every node class through MSVC RTTI: type descriptor name (.data) -> complete object locator
// (.rdata, signature 1, offset 0, self RVA) -> the vtable slot before the first virtual function points to it.
bool ResolveVtables() {
    const uintptr_t base = reinterpret_cast<uintptr_t>(g_img.base);
    int64_t tdRva[kTypeCount];
    for (uint32_t t = 0; t < kTypeCount; ++t) {
        const std::string name = std::string(".?AV") + kTypeClass[t] + "@ui@ext@@";
        tdRva[t] = -1;
        const uint8_t* p = g_data.begin;
        const uint8_t* end = g_data.begin + g_data.size;
        while (p + name.size() + 1 <= end) {
            p = static_cast<const uint8_t*>(std::memchr(p, '.', end - p));
            if (!p || p + name.size() + 1 > end) break;
            if (std::memcmp(p, name.c_str(), name.size() + 1) == 0) {
                tdRva[t] = static_cast<int64_t>(reinterpret_cast<uintptr_t>(p) - 0x10 - base);
                break;
            }
            ++p;
        }
        if (tdRva[t] < 0) {
            OPWS_LOG("wide UI: RTTI type '%s' not found", name.c_str());
            return false;
        }
    }
    uintptr_t col[kTypeCount] = {};
    const uint8_t* rb = g_rdata.begin;
    for (size_t o = 0; o + 0x18 <= g_rdata.size; o += 4) {
        const uint8_t* p = rb + o;
        if (Get<uint32_t>(p, 0) != 1 || Get<uint32_t>(p, 4) != 0) continue;
        if (Get<int32_t>(p, 0x14) != static_cast<int64_t>(reinterpret_cast<uintptr_t>(p) - base)) continue;
        const int32_t td = Get<int32_t>(p, 0xC);
        for (uint32_t t = 0; t < kTypeCount; ++t)
            if (td == tdRva[t] && !col[t]) col[t] = reinterpret_cast<uintptr_t>(p);
    }
    for (size_t o = 0; o + 8 <= g_rdata.size; o += 8) {
        const uint64_t v = Get<uint64_t>(rb, o);
        for (uint32_t t = 0; t < kTypeCount; ++t)
            if (col[t] && v == col[t] && !g_vtable[t]) g_vtable[t] = reinterpret_cast<uintptr_t>(rb + o + 8);
    }
    for (uint32_t t = 0; t < kTypeCount; ++t) {
        if (!g_vtable[t]) {
            OPWS_LOG("wide UI: vtable of %s not found", kTypeClass[t]);
            return false;
        }
    }
    return true;
}

// The node's class id, or -1 when its vtable is not the one of its type id.
int TypeOf(const uint8_t* n) {
    uintptr_t vt = 0;
    uint32_t type = 0;
    if (!Peek(n, 0, vt) || !Peek(n, kNodeType, type) || type >= kTypeCount || vt != g_vtable[type]) return -1;
    return static_cast<int>(type);
}

uint8_t* ParentOf(const uint8_t* n) {  // the tree parent (the walk reaches nodes only through the tree)
    uint8_t* tn = Get<uint8_t*>(n, kNodeParentTn);
    return tn ? tn - kNodeTree : nullptr;
}

using SetSizeFn = void (*)(uint8_t* node, const float* size);

bool SetSize(uint8_t* n, float w, float h) {
    uintptr_t vt = 0, fn = 0;
    if (!Peek(n, 0, vt) || !In(g_rdata, vt) || !Peek(reinterpret_cast<void*>(vt), kSetSizeSlot * sizeof(void*), fn) ||
        !In(g_text, fn))
        return false;
    const float size[2] = {w, h};
    reinterpret_cast<SetSizeFn>(fn)(n, size);
    return true;
}

// ---------------- layers (root -> layer, from the canvas hook) ----------------
struct RootLayer {
    uint8_t* layer;
    uint8_t* root;
};
RootLayer g_layers[256] = {};
size_t g_layerNext = 0;

// An entry is live while its layer still holds that root (layers are freed on close, roots replaced on rebuild).
bool Live(const RootLayer& e) {
    uint8_t* root = nullptr;
    return e.layer && Peek(e.layer, kLayerRoot, root) && root == e.root;
}

void RememberLayer(uint8_t* layer, uint8_t* root) {
    RootLayer* slot = nullptr;
    for (auto& e : g_layers) {
        if (e.layer == layer) {
            e.root = root;
            slot = &e;
        } else if (e.root == root) {
            e = {};  // a freed layer's root address reused by another layer
        }
    }
    if (slot) return;
    for (auto& e : g_layers)  // a free or dead slot first; the ring only when every entry is live
        if (!e.layer || !Live(e)) {
            e = {layer, root};
            return;
        }
    g_layers[g_layerNext] = {layer, root};
    g_layerNext = (g_layerNext + 1) % (sizeof(g_layers) / sizeof(g_layers[0]));
}

uint8_t* LayerOfRoot(const uint8_t* root) {
    if (!root) return nullptr;
    for (const auto& e : g_layers)
        if (e.root == root && Live(e)) return e.layer;
    return nullptr;
}

void LayerName(const uint8_t* layer, char (&out)[0x21]) {
    std::memset(out, 0, sizeof(out));
    if (!layer || !opws::SafeCopy(out, layer + kLayerName, 0x20)) std::snprintf(out, sizeof(out), "?");
}

void NodeName(const uint8_t* n, char (&out)[0x41]) {
    std::memset(out, 0, sizeof(out));
    if (!opws::SafeCopy(out, n + kNodeName, 0x40)) std::snprintf(out, sizeof(out), "?");
}

uint32_t TextureHash(const uint8_t* layer, const uint8_t* tex) {
    uint32_t count = 0;
    uint8_t* arr = nullptr;
    if (!layer || !Peek(layer, kLayerTexCount, count) || !Peek(layer, kLayerTexArray, arr) || !arr) return 0;
    for (uint32_t i = 0; i < count && i < 4096; ++i) {
        uint8_t* obj = nullptr;
        uint32_t hash = 0;
        if (!Peek(arr, i * kLayerTexStride, obj)) return 0;
        if (obj == tex && Peek(arr, i * kLayerTexStride + 8, hash)) return hash;
    }
    return 0;
}

// ---------------- canvas ----------------
using CanvasSetupFn = uint64_t (*)(uint8_t* layer, uint32_t w, uint32_t h);
constexpr uint8_t kSetSizeCode[] = {0x48, 0x8B, 0x02, 0x48, 0x89, 0x81, 0x94, 0x00, 0x00, 0x00, 0xC3};

CanvasSetupFn g_canvasSetup = nullptr;
float g_canvasWidth = kUiCanvasWidth;  // the width the last canvas setup gave (1920 when not widened)
float g_uiMaxAspect = 0.f;
bool g_canvasFailed = false;
uint64_t g_lastLogged = 0;

// Runs the game's canvas setup, then widens the root to W*1080/H units. Trans (screen centre) and scale (H/1080) stay
// the game's, so the canvas still covers the screen height and now also its full width.
uint64_t CanvasSetupHook(uint8_t* layer, uint32_t w, uint32_t h) {
    const uint64_t ret = g_canvasSetup(layer, w, h);
    uint8_t* root = nullptr;
    if (!Peek(layer, kLayerRoot, root) || !root) return ret;
    RememberLayer(layer, root);
    if (g_canvasFailed) return ret;
    const auto width = WideCanvasWidth(w, h, g_uiMaxAspect);
    g_canvasWidth = kUiCanvasWidth;  // until the root is widened (the map marker range follows it)
    if (!width) return ret;
    // The root's size setter must be the plain store the analysis found (ui::ext::BaseControl).
    uintptr_t vt = 0, fn = 0;
    uint8_t code[sizeof(kSetSizeCode)] = {};
    if (!Peek(root, 0, vt) || !Peek(reinterpret_cast<void*>(vt), kSetSizeSlot * sizeof(void*), fn) ||
        !opws::SafeCopy(code, reinterpret_cast<void*>(fn), sizeof(code)) ||
        std::memcmp(code, kSetSizeCode, sizeof(code)) != 0) {
        g_canvasFailed = true;
        OPWS_LOG("wide UI: layer root %p is not the expected ui node - the UI canvas is no longer widened",
                 static_cast<void*>(root));
        return ret;
    }
    const float size[2] = {*width, kUiCanvasHeight};
    reinterpret_cast<SetSizeFn>(fn)(root, size);
    g_canvasWidth = *width;
    const uint64_t key = (static_cast<uint64_t>(w) << 32) | h;
    if (g_lastLogged != key) {
        g_lastLogged = key;
        OPWS_LOG("wide UI: %ux%u -> UI canvas %.0fx%.0f units (game: 1920x1080)", w, h, *width, kUiCanvasHeight);
    }
    return ret;
}

// ---------------- backgrounds ----------------
BgFill g_fill = BgFill::Off;
// Framed full-screen backgrounds (1920x1440: the sea-chart frame of the title, the menus and the map tab), by the
// crc32 of their lower-case texture name in the layer's texture table. BackgroundFill=slice draws them 3-sliced.
constexpr uint32_t kFramedTex[] = {
    0xA5813179,  // menu_back
    0x9649E3C8,  // picture_back_title
    0x3A46BB13,  // menu_back_overmask (map tab: the same frame around a transparent window)
};
constexpr uint32_t kFramedTexW = 1920, kFramedTexH = 1440;
// Texels kept at 1:1 at each side: the wheel, sea serpent, emblem, palm island, waves, swirls and the curved ends of
// the oval chart border all lie inside them. Only the middle (texels 470..1420: islands, rhumb lines) is stretched.
constexpr float kSliceLeft = 470.f, kSliceRight = 500.f;

bool IsFramed(uint32_t hash) {
    for (uint32_t h : kFramedTex)
        if (h == hash) return true;
    return false;
}
// Canvas widths handed out so far: nodes at one of them (or at 1920) are re-fitted or restored when the canvas
// changes, also those of a layer that was hidden during the change.
float g_wideWidths[8] = {};
size_t g_wideCount = 0;

bool WasWidened(float w) {
    for (size_t i = 0; i < g_wideCount; ++i)
        if (g_wideWidths[i] == w) return true;
    return false;
}

void RecordWidth(float w) {
    if (WasWidened(w)) return;
    if (g_wideCount < sizeof(g_wideWidths) / sizeof(g_wideWidths[0])) g_wideWidths[g_wideCount++] = w;
    else g_wideWidths[sizeof(g_wideWidths) / sizeof(g_wideWidths[0]) - 1] = w;
}

// Horizontally centred in its parent: centre anchor and pivot, no x offset, no x scale.
bool CentredX(const uint8_t* n) {
    return Get<int32_t>(n, kNodeRef) == 0 && Get<int32_t>(n, kNodePivot) == 0 &&
           std::fabs(Get<float>(n, kNodeTrans)) < 0.5f && Get<float>(n, kNodeScale) == 1.f;
}

struct Logged {
    uint32_t a, b;
};
Logged g_logged[64] = {};
size_t g_loggedCount = 0;

uint32_t Fnv(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
    return h;
}

void LogFitted(uint8_t* n, int type, const uint8_t* root, const float (&from)[2], const float (&to)[2]) {
    char layer[0x21], name[0x41];
    LayerName(LayerOfRoot(root), layer);
    NodeName(n, name);
    const Logged key{Fnv(layer), Fnv(name) ^ static_cast<uint32_t>(type)};
    for (size_t i = 0; i < g_loggedCount; ++i)
        if (g_logged[i].a == key.a && g_logged[i].b == key.b) return;
    if (g_loggedCount < sizeof(g_logged) / sizeof(g_logged[0])) g_logged[g_loggedCount++] = key;
    else return;
    uint32_t tw = 0, th = 0, hash = 0;
    uint8_t* tex = nullptr;
    if (type == static_cast<int>(kTypePicture) && Peek(n, kPictureTexture, tex) && tex) {
        Peek(tex, kTextureW, tw);
        Peek(tex, kTextureH, th);
        hash = TextureHash(LayerOfRoot(root), tex);
    }
    const char* how = g_fill == BgFill::Cover && to[1] != from[1] ? "cover"
                      : g_fill == BgFill::Slice && IsFramed(hash) ? "3-slice"
                                                                  : "stretch";
    OPWS_LOG("wide UI: background '%s' (%s, texture %ux%u #%08x) in layer '%s': %.0fx%.0f -> %.0fx%.0f (%s)", name,
             kTypeClass[type], tw, th, hash, layer, from[0], from[1], to[0], to[1], how);
}

// Before a node's update: a centred, 1920-wide node (a full-screen picture or panel) under a widened root gets the
// canvas width. Lists, text, 3D models and movies keep their size (their content would be laid out or drawn wider).
void FitBackground(uint8_t* n) {
    const float w = Get<float>(n, kNodeSize);
    if (w != kUiCanvasWidth && !WasWidened(w)) return;  // the per-node fast path
    const int type = TypeOf(n);
    if (type < 0 || type == static_cast<int>(kTypeList) || type == static_cast<int>(kTypeHugeList) ||
        type == static_cast<int>(kTypeText) || type == static_cast<int>(kTypeModel) ||
        type == static_cast<int>(kTypeMovie))
        return;
    if (Get<uint32_t>(n, kNodeFlags) & kSucceedBits) return;
    // Every node up to (not including) the root must be horizontally centred.
    uint8_t* cur = n;
    uint8_t* root = nullptr;
    for (int depth = 0; depth < 64 && cur; ++depth) {
        uint8_t* parent = ParentOf(cur);
        if (!parent) {
            root = cur;
            break;
        }
        if (!CentredX(cur)) return;
        cur = parent;
    }
    if (!root || root == n || TypeOf(root) != static_cast<int>(kTypeNull) || !LayerOfRoot(root)) return;
    const float rootW = Get<float>(root, kNodeSize);
    if (Get<float>(root, kNodeSize + 4) != kUiCanvasHeight) return;

    const float h = Get<float>(n, kNodeSize + 4);
    // Cover keeps the picture's aspect (its height grows with the width; the canvas crops top and bottom). The rule
    // depends only on the type, so a re-fit or restore recovers the same 1920-wide height.
    const bool cover = g_fill == BgFill::Cover && type == static_cast<int>(kTypePicture);
    const float h0 = cover ? h * kUiCanvasWidth / w : h;  // the height at 1920 wide
    float to[2];
    if (rootW > kUiCanvasWidth + 0.5f) {
        if (w == rootW) return;
        to[0] = rootW;
        to[1] = cover ? h0 * rootW / kUiCanvasWidth : h0;
    } else {
        if (w == kUiCanvasWidth) return;  // canvas back at 1920 (resolution change): undo a former widening
        to[0] = kUiCanvasWidth;
        to[1] = h0;
    }
    const float from[2] = {w, h};
    if (!SetSize(n, to[0], to[1])) return;
    if (to[0] > kUiCanvasWidth) {
        RecordWidth(to[0]);
        LogFitted(n, type, root, from, to);
    }
}

// ---------------- 3-slice draw ----------------
// The PictureControl quad build computes the 4 screen corners (flip, rotation, skew and scale motions included),
// the vertex colours (alpha fades included) and the UVs, then calls AddQuad once. For a widened framed background the
// hook splits that quad along its width into 3 quads with the same batch state: both side strips at the texture's own
// scale and the middle stretched over the rest. Culling, batching and draw order stay the game's.
constexpr size_t kPictureBoundTex = 0x3C8;  // the texture the quad build binds (status texture or base texture)
constexpr size_t kDrawListVb = 0x10;        // DrawList: sprite vertex buffer (inner object at +8)
constexpr size_t kVbInner = 0x08;
constexpr size_t kVbFlags = 0xF0;          // bit4: active half (double buffered counts)
constexpr size_t kVbCount = 0x8C;          // u32 vertex count per half, stride 16
constexpr size_t kVbCapacity = 0xA8;       // u32 vertex capacity
constexpr uint32_t kQuadVertices = 4;

using AddQuadFn = void (*)(void* dl, const float* pos, const float* col, const float* uv);
AddQuadFn g_addQuad = nullptr;
bool g_sliceLogged = false;
bool g_roomLogged = false;

// Room for `quads` more quads in the sprite buffer (the game itself never checks: 500 quads per manager and frame).
bool QuadRoom(void* dl, uint32_t quads, uint32_t& count, uint32_t& cap) {
    uint8_t* vb = nullptr;
    uint32_t flags = 0;
    count = cap = 0;
    if (!Peek(dl, kDrawListVb, vb) || !vb) return false;
    const uint8_t* inner = vb + kVbInner;
    if (!Peek(inner, kVbFlags, flags) || !Peek(inner, kVbCount + 16 * ((flags >> 4) & 1), count) ||
        !Peek(inner, kVbCapacity, cap))
        return false;
    return cap != 0 && count <= cap && cap - count >= quads * kQuadVertices;
}

bool FramedTexture(uint8_t* node, uint8_t* tex) {
    uint8_t* cur = node;
    for (int depth = 0; depth < 64; ++depth) {
        uint8_t* parent = ParentOf(cur);
        if (!parent) break;
        cur = parent;
    }
    return IsFramed(TextureHash(LayerOfRoot(cur), tex));
}

template <size_t N>
void Lerp(const float* a, const float* b, float s, float* out) {
    for (size_t i = 0; i < N; ++i) out[i] = a[i] + (b[i] - a[i]) * s;
}

// pos[4][3], col[4][4], uv[4][2] in the order TL, TR, BR, BL (TL-TR is the texture's u axis, also when flipped).
void AddSlice(void* dl, const float* pos, const float* col, const float* uv, float s0, float s1, float t0, float t1) {
    float p[4][3], c[4][4], u[4][2];
    Lerp<3>(pos + 0, pos + 3, s0, p[0]);
    Lerp<3>(pos + 0, pos + 3, s1, p[1]);
    Lerp<3>(pos + 9, pos + 6, s1, p[2]);
    Lerp<3>(pos + 9, pos + 6, s0, p[3]);
    Lerp<4>(col + 0, col + 4, s0, c[0]);
    Lerp<4>(col + 0, col + 4, s1, c[1]);
    Lerp<4>(col + 12, col + 8, s1, c[2]);
    Lerp<4>(col + 12, col + 8, s0, c[3]);
    Lerp<2>(uv + 0, uv + 2, t0, u[0]);
    Lerp<2>(uv + 0, uv + 2, t1, u[1]);
    Lerp<2>(uv + 6, uv + 4, t1, u[2]);
    Lerp<2>(uv + 6, uv + 4, t0, u[3]);
    g_addQuad(dl, &p[0][0], &c[0][0], &u[0][0]);
}

bool DrawSliced(void* dl, const float* pos, const float* col, const float* uv, uint8_t* node) {
    if (Get<uintptr_t>(node, 0) != g_vtable[kTypePicture]) return false;
    uint8_t* tex = Get<uint8_t*>(node, kPictureBoundTex);
    if (!tex || Get<uint32_t>(tex, kTextureW) != kFramedTexW || Get<uint32_t>(tex, kTextureH) != kFramedTexH)
        return false;
    const float w = Get<float>(node, kNodeSize), h = Get<float>(node, kNodeSize + 4);
    if (!(w > kUiCanvasWidth + 0.5f) || !(h > 0.f)) return false;  // only widened nodes
    const float du = std::fabs(uv[2] - uv[0]), dv = std::fabs(uv[5] - uv[3]);
    if (!(du > 1e-4f) || !(dv > 1e-4f)) return false;
    const float unitsPerTexel = h / (kFramedTexH * dv);  // the texture's own scale, from the (unchanged) height
    const float aL = kSliceLeft * unitsPerTexel / w, aR = kSliceRight * unitsPerTexel / w;
    const float fL = kSliceLeft / (kFramedTexW * du), fR = kSliceRight / (kFramedTexW * du);
    if (aL + aR >= 0.98f || fL + fR >= 0.98f || aL + aR >= fL + fR) return false;  // the middle must stretch
    if (!FramedTexture(node, tex)) return false;
    uint32_t count = 0, cap = 0;
    if (!QuadRoom(dl, 3, count, cap)) {
        if (!g_roomLogged) {
            g_roomLogged = true;
            OPWS_LOG("wide UI: UI quad buffer full or unreadable (%u/%u vertices) - background drawn stretched", count,
                     cap);
        }
        return false;
    }
    AddSlice(dl, pos, col, uv, 0.f, aL, 0.f, fL);
    AddSlice(dl, pos, col, uv, aL, 1.f - aR, fL, 1.f - fR);
    AddSlice(dl, pos, col, uv, 1.f - aR, 1.f, 1.f - fR, 1.f);
    if (!g_sliceLogged) {
        g_sliceLogged = true;
        char name[0x41];
        NodeName(node, name);
        OPWS_LOG("wide UI: 3-slice drawing on ('%s' %.0fx%.0f: side strips %.0f/%.0f texels at 1:1, middle x%.3f; "
                 "quad buffer %u/%u vertices)",
                 name, w, h, kSliceLeft, kSliceRight,
                 (1.f - aL - aR) * w / ((1.f - fL - fR) * kFramedTexW * du * unitsPerTexel),
                 count, cap);
    }
    return true;
}

// Reached from the stub that stores the node (rdi at the call) as the 5th argument.
void SliceAddQuad(void* dl, const float* pos, const float* col, const float* uv, uint8_t* node) {
    if (g_fill == BgFill::Slice && node && DrawSliced(dl, pos, col, uv, node)) return;
    g_addQuad(dl, pos, col, uv);
}

// ---------------- UI dump ----------------
Hotkey g_dumpKey;
ULONGLONG g_dumpUntil = 0;
const uint8_t* g_dumped[64] = {};
size_t g_dumpedCount = 0;
unsigned g_dumpSerial = 0;
size_t g_dumpLines = 0;

void DumpNode(const uint8_t* layer, const uint8_t* n, int depth) {
    if (!n || depth > 40 || ++g_dumpLines > 6000) return;
    const int type = TypeOf(n);
    char name[0x41];
    NodeName(n, name);
    float trans[2] = {}, size[2] = {}, scale[2] = {}, wpos[2] = {}, wscale[2] = {}, alpha = 0;
    int32_t ref[2] = {}, piv[2] = {};
    uint32_t flags = 0, vis = 0;
    uint8_t draw = 0;
    Peek(n, kNodeTrans, trans);
    Peek(n, kNodeSize, size);
    Peek(n, kNodeScale, scale);
    Peek(n, kNodeAlpha, alpha);
    Peek(n, kNodeRef, ref);
    Peek(n, kNodePivot, piv);
    Peek(n, kNodeFlags, flags);
    Peek(n, kNodeDraw, draw);
    Peek(n, kNodeWorldPos, wpos);
    Peek(n, kNodeWorldScale, wscale);
    Peek(n, kNodeVisible, vis);
    char tex[64] = "";
    uint8_t* t = nullptr;
    if (type == static_cast<int>(kTypePicture) && Peek(n, kPictureTexture, t) && t) {
        uint32_t tw = 0, th = 0;
        Peek(t, kTextureW, tw);
        Peek(t, kTextureH, th);
        std::snprintf(tex, sizeof(tex), " tex %ux%u #%08x", tw, th, TextureHash(layer, t));
    }
    OPWS_LOG("  %*s%s '%s' draw %u vis %u a %.2f size %.0fx%.0f trans %.0f,%.0f scale %.2f,%.2f ref %d,%d piv %d,%d "
             "succ %u%u screen %.0f,%.0f x%.3f%s",
             depth * 2, "", type >= 0 ? kTypeClass[type] : "?", name, draw, vis & 1, alpha, size[0], size[1], trans[0],
             trans[1], scale[0], scale[1], ref[0], ref[1], piv[0], piv[1], (flags >> 2) & 1, (flags >> 3) & 1, wpos[0],
             wpos[1], wscale[0], tex);
    if (type < 0) return;  // never walk into an object that is not a known node
    if (!(vis & 1)) return;  // hidden subtree: the node line is enough
    uint8_t* tn = nullptr;
    Peek(n, kNodeChildTn, tn);
    for (int s = 0; tn && s < 4096; ++s) {
        const uint8_t* c = tn - kNodeTree;
        DumpNode(layer, c, depth + 1);
        if (!Peek(c, kNodeNextTn, tn)) break;
    }
}

void MaybeDump(const uint8_t* root) {
    if (g_dumpKey.Pressed()) {
        g_dumpUntil = GetTickCount64() + 300;  // every layer root walked in the next 300 ms
        g_dumpedCount = 0;
        g_dumpLines = 0;
        OPWS_LOG("wide UI: UI dump %u (layers walked in the next 300 ms; hidden subtrees not expanded)", ++g_dumpSerial);
    }
    if (!g_dumpUntil) return;
    if (GetTickCount64() > g_dumpUntil) {
        g_dumpUntil = 0;
        OPWS_LOG("wide UI: UI dump %u end (%zu layers)", g_dumpSerial, g_dumpedCount);
        return;
    }
    for (size_t i = 0; i < g_dumpedCount; ++i)
        if (g_dumped[i] == root) return;
    if (g_dumpedCount >= sizeof(g_dumped) / sizeof(g_dumped[0])) return;
    g_dumped[g_dumpedCount++] = root;
    const uint8_t* layer = LayerOfRoot(root);
    char lname[0x21];
    LayerName(layer, lname);
    OPWS_LOG("wide UI: layer '%s' (%p)", lname, static_cast<const void*>(layer));
    DumpNode(layer, root, 0);
}

// ---------------- tree walk hook ----------------
using WalkFn = uint64_t (*)(uint8_t* node, float dt, bool force);
WalkFn g_walk = nullptr;  // trampoline: the game's walk

uint64_t WalkHook(uint8_t* node, float dt, bool force) {
    if (g_fill != BgFill::Off) FitBackground(node);
    if (g_dumpKey.vk() && !ParentOf(node) && Get<uintptr_t>(node, 0) == g_vtable[kTypeNull] && LayerOfRoot(node))
        MaybeDump(node);
    return g_walk(node, dt, force);
}

NearPage g_nearPage;

bool InstallCanvas(const Config& cfg) {
    const auto fn = opws::Resolve(g_img, *opws::FindSigDef("ui.canvas_setup"));
    const auto build = opws::Resolve(g_img, *opws::FindSigDef("ui.canvas_call_build"));
    const auto resize = opws::Resolve(g_img, *opws::FindSigDef("ui.canvas_call_resize"));
    if (!fn.ok() || !build.ok() || !resize.ok()) {
        OPWS_LOG("wide UI: UI canvas code not found (matches=%zu/%zu/%zu) - not installed", fn.matches, build.matches,
                 resize.matches);
        return false;
    }
    // Both call sites must call the setup (call rel32, E8 + disp32).
    if (*build.address != 0xE8 || *resize.address != 0xE8 || Rel32Target(build.address, 1, 5) != fn.address ||
        Rel32Target(resize.address, 1, 5) != fn.address) {
        OPWS_LOG("wide UI: UI canvas call sites do not call the setup (rva %#x/%#x) - not installed", build.rva(),
                 resize.rva());
        return false;
    }
    uint8_t* stub = g_nearPage.AddJump(reinterpret_cast<const void*>(&CanvasSetupHook));
    if (!stub) {
        OPWS_LOG("wide UI: cannot write the UI canvas jump - not installed");
        return false;
    }
    g_uiMaxAspect = cfg.uiMaxAspect;
    g_canvasSetup = reinterpret_cast<CanvasSetupFn>(fn.address);
    if (!RedirectRel32(build.address, 1, 5, fn.address, stub)) {
        OPWS_LOG("wide UI: patch of the UI canvas call (rva %#x) failed - not installed", build.rva());
        return false;
    }
    if (!RedirectRel32(resize.address, 1, 5, fn.address, stub)) {
        RedirectRel32(build.address, 1, 5, stub, fn.address);  // all or nothing
        OPWS_LOG("wide UI: patch of the UI canvas call (rva %#x) failed - not installed", resize.rva());
        return false;
    }
    if (cfg.uiMaxAspect > 0.f)
        OPWS_LOG("wide UI: canvas hook installed (setup rva %#x, calls %#x/%#x; aspect capped at %.3f)", fn.rva(),
                 build.rva(), resize.rva(), cfg.uiMaxAspect);
    else
        OPWS_LOG("wide UI: canvas hook installed (setup rva %#x, calls %#x/%#x)", fn.rva(), build.rva(), resize.rva());
    return true;
}

// Entry detour of the tree walk: its first instruction (mov [rsp+8],rbx, 5 bytes) moves to a trampoline that jumps
// back to the second one; the entry becomes a jmp to the hook. The walk's own recursion enters through the entry, so
// the hook sees every node the game updates.
bool InstallWalk(const Config& cfg) {
    const char* const fillName[] = {"off", "stretch", "slice", "cover"};
    if (!ResolveVtables()) {
        OPWS_LOG("wide UI: UI node classes not found - backgrounds and UI dump not installed");
        return false;
    }
    const auto walk = opws::Resolve(g_img, *opws::FindSigDef("ui.tree_walk"));
    if (!walk.ok()) {
        OPWS_LOG("wide UI: UI tree walk not found (matches=%zu) - backgrounds and UI dump not installed", walk.matches);
        return false;
    }
    static const std::vector<uint8_t> kEntry = {0x48, 0x89, 0x5C, 0x24, 0x08};  // mov [rsp+8],rbx
    uint8_t* tramp = g_nearPage.NextAddress();
    if (!tramp) return false;
    std::vector<uint8_t> code = kEntry;
    const int64_t back = reinterpret_cast<intptr_t>(walk.address + kEntry.size()) -
                         reinterpret_cast<intptr_t>(tramp + kEntry.size() + 5);
    if (back <= INT32_MIN || back >= INT32_MAX) return false;
    code.push_back(0xE9);  // jmp rel32 walk+5
    for (int i = 0; i < 4; ++i) code.push_back(static_cast<uint8_t>(static_cast<uint32_t>(back) >> (8 * i)));
    if (g_nearPage.AddCode(code) != tramp) {
        OPWS_LOG("wide UI: cannot write the UI tree walk trampoline - not installed");
        return false;
    }
    uint8_t* stub = g_nearPage.AddJump(reinterpret_cast<const void*>(&WalkHook));
    if (!stub) {
        OPWS_LOG("wide UI: cannot write the UI tree walk jump - not installed");
        return false;
    }
    const int64_t to = reinterpret_cast<intptr_t>(stub) - reinterpret_cast<intptr_t>(walk.address + 5);
    if (to <= INT32_MIN || to >= INT32_MAX) return false;
    g_walk = reinterpret_cast<WalkFn>(tramp);
    g_fill = cfg.bgFill;
    g_dumpKey.Set(cfg.uiDumpVk);
    std::vector<uint8_t> jmp = {0xE9};
    for (int i = 0; i < 4; ++i) jmp.push_back(static_cast<uint8_t>(static_cast<uint32_t>(to) >> (8 * i)));
    if (!opws::PatchBytes(walk.address, jmp, kEntry)) {
        OPWS_LOG("wide UI: unexpected code at the UI tree walk (rva %#x) - backgrounds and UI dump not installed",
                 walk.rva());
        return false;
    }
    OPWS_LOG("wide UI: tree walk hook installed (rva %#x): backgrounds %s, UI dump key %s", walk.rva(),
             fillName[static_cast<int>(cfg.bgFill)], cfg.uiDumpVk ? "set" : "none");
    return true;
}

// The plain AddQuad call of the picture quad build goes to a stub: mov [rsp+28h],rdi (the node, as the 5th argument;
// the caller's outgoing slot is free there), then jmp SliceAddQuad.
bool InstallSlice() {
    static const std::vector<uint8_t> kAddQuadEntry = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24,
                                                       0x10, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x83, 0x79, 0x44, 0xFF};
    const auto site = opws::Resolve(g_img, *opws::FindSigDef("ui.picture_addquad"));
    if (!site.ok() || *site.address != 0xE8) {
        OPWS_LOG("wide UI: UI picture quad call not found (matches=%zu) - backgrounds stretched, not 3-sliced",
                 site.matches);
        return false;
    }
    uint8_t* addQuad = Rel32Target(site.address, 1, 5);
    uint8_t entry[19] = {};
    if (!addQuad || !opws::SafeCopy(entry, addQuad, sizeof(entry)) ||
        std::memcmp(entry, kAddQuadEntry.data(), sizeof(entry)) != 0) {
        OPWS_LOG("wide UI: unexpected UI quad function at rva %#x - backgrounds stretched, not 3-sliced", site.rva());
        return false;
    }
    std::vector<uint8_t> code = {0x48, 0x89, 0x7C, 0x24, 0x28, 0xFF, 0x25, 0, 0, 0, 0};  // mov [rsp+28h],rdi; jmp [rip]
    const auto target = reinterpret_cast<uint64_t>(&SliceAddQuad);
    for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>(target >> (8 * i)));
    uint8_t* stub = g_nearPage.AddCode(code);
    if (!stub) {
        OPWS_LOG("wide UI: cannot write the UI quad stub - backgrounds stretched, not 3-sliced");
        return false;
    }
    g_addQuad = reinterpret_cast<AddQuadFn>(addQuad);
    if (!RedirectRel32(site.address, 1, 5, addQuad, stub)) {
        OPWS_LOG("wide UI: patch of the UI quad call (rva %#x) failed - backgrounds stretched, not 3-sliced",
                 site.rva());
        return false;
    }
    OPWS_LOG("wide UI: 3-slice draw hook installed (quad call rva %#x)", site.rva());
    return true;
}

// ---------------- map markers ----------------
// MapMenu's script config (dictionary MapConfig) holds the vanilla map window in canvas units: markers outside
// disp_range_min/max = (-850,-360)/(850,420) are hidden and shown as arrows at out_draw_pos_min/max (same values).
// The map window grows by half the extra canvas width on each side, so x becomes +-(850 + (W - 1920) / 2): the
// marker icons stay visible up to the window edge and the arrows sit at it. The script reads them each frame through
// the dictionary's operator[]; the hook fixes the 2-float array it returns (y and every other key stay the game's).
constexpr float kMapMarkerX = 850.f;
constexpr size_t kDictValueObj = 0x00;     // CScriptDictValue: value (object pointer)
constexpr size_t kDictValueType = 0x08;    // type id
constexpr uint32_t kTypeIdObjectMask = 0x1C000000;
constexpr size_t kArrayBuffer = 0x18;      // CScriptArray: SArrayBuffer* {u32 max, u32 count, data}
constexpr size_t kArrayElementSize = 0x20;
constexpr size_t kArraySubType = 0x24;
constexpr int32_t kTypeIdFloat = 10;
constexpr size_t kStrSize = 0x10, kStrCap = 0x18;  // MSVC std::string: inline buffer when capacity < 16

using DictIndexFn = uint8_t* (*)(void* dict, const void* key);
DictIndexFn g_dictIndex = nullptr;
float g_markerX[2] = {kMapMarkerX, kMapMarkerX};  // the value last written per sign (min, max)
bool g_markerLogged = false;

// 0 = a *_min key, 1 = a *_max key, -1 = another key.
int MarkerKey(const void* key) {  // the game's own std::string argument: plain reads (this runs on every lookup)
    const auto* k = static_cast<const uint8_t*>(key);
    const uint64_t size = Get<uint64_t>(k, kStrSize);
    if (size != 14 && size != 16) return -1;
    const char* text = Get<uint64_t>(k, kStrCap) >= 16 ? Get<const char*>(k, 0) : reinterpret_cast<const char*>(k);
    if (!text || text[0] != (size == 14 ? 'd' : 'o')) return -1;
    char s[17] = {};
    std::memcpy(s, text, size);
    if (std::strcmp(s, "disp_range_min") == 0 || std::strcmp(s, "out_draw_pos_min") == 0) return 0;
    if (std::strcmp(s, "disp_range_max") == 0 || std::strcmp(s, "out_draw_pos_max") == 0) return 1;
    return -1;
}

uint8_t* DictIndexHook(void* dict, const void* key) {
    uint8_t* dv = g_dictIndex(dict, key);
    const int which = dv ? MarkerKey(key) : -1;
    if (which < 0) return dv;
    int32_t typeId = 0, elementSize = 0, subType = 0;
    uint8_t *arr = nullptr, *buf = nullptr;
    uint32_t count = 0;
    float x = 0.f;
    if (!Peek(dv, kDictValueType, typeId) || !(typeId & kTypeIdObjectMask) || !Peek(dv, kDictValueObj, arr) || !arr ||
        !Peek(arr, kArrayElementSize, elementSize) || elementSize != 4 || !Peek(arr, kArraySubType, subType) ||
        subType != kTypeIdFloat || !Peek(arr, kArrayBuffer, buf) || !buf || !Peek(buf, 4, count) || count != 2 ||
        !Peek(buf, 8, x))
        return dv;
    const float sign = which == 0 ? -1.f : 1.f;
    const float want = kMapMarkerX + (g_canvasWidth - kUiCanvasWidth) * 0.5f;
    // Only the game's value or ours: a script that changed it keeps its own.
    if (x != sign * kMapMarkerX && x != sign * g_markerX[which]) return dv;
    if (x != sign * want) {
        const float v = sign * want;
        std::memcpy(buf + 8, &v, sizeof(v));
        g_markerX[which] = want;
        if (!g_markerLogged && want != kMapMarkerX) {
            g_markerLogged = true;
            OPWS_LOG("wide UI: map marker range x +-%.0f (game: +-850): markers show up to the wider map window's edge",
                     want);
        }
    }
    return dv;
}

bool InstallMapMarkers() {
    const auto fn = opws::Resolve(g_img, *opws::FindSigDef("as.dictionary_index"));
    if (!fn.ok()) {
        OPWS_LOG("wide UI: script dictionary code not found (matches=%zu) - map marker range not widened", fn.matches);
        return false;
    }
    static const std::vector<uint8_t> kEntry = {0x48, 0x83, 0xEC, 0x38, 0x4C, 0x8B, 0xC2};  // sub rsp,38h; mov r8,rdx
    uint8_t* tramp = g_nearPage.NextAddress();
    if (!tramp) return false;
    std::vector<uint8_t> code = kEntry;
    const int64_t back = reinterpret_cast<intptr_t>(fn.address + kEntry.size()) -
                         reinterpret_cast<intptr_t>(tramp + kEntry.size() + 5);
    if (back <= INT32_MIN || back >= INT32_MAX) return false;
    code.push_back(0xE9);
    for (int i = 0; i < 4; ++i) code.push_back(static_cast<uint8_t>(static_cast<uint32_t>(back) >> (8 * i)));
    if (g_nearPage.AddCode(code) != tramp) return false;
    uint8_t* stub = g_nearPage.AddJump(reinterpret_cast<const void*>(&DictIndexHook));
    if (!stub) return false;
    const int64_t to = reinterpret_cast<intptr_t>(stub) - reinterpret_cast<intptr_t>(fn.address + 5);
    if (to <= INT32_MIN || to >= INT32_MAX) return false;
    g_dictIndex = reinterpret_cast<DictIndexFn>(tramp);
    std::vector<uint8_t> jmp = {0xE9};
    for (int i = 0; i < 4; ++i) jmp.push_back(static_cast<uint8_t>(static_cast<uint32_t>(to) >> (8 * i)));
    jmp.push_back(0x90);
    jmp.push_back(0x90);
    if (!opws::PatchBytes(fn.address, jmp, kEntry)) {
        OPWS_LOG("wide UI: unexpected code at the script dictionary (rva %#x) - map marker range not widened",
                 fn.rva());
        return false;
    }
    OPWS_LOG("wide UI: map marker range hook installed (script dictionary rva %#x)", fn.rva());
    return true;
}

}  // namespace

bool InstallWideUi(const opws::ImageInfo& img, const Config& cfg) {
    g_img = img;
    const auto text = opws::SectionRange(img, ".text");
    const auto rdata = opws::SectionRange(img, ".rdata");
    const auto data = opws::SectionRange(img, ".data");
    if (!text || !rdata || !data) {
        OPWS_LOG("wide UI: image sections not found - not installed");
        return false;
    }
    g_text = *text;
    g_rdata = *rdata;
    g_data = *data;
    if (!g_nearPage.Init(g_text.begin, g_text.begin + g_text.size)) {
        OPWS_LOG("wide UI: no free memory near the game image - not installed");
        return false;
    }
    if (!InstallCanvas(cfg)) return false;
    InstallMapMarkers();
    if ((cfg.bgFill != BgFill::Off || cfg.uiDumpVk) && InstallWalk(cfg) && cfg.bgFill == BgFill::Slice) InstallSlice();
    return true;
}

}  // namespace opwsfix
