// The game-free part of the 32-worm layer: verifies, applies and switches the generated patch tables
// (src/teams/w32/*_patches.inc) through a CodeMem, so a selftest can run it over a fake image.
// docs/w32-re.md "Engine layer".
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "teams/w32/patch_types.h"

namespace melange::teams::w32 {

// Code memory: the game's (w32.cpp) or a selftest's fake image.
class CodeMem {
public:
    virtual ~CodeMem() = default;
    virtual bool Read(uintptr_t a, void* out, size_t n) = 0;
    virtual bool Write(uintptr_t a, const void* d, size_t n) = 0;   // code bytes (protection handled)
    virtual uint8_t* AllocExec(size_t n) = 0;                       // read/write/execute, never freed
    virtual void Flush() {}
};

// One generated table set (engine, actors, entities): pointers into its *_patches.inc arrays.
struct PatchSet {
    const char* name = "";
    const W32Check* checks = nullptr;
    size_t nChecks = 0;
    const W32Put* puts = nullptr;
    size_t nPuts = 0;
    const W32Cave* caves = nullptr;
    size_t nCaves = 0;
    const W32Bound* bounds = nullptr;
    size_t nBounds = 0;
    const W32Reloc* relocs = nullptr;
    size_t nRelocs = 0;
    std::vector<uintptr_t> tables;   // base address of each relocation table id
};

struct Counts {
    size_t s = 0, b = 0, r = 0, caves = 0, checks = 0;
};

class Patcher {
public:
    explicit Patcher(CodeMem* m) : m_(m) {}
    void Add(PatchSet s) { sets_.push_back(std::move(s)); }

    // Internal consistency of the tables (no overlap, caves fit, bounds have two values, relocation tables exist).
    // Game-free; the selftest and Install both run it.
    bool Validate(std::string* why) const;
    // Every checked range still has its #1077 bytes. Writes nothing.
    bool Verify(std::string* why) const;
    // Verify, then write the S layer (caves, puts, relocations at their 16-mode values; bounds stay at v16). All or
    // nothing: a failed write puts back every byte written so far.
    bool Apply(std::string* why);
    // Puts every byte Apply wrote back to #1077's (caves stay allocated, unreachable).
    void Rollback();
    // B: every bound and mode-dependent relocation to `slots` (16 or 32). Checks first that each field holds the value
    // of one of the two modes; any other byte refuses the switch and writes nothing.
    bool SetMode(int slots, std::string* why);

    bool Applied() const { return applied_; }
    int Mode() const { return mode_; }
    Counts Count() const;
    // FNV-1a over every row of every set (addresses, original bytes, new bytes, bounds, relocations): equal tables give
    // an equal fnv on every peer.
    uint32_t Fnv() const;
    // FNV-1a over the bytes of every checked range, in table order: `live` reads them through the CodeMem now, else
    // takes #1077's (the tables' orig). Equal values mean no checked byte differs from #1077's (a set that is not
    // applied, or was rolled back). 0 when a live read fails.
    uint32_t BytesFnv(bool live) const;
    // The address of a cave's body (after Apply), for tests and status.
    uint8_t* CaveAddr(size_t set, size_t cave) const;

private:
    struct Undo {
        uintptr_t a;
        std::vector<uint8_t> orig;
    };
    uintptr_t FieldAddr(size_t set, int8_t cave, uint32_t field, uint8_t off) const;
    bool WriteUndo(uintptr_t a, const void* d, size_t n);

    CodeMem* m_;
    std::vector<PatchSet> sets_;
    std::vector<std::vector<uint8_t*>> caveMem_;   // per set, per cave
    std::vector<Undo> undo_;
    bool applied_ = false;
    int mode_ = 16;
};

}  // namespace melange::teams::w32
