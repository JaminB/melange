// The Wormsign contributor `melange.rules` (Melange 0.18, task ld-05; landsraad-lobby.md 6.5). It folds into the mods
// hash the SHA-256 of the rules document applied to this match VM and the dereferencing fnv of GM.SchemeData (the
// scheme and its 58 weapon objects). The fnv is read at tick 1 and again whenever a turn has started (GameState's turn
// count moved), not every tick: constant cost, and the value cannot differ between machines unless the applied
// settings do, so a late read cannot make the hash machine-dependent. With a teams member (0.19) it also folds the team
// count, the final worm counts, the spawn solver's digest once published (teams/apply.h) and the spawn watchdog's digest
// (spawns/spawns.h); without one its bytes are those of 0.18.
#include <cstring>
#include <string>

#include "core/log.h"
#include "melange/gamestate.h"
#include "melange/sim.h"
#include "melange/wormsign.h"
#include "rules/apply.h"
#include "spawns/spawns.h"
#include "teams/apply.h"

namespace melange::rules::contrib {
namespace {
int g_handle = 0;
uint32_t g_serial = 0, g_turns = 0;
bool g_have = false;
uint64_t g_fnv = 0;
uint8_t g_read = 0;   // 1 when the last read worked

void Reread() {
    g_read = CurrentSchemeFnv64(&g_fnv) ? 1 : 0;
    if (!g_read) g_fnv = 0;
}

void Contrib(wormsign::Hasher& h, uint32_t tick, void*) {
    const std::shared_ptr<const MatchRules> a = Applied();
    // No rules: a constant, so a match without them hashes the same on every machine.
    const uint8_t on = a ? 1 : 0;
    h.Val(on);
    if (!a) {
        g_have = false;
        return;
    }
    gamestate::Snapshot snap;
    const uint32_t turns = gamestate::Latest(&snap) && snap.match.inMatch ? snap.match.turnsStarted : 0;
    const uint32_t serial = sim::MatchSerial();
    if (!g_have || serial != g_serial || tick <= 1 || turns != g_turns) {
        Reread();
        g_have = true;
        g_serial = serial;
        g_turns = turns;
    }
    uint8_t digest[32] = {};
    for (size_t i = 0; i < 32 && i * 2 + 1 < a->sha256.size(); ++i) {
        auto nib = [](char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; };
        digest[i] = static_cast<uint8_t>(nib(a->sha256[i * 2]) << 4 | nib(a->sha256[i * 2 + 1]));
    }
    h.Bytes(digest, sizeof digest);
    h.Val(g_read);
    h.Val(g_fnv);
    const teams::Policy t = teams::Current();
    if (!t.hasTeams) return;
    // The digest is set by the solver's pass 1, inside Initialise (before tick 1), and is 0 until then.
    h.Val(static_cast<uint8_t>(t.n));
    for (int i = 0; i < teams::kMaxTeams; ++i)
        if (i < teams::kEngineTeams || i < t.n) h.Val(static_cast<uint8_t>(t.counts[i]));   // 4 or fewer teams: 0.20's bytes
    h.Val(teams::Applied().digest);
    // The spawn watchdog's moves (0 until it moves a worm; sim tick hook, before this read on every machine).
    h.Val(spawns::WatchDigest());
}
}  // namespace

void Register() {
    if (g_handle) return;
    g_handle = wormsign::AddContributor("melange.rules", &Contrib, nullptr);
    if (g_handle <= 0) {
        g_handle = 0;
        LOG_ERROR("[rules] the melange.rules Wormsign contributor could not be added");
        return;
    }
    LOG_INFO("[rules] Wormsign contributor melange.rules added");
}

void Unregister() {
    if (g_handle) wormsign::RemoveContributor(g_handle);
    g_handle = 0;
}
}  // namespace melange::rules::contrib
