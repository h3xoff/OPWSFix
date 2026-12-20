#include "mouselogic.h"

#include <cmath>
#include <cstring>

#include "memory.h"

namespace opwsfix {

namespace {
constexpr float kPi = 3.14159265358979f;

bool Bytes(const uint8_t* p, std::initializer_list<uint8_t> b) {
    return std::memcmp(p, b.begin(), b.size()) == 0;
}
// Target of a RIP-relative disp32 at insn+dispOff (instruction length len).
const uint8_t* RipTarget(const uint8_t* insn, int dispOff, int len) {
    int32_t d;
    std::memcpy(&d, insn + dispOff, 4);
    return insn + len + d;
}
bool FloatAt(const uint8_t* p, float want) {
    float v;
    std::memcpy(&v, p, 4);
    return v == want;
}
// Pointer value stored in the image -> address in this mapping (the live image is relocated and its header
// ImageBase updated by the loader; a disk copy keeps the preferred base).
const uint8_t* MapPtr(const opws::ImageInfo& img, uint64_t v) {
    if (v < img.preferredBase || v - img.preferredBase > 0x10000000) return nullptr;
    return img.base + (v - img.preferredBase);
}
}  // namespace

MouseDelta MouseStep(const MouseParams& p, const MouseInput& in) {
    float mx = in.mx, my = in.my;
    if (in.reverse & 2) mx = -mx;  // horizontal reverse -> yaw
    if (in.reverse & 1) my = -my;  // vertical reverse -> pitch
    // base: the game's yaw angle per count at 60 FPS (frames = 1, time scale 1), for both axes
    float kYaw = p.sensitivity / kMouseYawDiv;
    float kPitch = kYaw;
    if (p.useGameSens) {
        kYaw *= in.table * in.gainYaw;
        kPitch *= in.table * in.gainPitch;
    }
    kPitch *= p.verticalScale;
    if (in.snipe) kYaw *= p.snipeScale, kPitch *= p.snipeScale;
    MouseDelta d;
    d.yaw = mx * kYaw;
    d.pitch = my * kPitch;
    if (!std::isfinite(d.yaw)) d.yaw = 0.f;
    if (!std::isfinite(d.pitch)) d.pitch = 0.f;
    return d;
}

float WrapAngle(float a) {
    if (!std::isfinite(a)) return 0.f;
    float r = std::remainder(a, 2.f * kPi);  // [-pi, pi]
    if (r <= -kPi) r += 2.f * kPi;
    return r;
}

bool BehaviorLayoutMatches(const opws::ImageInfo& img, const uint8_t* f, const uint8_t* enginePtr) {
    if (!f || f < img.code.begin || f + 0x3A0 > img.code.begin + img.code.size) return false;
    return Bytes(f + 0x03A, {0x48, 0x8B, 0x05}) && RipTarget(f + 0x03A, 3, 7) == enginePtr &&  // rax = Engine*
           Bytes(f + 0x0C4, {0x0F, 0xB6, 0x41, 0x54}) &&                    // movzx eax,[cfg+54h] (reverse bits)
           Bytes(f + 0x0D8, {0xF6, 0x87, 0xB0, 0x00, 0x00, 0x00, 0x01}) &&  // test [b+0B0h],1 (input enabled)
           Bytes(f + 0x0EC, {0x48, 0x63, 0x41, 0x58}) &&                    // movsxd rax,[cfg+58h] (level)
           Bytes(f + 0x112, {0xF3, 0x44, 0x0F, 0x10, 0xBC, 0x87, 0x9C, 0x00, 0x00, 0x00}) &&  // table +9Ch[level]
           Bytes(f + 0x11C, {0x48, 0x8B, 0x82, 0x50, 0x01, 0x00, 0x00}) &&  // time scale holder Engine+150h
           Bytes(f + 0x17C, {0xF3, 0x0F, 0x10, 0x47, 0x48}) &&              // mouse Y +48h
           Bytes(f + 0x18A, {0xF3, 0x0F, 0x10, 0x4F, 0x44}) &&              // mouse X +44h
           Bytes(f + 0x1A5, {0xF3, 0x0F, 0x10, 0x05}) && FloatAt(RipTarget(f + 0x1A5, 4, 8), kMousePitchDiv) &&
           Bytes(f + 0x1B6, {0xF3, 0x0F, 0x10, 0x0D}) && FloatAt(RipTarget(f + 0x1B6, 4, 8), kMouseYawDiv) &&
           Bytes(f + 0x0B6, {0x4C, 0x8B, 0x82, 0x48, 0x01, 0x00, 0x00}) &&  // r8 = [Engine+148h]
           Bytes(f + 0x0BD, {0x49, 0x8B, 0x88, 0x98, 0x06, 0x00, 0x00}) &&  // rcx = [r8+698h] (config)
           Bytes(f + 0x0F0, {0x48, 0x8D, 0x5F, 0x64}) &&                    // rbx = b+64h (vel; gain +8, angle -0Ch)
           Bytes(f + 0x2B1, {0xF3, 0x0F, 0x59, 0x43, 0x08}) &&              // x gain [b+6Ch / +70h]
           Bytes(f + 0x2C3, {0xF3, 0x0F, 0x59, 0x40, 0x40}) &&              // x time scale [holder+40h]
           Bytes(f + 0x2CD, {0xF3, 0x0F, 0x11, 0x43, 0xF4}) &&              // angle store [b+58h / +5Ch]
           Bytes(f + 0x2E0, {0xF3, 0x0F, 0x10, 0x4F, 0x5C}) &&              // yaw wrap +5Ch
           Bytes(f + 0x342, {0xF3, 0x0F, 0x10, 0x4F, 0x58}) &&              // pitch +58h, then its clamp
           Bytes(f + 0x347, {0xF3, 0x0F, 0x5D, 0x8F, 0x80, 0x00, 0x00, 0x00});
}

std::vector<VtableSlot> FindMethodSlots(const opws::ImageInfo& img, const uint8_t* fn) {
    std::vector<VtableSlot> out;
    const auto rdata = opws::SectionRange(img, ".rdata");
    if (!rdata || !fn) return out;
    const uint64_t want = img.preferredBase + static_cast<uint64_t>(fn - img.base);
    for (size_t off = 0x10; off + 8 <= rdata->size; off += 8) {
        uint8_t* p = rdata->begin + off;
        uint64_t v;
        std::memcpy(&v, p, 8);
        if (v != want) continue;
        VtableSlot s;
        s.slot = p;
        // slot 1: the vtable starts at p-8, its CompleteObjectLocator pointer is at p-0x10
        uint64_t colPtr;
        std::memcpy(&colPtr, p - 0x10, 8);
        const uint8_t* col = MapPtr(img, colPtr);
        const auto data = opws::SectionRange(img, ".data");
        if (col && data && col >= rdata->begin && col + 0x18 <= rdata->begin + rdata->size) {
            uint32_t sig, tdRva, self;
            std::memcpy(&sig, col, 4);
            std::memcpy(&tdRva, col + 0xC, 4);
            std::memcpy(&self, col + 0x14, 4);
            const uint8_t* name = img.base + tdRva + 0x10;
            char buf[128] = {};
            // a real x64 CompleteObjectLocator: signature 1, its own RVA at +0x14; the TypeDescriptor is in .data
            if (sig == 1 && self == static_cast<uint32_t>(col - img.base) && name >= data->begin &&
                name + sizeof(buf) <= data->begin + data->size && opws::SafeCopy(buf, name, sizeof(buf)) &&
                std::memcmp(buf, ".?AV", 4) == 0) {
                size_t n = 0;
                while (n < sizeof(buf) && buf[n]) ++n;
                if (n < sizeof(buf)) s.className.assign(buf, n);
            }
        }
        out.push_back(s);
    }
    return out;
}

}  // namespace opwsfix
