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
