// The game part of teams/t8/wormmgr.h. The live objects come from the engine's own instance list of the class: the factory
// 0x5b4a50 links obj+4 into [0x95fe24+0x34] (0x638985: next at +8), the release 0x5b4ee0 unlinks it before the dtor. So
// an object is found from the end of its ctor to the start of its dtor, not only while [0x95fe18] names it.
#include "teams/t8/wormmgr.h"

#include <windows.h>

#include <cstdio>
#include <vector>

#include "core/mem.h"
#include "tools/json_mini.h"

namespace melange::teams::t8::wormmgr {
namespace {
constexpr uintptr_t kInstances = 0x95fe24 + 0x34, kVtable = 0x85ff7c;
constexpr uintptr_t kVectorDtor = 0x60c1f0;   // thiscall: frees begin when set

uint32_t U32(uintptr_t a) {
    uint32_t v = 0;
    mem::SafeRead(a, &v, sizeof v);
    return v;
}

std::vector<uintptr_t> Live() {
    std::vector<uintptr_t> out;
    for (uintptr_t x = U32(kInstances); x && out.size() < 8; x = U32(x + 8))
        if (U32(x - 4) == kVtable) out.push_back(x - 4);
    return out;
}

void FreeVector(uint8_t* vec) {
    __try {
        reinterpret_cast<void(__fastcall*)(void*)>(kVectorDtor)(vec);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

std::string Vectors(uintptr_t at, int n) {
    std::string out = "[";
    for (int i = 0; i < n; ++i) {
        const uint32_t b = U32(at + i * kVector), e = U32(at + i * kVector + 4);
        out += i ? ",[" : "[";
        if (b && e >= b && e - b <= 32 * 4)
            for (uint32_t p = b; p < e; p += 4) out += (p > b ? "," : "") + std::to_string(U32(p));
        else if (b != e) out += "\"bad\"";
        out += "]";
    }
    return out + "]";
}
}  // namespace

int Move(bool to8) {
    const auto live = Live();
    for (const uintptr_t o : live) MoveObject(reinterpret_cast<uint8_t*>(o), to8, &FreeVector);
    return static_cast<int>(live.size());
}

int LiveCount() { return static_cast<int>(Live().size()); }

std::string Json(bool mode8) {
    std::string out = "[";
    for (const uintptr_t o : Live()) {
        char a[12];
        snprintf(a, sizeof a, "%08x", static_cast<unsigned>(o));
        jsonmini::Obj j;
        j.Str("addr", a).Raw("teams", Vectors(o + kTeamVectors, mode8 ? 8 : 4)).Raw("alliances", Vectors(o + (mode8 ? kAlliance8 : kAllianceVanilla), 4));
        out += (out.size() > 1 ? "," : "") + j.End();
    }
    return out + "]";
}

}  // namespace melange::teams::t8::wormmgr
