// The row types of the generated 32-worm patch tables (src/teams/w32/*_patches.inc, written by tools/w32/x86patch.py).
// Every address is in WormsMayhem.exe build #1077. docs/w32-re.md "Engine layer" explains the kinds.
#pragma once
#include <cstddef>
#include <cstdint>

namespace melange::teams::w32 {

constexpr size_t kW32MaxOrig = 16;   // bytes of one checked range (an instruction, or a cave's stolen bytes)
constexpr size_t kW32MaxBody = 48;   // bytes of one cave body (before its jmp back)
constexpr size_t kW32MaxFix = 3;     // rel32 fix-ups in one cave body

// A byte range the layer touches or relies on, with its #1077 bytes. All are verified before anything is written.
struct W32Check {
    uint32_t addr;
    uint8_t n;
    uint8_t orig[kW32MaxOrig];
};
// S, in place: the new bytes of one instruction (same length; the original is in the W32Check at the same address).
struct W32Put {
    uint32_t addr;
    uint8_t n;
    uint8_t neu[kW32MaxOrig];
};
struct W32Fix {
    uint16_t off;      // offset of a rel32 in the body
    uint32_t target;   // the absolute target it must reach
};
// S, a code cave: `site` (n bytes) becomes `jmp cave` + nops; the cave holds `body` then `jmp back`.
struct W32Cave {
    uint32_t site;
    uint8_t n;
    uint8_t len;
    uint8_t body[kW32MaxBody];
    uint8_t nfix;
    W32Fix fix[kW32MaxFix];
    uint32_t back;
};
// B: a per-match field: v16 in 16-mode (installed), v32 in 32-mode. In place (cave < 0) at `field`, or in cave `cave`
// at body offset `off`. `addr` is the instruction's address in #1077 (for logs).
struct W32Bound {
    uint32_t addr;
    uint32_t field;
    int8_t cave;
    uint8_t off;
    uint8_t n;
    uint8_t v16[4];
    uint8_t v32[4];
};
// R: a 4-byte address field that points into a table moved into Melange: base(table) + add16 (16-mode) or + add32
// (32-mode; the same for everything but a pointer-walk end).
struct W32Reloc {
    uint32_t addr;
    uint32_t field;
    int8_t cave;
    uint8_t off;
    uint8_t table;
    int32_t add16;
    int32_t add32;
};

}  // namespace melange::teams::w32
