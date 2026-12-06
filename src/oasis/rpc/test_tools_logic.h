#pragma once
// The game-free part of the core test_* MCP tools (src/oasis/rpc/test_tools.cpp): who may act, the state digest, the
// skip-turn weapon choice, the fire sequencer and the tools' declarations. Pure: tests/mcp_selftest.cpp drives it all.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace melange::testtools {
// Engine weapon ids (the name table at 0x90c920, build #1077).
constexpr int kBazooka = 1;
constexpr int kProd = 11;
constexpr int kSkipGo = 38;

// What decides whether an input tool may act on this machine now.
struct ActCtx {
    bool inMatch = false;
    bool online = false;        // a network match (the NetService exists and is in a match)
    bool netInGame = false;     // online: the NetService state is InGame
    int team = -1, worm = -1;   // the active team and worm; -1 between turns
    bool teamAi = false;        // the active team is a CPU team
    bool teamLocal = false;     // offline: the active team is played here
    int currentLocal = 0;       // online: 0 unknown (between turns), 1 the current player is remote, 2 it is this machine's
    const char* phase = "none"; // the turn phase: intro | play | retreat | settle | none
    bool menuOpen = false;      // a frontend layer (the pause menu, a popup) is open
};

// Whether the active worm is this machine's to play. Online, only the engine's own answer counts (NetPlayer +0x4e of
// the current player, the test behind its replication gate); unknown counts as no.
inline bool LocalTurn(const ActCtx& c) {
    if (!c.inMatch || c.team < 0 || c.teamAi) return false;
    return c.online ? c.currentLocal == 2 : c.teamLocal;
}

// nullptr when an input tool may act now, else why not (shown to the model).
inline const char* WhyCannotAct(const ActCtx& c) {
    if (!c.inMatch) return "no match is running";
    if (c.team < 0 || c.worm < 0) return "no turn is being played now (between turns): call test_state and wait for the next turn";
    if (c.teamAi) return "the active team is a CPU team: the game plays it";
    if (c.online) {
        if (!c.netInGame) return "the online match is not in play (the net session is not InGame)";
        if (c.currentLocal != 2)
            return "this machine does not own the active turn: in a network match only the machine whose turn it is may "
                   "act (call the tool on that machine; test_state says localTurn)";
    } else if (!c.teamLocal) {
        return "the active team is not played on this machine";
    }
    if (std::strcmp(c.phase, "play") != 0) return "the turn is not in play yet (or any more): wait until test_state says phase play";
    if (c.menuOpen) return "a menu is open on this machine (the pause menu or a popup): close it first";
    return nullptr;
}

// The digest: FNV-1a 64 over every worm's slot, team, health and alive flag and every team's ammo of the panel's items,
// in slot and id order, as 16 hex digits. Equal digests at the same turn on two peers: the same hp, deaths and
// inventories (positions are left out: two peers are read at different moments of a turn).
struct DigestWorm {
    int slot, team, hp;
    bool alive;
};
struct DigestAmmo {
    int team, weapon, ammo;  // ammo -1 = unlimited
};
inline uint64_t Fnv(uint64_t h, const std::string& s) {
    for (unsigned char ch : s) {
        h ^= ch;
        h *= 1099511628211ull;
    }
    return h;
}
inline std::string Digest(const std::vector<DigestWorm>& worms, const std::vector<DigestAmmo>& ammo) {
    uint64_t h = 14695981039346656037ull;
    char b[64];
    for (const DigestWorm& w : worms) {
        snprintf(b, sizeof b, "w%d:%d:%d:%d;", w.slot, w.team, w.hp, w.alive ? 1 : 0);
        h = Fnv(h, b);
    }
    for (const DigestAmmo& a : ammo) {
        snprintf(b, sizeof b, "t%d:%d=%d;", a.team, a.weapon, a.ammo);
        h = Fnv(h, b);
    }
    snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    return b;
}

// Standard base64 (RFC 4648, with padding), for the MCP image content.
inline std::string Base64(const std::string& in) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = (uint32_t(uint8_t(in[i])) << 16) | (uint32_t(uint8_t(in[i + 1])) << 8) | uint8_t(in[i + 2]);
        out += k[v >> 18], out += k[(v >> 12) & 63], out += k[(v >> 6) & 63], out += k[v & 63];
    }
    if (i < in.size()) {
        uint32_t v = uint32_t(uint8_t(in[i])) << 16;
        if (i + 1 < in.size()) v |= uint32_t(uint8_t(in[i + 1])) << 8;
        out += k[v >> 18], out += k[(v >> 12) & 63];
        out += i + 1 < in.size() ? k[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

// test_skip_turn online: Skip Go when the active worm has one, else the Prod (no damage; it only pushes a worm that
// stands right next to the active one), else nothing. Ammo as the engine counts it: 0 none or delayed, -1 unlimited.
inline int SkipWeapon(int skipGoAmmo, int prodAmmo) {
    if (skipGoAmmo != 0) return kSkipGo;
    if (prodAmmo != 0) return kProd;
    return -1;
}

// The fire sequencer: take the weapon (if asked), hold aim up, hold aim down, hold fire. One Step per frame; each
// action is done once by the caller (the select message, or a drive hold of `ms`).
enum class Act : uint8_t { None, Select, AimUp, AimDown, Fire, Done, Fail };
struct FirePlan {
    int weapon = -1;  // -1: keep the weapon the worm holds
    int aimUpMs = 0, aimDownMs = 0, fireMs = 300;
    const char* fireInput = "Input.Fire";
};
class Sequencer {
public:
    static constexpr uint64_t kSelectTimeoutMs = 3000;
    static constexpr uint64_t kGapMs = 120;  // between one hold's release and the next press

    void Start(const FirePlan& p, uint64_t now) {
        plan_ = p;
        stage_ = Stage::Select;
        at_ = now;
        why_.clear();
        active_ = true;
    }
    bool Active() const { return active_; }
    const FirePlan& Plan() const { return plan_; }
    const std::string& Why() const { return why_; }
    const char* StageName() const {
        switch (stage_) {
            case Stage::Select: return "select";
            case Stage::WaitSelected: return "selecting";
            case Stage::AimUp: return "aim-up";
            case Stage::AimDown: return "aim-down";
            case Stage::Fire: return "fire";
            case Stage::Firing: return "firing";
            case Stage::Done: return "done";
            case Stage::Failed: return "failed";
        }
        return "?";
    }
    void Cancel(const std::string& why) {
        if (!active_) return;
        stage_ = Stage::Failed;
        why_ = why;
        active_ = false;
    }

    // `canAct`: WhyCannotAct is null (`why` says why not); `wormWeapon`: the weapon the active worm holds now.
    // Returns the action to do now (Select, AimUp, AimDown or Fire, with its hold in *ms), None to wait, or Done/Fail
    // once (then the sequencer is idle).
    Act Step(uint64_t now, bool canAct, const char* why, int wormWeapon, int* ms) {
        *ms = 0;
        if (!active_) return Act::None;
        // once fire is pressed the turn may leave its play phase (the shot's retreat): that is success, not a refusal
        if (stage_ != Stage::Firing && !canAct) {
            Cancel(std::string("stopped before firing: ") + (why ? why : "the tool may not act now"));
            return Act::Fail;
        }
        if (now < at_) return Act::None;
        switch (stage_) {
            case Stage::Select:
                if (plan_.weapon >= 0 && wormWeapon != plan_.weapon) {
                    stage_ = Stage::WaitSelected;
                    selectAt_ = now;
                    return Act::Select;
                }
                stage_ = Stage::AimUp;
                return Step(now, canAct, why, wormWeapon, ms);
            case Stage::WaitSelected:
                if (wormWeapon == plan_.weapon) {
                    stage_ = Stage::AimUp;
                    at_ = now + kGapMs;
                    return Act::None;
                }
                if (now - selectAt_ > kSelectTimeoutMs) {
                    Cancel("the worm did not take the weapon within 3 s");
                    return Act::Fail;
                }
                return Act::None;
            case Stage::AimUp:
                stage_ = Stage::AimDown;
                if (plan_.aimUpMs > 0) {
                    *ms = plan_.aimUpMs;
                    at_ = now + static_cast<uint64_t>(plan_.aimUpMs) + kGapMs;
                    return Act::AimUp;
                }
                return Step(now, canAct, why, wormWeapon, ms);
            case Stage::AimDown:
                stage_ = Stage::Fire;
                if (plan_.aimDownMs > 0) {
                    *ms = plan_.aimDownMs;
                    at_ = now + static_cast<uint64_t>(plan_.aimDownMs) + kGapMs;
                    return Act::AimDown;
                }
                return Step(now, canAct, why, wormWeapon, ms);
            case Stage::Fire:
                stage_ = Stage::Firing;
                *ms = plan_.fireMs;
                at_ = now + static_cast<uint64_t>(plan_.fireMs) + kGapMs;
                return Act::Fire;
            case Stage::Firing:
                stage_ = Stage::Done;
                active_ = false;
                return Act::Done;
            case Stage::Done:
            case Stage::Failed: break;
        }
        return Act::None;
    }

private:
    enum class Stage : uint8_t { Select, WaitSelected, AimUp, AimDown, Fire, Firing, Done, Failed };
    FirePlan plan_;
    Stage stage_ = Stage::Done;
    uint64_t at_ = 0, selectAt_ = 0;
    std::string why_;
    bool active_ = false;
};

// ---- the tools' declarations (schemas in the registry's subset, checked by mcp_selftest)
struct ToolDecl {
    const char* name;
    const char* title;
    const char* description;
    const char* schema;
};

inline const ToolDecl kTools[] = {
    {"test_state", "Game state for testing",
     "Where the game is and what the match looks like: scene, phase (menu, lobby or match), net phase, lobby members, "
     "and in a match the turn count, turn phase, active team and worm, localTurn (whether the active worm is played on "
     "this machine: in a network match only that machine may use the input tools), turn and round time left, sudden "
     "death, water level, every worm {slot, team, hp, alive, pos, weapon}, the active worm's inventory (ammo per panel "
     "item, -1 unlimited) and a digest (hp, deaths and every team's ammo) to compare peers; turnDigests holds the digest "
     "taken at each turn start, the one to compare between peers. fire is the last test_fire or test_skip_turn's "
     "progress. Read-only.",
     "{\"type\":\"object\",\"additionalProperties\":false}"},
    {"test_select_weapon", "Select a weapon",
     "The active worm takes a weapon, as a pick in the weapon panel does. Offline: sent in the next sim tick. In a "
     "network match: only on the machine whose turn it is (else refused), sent exactly as the panel sends it. Refused "
     "when the worm has none of it (or it is delayed), between turns and outside the turn's play phase. test_state "
     "shows the worm's weapon a moment later.",
     "{\"type\":\"object\",\"additionalProperties\":false,\"required\":[\"weapon\"],\"properties\":{"
     "\"weapon\":{\"type\":[\"integer\",\"string\"],\"description\":\"An engine weapon id (1-29, 34-43) or name: "
     "kWeaponBazooka, bazooka, kUtilitySkipGo, ...\"}}}"},
    {"test_fire", "Aim and fire",
     "Optionally takes a weapon, then holds aim up for aimUpMs, aim down for aimDownMs and fire for fireMs (the power "
     "of a charged weapon), through the game's own key inputs, as a player's keys do. Offline: any human turn. In a "
     "network match: only the local active worm (else refused). Answers at once; test_state's fire shows the progress "
     "(done or failed with why).",
     "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{"
     "\"weapon\":{\"type\":[\"integer\",\"string\"],\"description\":\"Optional: an engine weapon id or name to take first\"},"
     "\"aimUpMs\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":5000},"
     "\"aimDownMs\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":5000},"
     "\"fireMs\":{\"type\":\"integer\",\"minimum\":30,\"maximum\":5000,\"description\":\"How long fire is held (default 300)\"}}}"},
    {"test_skip_turn", "Skip the turn",
     "Ends the turn being played. Offline: the turn timer's own time-out, sent in the next sim tick. In a network "
     "match: on the machine whose turn it is (else refused), the worm takes Skip Go and fires it, as a player does; "
     "without Skip Go it fires the Prod (no damage). Watch test_state's turn for the next turn.",
     "{\"type\":\"object\",\"additionalProperties\":false}"},
    {"test_shot", "Screenshot",
     "A screenshot of the game's own view (what the window shows, with the HUD), saved as "
     "Documents\\Melange\\shots\\test_<name>.png and returned as a PNG image at most `width` pixels wide (default 960). "
     "Never moves the camera.",
     "{\"type\":\"object\",\"additionalProperties\":false,\"required\":[\"name\"],\"properties\":{"
     "\"name\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":48,\"description\":\"A file name: A-Z a-z 0-9 _ - .\"},"
     "\"width\":{\"type\":\"integer\",\"minimum\":160,\"maximum\":1280}}}"},
    {"test_quit_now", "Quit the game now",
     "Ends the game process at once: Melange's logs and mod storage are flushed, then the process is terminated. "
     "Nothing else is written: no Steam save, no match result, no settings. In a network match the other machines see "
     "this player drop. The call answers first, then the game is gone about half a second later.",
     "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{"
     "\"reason\":{\"type\":\"string\",\"maxLength\":200,\"description\":\"Logged\"}}}"},
};
}  // namespace melange::testtools
