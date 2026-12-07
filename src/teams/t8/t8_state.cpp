// The 8-team layer's state (Ready, Mode, the parts and the capability flag, the patch-set fnv): game-free, so the
// selftests link it alone and drive it with ForTestsForce. The engine glue (t8.cpp) plugs its mode switch in through
// internal::SetBackend and sets Part::Storage.
#include <atomic>
#include <string>

#include "rules/roster_caps.h"
#include "teams/t8/t8.h"
#include "teams/t8/t8_internal.h"

namespace melange::teams::t8 {
namespace {
std::atomic<uint32_t> g_parts{0};
bool g_forced = false, g_forcedReady = false;
int g_mode = kVanillaTeams;
uint32_t g_fnv = 0;
uintptr_t g_table = 0;
internal::SetModeFn g_backend = nullptr;
internal::BytesFn g_bytes = nullptr;
constexpr const char* kNames[] = {"storage", "bounds", "wormManager", "arrays", "containers", "init", "state", "net", "hud"};
static_assert(sizeof(kNames) / sizeof(kNames[0]) == static_cast<size_t>(Part::kCount), "a part without a name");
constexpr uint32_t kAll = (1u << static_cast<int>(Part::kCount)) - 1;
}  // namespace

const char* PartName(Part p) {
    const int i = static_cast<int>(p);
    return i >= 0 && i < static_cast<int>(Part::kCount) ? kNames[i] : "?";
}

void SetPartReady(Part p, bool ready) {
    const int i = static_cast<int>(p);
    if (i < 0 || i >= static_cast<int>(Part::kCount)) return;
    if (ready) g_parts.fetch_or(1u << i);
    else g_parts.fetch_and(~(1u << i));
    rules::roster::SetTeams8Ready(LayerReady());
}

bool PartReady(Part p) {
    const int i = static_cast<int>(p);
    return i >= 0 && i < static_cast<int>(Part::kCount) && (g_parts.load() >> i) & 1u;
}

bool LayerReady() { return (g_parts.load() & kAll) == kAll; }

std::string PartsJson() {
    std::string s = "{";
    for (int i = 0; i < static_cast<int>(Part::kCount); ++i)
        s += std::string(i ? "," : "") + "\"" + kNames[i] + "\":" + (PartReady(static_cast<Part>(i)) ? "true" : "false");
    return s + "}";
}

bool Ready() { return g_forced ? g_forcedReady : PartReady(Part::Storage); }
int Mode() { return g_mode; }

bool SetMode(int teams) {
    if (teams != kVanillaTeams && teams != kMaxTeams) return false;
    if (teams == kMaxTeams && !Ready()) return false;
    if (g_backend && !g_forced && !g_backend(teams)) return false;
    g_mode = teams;
    return true;
}

uintptr_t TeamTable(int* entries) {
    const bool eight = g_mode == kMaxTeams && g_table;
    *entries = eight ? kMaxTeams : kVanillaTeams;
    return eight ? g_table : kGameTeamTable;
}

uint32_t PatchSetFnv() { return Ready() ? g_fnv : 0; }
bool BytesVanilla() { return g_bytes && !g_forced ? g_bytes() : g_mode == kVanillaTeams; }

void ForTestsForce(bool ready, int mode) {
    g_forced = true;
    g_forcedReady = ready;
    g_mode = mode;
}

namespace internal {
void SetBackend(SetModeFn fn, BytesFn bytesVanilla) {
    g_backend = fn;
    g_bytes = bytesVanilla;
}
void SetPatchSetFnv(uint32_t fnv) { g_fnv = fnv; }
void SetTeamTable(uintptr_t table) { g_table = table; }
}  // namespace internal
}  // namespace melange::teams::t8
