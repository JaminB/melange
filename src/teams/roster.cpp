#include "teams/roster.h"

#include <algorithm>
#include <cstdlib>

namespace melange::teams {
namespace {
// GM.GameInitData's property table (build #1077, records at 0x9323xx..0x9331a8). Team 4's look and weapon sit in holes
// of the other blocks.
constexpr uint32_t kAllyToStartAt = 0x18, kAllyTeamAt = 0x1c, kIsLocalAt = 0x18c;
constexpr uint32_t kStrAt[kInitStrs][kEngineTeams] = {
    {0x2c, 0x94, 0xf4, 0x14c},   // Name
    {0x30, 0x98, 0xf8, 0x150},   // Player
    {0x38, 0xa0, 0x100, 0x158},  // W1_Name .. W6_Name
    {0x3c, 0xa4, 0x104, 0x15c},
    {0x40, 0xa8, 0x108, 0x160},
    {0x44, 0xac, 0x10c, 0x164},
    {0x48, 0xb0, 0x110, 0x168},
    {0x4c, 0xb4, 0x114, 0x16c},
    {0x5c, 0xc4, 0x120, 0x148},  // Flag
    {0x60, 0xc8, 0x124, 0x17c},  // Speech
    {0x74, 0xdc, 0x134, 0x64},   // HatAttachment
    {0x78, 0xe0, 0x138, 0x88},   // GlovesAttachment
    {0x7c, 0xe4, 0x13c, 0x8c},   // GlassesAttachment
    {0x80, 0xe8, 0x140, 0x90},   // TashAttachment
};
constexpr uint32_t kNumAt[kInitNums][kEngineTeams] = {
    {kWormsAt[0], kWormsAt[1], kWormsAt[2], kWormsAt[3]},
    {0x50, 0xb8, 0x118, 0x170},  // Skill
    {0x54, 0xbc, 0xf0, 0x174},   // Grave
    {0x58, 0xc0, 0x11c, 0x178},  // SWeapon
    {0x68, 0xd0, 0x128, 0x180},  // AlliedGroup
    {kFirstAt[0], kFirstAt[1], kFirstAt[2], kFirstAt[3]},
    {0x70, 0xd8, 0x130, 0x188},  // Handicap
};
constexpr uint32_t kCustomAt[kEngineTeams] = {0x84, 0xec, 0x144, 0xcc};

bool ReadRef(InitMem* m, uintptr_t a, uintptr_t* v) {
    int32_t x = 0;
    if (!m->Read32(a, &x)) return false;
    *v = static_cast<uint32_t>(x);
    return true;
}
bool WriteRef(InitMem* m, uintptr_t a, uintptr_t v) { return m->Write32(a, static_cast<int32_t>(v)); }

// The look and voice of an AI team: the persona's preset; what it leaves out is the owner's flag and speech, no hat,
// glasses, moustache or gloves, grave 0.
void ApplyLook(const RosterAi& a, TeamBlock* b) {
    if (!a.speech.empty()) b->str[kIsSpeech] = a.speech;
    for (int k : {kIsHat, kIsGloves, kIsGlasses, kIsTash}) b->str[k].clear();
    b->num[kInGrave] = 0;
    for (const auto& [key, v] : a.cosmetics) {
        if (key == "flag") b->str[kIsFlag] = v;
        else if (key == "hat") b->str[kIsHat] = v;
        else if (key == "gloves") b->str[kIsGloves] = v;
        else if (key == "glasses") b->str[kIsGlasses] = v;
        else if (key == "tash") b->str[kIsTash] = v;
        else if (key == "grave" && !v.empty() && v.size() <= 3 && v.find_first_not_of("0123456789") == std::string::npos)
            b->num[kInGrave] = std::atoi(v.c_str());
    }
}

// The AllyTeam rule (docs/re/multipeer.md): AllyTeam<a> must be a member of alliance a or the engine's turn queues give
// one team every turn, in lockstep, so no desync check finds it.
void FixAllyTeams(InitImage* g) {
    auto member = [g](int team, int a) {
        return team >= 0 && team < g->n && g->t[team].num[kInWorms] > 0 && g->t[team].num[kInAlly] == a;
    };
    bool any[4] = {};
    for (int a = 0; a < 4; ++a) {
        if (!member(g->allyTeam[a], a)) {
            g->allyTeam[a] = -1;
            for (int i = g->n - 1; i >= 0; --i)
                if (member(i, a)) g->allyTeam[a] = i;
        }
        any[a] = g->allyTeam[a] >= 0;
    }
    int st = g->allyToStart >= 0 && g->allyToStart < 4 ? g->allyToStart : 0;
    for (int k = 0; k < 4 && !any[st]; ++k) st = (st + 1) % 4;
    g->allyToStart = st;
}

// Every team's alliance. With `sides`, alliances are numbered in start order: a side's teams share one, a team on no side
// gets its own. Without, the frontend's teams keep theirs and each AI side (or AI team) takes the lowest free one. Returns the
// first team that found none of the 4 free (an AI team: the humans come first and are at most 4), or -1.
int Alliances(const RosterSpec& spec, const int* ai, InitImage* g) {
    bool used[4] = {};
    int ofSide[5] = {0, -1, -1, -1, -1};
    auto sideOf = [&](int i) {
        if (ai[i] >= 0) return spec.ai[static_cast<size_t>(ai[i])].side;
        const std::string key = spec.sidesNumeric ? std::to_string(i + 1) : g->t[i].str[kIsPlayer];
        for (size_t s = 0; s < spec.sides.size() && s < 4; ++s)
            if (std::find(spec.sides[s].begin(), spec.sides[s].end(), key) != spec.sides[s].end()) return static_cast<int>(s) + 1;
        return 0;
    };
    if (spec.sides.empty())
        for (int i = 0; i < g->n; ++i)
            if (const int a = g->t[i].num[kInAlly]; ai[i] < 0 && a >= 0 && a < 4) used[a] = true;
    for (int i = 0; i < g->n; ++i) {
        if (spec.sides.empty() && ai[i] < 0) continue;
        const int s = sideOf(i);
        int a = s >= 1 && s <= 4 ? ofSide[s] : -1;
        for (int k = 0; k < 4 && a < 0; ++k)
            if (!used[k]) a = k;
        if (a < 0) return i;
        used[a] = true;
        if (s >= 1 && s <= 4) ofSide[s] = a;
        g->t[i].num[kInAlly] = a;
    }
    return -1;
}

int32_t EngineN(int32_t n) { return std::min<int32_t>(n, kEngineTeams); }
}  // namespace

bool ReadInit(InitMem* m, uintptr_t init, InitImage* out) {
    *out = InitImage{};
    bool ok = m && init && m->Read32(init + kTeamsAt, &out->n) && m->Read32(init + kAllyToStartAt, &out->allyToStart);
    for (int a = 0; a < 4 && ok; ++a) ok = m->Read32(init + kAllyTeamAt + 4 * static_cast<uint32_t>(a), &out->allyTeam[a]);
    for (int i = 0; i < kEngineTeams && ok; ++i) {
        TeamBlock& b = out->t[i];
        for (int k = 0; k < kInitStrs && ok; ++k) ok = m->ReadStr(init + kStrAt[k][i], &b.str[k]);
        for (int k = 0; k < kInitNums && ok; ++k) ok = m->Read32(init + kNumAt[k][i], &b.num[k]);
        ok = ok && m->Read8(init + kIsLocalAt + static_cast<uint32_t>(i), &b.isLocal) && ReadRef(m, init + kCustomAt[i], &b.custom);
    }
    return ok;
}

bool WriteInit(InitMem* m, uintptr_t init, const InitImage& was, const InitImage& now) {
    bool ok = true;
    auto num = [&](uint32_t at, int32_t a, int32_t b) {
        if (a != b && !m->Write32(init + at, b)) ok = false;
    };
    for (int i = 0; i < kEngineTeams; ++i) {
        const TeamBlock &a = was.t[i], &b = now.t[i];
        for (int k = 0; k < kInitStrs; ++k)
            if (a.str[k] != b.str[k] && !m->WriteStr(init + kStrAt[k][i], b.str[k])) ok = false;
        for (int k = 0; k < kInitNums; ++k) num(kNumAt[k][i], a.num[k], b.num[k]);
        if (a.isLocal != b.isLocal && !m->Write8(init + kIsLocalAt + static_cast<uint32_t>(i), b.isLocal)) ok = false;
        if (a.custom != b.custom) {
            // The field's reference to the old object passes to the backup; the field takes one on the new object.
            if (b.custom) m->AddRef(b.custom);
            if (!WriteRef(m, init + kCustomAt[i], b.custom)) ok = false;
        }
    }
    for (int a = 0; a < 4; ++a) num(kAllyTeamAt + 4 * static_cast<uint32_t>(a), was.allyTeam[a], now.allyTeam[a]);
    num(kAllyToStartAt, was.allyToStart, now.allyToStart);
    num(kTeamsAt, EngineN(was.n), EngineN(now.n));   // last: a half-written block is never counted
    return ok;
}

InitRestore RestoreInit(InitMem* m, uintptr_t init, const InitImage& orig, const InitImage& ours) {
    InitRestore r;
    InitImage cur;
    if (!ReadInit(m, init, &cur)) return r;
    InitImage next = cur;
    auto field = [&r](const auto& o, const auto& w, const auto& c, auto* n) {
        if (o == w) return;        // we never changed it
        if (c == w) {
            *n = o;
            ++r.restored;
        } else {
            ++r.kept;
        }
    };
    for (int i = 0; i < kEngineTeams; ++i) {
        const TeamBlock &o = orig.t[i], &w = ours.t[i], &c = cur.t[i];
        for (int k = 0; k < kInitStrs; ++k) field(o.str[k], w.str[k], c.str[k], &next.t[i].str[k]);
        for (int k = 0; k < kInitNums; ++k) field(o.num[k], w.num[k], c.num[k], &next.t[i].num[k]);
        field(o.isLocal, w.isLocal, c.isLocal, &next.t[i].isLocal);
        if (o.custom != w.custom) {
            if (c.custom == w.custom) {   // the backup's reference goes back into the field, the field's own is dropped
                if (WriteRef(m, init + kCustomAt[i], o.custom) && w.custom) m->Release(w.custom);
                ++r.restored;
            } else {                      // the game replaced it (and released ours): drop the backup's
                if (o.custom) m->Release(o.custom);
                ++r.kept;
            }
        }
    }
    for (int a = 0; a < 4; ++a) field(orig.allyTeam[a], ours.allyTeam[a], cur.allyTeam[a], &next.allyTeam[a]);
    field(orig.allyToStart, ours.allyToStart, cur.allyToStart, &next.allyToStart);
    field(EngineN(orig.n), EngineN(ours.n), cur.n, &next.n);
    WriteInit(m, init, cur, next);
    return r;
}

RosterResult ComposeRoster(const InitImage& in, const RosterSpec& spec, const RosterOptions& o) {
    RosterResult r;
    r.img = in;
    r.humans = in.n;
    for (int i = 0; i < kEngineTeams; ++i) r.worms[i] = i < in.n ? spec.worms[i] : 0;
    const bool adds = std::any_of(spec.ai.begin(), spec.ai.end(), [](const RosterAi& a) { return !a.seat; });
    const bool only = o.only && !o.online && adds;
    if (only) {
        r.humans = 0;
        r.img.n = 0;
        for (int& w : r.worms) w = 0;
    }
    if (!only && !o.online && o.keep > 0 && o.keep < in.n) {   // a match started from the phone: the player's own team, not the Quick Game's computer
        r.humans = r.img.n = o.keep;
        for (int i = o.keep; i < kEngineTeams; ++i) r.worms[i] = 0;
    }
    // Offline a team with no owner in the match belongs to this machine: the first human-played team's player.
    int local = 0;
    for (int i = in.n - 1; i >= 0; --i)
        if (in.t[i].num[kInSkill] == 0) local = i;
    for (size_t k = 0; k < spec.ai.size(); ++k) {
        const RosterAi& a = spec.ai[k];
        if (a.seat) continue;
        const std::string who = "AI team " + std::to_string(k + 1) + " (" + a.name + ")";
        if (r.img.n >= o.maxTeams) {
            r.errors.push_back(who + (o.maxTeams > kEngineTeams ? ": no free team slot" : ": no free team slot (teams 5 to 8 need the 8-team layer)"));
            continue;
        }
        int owner = -1;
        for (int i = in.n - 1; i >= 0; --i)
            if (!a.owner.empty() && in.t[i].str[kIsPlayer] == a.owner) owner = i;
        if (owner < 0 && o.online) {
            r.errors.push_back(who + ": its owner '" + a.owner + "' is not in the match");
            continue;
        }
        const int slot = r.img.n++;
        // From the owner's block, so nothing of an unused block is left: those differ between machines.
        TeamBlock b = in.t[owner < 0 ? local : owner];
        b.str[kIsName] = a.name;
        for (int w = 0; w < 6; ++w) b.str[kIsW1 + w] = a.wormNames[w].empty() ? "Worm " + std::to_string(w + 1) : a.wormNames[w];
        ApplyLook(a, &b);
        b.num[kInWorms] = std::clamp(a.worms, 1, kMaxPerTeam);
        b.num[kInSkill] = o.stock && !o.online ? std::clamp(a.level, 1, 5) : 0;
        b.num[kInFirst] = 0;
        b.num[kInHandicap] = 0;
        r.img.t[slot] = b;
        r.ai[slot] = static_cast<int>(k);
        r.worms[slot] = b.num[kInWorms];
    }
    const InitImage before = r.img;   // the humans' alliances as they were: each try starts from them
    // Nothing added and no sides (seats only, or max and takeover alone): the alliances and the turn order stay the game's.
    const bool order = adds || !spec.sides.empty() || r.humans < in.n;
    for (int i; order && (i = Alliances(spec, r.ai, &r.img)) >= 0;) {
        if (r.ai[i] < 0) break;       // never: humans are at most 4
        r.errors.push_back("AI team " + std::to_string(r.ai[i] + 1) + " (" + r.img.t[i].str[kIsName] +
                           "): no alliance is free (at most 4; give it a side)");
        for (int k = i; k + 1 < r.img.n; ++k) {
            r.img.t[k] = r.img.t[k + 1];
            r.ai[k] = r.ai[k + 1];
            r.worms[k] = r.worms[k + 1];
        }
        --r.img.n;
        // The block falls back to what the frontend had there, or to an empty one past the fourth.
        r.img.t[r.img.n] = r.img.n < kEngineTeams ? in.t[r.img.n] : TeamBlock{};
        r.ai[r.img.n] = -1;
        r.worms[r.img.n] = 0;
        for (int k = 0; k < r.humans; ++k) r.img.t[k].num[kInAlly] = before.t[k].num[kInAlly];
    }
    if ((only || o.online) && o.start >= 0 && o.start < 4) r.img.allyToStart = o.start;
    if (order) FixAllyTeams(&r.img);
    // Seats last: up to here their owners' teams were players' teams like any other.
    for (size_t k = 0; k < spec.ai.size(); ++k) {
        const RosterAi& a = spec.ai[k];
        if (!a.seat) continue;
        int slot = -1;
        for (int i = r.humans - 1; i >= 0; --i)
            if (r.ai[i] < 0 && (a.owner.empty() ? !o.online && r.img.t[i].num[kInSkill] == 0 : r.img.t[i].str[kIsPlayer] == a.owner)) slot = i;
        if (slot < 0) {
            r.errors.push_back("AI team " + std::to_string(k + 1) + " (" + a.name + "): its owner '" + a.owner + "' has no team in the match");
            continue;
        }
        if (o.stock && !o.online) r.img.t[slot].num[kInSkill] = std::clamp(a.level, 1, 5);
        r.ai[slot] = static_cast<int>(k);
    }
    return r;
}

void GrowTeams(InitImage* g, int teams) {
    if (g->n != kEngineTeams) return;
    for (; g->n < teams && g->n < kMaxTeams; ++g->n) {
        TeamBlock b = g->t[g->n - kEngineTeams];
        b.str[kIsName] = Utf8Cut(b.str[kIsName], 28) + " II";
        b.num[kInFirst] = 0;
        g->t[g->n] = b;
    }
}

SetupArg TeamSetupArg(const TeamBlock& b, int k) {
    SetupArg a;
    const auto text = [&](int s) {
        a.kind = SetupArg::Text;
        a.text = b.str[s];
    };
    const auto num = [&](int n) {
        a.kind = SetupArg::Number;
        a.number = b.num[n];
    };
    switch (k) {
        case 1: text(kIsName); break;
        case 2: text(kIsPlayer); break;
        case 3: num(kInWorms); break;
        case 4: case 5: case 6: case 7: case 8: case 9: text(kIsW1 + k - 4); break;
        case 10: num(kInSkill); break;
        case 11: num(kInGrave); break;
        case 12: text(kIsFlag); break;
        case 13: text(kIsSpeech); break;
        case 14:
            a.kind = SetupArg::Flag;
            a.number = b.isLocal ? 1 : 0;
            break;
        case 15: num(kInAlly); break;
        case 16: num(kInHandicap); break;
        case 17: text(kIsHat); break;
        case 18: text(kIsGlasses); break;
        case 19: text(kIsTash); break;
        case 20: text(kIsGloves); break;
        default: break;
    }
    return a;
}

void PickNames(const std::vector<std::string>& pool, int64_t seed, std::vector<std::string>* used, std::string* out, int count) {
    std::vector<std::string> p;
    for (const std::string& s : pool)
        if (std::find(p.begin(), p.end(), s) == p.end()) p.push_back(s);
    uint64_t x = static_cast<uint64_t>(seed) * 0x9e3779b97f4a7c15ull + 0x632be59bd9b4e019ull;
    auto next = [&x] {
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        return static_cast<uint32_t>((x * 0x2545f4914f6cdd1dull) >> 32);
    };
    for (size_t i = p.size(); i > 1; --i) std::swap(p[i - 1], p[next() % i]);
    std::stable_partition(p.begin(), p.end(), [&](const std::string& s) { return std::find(used->begin(), used->end(), s) == used->end(); });
    for (int k = 0; k < count; ++k) {
        out[k] = static_cast<size_t>(k) < p.size() ? p[static_cast<size_t>(k)] : std::string();
        if (!out[k].empty()) used->push_back(out[k]);
    }
}

uint64_t FoldRoster(uint64_t h, int n, const InitImage& img, const int counts[kMaxTeams], const int levels[kMaxTeams]) {
    auto byte = [&h](uint8_t b) { h = (h ^ b) * 0x100000001b3ull; };
    byte('R');
    byte(static_cast<uint8_t>(n));
    for (int i = 0; i < n && i < kMaxTeams; ++i) {
        for (char c : img.t[i].str[kIsPlayer]) byte(static_cast<uint8_t>(c));
        byte(0);
        byte(static_cast<uint8_t>(counts[i]));
        byte(static_cast<uint8_t>(img.t[i].num[kInAlly]));
        byte(static_cast<uint8_t>(levels[i]));
    }
    return h;
}

}  // namespace melange::teams
