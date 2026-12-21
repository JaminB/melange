// sandbox_selftest fakes for the Melange 0.21 world reads (core-reads): the engine half of game/state/reads.h and the
// gamestate sweep and entity walk. The pure half (reads_logic.cpp: allow-lists, the honesty gate) is linked for real.
// Included inside namespace melange, after sandbox_fakes_game.inc.
namespace gamestate {
std::vector<Entity> g_entities;
uint32_t g_simTime = 0;
int Entities(Entity* out, int max) {
    const int n = static_cast<int>(g_entities.size());
    for (int i = 0; i < n && i < max; ++i) out[i] = g_entities[static_cast<size_t>(i)];
    return n;
}
uint32_t SimTimeMs() { return g_simTime; }
LandRayResult g_sweepResult = LandRayResult::Unavailable;
SweepHit g_sweepHit{};
int g_sweepCalls = 0, g_sweepBudget = 1 << 30, g_sweepMaxMs = 0;
Vec3 g_sweepP{}, g_sweepV{}, g_sweepA{};
LandRayResult Sweep(const Vec3& p, const Vec3& v, const Vec3& a, int maxMs, SweepHit* out) {
    if (g_sweepBudget-- <= 0) return LandRayResult::Budget;
    ++g_sweepCalls;
    g_sweepP = p, g_sweepV = v, g_sweepA = a, g_sweepMaxMs = maxMs;
    if (g_sweepResult == LandRayResult::Hit) *out = g_sweepHit;
    return g_sweepResult;
}
namespace reads {
int g_ammoCalls = 0;
int Ammo(const Snapshot& s, int viewer, int team, AmmoEntry* out, int max, const char** why) {
    ++g_ammoCalls;
    if (!MayRead(s, viewer, team, why)) return -1;
    if (max < 2) return 0;
    out[0] = AmmoEntry{"kWeaponBazooka", 1, -1};
    out[1] = AmmoEntry{"kWeaponGrenade", 2, 3 + team};
    return 2;
}
void MarkLocalTeams(Snapshot*) {}
int g_observed = 0;
void ObserveWorms(const Snapshot&) { ++g_observed; }
bool ReadUtility(const Snapshot&, UtilityState*) { return false; }
WormExtra g_extra{Move::Backflipping, 2, true, 500, 1000};
WormExtra ExtraOf(int) { return g_extra; }
bool SentryPos(uintptr_t object, Vec3* out) {
    if (!object) return false;
    *out = Vec3{7.f, 8.f, 9.f};
    return true;
}
const char* ContentName(int32_t id) { return id == 9 ? "kWeaponHomingMissile" : id > 0 ? "kWeaponSheep" : nullptr; }
bool ReadVar(const char* name, VarValue* out) {
    if (strcmp(name, "Gravity") == 0) return *out = VarValue{false, -0.00025, {}}, true;
    return false;
}
bool WeaponExists(const char* name) { return strcmp(name, "kWeaponBazooka") == 0 || strncmp(name, "Inventory", 9) == 0; }
const char* WeaponField(const char* weapon, const char* field, FieldValue* out) {
    if (strcmp(weapon, "kWeaponBazooka") != 0) return "unknown weapon";
    if (strcmp(field, "WormDamageMagnitude") == 0) return *out = FieldValue{FieldValue::Type::Number, 50, false, nullptr}, nullptr;
    if (strcmp(field, "IsLowGravity") == 0) return *out = FieldValue{FieldValue::Type::Bool, 0, true, nullptr}, nullptr;
    return "unknown field";
}
}  // namespace reads
}  // namespace gamestate
