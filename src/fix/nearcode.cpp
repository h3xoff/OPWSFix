#include "nearcode.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "memory.h"

namespace opwsfix {

namespace {
constexpr size_t kPage = 0x10000;  // one allocation-granularity block
constexpr size_t kJumpSize = 16;   // 14 bytes, padded for alignment
constexpr int64_t kReach = 0x7FF00000;

bool InRange(const uint8_t* from, const uint8_t* to) {
    const int64_t d = reinterpret_cast<intptr_t>(to) - reinterpret_cast<intptr_t>(from);
    return d > -kReach && d < kReach;
}
}  // namespace

bool NearPage::Init(const uint8_t* lo, const uint8_t* hi) {
    if (page_) return true;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    // Search downward from the image first (the usual free space), then upward from its end.
    const uintptr_t loAddr = reinterpret_cast<uintptr_t>(lo);
    const uintptr_t hiAddr = reinterpret_cast<uintptr_t>(hi);
    const uintptr_t minAddr = std::max<uintptr_t>(reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress),
                                                  hiAddr > static_cast<uintptr_t>(kReach) ? hiAddr - kReach + gran : 0);
    const uintptr_t maxAddr = std::min<uintptr_t>(reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress),
                                                  loAddr + kReach - gran);
    for (int dir = 0; dir < 2 && !page_; ++dir) {
        uintptr_t a = dir == 0 ? (loAddr - gran) & ~(gran - 1) : (hiAddr + gran) & ~(gran - 1);
        while (!page_ && a >= minAddr && a <= maxAddr) {
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof(mbi)) && mbi.State == MEM_FREE)
                page_ = static_cast<uint8_t*>(
                    VirtualAlloc(reinterpret_cast<void*>(a), kPage, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READ));
            a = dir == 0 ? a - gran : a + gran;
        }
    }
    if (page_ && !(InRange(lo, page_) && InRange(hi, page_))) {
        VirtualFree(page_, 0, MEM_RELEASE);
        page_ = nullptr;
    }
    return page_ != nullptr;
}

uint8_t* NearPage::AddJump(const void* target) {
    if (!page_ || used_ + kJumpSize > kPage) return nullptr;
    uint8_t* stub = page_ + used_;
    std::vector<uint8_t> bytes = {0xFF, 0x25, 0, 0, 0, 0};  // jmp qword ptr [rip+0]
    const uint64_t abs = reinterpret_cast<uint64_t>(target);
    bytes.insert(bytes.end(), reinterpret_cast<const uint8_t*>(&abs), reinterpret_cast<const uint8_t*>(&abs) + 8);
    if (!opws::PatchBytes(stub, bytes)) return nullptr;
    used_ += kJumpSize;
    return stub;
}

uint8_t* NearPage::AddCode(const std::vector<uint8_t>& code) {
    const size_t size = (code.size() + 15) & ~static_cast<size_t>(15);
    if (!page_ || code.empty() || used_ + size > kPage) return nullptr;
    uint8_t* at = page_ + used_;
    if (!opws::PatchBytes(at, code)) return nullptr;
    used_ += size;
    return at;
}

uint8_t* Rel32Target(const uint8_t* insn, size_t dispOffset, size_t insnLen) {
    int32_t disp;
    std::memcpy(&disp, insn + dispOffset, sizeof(disp));
    return const_cast<uint8_t*>(insn) + insnLen + disp;
}

bool RedirectRel32(uint8_t* insn, size_t dispOffset, size_t insnLen, const void* expectTarget, const void* newTarget) {
    if (!insn || !newTarget || Rel32Target(insn, dispOffset, insnLen) != expectTarget) return false;
    const int64_t d = reinterpret_cast<intptr_t>(newTarget) - reinterpret_cast<intptr_t>(insn + insnLen);
    if (d <= INT32_MIN || d >= INT32_MAX) return false;
    const int32_t disp = static_cast<int32_t>(d);
    std::vector<uint8_t> now(insn + dispOffset, insn + dispOffset + 4);
    std::vector<uint8_t> bytes(reinterpret_cast<const uint8_t*>(&disp), reinterpret_cast<const uint8_t*>(&disp) + 4);
    return opws::PatchBytes(insn + dispOffset, bytes, now);
}

}  // namespace opwsfix
