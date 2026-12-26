#include "signatures.h"

#include <cstring>

#include "pattern.h"

namespace opws {

namespace {
// Locations documented in docs/feasibility-and-architecture.md (sections 3.1/3.2). Every pattern is asserted
// unique in .text, and at its known RVA, by tests/tests.cpp --exe.
const std::vector<SigDef> kSigs = {
    // ---------------- frame rate ----------------
    // EngineScheme fps getter: mov ecx,[rcx+48h]; cmp ecx,1; je +9; movss xmm0,[30.0f]; ret;
    // (+0x11) movss xmm0,[60.0f]; ret; int3. The FrameRate=1 branch is rewritten in place.
    {"fps.getter_60", "8B 49 48 83 F9 01 74 09 F3 0F 10 05 ?? ?? ?? ?? C3 F3 0F 10 05 ?? ?? ?? ?? C3",
     SigKind::Code, 0x11, 0, 0, 0x369071, "code: 'movss xmm0,[60.0f]; ret' branch of the fps getter"},
    // CRI ADX2 (Atom/ASR/HCA-MX) init: server_frequency = fps getter * 2.0 (120 Hz at 60 FPS). Pinned to 120.
    {"audio.server_freq", "48 8B 48 08 48 8B 01 FF 50 50 F3 0F 59 05 ?? ?? ?? ?? F3 0F 11 45 C7 C6 45 D0 00",
     SigKind::Code, 7, 0, 0, 0x334642,
     "CRI ADX2 init: call [rax+50h] (fps getter); mulss xmm0,[2.0] -> server_frequency = fps*2"},
    // app::Engine vtable slot 28 (frame limiter): Sleep(1) loop on a microsecond clock.
    {"fps.limiter", "40 56 48 83 EC 20 80 B9 F9 00 00 00 00 48 8B F1 0F 85 ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? F3 0F 5E 41 24",
     SigKind::Code, 0, 0, 0, 0x51BD00, "code: Engine::WaitFrame (limiter, vtable slot 28)"},
    // Engine frame step (0x14051edb0): mov [rbx+80h],rax (frame start, us); movss xmm1,[rbx+28h] (dt); mov rcx,rbx;
    // call (movie fade). Confirms the step still lives at Engine+0x28 before the variable step writes it.
    {"engine.dt_read", "48 89 83 80 00 00 00 F3 0F 10 4B 28 48 8B CB E8",
     SigKind::Code, 7, 0, 0, 0x51EE26, "code: first read of Engine+0x28 (dt) in the frame step"},
    // get_delta_update_frames native: mov rax,[Engine*]; movss xmm0,[rax+120h]; mulss xmm0,[60.0f]; ret
    {"engine.ptr", "48 8B 05 ?? ?? ?? ?? F3 0F 10 80 20 01 00 00 F3 0F 59 05 ?? ?? ?? ?? C3",
     SigKind::Rip, 0, 3, 7, 0x77B140, "ptr: app::Engine (+0x20 fps, +0x24 limiter fps, +0x28 dt, +0x88 limiter clock)"},

    // ---------------- mouse camera ----------------
    // GameCameraBehaviorForControl/ForSnipe update (vtable slot 1 of both; no direct calls): prologue.
    {"camera.behavior_update", "48 8B C4 53 56 57 48 81 EC 10 01 00 00 0F 29 70 B8 48 8B F9 0F 29 78 A8",
     SigKind::Code, 0, 0, 0, 0x32B540, "code: follow/aiming camera update (pad + mouse -> pitch/yaw)"},
    // Its mouse term: mov rax,[rsp+30h]; movaps xmm0,xmm9; divss xmm0,[rbx+r13-64h] (1/960 or 1/540 per axis).
    {"camera.mouse_term", "48 8B 44 24 30 41 0F 28 C1 F3 42 0F 5E 44 2B 9C",
     SigKind::Code, 0, 0, 0, 0x32B7D0, "code: mouse velocity term of the camera update (update + 0x290)"},

    // ---------------- display settings ----------------
    // get_frame_rate_type native: mov rax,[Settings*]; mov eax,[rax+48h]; ret
    {"settings.ptr", "48 8B 05 ?? ?? ?? ?? 8B 40 48 C3",
     SigKind::Rip, 0, 3, 7, 0x77C738, "ptr: graphics settings (+0x40 w, +0x42 h, +0x44 window, +0x48 fps type)"},
    // Static initializer: aspect doubles (h/w: 16:9, 16:10, 4:3) -> integer table (x100000).
    {"aspect.double_43", "F2 0F 10 15 ?? ?? ?? ?? F2 0F 10 05 ?? ?? ?? ?? F2 0F 10 0D ?? ?? ?? ?? F2 0F 59 C2 F2 0F 59 CA",
     SigKind::Rip, 0, 20, 24, 0x725E40, "double: 4:3 aspect slot (0.75), replaced by the monitor's aspect"},
    {"aspect.int_43", "F2 48 0F 2C C0 89 05 ?? ?? ?? ?? F2 48 0F 2C C1 89 05 ?? ?? ?? ?? C3",
     SigKind::Rip, 0, 18, 22, 0x77C748, "int: 4:3 aspect slot as (int)(d*100000) (75000)"},

    // ---------------- wide UI ----------------
    // UI canvas setup FUN_14034E7F0(layer, W, H): sets the layer's root node ([layer+40h]) trans/scale/size through
    // vtable +80h/+90h/+88h. At >= 16:9 the size is 1920x1080 (centred 16:9 block). Prologue + first instructions.
    {"ui.canvas_setup", "48 89 5C 24 08 55 48 8B EC 48 83 EC 50 8B C2 48 8B D9 48 8B 49 40 48 8D 55 28 0F 29 7C 24 30",
     SigKind::Code, 0, 0, 0, 0x34E7F0, "code: UI canvas setup (layer root size/scale/centre from W,H)"},
    // Its only two callers (no other call/jmp/pointer reaches it): the layer build (FUN_14034D9C0: mov r8d,r14d;
    // mov edx,r15d; mov rcx,rbx; call) and the per-frame resize loop over the layers (FUN_140357500).
    {"ui.canvas_call_build", "45 8B C6 48 8B 43 40 41 8B D7 48 89 41 08 48 8B CB E8 ?? ?? ?? ??",
     SigKind::Code, 17, 0, 0, 0x34DAB1, "code: call UI canvas setup at layer build"},
    {"ui.canvas_call_resize", "48 8B 8E D8 05 00 00 44 8B C5 41 8B D6 48 8B 0C 19 E8 ?? ?? ?? ?? 48 8D 5B 08",
     SigKind::Code, 17, 0, 0, 0x357591, "code: call UI canvas setup when the render size changes"},
    // UI tree walk FUN_1405544B0(node, dt, force): node->vtbl+10h (update: layout, world transform), then the visible
    // children (recursive call rel32 to itself), then node->vtbl+18h. Entry: mov [rsp+8],rbx (5 bytes, moved to a
    // trampoline by the wide-UI background fill, which runs before each node's update).
    {"ui.tree_walk", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 48 8B 01 41 0F B6 F0 0F 29 74 24 20 48 8B F9 0F 28 F1 FF 50 10",
     SigKind::Code, 0, 0, 0, 0x5544B0, "code: UI tree walk (per node: update, visible children)"},
    // PictureControl quad build (vtbl+0x128, FUN_140564F40): the plain AddQuad call (texture, no mask, no tiling, full
    // ratio). rdi = the node, rdx = pos[4][3], r8 = colour[4][4], r9 = uv[4][2]; E8 at +0x1F.
    // AngelScript add-on CScriptDictionary::operator[](const std::string&) (returns the CScriptDictValue at node+0x30).
    // Entry: sub rsp,38h; mov r8,rdx (7 bytes, moved to a trampoline by the map marker range fix).
    {"as.dictionary_index", "48 83 EC 38 4C 8B C2 48 83 C1 18 48 8D 54 24 20 E8 ?? ?? ?? ?? 48 8B 44 24 20 48 83 C0 30 48 83 C4 38 C3",
     SigKind::Code, 0, 0, 0, 0x3A4CF0, "code: script dictionary operator[]"},
    {"ui.picture_addquad", "F3 0F 10 87 48 04 00 00 4C 8D 4D F0 0F 2F C7 4C 8B C6 48 8D 55 80 72 11 48 8B 8F 98 03 00 00 E8 ?? ?? ?? ??",
     SigKind::Code, 0x1F, 0, 0, 0x565AC2, "code: UI picture quad (plain AddQuad call)"},
    // Story/title movie fit (FUN_14051F850): comiss xmm1(layerH/W),xmm0(videoH/W); jbe height-fit. Screens wider than
    // the video take the jbe (pillarbox); falling through fits the width (fills the screen, crops top and bottom).
    {"movie.fit_branch", "0F 2F C8 76 19 F3 0F 5E D7 F3 0F 59 F2",
     SigKind::Code, 3, 0, 0, 0x51F9D9, "code: 'jbe' choosing pillarbox (height fit) for movies on wide screens"},
};
}  // namespace

const std::vector<SigDef>& AllSignatures() { return kSigs; }

const SigDef* FindSigDef(const std::string& name) {
    for (const auto& s : kSigs)
        if (name == s.name) return &s;
    return nullptr;
}

SigResult Resolve(const ImageInfo& img, const SigDef& def) {
    SigResult r;
    r.def = &def;
    r.base = img.base;
    const auto pat = ParsePattern(def.aob);
    if (!pat) return r;
    const auto hits = Scan(img.code.begin, img.code.size, *pat, 2);
    r.matches = hits.size();
    if (hits.size() != 1) return r;
    auto* m = const_cast<uint8_t*>(hits[0]);
    if (def.kind == SigKind::Code) {
        r.address = m + def.offset;
    } else {
        int32_t disp;
        std::memcpy(&disp, m + def.dispOffset, sizeof(disp));
        r.address = m + def.insnEnd + disp;
    }
    return r;
}

}  // namespace opws
