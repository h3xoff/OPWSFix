#pragma once
// Redirection of a rel32 call in the game image to a function of this DLL. A rel32 only reaches +-2 GB, so the call
// goes through a 14-byte absolute jump placed in a page allocated near the image.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace opwsfix {

class NearPage {
public:
    // Allocates one executable page within rel32 reach of [lo, hi). Returns false if no free page was found.
    bool Init(const uint8_t* lo, const uint8_t* hi);
    // Writes `jmp [rip+0]; dq target` and returns its address (nullptr when the page is full or not initialized).
    uint8_t* AddJump(const void* target);
    // Copies `code` (position-dependent: built for the address NextAddress() returns) and returns its address.
    uint8_t* AddCode(const std::vector<uint8_t>& code);
    uint8_t* NextAddress() const { return page_ ? page_ + used_ : nullptr; }

private:
    uint8_t* page_ = nullptr;
    size_t used_ = 0;
};

// Target of the rel32 operand of the instruction at `insn` (disp32 at insn+dispOffset, instruction length insnLen).
uint8_t* Rel32Target(const uint8_t* insn, size_t dispOffset, size_t insnLen);

// Rewrites that rel32 so it reaches `newTarget`, only if it currently reaches `expectTarget`. Returns false (and
// changes nothing) otherwise or when out of range.
bool RedirectRel32(uint8_t* insn, size_t dispOffset, size_t insnLen, const void* expectTarget, const void* newTarget);

}  // namespace opwsfix
