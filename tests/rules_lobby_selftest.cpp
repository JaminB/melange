// Offline self-test of the lobby agreement's wire values and decisions (src/rules/lobby_wire.*): the mlg.rules header
// and chunks, acks, the applied value, the owner status, the version gate, the start hold verdict, the applied compare
// and the change count. The game side (lobby.cpp) is tested on LocalNet. Exit 0 = all passed.
#include <cstdio>
#include <string>
#include <vector>

#include "rules/doc.h"
#include "rules/fields.h"
#include "rules/lobby_wire.h"
#include "local/quit.h"
#include "rules/local_match.h"

using namespace melange::rules;
using namespace melange::rules::wire;
namespace json = melange::json;

namespace {
int g_checks = 0, g_failed = 0;
void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    printf("FAIL: %s\n", what.c_str());
}

void TestHeader() {
    Header h;
    h.owner = 76561198000000001ull;
    h.hash16 = "0123456789abcdef";
    h.bytes = 3400;
    h.chunks = 1;
    const std::string v = BuildHeader(h);
    Check(v == "1;76561198000000001;0123456789abcdef;3400;1", "header text " + v);
    Header p;
    Check(ParseHeader(v, &p) && p.owner == h.owner && p.hash16 == h.hash16 && p.bytes == 3400 && p.chunks == 1, "header round trip");
    Check(!ParseHeader("", &p), "empty header");
    Check(!ParseHeader("2;1;0123456789abcdef;3400;1", &p), "future protocol");
    Check(!ParseHeader("1;0;0123456789abcdef;3400;1", &p), "owner 0");
    Check(!ParseHeader("1;1;0123456789ABCDEF;3400;1", &p), "upper-case hash");
    Check(!ParseHeader("1;1;0123456789abcde;3400;1", &p), "short hash");
    Check(!ParseHeader("1;1;0123456789abcdef;3400;2", &p), "chunk count must match the bytes");
    Check(!ParseHeader("1;1;0123456789abcdef;30000;5", &p), "over 24 KB");
    Check(ParseHeader("1;1;0123456789abcdef;7001;2", &p) && p.chunks == 2, "two chunks");
    Check(!ParseHeader("1;1;0123456789abcdef;3400;1;x", &p), "extra field");
}

void TestChunks() {
    std::string doc(15000, 'x');
    for (size_t i = 0; i < doc.size(); ++i) doc[i] = static_cast<char>('a' + i % 26);
    const auto c = Split(doc);
    Check(c.size() == 3 && c[0].size() == kChunkBytes && c[1].size() == kChunkBytes && c[2].size() == 1000, "split 15000");
    Header h;
    h.owner = 1;
    h.hash16 = Hash16(Sha256Hex(doc));
    h.bytes = doc.size();
    h.chunks = c.size();
    std::string out, why;
    Check(Join(h, c, &out, &why) && out == doc, "join round trip: " + why);
    auto bad = c;
    bad[1][5] = '#';
    Check(!Join(h, bad, &out, &why) && why.find("hashes to") != std::string::npos, "a changed chunk fails the hash: " + why);
    bad = c;
    bad.pop_back();
    Check(!Join(h, bad, &out, &why), "a missing chunk fails");
    bad = c;
    bad[2] += "y";
    Check(!Join(h, bad, &out, &why) && why.find("bytes") != std::string::npos, "a longer document fails the byte count");
    Check(Split("").size() == 1, "an empty document is one chunk");
    Check(Split(std::string(kChunkBytes, 'a')).size() == 1, "exactly one chunk");
    Check(Hash16(Sha256Hex("abc")) == "ba7816bf8f01cfea", "sha256 prefix of abc");
}

void TestAcks() {
    Ack a;
    a.kind = AckKind::Ok;
    a.hash16 = "0123456789abcdef";
    Check(BuildAck(a) == "1;0123456789abcdef;ok", "ok ack");
    Ack p = ParseAck(BuildAck(a));
    Check(p.kind == AckKind::Ok && p.hash16 == a.hash16, "ok round trip");
    a.kind = AckKind::Error;
    a.code = "mode_unavailable";
    Check(BuildAck(a) == "1;0123456789abcdef;err:mode_unavailable", "error ack");
    p = ParseAck(BuildAck(a));
    Check(p.kind == AckKind::Error && p.code == "mode_unavailable", "error round trip");
    a.code = "Bad Code!";
    Check(BuildAck(a) == "1;0123456789abcdef;err:invalid", "an odd code becomes invalid");
    a.kind = AckKind::Off;
    Check(BuildAck(a) == "1;;off", "off ack");
    Check(ParseAck("1;;off").kind == AckKind::Off, "off parses");
    Check(ParseAck("").kind == AckKind::None, "empty is none");
    Check(ParseAck("1;0123456789abcdef;maybe").kind == AckKind::None, "unknown verdict is none");
    Check(ParseAck("1;nothex;ok").kind == AckKind::None, "bad hash is none");
    Check(ParseAck("2;0123456789abcdef;ok").kind == AckKind::None, "future protocol is none");
    a.kind = AckKind::None;
    Check(BuildAck(a).empty(), "none is the empty value");
}

void TestApplied() {
    Applied a{"0123456789abcdef", "fedcba9876543210"};
    Check(BuildApplied(a) == "1;0123456789abcdef;fedcba9876543210", "applied text");
    Applied p;
    Check(ParseApplied(BuildApplied(a), &p) && p.hash16 == a.hash16 && p.fnv16 == a.fnv16, "applied round trip");
    Check(ParseApplied("1;-;06700fb9958d34a7", &p) && p.hash16 == "-", "no rules applied");
    Check(!ParseApplied("1;xyz;06700fb9958d34a7", &p), "bad hash");
    Check(!ParseApplied("", &p), "empty");
    Check(CompareApplied(a, a).empty(), "equal applied");
    Check(CompareApplied(a, {"0123456789abcdef", "0000000000000000"}).find("scheme fnv") == 0, "fnv differs");
    Check(CompareApplied(a, {"-", "fedcba9876543210"}).find("applied no rules") == 0, "member applied nothing");
    Check(CompareApplied(a, {"1111111111111111", "fedcba9876543210"}).find("applied rules 1111") == 0, "other rules");

    // 0.19 teams: the 4-field form only with a document that has teams; the 3-field form stays byte for byte 0.18's.
    // Old18 is 0.18's parser (lobby_wire.cpp at df474c9): exactly three fields.
    auto old18 = [](const std::string& v) {
        std::vector<std::string> p;
        size_t i = 0;
        for (;;) {
            const size_t j = v.find(';', i);
            p.push_back(v.substr(i, j == std::string::npos ? std::string::npos : j - i));
            if (j == std::string::npos) break;
            i = j + 1;
        }
        auto hex16 = [](const std::string& s) {
            if (s.size() != 16) return false;
            for (char c : s)
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
            return true;
        };
        return p.size() == 3 && p[0] == "1" && (p[1] == "-" || hex16(p[1])) && (p[2].empty() || hex16(p[2]));
    };
    Check(old18(BuildApplied(a)) && old18("1;-;06700fb9958d34a7"), "the 3-field form (no teams) parses under 0.18's parser");
    Applied t = a;
    t.hasTeams = true;
    t.teams16 = "00112233aabbccdd";
    Check(BuildApplied(t) == "1;0123456789abcdef;fedcba9876543210;00112233aabbccdd", "applied text with teams");
    Check(!old18(BuildApplied(t)), "0.18's parser refuses the 4-field form (only a document with teams writes it; 0.18 never acks one)");
    Check(ParseApplied(BuildApplied(t), &p) && p.hasTeams && p.teams16 == t.teams16 && p.hash16 == t.hash16 && p.fnv16 == t.fnv16,
          "applied round trip with teams");
    Check(ParseApplied(BuildApplied(a), &p) && !p.hasTeams && p.teams16.empty(), "a 0.19 host reads the 3-field form");
    Check(!ParseApplied("1;-;06700fb9958d34a7;00112233aabbccdd", &p), "teams without rules is malformed");
    Check(!ParseApplied("1;0123456789abcdef;fedcba9876543210;xyz", &p), "bad teams fnv");
    Check(!ParseApplied("1;0123456789abcdef;fedcba9876543210;00112233aabbccdd;1", &p), "five fields");
    Check(CompareApplied(t, t).empty(), "equal applied with teams");
    Applied t2 = t;
    t2.teams16 = "ffffffffffffffff";
    Check(CompareApplied(t, t2).find("teams fnv ffff") == 0, "teams fnv differs: " + CompareApplied(t, t2));
    Check(CompareApplied(t, a).find("applied no teams") == 0, "member applied no teams: " + CompareApplied(t, a));
    Check(CompareApplied(a, t).find("applied teams 0011") == 0, "member applied teams the host has not: " + CompareApplied(a, t));
}

void TestStatus() {
    Check(BuildStatus(42, "drafting") == "1;42;drafting", "status drafting");
    Check(BuildStatus(42, "proposed") == "1;42;proposed", "status proposed");
    Check(BuildStatus(42, "").empty(), "cleared status deletes the key");
    Check(BuildStatus(42, "thinking").empty(), "unknown status is not written");
    Check(StatusFor("1;42;drafting", 42) == "drafting", "owner's status read");
    Check(StatusFor("1;42;drafting", 43).empty(), "an earlier owner's status never counts");
    Check(StatusFor("1;42;weird", 42).empty(), "unknown status read as none");
    Check(StatusFor("", 42).empty(), "no status");
    Check(ValidStatus("") && ValidStatus("drafting") && ValidStatus("proposed") && !ValidStatus("x"), "valid statuses");
}

void TestVersion() {
    Check(VersionAtLeast("0.18.0", 0, 18, 0), "0.18.0");
    Check(VersionAtLeast("0.18.1-dev", 0, 18, 0), "0.18.1-dev");
    Check(VersionAtLeast("0.19", 0, 18, 0), "0.19");
    Check(VersionAtLeast("1.0.0", 0, 18, 0), "1.0.0");
    Check(!VersionAtLeast("0.17.0", 0, 18, 0), "0.17.0");
    Check(!VersionAtLeast("0.9.9", 0, 18, 0), "0.9.9");
    Check(!VersionAtLeast("", 0, 18, 0), "empty");
    Check(!VersionAtLeast("x", 0, 18, 0), "garbage");
}

void TestHold() {
    const std::string h = "0123456789abcdef";
    auto mem = [](const char* name, bool self, bool mlg, const char* ver, std::string ack) {
        Member m;
        m.name = name;
        m.self = self;
        m.hasMlg = mlg;
        m.version = ver;
        m.ack = std::move(ack);
        return m;
    };
    const std::string ok = "1;" + h + ";ok";
    std::vector<Member> all = {mem("Host", true, true, "0.18.0", ok), mem("Bob", false, true, "0.18.0", ok)};
    HoldVerdict v = EvaluateHold(h, false, all);
    Check(!v.hold && v.agreed == 2 && v.total == 2, "everyone acked: no hold");
    Check(!EvaluateHold("", false, all).hold, "no rules: no hold");

    {   // 5 or more teams on a map for 4
        const std::string doc = R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"ai":[)"
                                R"({"name":"A","persona":"a","level":3,"seed":1,"side":2,"worms":2},{"name":"B","persona":"a","level":3,"seed":1,"side":2,"worms":2},)"
                                R"({"name":"C","persona":"a","level":3,"seed":1,"side":2,"worms":2}],"max":8}})";
        HoldVerdict f = v;
        HoldForLevel(&f, doc, 2, 11);
        Check(f.hold && f.lines.size() == 1 && f.why.find("Fort maps have forts for 4 teams only") == 0, "5 teams on a Fort map hold with the reason: " + f.why);
        f = v;
        HoldForLevel(&f, doc, 1, 11);
        Check(!f.hold, "4 teams on it do not");
        HoldForLevel(&f, doc, 5, 0);
        Check(!f.hold, "8 teams on a normal map do not");
        HoldForLevel(&f, "{}", 8, 11);
        Check(!f.hold, "no AI teams: no hold");
    }

    all[1].ack = "";
    v = EvaluateHold(h, false, all);
    Check(v.hold && v.lines.size() == 1 && v.lines[0].find("Bob has not confirmed") == 0, "missing ack holds: " + v.why);
    all[1].ack = "1;1111111111111111;ok";
    Check(EvaluateHold(h, false, all).hold, "an ack of an older hash holds");
    all[1].ack = "1;" + h + ";err:mode_unavailable";
    v = EvaluateHold(h, false, all);
    Check(v.hold && v.why.find("mode_unavailable") != std::string::npos, "an error ack is named: " + v.why);
    all[1].ack = "1;;off";
    v = EvaluateHold(h, false, all);
    Check(v.hold && v.why.find("Bob has the rules turned off") == 0, "Enabled=0 named: " + v.why);
    all[1] = mem("Vic", false, false, "", "");
    v = EvaluateHold(h, false, all);
    Check(v.hold && v.why.find("Vic has no Melange") == 0, "vanilla peer: " + v.why);
    all[1] = mem("Old", false, true, "0.17.0", "");
    v = EvaluateHold(h, false, all);
    Check(v.hold && v.why.find("Old runs Melange 0.17.0") == 0, "old peer: " + v.why);

    // pending: the edit is not out yet
    all[1] = mem("Bob", false, true, "0.18.0", ok);
    v = EvaluateHold(h, true, all);
    Check(v.hold && v.lines[0].find("being published") != std::string::npos, "a pending edit holds");
    v = EvaluateHold("", true, all);
    Check(v.hold && v.lines.size() == 1, "pending with nothing published yet holds once");
    all[1] = mem("Vic", false, false, "", "");
    v = EvaluateHold("", true, all);
    Check(v.hold && v.lines.size() == 2, "pending: a vanilla peer is named already");
    // the owner's own error
    all = {mem("Host", true, true, "0.18.0", "1;" + h + ";err:deps"), mem("Bob", false, true, "0.18.0", ok)};
    v = EvaluateHold(h, false, all);
    Check(v.hold && v.why.find("this machine can't use") == 0, "the owner's own error holds: " + v.why);

    // HoldNow: the per-frame view between two polls (gt-ld-1: an edit 46 ms before Start left on the old document)
    all = {mem("Host", true, true, "0.18.0", ok), mem("Bob", false, true, "0.18.0", ok)};
    const HoldVerdict agreed = EvaluateHold(h, false, all);
    const std::string h2 = "1111111111111111";
    Check(!HoldNow(h, h, agreed).hold, "HoldNow: the wanted document is published and agreed: no hold");
    v = HoldNow(h2, h, agreed);
    Check(v.hold && v.lines.size() == 1 && v.why == "the latest rules edit is being published", "HoldNow: an edit since the poll holds: " + v.why);
    Check(HoldNow(h2, "", EvaluateHold("", false, all)).hold, "HoldNow: a first document not published yet holds");
    Check(HoldNow("", h, agreed).hold, "HoldNow: the switch went off since the poll (published rules not wanted any more) holds");
    Check(!HoldNow("", "", EvaluateHold("", false, all)).hold, "HoldNow: no rules wanted, none published: no hold");
    all[1].ack = "";
    const HoldVerdict waiting = EvaluateHold(h, true, all);
    v = HoldNow(h2, h, waiting);
    Check(v.hold && v.lines.size() == waiting.lines.size() && v.why == waiting.why, "HoldNow: the publishing line is not repeated: " + v.why);
    v = HoldNow(h2, h, EvaluateHold(h, false, all));
    Check(v.hold && v.lines.size() == 2 && v.lines[0].find("being published") != std::string::npos && v.lines[1].find("Bob") == 0,
          "HoldNow: the poll's lines are kept after the publishing line: " + v.why);
}

// 0.20: the ack gate for teams.slots 32 (rules/lobby.cpp acks what SlotsGate says).
void TestSlotsGate() {
    const std::string doc16 = R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"spawns":"safe","worms":[8,8,8,8]}})";
    const std::string doc32 = R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"slots":32,"spawns":"safe","worms":[8,8,8,8]}})";
    Check(SlotsGate(doc32, false) == "w32_unavailable", "slots 32 without w32: w32_unavailable");
    Check(SlotsGate(doc32, true).empty(), "slots 32 with w32 ready: no error");
    Check(SlotsGate(doc16, false).empty() && SlotsGate("", false).empty() && SlotsGate("not json", false).empty(), "16 slots, empty and garbage pass the gate");
    Check(SlotsGate(R"({"mode":"x"})", false).empty(), "no teams member passes");
    Check(std::string(kW32UnavailableText) == "this machine can't hold 32 worms", "the message");
    Ack a;
    a.kind = AckKind::Error;
    a.hash16 = "0123456789abcdef";
    a.code = SlotsGate(doc32, false);
    Check(BuildAck(a) == "1;0123456789abcdef;err:w32_unavailable", "the ack text: " + BuildAck(a));
    const Ack b = ParseAck(BuildAck(a));
    Check(b.kind == AckKind::Error && b.code == "w32_unavailable", "the ack parses");
    Member self, bob;
    self.name = "Host", self.self = true, self.hasMlg = true, self.version = "0.20.0", self.ack = "1;0123456789abcdef;ok";
    bob.name = "Bob", bob.hasMlg = true, bob.version = "0.20.0", bob.ack = BuildAck(a);
    const HoldVerdict v = EvaluateHold("0123456789abcdef", false, {self, bob});
    Check(v.hold && v.why.find("Bob can't use these rules (w32_unavailable)") == 0, "the start is held like unknown_field: " + v.why);
}

void TestChanges() {
    Registry reg;
    Style s;
    s.key = "FE.Scheme.Test";
    s.fields["TurnTime"] = {Lit::Int, 45000, {}};
    s.fields["WormHealth"] = {Lit::Int, 100, {}};
    s.fields["SuddenDeath"] = {Lit::Int, 0, {}};
    s.fields["TelepadsOn"] = {Lit::Bool, 1, {}};
    s.fields["AssistedShotLevel"] = {Lit::Str, 0, "Off"};
    s.weapons["Bazooka"] = {-1, 10, 0};
    s.weapons["Sheep"] = {1, 5, 2};
    reg.styles.push_back(s);
    Mode m;
    m.id = "test/mode";
    m.scheme = s.key;
    m.lock = {{"SuddenDeath", {Lit::Int, 1, {}}}};
    reg.modes.push_back(m);
    ModEntry me;
    me.id = "test";
    reg.mods.push_back(me);
    Mode v;
    v.id = "vanilla/FE.Scheme.Test";
    v.scheme = s.key;
    reg.modes.push_back(v);

    const std::string same = R"({"mode":"vanilla/FE.Scheme.Test","scheme":{"AssistedShotLevel":"Off","SuddenDeath":0,"TelepadsOn":true,"TurnTime":45000,"WormHealth":100},"weapons":{"Bazooka":[-1,10,0],"Sheep":[1,5,2]}})";
    Check(CountChanges(same, reg) == 0, "no changes");
    const std::string two = R"({"mode":"vanilla/FE.Scheme.Test","scheme":{"AssistedShotLevel":"Off","SuddenDeath":0,"TelepadsOn":false,"TurnTime":20000,"WormHealth":100},"weapons":{"Bazooka":[2,10,1],"Sheep":[1,5,2]}})";
    Check(CountChanges(two, reg) == 4, "TurnTime, TelepadsOn, Bazooka ammo and delay: " + std::to_string(CountChanges(two, reg)));
    const std::string locked = R"({"mode":"test/mode","scheme":{"SuddenDeath":1,"TurnTime":45000},"weapons":{}})";
    Check(CountChanges(locked, reg) == 0, "a mode lock is part of the base");
    Check(CountChanges(R"({"mode":"nope/x"})", reg) == -1, "unknown mode");
    Check(CountChanges("not json", reg) == -1, "not json");
}

// 0.21: the roster's ack gate (rules/lobby.cpp acks what RosterGate says before the validation).
void TestRosterGate() {
    Check(PlayerKey(0x01100001000DBBA0ull) == "ST:dbba0" && PlayerKey(0x1100001000DBBA1ull) == "ST:dbba1" && PlayerKey(0) == "ST:0",
          "PlayerKey is ST: and the low 32 bits in lower-case hex: " + PlayerKey(0x01100001000DBBA0ull));
    Registry with, without, off;
    AiCatalog c;
    c.mod = "mentat", c.version = "1.0.0";
    c.decl.levels = {{1, "CPU 1"}, {3, "CPU 3"}, {6, "God"}};
    AiPersonaDecl fr;
    fr.id = "fremen", fr.label = "Fremen";
    c.decl.personas = {fr};
    with.ai = {c};
    off.mods.push_back({"mentat", "Mentat", "1.0.0", false, {}});   // installed but off: BuildRegistry adds no catalogue
    auto doc = [](const std::string& teams, const std::string& deps = R"({"mentat":"1.0.0"})") {
        return R"({"deps":)" + deps + R"(,"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","resolved":1,"teams":)" + teams + "}";
    };
    const std::string aiDoc = doc(R"({"ai":[{"level":3,"name":"House Varkesh","owner":"ST:dbba0","persona":"fremen","seed":7,"side":1,"worms":4}],"spawns":"safe"})");
    const std::string takeDoc = doc(R"({"spawns":"safe","takeover":{"afkTurns":2,"level":3,"on":true}})");
    const std::string maxDoc = doc(R"({"max":8,"spawns":"safe"})", "{}");
    const std::string plain = doc(R"({"spawns":"safe","worms":[8,8,8,8]})", "{}");
    RosterCaps ready;
    ready.aiReady = true, ready.teams8Ready = true;
    RosterCaps none;
    std::string why;
    // No roster: nothing to gate, whatever this machine has (0.20 documents are acked as in 0.20).
    for (const std::string& d : {plain, std::string(R"({"mode":"x"})"), std::string(), std::string("not json")})
        Check(RosterGate(d, without, none, &why).empty(), "a document without a roster passes the gate: " + d);
    // ai_unavailable: no AI layer, no brain mod (absent or off), the brain at another version. A takeover-only document
    // gates exactly like ai (critique B2).
    for (const std::string* d : {&aiDoc, &takeDoc}) {
        Check(RosterGate(*d, with, none, &why) == kAiUnavailable && why.find("no AI-team layer") != std::string::npos, "no AI layer: ai_unavailable: " + why);
        Check(RosterGate(*d, without, ready, &why) == kAiUnavailable && why.find("mentat is not enabled") != std::string::npos,
              "no brain mod: ai_unavailable: " + why);
        Check(RosterGate(*d, off, ready, &why) == kAiUnavailable, "the brain mod off: ai_unavailable");
        Check(RosterGate(*d, with, ready, &why).empty(), "AI layer and brain mod at the version: no error: " + why);
    }
    const std::string aiDoc101 = doc(R"({"ai":[{"level":3,"name":"A","persona":"fremen","seed":7,"worms":4}],"spawns":"safe"})", R"({"mentat":"1.0.1"})");
    Check(RosterGate(aiDoc101, with, ready, &why) == kAiUnavailable && why.find("1.0.1 in the rules, 1.0.0 here") != std::string::npos,
          "the brain at another version: ai_unavailable: " + why);
    const std::string otherBrain = doc(R"({"ai":[{"brain":"other","level":3,"name":"A","persona":"fremen","seed":7,"worms":4}],"spawns":"safe"})", "{}");
    Check(RosterGate(otherBrain, with, ready, &why) == kAiUnavailable && why.find("other is not enabled") != std::string::npos, "another brain mod: " + why);
    // teams8_unavailable: max 8 without the 8-team layer (with or without AI).
    RosterCaps no8 = ready;
    no8.teams8Ready = false;
    Check(RosterGate(maxDoc, without, no8, &why) == kTeams8Unavailable && why == "this machine can't hold more than 4 teams", "max 8 without t8: " + why);
    Check(RosterGate(maxDoc, without, ready, &why).empty(), "max 8 with t8: no error");
    // The AI layer comes first: a document with both reports ai_unavailable.
    const std::string both = doc(R"({"ai":[{"level":3,"name":"A","persona":"fremen","seed":7,"worms":4}],"max":8,"spawns":"safe"})");
    Check(RosterGate(both, with, none, &why) == kAiUnavailable, "ai_unavailable before teams8_unavailable");
    Check(RosterGate(both, with, no8, &why) == kTeams8Unavailable, "teams8_unavailable with the AI layer ready");
    // ai_owner (online): no owner, or an owner who is not a lobby member.
    RosterCaps lobby = ready;
    lobby.online = true;
    lobby.members = {"ST:dbba0", "ST:dbba1"};
    Check(RosterGate(aiDoc, with, lobby, &why).empty(), "an owner in the lobby: no error: " + why);
    RosterCaps gone = lobby;
    gone.members = {"ST:dbba1"};
    Check(RosterGate(aiDoc, with, gone, &why) == kAiOwner && why.find("ST:dbba0 is not in the lobby") != std::string::npos, "an owner who left: " + why);
    const std::string noOwner = doc(R"({"ai":[{"level":3,"name":"A","persona":"fremen","seed":7,"worms":4}],"spawns":"safe"})");
    Check(RosterGate(noOwner, with, lobby, &why) == kAiOwner && why.find("has no owner") != std::string::npos, "online, an AI team needs an owner: " + why);
    Check(RosterGate(noOwner, with, ready, &why).empty(), "offline, no owner is the local machine");
    // Online counts: the lobby's humans plus the AI teams against max, and the sides once there are more than 4 teams.
    RosterCaps four = lobby;
    four.members = {"ST:a", "ST:b", "ST:c", "ST:dbba0"};
    Check(RosterGate(aiDoc, with, four, &why) == "too_many_teams", "4 players and 1 AI without max 8: too_many_teams: " + why);
    const std::string eightOk = doc(R"({"ai":[{"level":3,"name":"A","owner":"ST:dbba0","persona":"fremen","seed":7,"side":1,"worms":4}],"max":8,"sides":[["ST:a","ST:dbba0"],["ST:b"],["ST:c"]],"spawns":"safe"})");
    Check(RosterGate(eightOk, with, four, &why).empty(), "5 teams on 3 sides with max 8: no error: " + why);
    const std::string fiveSides = doc(R"({"ai":[{"level":3,"name":"A","owner":"ST:dbba0","persona":"fremen","seed":7,"worms":4}],"max":8,"spawns":"safe"})");
    Check(RosterGate(fiveSides, with, four, &why) == "too_many_sides", "5 teams on sides of their own: too_many_sides: " + why);
    // seat_refused: a seat is given only by its own player, from the phone. An owner who seats another member's team (that
    // player then has no say over it) is refused by that member's machine; the other machines have no say in it.
    const std::string seatDoc = doc(R"({"ai":[{"level":1,"name":"Phone","owner":"ST:dbba1","persona":"fremen","seat":true,"seed":7,"worms":4}],"spawns":"safe"})");
    RosterCaps seated = lobby;
    seated.me = "ST:dbba1";
    Check(RosterGate(seatDoc, with, seated, &why) == kSeatRefused && why.find("don't play from one") != std::string::npos,
          "a seat for this player, who is not on the phone: seat_refused: " + why);
    seated.phone = true;
    Check(RosterGate(seatDoc, with, seated, &why).empty(), "a seat for this player, on the phone: no error: " + why);
    RosterCaps other = lobby;
    other.me = "ST:dbba0";
    Check(RosterGate(seatDoc, with, other, &why).empty(), "another member's seat is that member's to refuse: " + why);
    Check(RosterGate(seatDoc, with, lobby, &why).empty(), "no key of its own given: not checked: " + why);
    // The ack text for each code builds and parses (a 0.20 member acks the same documents err:unknown_field).
    for (const char* code : {kAiUnavailable, kTeams8Unavailable, kAiOwner, kSeatRefused}) {
        Ack a;
        a.kind = AckKind::Error, a.hash16 = "0123456789abcdef", a.code = code;
        const Ack b = ParseAck(BuildAck(a));
        Check(BuildAck(a) == std::string("1;0123456789abcdef;err:") + code && b.kind == AckKind::Error && b.code == code, std::string("the ack for ") + code);
        Member self, bob;
        self.name = "Host", self.self = true, self.hasMlg = true, self.version = "0.21.0", self.ack = "1;0123456789abcdef;ok";
        bob.name = "Bob", bob.hasMlg = true, bob.version = "0.21.0", bob.ack = BuildAck(a);
        const HoldVerdict v = EvaluateHold("0123456789abcdef", false, {self, bob});
        Check(v.hold && v.why.find(std::string("Bob can't use these rules (") + code + ")") == 0, "the start is held like unknown_field: " + v.why);
    }
}
}  // namespace

// Phone players' teams, composed by the owner (lobby_wire.h ComposePhone).
void TestComposePhone() {
    Registry reg;
    Style st;
    st.key = "FE.Scheme.Standard";
    size_t nf = 0;
    const Field* fs = Fields(&nf);
    for (size_t i = 0; i < nf; ++i) {
        if (!fs[i].editable) continue;
        if (fs[i].type == FieldType::Bool) st.fields[fs[i].name] = {Lit::Bool, 0, {}};
        else if (fs[i].type == FieldType::StrEnum) st.fields[fs[i].name] = {Lit::Str, 0, fs[i].options[0].key};
        else if (fs[i].type == FieldType::Enum) st.fields[fs[i].name] = {Lit::Int, fs[i].options[0].value, {}};
        else st.fields[fs[i].name] = {Lit::Int, fs[i].min, {}};
    }
    st.fields["TurnTime"] = {Lit::Int, 45000, {}};
    size_t nw = 0;
    const Weapon* ws = Weapons(&nw);
    for (size_t k = 0; k < nw; ++k) st.weapons[ws[k].key] = {1, 5, 0};
    reg.styles.push_back(st);
    Mode v;
    v.id = "vanilla/FE.Scheme.Standard";
    v.scheme = st.key;
    reg.modes.push_back(v);
    const std::vector<std::string> both = {"ST:dbba0", "ST:dbba1"};
    Resolved r;
    std::string why;
    Check(!ComposePhone("", v.id, both, reg, &r, &why) && !why.empty(), "no Mentat that plays from a phone: nothing");
    AiCatalog c;
    c.mod = "mentat", c.version = "1.0.0";
    c.decl.levels = {{1, "CPU 1"}, {6, "God"}};
    AiPersonaDecl p;
    p.id = "companion", p.label = "Phone";
    p.hidden = true;
    c.decl.personas = {p};
    reg.ai = {c};
    reg.mods.push_back({"mentat", "Mentat", "1.0.0", true, {}});
    const bool made = ComposePhone("", v.id, both, reg, &r, &why);
    Check(made, "composed with no draft: " + why);
    const std::string& d = r.canonical;
    Check(d.find(R"("owner":"ST:dbba0","persona":"companion","seat":true)") != std::string::npos &&
              d.find(R"("owner":"ST:dbba1","persona":"companion","seat":true)") != std::string::npos,
          "a seat for each phone player: " + d);
    Check(d.find(R"("TurnTime":120000)") != std::string::npos, "the phone's turn: " + d);
    Check(d.find(R"("deps":{"mentat":"1.0.0"})") != std::string::npos, "Mentat is depended on: " + d);
    Check(ValidateText(d, reg, nullptr).empty(), "what it publishes validates");
    Resolved again;
    const bool over = ComposePhone(d, v.id, both, reg, &again, &why);
    Check(over && again.canonical == d, "composing over it adds nothing: " + why);
    RosterCaps caps;
    caps.aiReady = true;
    caps.online = true;
    caps.members = both;
    Check(RosterGate(d, reg, caps, &why).empty(), "both members here: " + why);
    caps.members = {"ST:dbba0"};
    Check(RosterGate(d, reg, caps, &why) == kAiOwner, "a phone player not here yet holds the start");
}

// The teams of a match started with the draft (wum.rules.start).
void TestLineUp() {
    namespace lm = local;
    auto doc = [](const std::string& teams) { return "{\"format\":\"melange-rules-1\",\"mode\":\"x\"" + (teams.empty() ? "" : ",\"teams\":" + teams) + "}"; };
    auto ai = [](int n, int seats, const char* more = "") {
        std::string s = "{\"spawns\":\"safe\",\"ai\":[";
        for (int i = 0; i < n; ++i)
            s += std::string(i ? "," : "") + "{\"persona\":\"p\",\"name\":\"T" + std::to_string(i) + "\",\"level\":1,\"worms\":2,\"seed\":1" + (i < seats ? ",\"seat\":true}" : "}");
        return s + "]" + more + "}";
    };
    lm::Line l;
    std::string why;
    Check(lm::LineUp(doc(""), 2, &l, &why).empty() && l.humans == 2 && l.ai == 0 && l.seats == 0, "two people and no computer team: " + why);
    Check(lm::LineUp(doc(""), 1, &l, &why) == "no_teams" && !why.empty(), "one person alone is no match");
    Check(lm::LineUp(doc(ai(1, 0)), 1, &l, &why).empty() && l.ai == 1 && l.seats == 0, "one person and a computer: " + why);
    Check(lm::LineUp(doc(ai(2, 1)), 1, &l, &why).empty() && l.ai == 2 && l.seats == 1, "the person's own team from a phone is no team more: " + why);
    Check(lm::LineUp(doc(ai(1, 1)), 1, &l, &why) == "no_teams", "nor an opponent");
    Check(lm::LineUp(doc(ai(3, 0)), 2, &l, &why) == "too_many_teams", "five teams need max 8");
    Check(lm::LineUp(doc(ai(3, 0, ",\"max\":8")), 2, &l, &why).empty() && l.ai == 3, "with it they fit: " + why);
    Check(lm::LineUp(doc(""), 0, &l, &why) == "bad_request" && lm::LineUp(doc(""), 5, &l, &why) == "bad_request", "one to four people");
}

// The match the phone starts (rules/local_match.h, docs/phone-protocol.md section 14).
void TestLocalMatch() {
    namespace lm = local;
    Registry reg;
    auto style = [&](const char* key, int turn, int round) {
        Style st;
        st.key = key;
        size_t nf = 0;
        const Field* fs = Fields(&nf);
        for (size_t i = 0; i < nf; ++i) {
            if (!fs[i].editable) continue;
            if (fs[i].type == FieldType::Bool) st.fields[fs[i].name] = {Lit::Bool, 0, {}};
            else if (fs[i].type == FieldType::StrEnum) st.fields[fs[i].name] = {Lit::Str, 0, fs[i].options[0].key};
            else if (fs[i].type == FieldType::Enum) st.fields[fs[i].name] = {Lit::Int, fs[i].options[0].value, {}};
            else st.fields[fs[i].name] = {Lit::Int, fs[i].min, {}};
        }
        st.fields["TurnTime"] = {Lit::Int, turn, {}};
        st.fields["RoundTime"] = {Lit::Int, round, {}};
        size_t nw = 0;
        const Weapon* ws = Weapons(&nw);
        for (size_t k = 0; k < nw; ++k) st.weapons[ws[k].key] = {1, 5, 0};
        reg.styles.push_back(st);
    };
    auto mode = [&](Mode::Kind kind, const char* id, const char* title, const char* scheme) -> Mode& {
        Mode m;
        m.kind = kind, m.id = id, m.title = title, m.scheme = scheme;
        if (kind == Mode::Declared) m.mod = std::string(id).substr(0, std::string(id).find('/'));
        reg.modes.push_back(m);
        return reg.modes.back();
    };
    style("FE.Scheme.Standard", 60000, 900000);
    style("FETXT.Scheme.Kanly", 45000, 300000);
    style("FETXT.Scheme.Sandworms", 45000, 300000);
    style("FE.Scheme.BnG", 60000, 900000);
    mode(Mode::Vanilla, lm::kStandard, "Standard", "FE.Scheme.Standard");
    mode(Mode::Vanilla, "vanilla/FE.Scheme.BnG", "BnG", "FE.Scheme.BnG");
    mode(Mode::Declared, "kanly/kanly", "Kanly", "FETXT.Scheme.Kanly");
    SettingDecl clock;
    clock.key = "teamClockMs";
    clock.def = {Lit::Int, 180000, {}};
    clock.min = 30000, clock.max = 600000;
    mode(Mode::Declared, "sandtide/sandworms", "Sandworms", "FETXT.Scheme.Sandworms").settings.push_back(clock);
    mode(Mode::Declared, "quick/quick", "Quick", "FE.Scheme.Standard").lock.push_back({"TurnTime", {Lit::Int, 20000, {}}});
    mode(Mode::Declared, "pinned/pinned", "Pinned", "FE.Scheme.Standard").lock.push_back({"RoundTime", {Lit::Int, 600000, {}}});
    mode(Mode::Declared, "gone/gone", "Gone", "FE.Scheme.Standard").available = false;
    for (const char* id : {"kanly", "sandtide", "quick", "pinned"}) reg.mods.push_back({id, id, "1.0.0", true, {}, {}});

    lm::Ask a;
    Resolved r;
    std::string why;
    Check(lm::Compose(a, reg, &r, &why) == "no_mentat" && lm::ModesFor(reg).modes.empty(), "no Mentat: nothing to play");
    AiCatalog c;
    c.mod = "mentat", c.version = "1.0.0";
    c.decl.levels = {{1, "CPU 1"}, {2, "CPU 2"}, {3, "CPU 3"}, {4, "CPU 4"}, {5, "CPU 5"}, {6, "God"}};
    for (const char* id : {"alpha", "beta", "gamma", "companion", "neutral", "random"}) {
        AiPersonaDecl p;
        p.id = p.label = id;
        p.hidden = p.id == "companion" || p.id == "neutral";
        if (p.id != "random" && p.id != "companion") p.teamNames = {"House " + p.id, "Sietch " + p.id};
        c.decl.personas.push_back(p);
    }
    reg.ai = {c};
    reg.mods.push_back({"mentat", "Mentat", "1.0.0", true, {}, {}});

    const lm::Choices ch = lm::ModesFor(reg);
    std::string modes, left;
    for (const auto& m : ch.modes) modes += m.id + " ";
    for (const auto& m : ch.left) left += m.title + " ";
    Check(modes == "vanilla/FE.Scheme.Standard kanly/kanly pinned/pinned ", "the modes a phone can play: " + modes);
    Check(left == "Sandworms Quick " && !ch.left[0].why.empty() && !ch.left[1].why.empty(), "and the ones it cannot, with why: " + left);

    auto teams = [](const std::string& canonical, TeamsSpec* t) {
        json::Value v;
        json::Error e;
        std::vector<Problem> p;
        return json::Parse(canonical, &v, &e) && v.Get("teams") && ParseTeams(*v.Get("teams"), t, &p);
    };
    auto number = [](const std::string& canonical, const char* key) {
        json::Value v;
        json::Error e;
        const json::Value* s = json::Parse(canonical, &v, &e) ? v.Get("scheme") : nullptr;
        const json::Value* n = s ? s->Get(key) : nullptr;
        return n ? static_cast<int>(n->number) : -1;
    };
    uint64_t one = 0xcbf29ce484222325ull;   // the documents of one person, all of them
    for (uint32_t seed = 0; seed < 200; ++seed) {
        a = {};
        a.seed = seed;
        a.opponents = 1 + static_cast<int>(seed % 3);
        a.skill = 1 + static_cast<int>(seed / 3 % 3);
        TeamsSpec t;
        const std::string code = lm::Compose(a, reg, &r, &why);
        for (char ch1 : r.canonical) one = (one ^ static_cast<uint8_t>(ch1)) * 0x100000001b3ull;
        bool ok = code.empty() && teams(r.canonical, &t) && static_cast<int>(t.ai.size()) == a.opponents + 1;
        ok = ok && t.ai[0].seat && t.ai[0].owner.empty() && t.ai[0].persona == "companion" && ExtraAiTeams(t.ai) == static_cast<size_t>(a.opponents);
        for (size_t i = 1; ok && i < t.ai.size(); ++i) {
            ok = !t.ai[i].seat && t.ai[i].level == (a.skill == 1 ? 1 : a.skill == 2 ? 3 : 5) && t.ai[i].worms == 4 && t.ai[i].persona != "companion" &&
                 t.ai[i].persona != "neutral" && t.ai[i].persona != "random";
            for (size_t k = 1; k < i; ++k) ok = ok && t.ai[k].name != t.ai[i].name && t.ai[k].persona != t.ai[i].persona;
        }
        if (!ok) {
            Check(false, "seed " + std::to_string(seed) + ": " + code + " " + why + " " + r.canonical);
            break;
        }
    }
    Check(one == 0x28afef37b5b65d89ull, "one person's documents are what they were before several could play: " + std::to_string(one));
    Check(number(r.canonical, "TurnTime") == 120000 && number(r.canonical, "RoundTime") == 1800000, "twice the turn, twice the match: " + r.canonical);
    a = {};
    a.mode = "kanly/kanly";
    Check(lm::Compose(a, reg, &r, &why).empty() && number(r.canonical, "TurnTime") == 120000 && number(r.canonical, "RoundTime") == 800000,
          "a short mode's clocks grow together: " + why);
    a.mode = "pinned/pinned";
    Check(lm::Compose(a, reg, &r, &why).empty() && number(r.canonical, "RoundTime") == 600000, "a match clock the mode pins is left: " + why);
    for (const char* id : {"sandtide/sandworms", "quick/quick", "gone/gone", "vanilla/FE.Scheme.BnG", "nothing", "../x"}) {
        a.mode = id;
        Check(lm::Compose(a, reg, &r, &why) == "bad_mode", std::string("not offered, not played: ") + id);
    }
    const Resolved before = r;
    for (const lm::Ask& bad : {lm::Ask{0, 1, 4, "", 1}, lm::Ask{4, 1, 4, "", 1}, lm::Ask{1, 0, 4, "", 1}, lm::Ask{1, 4, 4, "", 1}, lm::Ask{1, 1, 0, "", 1},
                               lm::Ask{1, 1, 9, "", 1}, lm::Ask{3, 1, 5, "", 1}, lm::Ask{2, 1, 6, "", 1}})
        Check(lm::Compose(bad, reg, &r, &why) == "bad_request" && r.canonical == before.canonical, "out of range");
    Check(lm::Compose(lm::Ask{1, 1, 8, "", 1}, reg, &r, &why).empty() && lm::Compose(lm::Ask{3, 1, 4, "", 1}, reg, &r, &why).empty(), "16 worms: " + why);

    // Several people, each with a phone (section 15): their seats first, in their order, then the computer's teams.
    for (int people = 1; people <= 5; ++people)
        for (int opponents = 0; opponents <= 4; ++opponents)
            for (int worms : {4, 5, 8}) {
                a = {};
                a.people.assign(static_cast<size_t>(people), "");
                a.opponents = opponents, a.worms = worms, a.seed = static_cast<uint32_t>(people * 10 + opponents);
                const int all = people + opponents;
                const bool fits = people <= 4 && opponents <= 3 && all >= 2 && all <= 4 && all * worms <= 16;
                const std::string at = std::to_string(people) + " people, " + std::to_string(opponents) + " opponents, " + std::to_string(worms) + " worms: ";
                const std::string code = lm::Compose(a, reg, &r, &why);
                Check(code == (fits ? "" : "bad_request"), at + code + " " + why);
                if (!fits || !code.empty()) continue;
                TeamsSpec t;
                lm::Line l;
                bool ok = teams(r.canonical, &t) && static_cast<int>(t.ai.size()) == all;
                for (int i = 0; ok && i < all; ++i) {
                    const AiEntry& e = t.ai[static_cast<size_t>(i)];
                    ok = e.seat == (i < people) && (e.persona == "companion") == (i < people) && e.worms == worms && e.owner.empty();
                    for (int k = 0; k < i; ++k) ok = ok && t.ai[static_cast<size_t>(k)].name != e.name;
                }
                Check(ok, at + r.canonical);
                Check(lm::LineUp(r.canonical, people, &l, &why).empty() && l.humans == people && l.seats == people && l.ai == all, at + "its line " + why);
            }
    a = {};
    a.people.clear();
    Check(lm::Compose(a, reg, &r, &why) == "bad_request", "nobody plays");
    auto named = [&](std::vector<std::string> people, int opponents, const char* m) {
        a = {};
        a.people = std::move(people), a.opponents = opponents, a.worms = 2, a.mode = m;
        TeamsSpec t;
        std::string out;
        if (!lm::Compose(a, reg, &r, &why).empty() || !teams(r.canonical, &t)) return "refused " + why;
        for (const AiEntry& e : t.ai) out += (e.seat ? "+" : "-") + e.name;
        return out;
    };
    Check(named({"Ann", "", "ann", " "}, 0, "") == "+Ann+Phone+ann 2+Phone 2", "names, and no two alike: " + named({"Ann", "", "ann", " "}, 0, ""));
    Check(named({"House alpha", "House beta", "House gamma"}, 1, "kanly/kanly").find("-House") == std::string::npos ||
              named({"House alpha", "House beta", "House gamma"}, 1, "kanly/kanly").ends_with(" 2"),
          "a computer team is not named as a person is");
    for (const char* id : {"sandtide/sandworms", "quick/quick", "gone/gone"})
        Check(named({"", ""}, 0, id).rfind("refused", 0) == 0, std::string("not for two either: ") + id);
    Check(lm::CleanPerson("  Ann\t\n Lee ") == "Ann Lee" && lm::CleanPerson("").empty() && lm::CleanPerson("\x01\xE2\x80\xAE \x7F").empty(), "a name is cleaned");
    Check(lm::CleanPerson("A\xFF\xC3") == "A" && lm::CleanPerson("J\xC3\xB6rg") == "J\xC3\xB6rg", "broken bytes go, letters stay");
    Check(lm::CleanPerson("1234567890123456789") == "1234567890123456", "16 characters");
    std::string wide, two = "\xF0\x9F\x98\x80";
    for (int i = 0; i < 16; ++i) wide += two;
    Check(lm::CleanPerson(wide).size() == 28, "and no more bytes than a team's name has");
    Check(named({wide, wide}, 0, "").size() <= 2 + 2 * kMaxAiNameBytes && named({wide, wide}, 0, "").ends_with(" 2"), "two of the longest fit: " + why);
}

void TestQuit() {
    // "End match" while the game is paused: no tick takes the order. It must not wait for the next match, nor end one online.
    melange::local::Quit q;
    Check(!q.Take(5, false), "quit: nothing asked, nothing ended");
    q.Ask(5);
    Check(!q.Sent() && q.Take(5, false) && !q.Take(5, false), "quit: the match it is for, once");
    q.Ask(5);
    Check(q.Sent(), "quit: asked again, it still ends");
    q.Drop();
    Check(!q.Sent(), "quit: a new order");
    q.Ask(5);
    Check(!q.Take(6, false) && !q.Take(5, false), "quit: not the match after it");
    q.Ask(5);
    Check(!q.Take(5, true), "quit: never online");
    q.Ask(5);
    q.Drop();
    Check(!q.Take(5, false), "quit: given up");
    melange::local::Still s;
    Check(!s.Look(100, 1000) && !s.Look(101, 3400) && !s.Look(101, 5800), "still: a match that ticks is not paused");
    Check(s.Look(101, 5900), "still: no tick for 2.5 s");
    s.Reset();
    Check(!s.Look(101, 9000) && !s.Look(102, 11600), "still: looked at afresh");
    using melange::local::DemoPlays;
    Check(!DemoPlays(false, true, 0) && !DemoPlays(true, true, 500), "demo: not ended while it loads");
    Check(!DemoPlays(true, false, 0) && !DemoPlays(true, false, 49), "demo: nor as its match is set up");
    Check(DemoPlays(true, false, 50) && !DemoPlays(false, false, 500), "demo: ended once it plays");
}

void TestSecondPost() {
    namespace lm = melange::rules::local;
    Check(lm::SecondPost("NOW", 7, 7), "the second message of one start");
    Check(!lm::SecondPost("QuickStartHvC", 7, 7) && !lm::SecondPost(nullptr, 7, 7), "a new start is not");
    Check(!lm::SecondPost("NOW", 8, 7), "nor one after a match");
}

void TestPlaysDraft() {
    namespace lm = melange::rules::local;
    for (const char* t : {"Multiplayer", "QuickStart", "QuickStartHvC", "QuickStartHvHvHvH"}) {
        Check(lm::PlaysDraft(t, "Story"), "a match between teams, whatever was played before");
        Check(lm::PlaysDraft("NOW", t) && lm::PlaysDraft("FromControllerSelect", t), "its second message");
    }
    Check(lm::PlaysDraft("NOW", "Quick") && lm::PlaysDraft("NextRound", "Multiplayer"), "the next round");
    for (const char* t : {"Story", "Challenge", "Tutorial", "Deathmatch", "W3DChallenge", "Network", ""}) {
        Check(!lm::PlaysDraft(t, "Multiplayer"), "a mission keeps its own rules");
        Check(!lm::PlaysDraft("NOW", t) && !lm::PlaysDraft("FromControllerSelect", t), "its second message too");
    }
}

void TestLeftOver() {
    namespace lm = melange::rules::local;
    Check(lm::LeftOver(1, "draft", "aa", "draft", "aa", false), "frozen by the start that failed");
    Check(!lm::LeftOver(1, "draft", "aa", "draft", "aa", true), "a match came up: it keeps them");
    Check(!lm::LeftOver(-1, "draft", "aa", "draft", "aa", false), "the switch froze them for the game's own start");
    Check(!lm::LeftOver(1, "draft", "bb", "draft", "aa", false) && !lm::LeftOver(1, "phone", "aa", "draft", "aa", false), "another start's");
}

int main() {
    TestHeader();
    TestChunks();
    TestAcks();
    TestApplied();
    TestStatus();
    TestVersion();
    TestHold();
    TestSlotsGate();
    TestRosterGate();
    TestChanges();
    TestComposePhone();
    TestLineUp();
    TestLocalMatch();
    TestSecondPost();
    TestPlaysDraft();
    TestLeftOver();
    TestQuit();
    printf("rules_lobby_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
