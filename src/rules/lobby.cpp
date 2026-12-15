// The lobby agreement on the match's rules (Melange 0.18, task ld-06; docs/rules.md "The lobby agreement";
// landsraad-lobby.md section 6). Steam lobby data only: nothing travels over the game's own channel.
// - The owner publishes its rules (the draft while the local switch / wum.rules.active is on) as mlg.rules plus chunks,
//   500 ms after the last edit, or at once when the start is attempted; with no rules it deletes the keys.
// - Every member (the owner too) reads the chunks, checks the owner tag, the byte count and the hash, validates the
//   document against its own registry and writes mlg.rules.ack.
// - The owner's start is held (starthold "rules") while a member is vanilla, older than 0.18, has the Rules module off,
//   has not acked the current hash, or acked it with an error; the lobby banner names them.
// - At the simfix agreement point (the match leaving the lobby) every machine reads mlg.rules once and freezes the
//   document it validated and acked, or nothing (and says why).
// - After each match VM's apply every machine writes mlg.rules.applied; the host compares, and a mismatch is logged and
//   bundled by Wormsign. With a teams member (0.19) the value gains the teams fnv and is written once the set-up and the
//   spawn pass have run (teams::PublishApplied), still inside the host's check window.
// - mlg.rules.status: the owner's "drafting" / "proposed" (the AI banner), read by every member.
#include "rules/lobby.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "melange/jlog.h"
#include "melange/testcmd.h"
#include "mods/handshake_internal.h"
#include "mods/lobby.h"
#include "mods/lobbybanner.h"
#include "mods/simfix.h"
#include "mods/starthold.h"
#include "net/lobby_control.h"
#include "net/net.h"
#include "rules/apply.h"
#include "rules/apply_plan.h"
#include "rules/draft.h"
#include "rules/lobby_wire.h"
#include "rules/registry.h"
#include "rules/roster_caps.h"
#include "levels/engine.h"
#include "teams/apply.h"
#include "teams/w32/w32.h"
#include "version.h"
#include "wormsign/detector.h"

namespace melange::rules::lobby {
namespace {
namespace hl = handshake::lobby;
namespace lobbybanner = mods::lobbybanner;

constexpr uint64_t kDebounceMs = 500;         // the owner publishes this long after the last edit
constexpr uint64_t kHashRetryMs = 4000;       // a chunk/hash mismatch this old is acked as an error (not a mid-update read)
constexpr uint64_t kCheckWindowMs = 60000;    // the host waits this long for every member's applied value
constexpr uint64_t kMismatchHoldMs = 5000;    // a mismatch must persist this long (a member may still be loading)
constexpr int kPollEvery = 6;                 // frames between lobby polls
constexpr uint32_t kGreen = 0xff60d060u, kAmber = 0xff30a0ffu, kRed = 0xff4040ffu;

uint64_t NowMs() { return GetTickCount64(); }
bool InLobbyScreen() { return game::IsKnownBuild() && wum::CurrentState() == wum::state::WaitingGameStart; }
bool Online() { return hl::Current() != 0 && wum::Phase() != wum::SessionPhase::None; }
std::string ChunkKey(size_t i) { return "mlg.rules." + std::to_string(i); }

struct Doc {
    std::string header;          // the raw header this verdict is for
    std::string hash16, mode, modeTitle, canonical, error, message;
    uint64_t ownerTag = 0;       // the owner the header names: the document counts only while it still owns the lobby
    std::vector<std::string> members;   // the lobby members (player keys, sorted) the verdict was made with
    bool phone = false;                 // whether this player was on the phone then (a seat for them needs it)
    int changes = -1;
    bool ok = false;
    Resolved r;
};

bool g_installed = false;
uint32_t g_mismatches = 0;   // MISMATCH lines this session (State::mismatches)
int g_banner = 0;
uint64_t g_lobby = 0;

// owner side
std::string g_pubHash;              // what our mlg.rules names ("" = nothing published by us)
size_t g_pubChunks = 0;
bool g_wasOwner = false;
uint64_t g_draftRev = UINT64_MAX;   // the draft we validated last (rev, registry, switch)
const Registry* g_draftReg = nullptr;
bool g_draftActive = false;
bool g_draftOk = false;
Resolved g_draft;
std::string g_draftPhones;          // the phone players (and the base mode) it was made with
bool g_myPhone = false;             // mlg.phone as we last wrote it
std::string g_wantHash;
uint64_t g_wantSince = 0;
uint32_t g_heldSeen = 0;
std::string g_clearTried;           // the stale lobby value we last tried to delete

// member side
Doc g_doc;
std::string g_myAck;
uint64_t g_mismatchSince = 0;
std::string g_mismatchHeader;
wire::HoldVerdict g_verdict;
bool g_pending = false;
std::string g_status, g_lastWhy;

// the match
bool g_decided = false;
std::string g_myApplied;
bool g_appliedWaits = false;   // this VM's applied value waits for the teams report (teams::PublishApplied)
struct Check {
    bool active = false;
    wire::Applied ours;
    uint64_t since = 0;
    std::set<uint64_t> done;
    std::map<uint64_t, uint64_t> mismatchSince;
    bool warned = false;
};
Check g_check;

std::string Short(const std::string& s, size_t n = 300) { return s.size() <= n ? s : s.substr(0, n) + "..."; }

std::string ModeTitle(const Registry* reg, const std::string& mode) {
    const Mode* m = reg ? reg->FindMode(mode) : nullptr;
    return m && !m->title.empty() ? m->title : mode;
}

void WriteAck(const std::string& v) {
    if (v == g_myAck) return;
    g_myAck = v;
    hl::SetMyData("mlg.rules.ack", v.c_str());
}

void ResetMember() {
    g_doc = Doc{};
    g_mismatchSince = 0;
    g_mismatchHeader.clear();
    g_myAck.clear();
    g_verdict = {};
    g_status.clear();
}

void ResetOwner() {
    g_pubHash.clear();
    g_pubChunks = 0;
    g_wantHash.clear();
    g_wantSince = 0;
    g_clearTried.clear();
    g_pending = false;
}

// ---------------------------------------------------------------- owner: publish
void DeleteKeys(size_t from) {
    for (size_t i = from; i < wire::kMaxChunks; ++i)
        if (!hl::Data(ChunkKey(i).c_str()).empty()) hl::DeleteData(ChunkKey(i).c_str());
}

void Publish(const Resolved& r) {
    const std::vector<std::string> chunks = wire::Split(r.canonical);
    for (size_t i = 0; i < chunks.size(); ++i) hl::SetData(ChunkKey(i).c_str(), chunks[i].c_str());
    wire::Header h;
    h.owner = hl::Me();
    h.hash16 = r.hash16;
    h.bytes = r.canonical.size();
    h.chunks = chunks.size();
    const bool ok = hl::SetData("mlg.rules", wire::BuildHeader(h).c_str());
    DeleteKeys(chunks.size());
    g_pubHash = r.hash16;
    g_pubChunks = chunks.size();
    LOG_INFO("[rules] lobby: published %s (%s, %u bytes in %u chunk(s))%s", r.hash16.c_str(), r.mode.c_str(),
             static_cast<unsigned>(h.bytes), static_cast<unsigned>(h.chunks), ok ? "" : " -- Steam REFUSED the lobby data");
    jlog::Rec("rules", ok ? jlog::Level::Info : jlog::Level::Error, "lobby_publish")
        .Str("hash16", r.hash16).Str("mode", r.mode).Uint("bytes", h.bytes).Uint("chunks", h.chunks).Bool("ok", ok);
}

void Clear(const char* why) {
    const bool had = !hl::Data("mlg.rules").empty();
    if (had) hl::DeleteData("mlg.rules");
    DeleteKeys(0);
    if (had || !g_pubHash.empty()) {
        LOG_INFO("[rules] lobby: the rules are cleared (%s)", why);
        jlog::Rec("rules", jlog::Level::Info, "lobby_clear").Str("why", why);
    }
    g_pubHash.clear();
    g_pubChunks = 0;
}

// The player keys of the members who play from their phones (mlg.phone; this machine reads its own state), sorted.
std::vector<std::string> PhonePlayers() {
    std::vector<std::string> keys;
    if (net::lobbyctl::PhoneSession()) keys.push_back(wire::PlayerKey(hl::Me()));
    for (uint64_t id : hl::Members())
        if (hl::MemberData(id, "mlg.phone") == "1") keys.push_back(wire::PlayerKey(id));
    std::sort(keys.begin(), keys.end());
    return keys;
}

// Every member: says whether its player is on the phone, for the owner's Wanted().
void PhoneTick() {
    const bool phone = net::lobbyctl::PhoneSession();
    if (phone == g_myPhone) return;
    g_myPhone = phone;
    hl::SetMyData("mlg.phone", phone ? "1" : "");
    LOG_INFO("[rules] lobby: this player %s from the phone", phone ? "plays" : "no longer plays");
}

// The document the owner wants published: the draft while the switch is on (validated again when it changes), and with
// phone players in the lobby the composed one (lobby_wire.h ComposePhone). The draft and the switch are never written.
const Resolved* Wanted() {
    const bool active = LocalActive();
    const std::shared_ptr<const Registry> reg = Current();
    const DraftFile d = Draft();
    const std::vector<std::string> phones = PhonePlayers();
    std::string mode, key;
    if (!phones.empty()) {
        mode = "vanilla/" + FrontendScheme();
        if (!reg || !reg->FindMode(mode)) mode = "vanilla/FE.Scheme.Standard";
        key = mode;
        for (const std::string& p : phones) key += "," + p;
    }
    if (d.rev != g_draftRev || reg.get() != g_draftReg || active != g_draftActive || key != g_draftPhones) {
        g_draftRev = d.rev;
        g_draftReg = reg.get();
        g_draftActive = active;
        g_draftPhones = key;
        g_draftOk = false;
        std::string why;
        if (!phones.empty() && reg &&
            wire::ComposePhone(active ? d.doc : std::string(), mode, phones, *reg, &g_draft, &why)) {
            g_draftOk = true;
            LOG_INFO("[rules] lobby: %u player(s) on the phone: their teams are played from it (%s)", static_cast<unsigned>(phones.size()),
                     g_draft.hash16.c_str());
            return &g_draft;
        }
        if (!phones.empty()) LOG_WARN("[rules] lobby: no phone teams: %s", why.empty() ? "no registry yet" : why.c_str());
        if (active && reg && !d.doc.empty()) {
            Resolved r;
            const auto problems = ValidateText(d.doc, *reg, &r);
            if (problems.empty()) {
                g_draft = r;
                g_draftOk = true;
            } else {
                LOG_WARN("[rules] lobby: the draft (rev %llu) is not valid here, so nothing is published: %s",
                         static_cast<unsigned long long>(d.rev), Short(ProblemsJson(problems)).c_str());
            }
        } else if (active && d.doc.empty()) {
            LOG_INFO("[rules] lobby: the rules switch is on but there is no draft: nothing is published");
        }
    }
    return g_draftOk ? &g_draft : nullptr;
}

void OwnerTick() {
    // A start attempt shows as frames the start hold counted for us; read it every poll so only new ones count.
    const uint32_t held = mods::starthold::HeldFrames("rules");
    const bool attempt = held != g_heldSeen;
    g_heldSeen = held;
    if (!InLobbyScreen()) {
        g_pending = false;
        return;
    }
    const Resolved* want = Wanted();
    const std::string wantHash = want ? want->hash16 : "";
    if (wantHash.empty()) {
        g_pending = false;
        g_wantHash.clear();
        const std::string header = hl::Data("mlg.rules");
        if (!g_pubHash.empty() || (!header.empty() && header != g_clearTried)) {
            g_clearTried = header;
            Clear(LocalActive() ? "no valid draft" : "the rules switch is off");
        }
        return;
    }
    g_clearTried.clear();
    if (wantHash == g_pubHash) {
        g_pending = false;
        return;
    }
    const bool unseen = wantHash != g_wantHash;   // the previous poll did not know this edit yet
    if (unseen) {
        g_wantHash = wantHash;
        g_wantSince = NowMs();
    }
    g_pending = true;
    // Publish 500 ms after the last edit, at once for the first document, and at once when the start was attempted
    // while the edit waited (the hold's "being published" line held it).
    if (attempt || g_pubHash.empty() || NowMs() - g_wantSince >= kDebounceMs) {
        // unseen: the start came between the edit and this poll, and only the per-frame check (HoldReason) held it
        if (attempt) LOG_INFO("[rules] lobby: the start was attempted with an unpublished edit%s; publishing %s now",
                              unseen ? " (made since the last lobby poll: held by the per-frame check)" : "", wantHash.c_str());
        Publish(*want);
        g_pending = false;
    }
}

// ---------------------------------------------------------------- every member: read, check, ack
void MemberTick() {
    const std::string header = hl::Data("mlg.rules");
    wire::Header h;
    const bool parsed = !header.empty() && wire::ParseHeader(header, &h);
    const uint64_t owner = hl::Owner();
    if (header.empty() || !parsed || h.owner != owner) {
        if (!g_doc.header.empty() || !g_doc.hash16.empty()) {
            LOG_INFO("[rules] lobby: no rules%s", header.empty() ? "" : parsed ? " (the lobby's rules were written by an earlier owner)"
                                                                               : " (the lobby's rules value is malformed)");
            jlog::Rec("rules", jlog::Level::Info, "lobby_rules").Str("hash16", "").Str("why", header.empty() ? "none" : "stale");
        }
        g_doc = Doc{};
        g_doc.header = header;
        g_mismatchSince = 0;
        WriteAck("");
        return;
    }
    // A roster's verdict (its owners, its sides, the team count) depends on who is in the lobby: decided again when a
    // member came or left while in the lobby. Any other document is decided once per value.
    std::vector<std::string> members{wire::PlayerKey(hl::Me())};
    for (uint64_t id : hl::Members()) members.push_back(wire::PlayerKey(id));   // every member other than us
    std::sort(members.begin(), members.end());
    const bool byMembers = g_doc.canonical.find("\"ai\":[") != std::string::npos || g_doc.canonical.find("\"sides\":[") != std::string::npos;
    const bool phone = net::lobbyctl::PhoneSession();
    if (header == g_doc.header && (g_doc.ok || !g_doc.error.empty()) &&
        (!byMembers || (members == g_doc.members && phone == g_doc.phone) || !InLobbyScreen()))
        return;

    std::vector<std::string> chunks;
    for (size_t i = 0; i < h.chunks; ++i) chunks.push_back(hl::Data(ChunkKey(i).c_str()));
    std::string canonical, why;
    Doc d;
    d.header = header;
    d.hash16 = h.hash16;
    d.ownerTag = h.owner;
    d.members = members;
    d.phone = phone;
    if (!wire::Join(h, chunks, &canonical, &why)) {
        if (g_mismatchHeader != header) {
            g_mismatchHeader = header;
            g_mismatchSince = NowMs();
        }
        if (NowMs() - g_mismatchSince < kHashRetryMs) return;   // likely read mid-update: try again
        d.error = "hash";
        d.message = why;
    } else {
        const std::shared_ptr<const Registry> reg = Current();
        if (!reg) return;   // no registry yet: decide later
        Resolved r;
        const auto problems = ValidateText(canonical, *reg, &r);
        Plan plan;
        std::string pwhy, rwhy;
        // The roster's gate first (Melange 0.21): a machine without the AI layer, the brain mod at the document's version
        // or the 8-team layer acks its own code, not the validation's (docs/rules.md "AI teams").
        wire::RosterCaps caps;
        caps.aiReady = roster::AiLayerReady();
        caps.teams8Ready = roster::Teams8Ready();
        caps.online = true;
        caps.members = members;
        caps.me = wire::PlayerKey(hl::Me());
        caps.phone = phone;
        const std::string rgate = wire::RosterGate(canonical, *reg, caps, &rwhy);
        if (!rgate.empty()) {
            d.error = rgate;   // held exactly like unknown_field (0.20 peers)
            d.message = rwhy;
        } else if (!problems.empty()) {
            d.error = problems.front().code.empty() ? "invalid" : problems.front().code;
            d.message = problems.front().path + ": " + problems.front().message;
            if (problems.size() > 1) d.message += " (+" + std::to_string(problems.size() - 1) + " more)";
        } else if (const std::string gate = wire::SlotsGate(r.canonical, teams::w32::Ready()); !gate.empty()) {
            d.error = gate;   // held exactly like unknown_field (0.19 peers); docs/rules.md "Teams"
            d.message = wire::kW32UnavailableText;
        } else if (r.hash16 != h.hash16) {
            d.error = "resolve";
            d.message = "the document resolves to " + r.hash16 + " here";
        } else if (!MakePlan(r.canonical, &plan, &pwhy)) {
            d.error = "apply";
            d.message = pwhy;
        } else {
            d.ok = true;
            d.r = r;
        }
        d.canonical = canonical;
        d.mode = r.mode;
        json::Value v;
        json::Error e;
        if (d.mode.empty() && json::Parse(canonical, &v, &e))
            if (const json::Value* m = v.Get("mode"); m && m->IsString()) d.mode = m->string;
        d.modeTitle = ModeTitle(reg.get(), d.mode);
        d.changes = wire::CountChanges(canonical, *reg);
    }
    g_mismatchSince = 0;
    g_mismatchHeader.clear();
    g_doc = d;
    wire::Ack a;
    a.kind = d.ok ? wire::AckKind::Ok : wire::AckKind::Error;
    a.hash16 = d.hash16;
    a.code = d.error;
    WriteAck(wire::BuildAck(a));
    const std::string from = owner == hl::Me() ? std::string("this machine") : hl::Name(owner);
    if (d.ok)
        LOG_INFO("[rules] lobby: rules %s from %s (%s, changes %d): ok", d.hash16.c_str(), from.c_str(), d.mode.c_str(), d.changes);
    else
        LOG_WARN("[rules] lobby: rules %s from %s can't be used here (%s): %s", d.hash16.c_str(), from.c_str(), d.error.c_str(),
                 Short(d.message).c_str());
    jlog::Rec("rules", d.ok ? jlog::Level::Info : jlog::Level::Warn, "lobby_ack")
        .Str("hash16", d.hash16).Str("mode", d.mode).Str("ack", g_myAck).Str("why", d.message).Int("changes", d.changes);
}

// docHash: the lobby document the members' acks are read against (Snapshot passes "" for a document whose owner left).
std::vector<wire::Member> GatherMembers(std::vector<Member>* out, const std::string& docHash = g_doc.hash16) {
    std::vector<wire::Member> v;
    const uint64_t me = hl::Me(), owner = hl::Owner();
    auto add = [&](uint64_t id, bool self) {
        wire::Member m;
        m.self = self;
        m.name = self ? std::string("this machine") : hl::Name(id);
        std::string hash16;
        uint32_t cnt = 0;
        if (self) {
            m.hasMlg = true;
            m.version = MELANGE_VERSION;
            m.ack = g_myAck;
        } else {
            m.hasMlg = handshake::ParseMlgValue(hl::MemberData(id, "mlg"), &m.version, &hash16, &cnt);
            m.ack = hl::MemberData(id, "mlg.rules.ack");
        }
        v.push_back(m);
        if (out) {
            Member x;
            x.id = id;
            x.name = self ? hl::Name(id) : m.name;
            x.self = self;
            x.owner = id == owner;
            const wire::Ack a = wire::ParseAck(m.ack);
            if (!m.hasMlg) x.ack = "vanilla";
            else if (!wire::VersionAtLeast(m.version, wire::kMinMajor, wire::kMinMinor, wire::kMinPatch)) x.ack = "old";
            else if (a.kind == wire::AckKind::Off) x.ack = "off";
            else if (a.kind == wire::AckKind::Ok && a.hash16 == docHash && !docHash.empty()) x.ack = "ok";
            else if (a.kind == wire::AckKind::Error && a.hash16 == docHash && !docHash.empty()) x.ack = "err:" + a.code;
            else x.ack = "none";
            x.applied = self ? g_myApplied : hl::MemberData(id, "mlg.rules.applied");
            out->push_back(x);
        }
    };
    add(me, true);
    for (uint64_t id : hl::Members()) add(id, false);
    return v;
}

void Evaluate() {
    const bool owner = hl::Owner() == hl::Me();
    // The owner holds for its published hash; a member evaluates the lobby's document the same way (for its banner).
    const std::string hash = owner ? g_pubHash : g_doc.hash16;
    g_verdict = wire::EvaluateHold(hash, owner && g_pending, GatherMembers(nullptr));
    if (owner && g_doc.ok && g_doc.hash16 == hash) {
        levels::engine::Details d;
        const std::string key = levels::engine::CurrentLevelKey();
        if (!key.empty() && levels::engine::LevelDetails(key.c_str(), &d))
            wire::HoldForLevel(&g_verdict, g_doc.canonical, static_cast<int>(hl::Members().size()) + 1, d.levelType);
    }
    if (owner && g_verdict.why != g_lastWhy) {
        g_lastWhy = g_verdict.why;
        if (g_verdict.hold) LOG_INFO("[rules] lobby: waiting: %s", g_verdict.why.c_str());
        else if (!hash.empty()) LOG_INFO("[rules] lobby: every member (%u) agreed on %s", static_cast<unsigned>(g_verdict.total), hash.c_str());
        jlog::Rec("rules", jlog::Level::Info, "lobby_hold").Bool("hold", g_verdict.hold).Str("hash16", hash).Str("why", g_verdict.why)
            .Uint("agreed", g_verdict.agreed).Uint("total", g_verdict.total);
    }
    const std::string st = wire::StatusFor(hl::Data("mlg.rules.status"), hl::Owner());
    if (st != g_status) {
        g_status = st;
        LOG_INFO("[rules] lobby: the host's rules status is now '%s'", st.c_str());
        jlog::Rec("rules", jlog::Level::Info, "lobby_status").Str("status", st);
    }
}

// Read by the start hold on every frame, while the lobby is polled only every kPollEvery frames: an edit (or a switch
// change) made since the last poll holds at once, else a Start in those frames would leave the lobby on the previous
// document (gt-ld-1: an edit 46 ms before Start was dropped). The next poll sees the held start and publishes at once.
bool HoldReason(std::string* why, void*) {
    if (!g_installed || !hl::Current() || hl::Owner() != hl::Me() || !InLobbyScreen()) return false;
    const Resolved* want = Wanted();
    const wire::HoldVerdict v = wire::HoldNow(want ? want->hash16 : std::string(), g_pubHash, g_verdict);
    if (!v.hold) return false;
    if (why) *why = v.why;
    return true;
}

void UpdateBanner() {
    if (!g_banner) return;
    if (!hl::Current() || (g_doc.hash16.empty() && !g_verdict.hold)) {
        lobbybanner::Set(g_banner, kGreen, "", {});
        return;
    }
    const bool owner = hl::Owner() == hl::Me();
    std::string what = g_doc.modeTitle.empty() ? g_doc.mode : g_doc.modeTitle;
    if (g_doc.changes >= 0) what += ", " + std::to_string(g_doc.changes) + (g_doc.changes == 1 ? " change" : " changes");
    const std::string tag = g_doc.hash16.empty() ? "" : " (" + g_doc.hash16.substr(0, 8) + ")";
    if (!g_doc.error.empty() && !owner) {
        lobbybanner::Set(g_banner, kRed, "Host rules" + tag + ": your game can't use them (" + g_doc.error + ")", {g_doc.message});
        return;
    }
    if (g_verdict.hold) {
        std::vector<std::string> lines = g_verdict.lines;
        if (owner) lobbybanner::Set(g_banner, kAmber, "Rules" + tag + ": the match can't start yet", lines);
        else lobbybanner::Set(g_banner, kAmber, "Host rules: " + what + tag + ": waiting", lines);
        return;
    }
    const std::string count = std::to_string(g_verdict.agreed) + "/" + std::to_string(g_verdict.total);
    lobbybanner::Set(g_banner, kGreen, (owner ? "Your rules: " : "Host rules: ") + what + tag + ", agreed " + count, {});
}

// ---------------------------------------------------------------- the match
void ResetMatch() {
    g_decided = false;
    g_check = Check{};
    g_appliedWaits = false;
}

void ClearApplied() {
    if (g_myApplied.empty()) return;
    g_myApplied.clear();
    hl::SetMyData("mlg.rules.applied", "");
}

// Read once as the match leaves the lobby: keep the document only if the owner tag, the hash we validated and our own
// ok ack all agree; else nothing is applied (and the host's applied check names this machine).
void Decide(const char* when) {
    g_decided = true;
    g_check = Check{};
    if (!g_installed || !hl::Current()) return;
    ClearApplied();
    const std::string header = hl::Data("mlg.rules");
    std::shared_ptr<const MatchRules> f = Frozen();
    const bool frozenLobby = f && f->source == "lobby";
    if (header.empty()) {
        LOG_INFO("[rules] lobby: the match has no rules (%s)", when);
        jlog::Rec("rules", jlog::Level::Info, "lobby_freeze").Str("hash16", "").Str("when", when);
        if (frozenLobby) Unfreeze("the lobby has no rules");
        return;
    }
    wire::Header h;
    std::string why;
    const wire::Ack mine = wire::ParseAck(g_myAck);
    if (!wire::ParseHeader(header, &h)) why = "the lobby's rules value is malformed";
    else if (h.owner != hl::Owner()) why = "the lobby's rules were written by an earlier owner";
    else if (!g_doc.ok || g_doc.hash16 != h.hash16) why = g_doc.hash16 == h.hash16 ? "this machine can't use them (" + g_doc.error + ")"
                                                                                    : "this machine has not checked " + h.hash16 + " yet";
    else if (mine.kind != wire::AckKind::Ok || mine.hash16 != h.hash16) why = "this machine has not acked " + h.hash16;
    if (!why.empty()) {
        LOG_WARN("[rules] lobby: rules: NOT applied (%s) (%s)", why.c_str(), when);
        jlog::Rec("rules", jlog::Level::Warn, "lobby_freeze").Str("hash16", "").Str("why", why).Str("when", when);
        if (frozenLobby) Unfreeze("the lobby's rules are not agreed here");
        return;
    }
    Freeze(g_doc.r, "lobby");
    LOG_INFO("[rules] lobby: frozen %s (%s, changes %d) for this match (%s)", g_doc.hash16.c_str(), g_doc.mode.c_str(), g_doc.changes, when);
    jlog::Rec("rules", jlog::Level::Info, "lobby_freeze").Str("hash16", g_doc.hash16).Str("mode", g_doc.mode).Str("when", when);
}

void OnDecided() { Decide("the match left the lobby"); }

void ReportApplied();

void OnVm(bool before) {
    if (!g_installed || !Online()) return;
    if (before) {
        if (!g_decided) Decide("late: at the match VM's creation");
        return;
    }
    g_appliedWaits = false;
    const teams::Report t = teams::Applied();
    if (t.hasTeams && !t.published) {
        g_appliedWaits = true;
        LOG_INFO("[rules] lobby: the applied report waits for the teams set-up");
        return;
    }
    ReportApplied();
}

void OnTeamsPublished(const std::string&) {
    if (!g_installed || !Online() || !g_appliedWaits) return;
    g_appliedWaits = false;
    ReportApplied();
}

// This machine's mlg.rules.applied for the live VM; the host starts its check with it.
void ReportApplied() {
    const std::shared_ptr<const MatchRules> a = Applied();
    const ApplyResult last = LastApply();
    wire::Applied v;
    v.hash16 = a ? a->hash16 : "-";
    v.fnv16 = a && last.ok ? last.fnv16 : CurrentSchemeFnv();
    if (a && !last.ok) v.fnv16 = CurrentSchemeFnv();
    const teams::Report t = teams::Applied();
    if (a && t.hasTeams) {
        v.hasTeams = true;
        v.teams16 = t.published ? t.fnv16 : "0000000000000000";
    }
    g_myApplied = wire::BuildApplied(v);
    hl::SetMyData("mlg.rules.applied", g_myApplied.c_str());
    LOG_INFO("[rules] lobby: reported applied %s", g_myApplied.c_str());
    if (hl::Owner() == hl::Me()) {
        g_check = Check{};
        g_check.active = true;
        g_check.ours = v;
        g_check.since = NowMs();
    }
}

// The host: every member's applied value against ours.
void CheckTick() {
    if (!g_check.active || hl::Owner() != hl::Me()) return;
    const bool anyRules = g_check.ours.hash16 != "-";
    const uint64_t now = NowMs();
    for (uint64_t id : hl::Members()) {
        if (g_check.done.count(id)) continue;
        const std::string raw = hl::MemberData(id, "mlg.rules.applied");
        wire::Applied theirs;
        if (raw.empty() || !wire::ParseApplied(raw, &theirs)) continue;
        const std::string diff = wire::CompareApplied(g_check.ours, theirs);
        const std::string name = hl::Name(id);
        if (diff.empty() || (!anyRules && theirs.hash16 == "-")) {
            g_check.done.insert(id);
            LOG_INFO("[rules] applied check: %s ok (%s fnv %s)", name.c_str(), theirs.hash16.c_str(), theirs.fnv16.c_str());
            jlog::Rec("rules", jlog::Level::Info, "applied_check").Str("member", name).Str("hash16", theirs.hash16).Str("fnv", theirs.fnv16);
            continue;
        }
        auto [it, fresh] = g_check.mismatchSince.try_emplace(id, now);
        if (now - it->second < kMismatchHoldMs) continue;
        g_check.done.insert(id);
        ++g_mismatches;
        LOG_ERROR("[rules] MISMATCH %s: %s; ours %s fnv %s", name.c_str(), diff.c_str(), g_check.ours.hash16.c_str(), g_check.ours.fnv16.c_str());
        jlog::Rec("rules", jlog::Level::Error, "mismatch").Str("member", name).Str("theirs", raw).Str("oursHash16", g_check.ours.hash16)
            .Str("oursFnv", g_check.ours.fnv16).Str("diff", diff);
        if (!wormsign::detector::BundleNow("rules: " + name + " " + diff + " (ours " + g_check.ours.hash16 + " fnv " + g_check.ours.fnv16 + ")", id))
            LOG_WARN("[rules] no Wormsign bundle for the mismatch: the desync detector is off");
    }
    if (!g_check.warned && now - g_check.since > kCheckWindowMs) {
        g_check.warned = true;
        for (uint64_t id : hl::Members())
            if (!g_check.done.count(id) && anyRules)
                LOG_WARN("[rules] applied check: %s did not report what it applied within %llu s", hl::Name(id).c_str(),
                         static_cast<unsigned long long>(kCheckWindowMs / 1000));
        g_check.active = false;
    }
}

// ---------------------------------------------------------------- per frame
void OnFrame() {
    const uint64_t l = hl::Current();
    if (l != g_lobby) {
        g_lobby = l;
        g_myPhone = false;
        ResetMember();
        ResetOwner();
        g_myApplied.clear();
        g_wasOwner = false;
        if (!l) {
            UpdateBanner();
            return;
        }
    }
    if (!l) {
        g_myPhone = false;
        return;
    }
    if (events::FrameCount() % kPollEvery) return;
    PhoneTick();
    const bool owner = hl::Owner() != 0 && hl::Owner() == hl::Me();
    if (owner != g_wasOwner) {
        g_wasOwner = owner;
        ResetOwner();
        if (owner) LOG_INFO("[rules] lobby: this machine owns the lobby");
    }
    if (owner) OwnerTick();
    MemberTick();
    Evaluate();
    CheckTick();
    UpdateBanner();
}

void OnLobbyEnter() {
    std::shared_ptr<const MatchRules> f = Frozen();
    if (f && f->source == "lobby") Unfreeze("back in the lobby");
    ResetMatch();
    ClearApplied();
    g_doc.header.clear();   // read the lobby's rules again
}

void OnLobbyLeave() {
    std::shared_ptr<const MatchRules> f = Frozen();
    if (f && f->source == "lobby") Unfreeze("left the lobby");
    ResetMatch();
    ResetMember();
    ResetOwner();
    g_myApplied.clear();
    g_lobby = 0;
}

// ---------------------------------------------------------------- verbs
void LogSnapshot() {
    const State s = Snapshot();
    LOG_INFO("[rules] lobby state: inLobby=%d owner=%d hash16=%s mode=%s changes=%d ourAck=%s pending=%d holding=%d heldFrames=%u status='%s'%s%s",
             s.inLobby, s.owner, s.hash16.empty() ? "-" : s.hash16.c_str(), s.mode.c_str(), s.changes, s.ourAck.c_str(), s.pending,
             s.holding, s.heldFrames, s.status.c_str(), s.why.empty() ? "" : " why: ", s.why.c_str());
    for (const Member& m : s.members)
        LOG_INFO("[rules] lobby member: %s%s%s ack=%s applied=%s", m.name.c_str(), m.self ? " (this machine)" : "", m.owner ? " (owner)" : "",
                 m.ack.c_str(), m.applied.empty() ? "-" : m.applied.c_str());
}

bool VerbLobby(std::string_view, void*) {
    LogSnapshot();
    return true;
}

// rules.set <json>: the draft becomes this document (validated; at the draft's current rev).
bool VerbSet(std::string_view args, void*) {
    while (!args.empty() && args.front() == ' ') args.remove_prefix(1);
    std::vector<Problem> problems;
    DraftFile now;
    const SetDraftResult r = SetDraft(args, Draft().rev, &problems, &now);
    if (r != SetDraftResult::Ok) {
        LOG_INFO("[rules] set: refused (%d) %s", static_cast<int>(r), Short(ProblemsJson(problems), 600).c_str());
        return false;
    }
    std::shared_ptr<const Registry> reg = Current();
    Resolved res;
    if (reg) ValidateText(now.doc, *reg, &res);
    LOG_INFO("[rules] set: draft rev %llu, hash16 %s", static_cast<unsigned long long>(now.rev), res.hash16.c_str());
    return true;
}

bool VerbStatus(std::string_view args, void*) {
    while (!args.empty() && args.front() == ' ') args.remove_prefix(1);
    if (!args.empty()) {
        std::string why;
        const bool ok = SetStatus(args == "clear" ? std::string_view() : args, &why);
        LOG_INFO("[rules] status: set '%.*s' -> %s%s", static_cast<int>(args.size()), args.data(), ok ? "ok" : "refused: ", why.c_str());
        if (!ok) return false;
    }
    LOG_INFO("[rules] status: the host's rules status is '%s'", Status().c_str());
    return true;
}
}  // namespace

State Snapshot() {
    State s;
    s.mismatches = g_mismatches;
    s.inLobby = hl::Current() != 0;
    if (!s.inLobby) return s;
    s.owner = hl::Owner() == hl::Me();
    // The lobby is polled every kPollEvery frames, but the owner is read live: in the frames between an owner change and
    // the next poll, g_doc still holds the old owner's document. It no longer counts (the freeze at match start drops it
    // too), so it is not reported: gt-ld-2 saw the new owner's Landsraad pill show the old owner's rules as its own
    // ("Rules: QuickGame | 5 changes | Agreed 1/1") for one poll after the host left.
    const bool current = g_doc.hash16.empty() || g_doc.ownerTag == hl::Owner();
    if (current) {
        s.hash16 = g_doc.hash16;
        s.mode = g_doc.mode;
        s.modeTitle = g_doc.modeTitle;
        s.canonical = g_doc.canonical;
        s.changes = g_doc.changes;
        s.ourAck = g_myAck;
        s.holding = s.owner && g_verdict.hold;
        s.why = g_verdict.why;
    }
    s.pending = g_pending;
    s.heldFrames = mods::starthold::HeldFrames("rules");
    s.status = wire::StatusFor(hl::Data("mlg.rules.status"), hl::Owner());
    GatherMembers(&s.members, current ? g_doc.hash16 : std::string());
    return s;
}

bool SetStatus(std::string_view status, std::string* why) {
    auto fail = [&](const char* w) {
        if (why) *why = w;
        return false;
    };
    if (!wire::ValidStatus(status)) return fail("the status is \"drafting\", \"proposed\" or empty");
    if (!hl::Current()) return fail("not in a lobby");
    if (hl::Owner() != hl::Me()) return fail("only the lobby owner writes the rules status");
    const std::string v = wire::BuildStatus(hl::Me(), status);
    const bool ok = v.empty() ? (hl::Data("mlg.rules.status").empty() || hl::DeleteData("mlg.rules.status"))
                              : hl::SetData("mlg.rules.status", v.c_str());
    if (!ok) return fail("Steam refused the lobby data");
    jlog::Rec("rules", jlog::Level::Info, "status_set").Str("status", std::string(status));
    return true;
}

std::string Status() { return hl::Current() ? wire::StatusFor(hl::Data("mlg.rules.status"), hl::Owner()) : std::string(); }

bool Install() {
    if (g_installed) return true;
    g_installed = true;
    mods::starthold::Add("rules", &HoldReason, nullptr);
    g_banner = lobbybanner::Add("rules", 5);
    handshake::simfix::OnDecided(&OnDecided);
    SetVmHook(&OnVm);
    teams::SetPublishSink(&OnTeamsPublished);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
    events::Subscribe(events::Event::LobbyEnter, [] { OnLobbyEnter(); });
    events::Subscribe(events::Event::LobbyLeave, [] { OnLobbyLeave(); });
    testcmd::Register("rules.lobby", &VerbLobby);
    testcmd::Register("rules.set", &VerbSet);
    testcmd::Register("rules.status", &VerbStatus);
    return true;
}

}  // namespace melange::rules::lobby
