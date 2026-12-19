// Offline self-test for Melange.exe --phone: the fixed vectors of docs/phone-protocol.md (tests/fixtures/phone), the
// levels, puzzles and turn logic against a fake game, the Melange.ini switch, and the whole helper against a throwaway
// Oasis server, a stand-in relay and a stand-in phone on this PC. No game, no internet. Exit code 0 = all passed.
#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "civetweb.h"
#include "launcher/oasislink/ws_client.h"
#include "launcher/phone/brain.h"
#include "launcher/phone/channel.h"
#include "launcher/phone/control.h"
#include "launcher/phone/crypto.h"
#include "launcher/phone/game.h"
#include "launcher/phone/game_thread.h"
#include "launcher/phone/helper.h"
#include "launcher/phone/log.h"
#include "launcher/phone/names.h"
#include "launcher/phone/party_chat.h"
#include "launcher/phone/pc_game.h"
#include "launcher/phone/phone_link.h"
#include "launcher/phone/puzzles.h"
#include "launcher/phone/relay.h"
#include "launcher/phone/social.h"
#include "launcher/phone/store.h"
#include "launcher/play.h"
#include "launcher/util.h"
#include "melange/oasis.h"
#include "oasis/core/router.h"
#include "oasis/core/server.h"
#include "oasis/providers.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace ph = melange::launcher::phone;
namespace cr = melange::launcher::phone::crypto;
namespace ol = melange::launcher::oasislink;
namespace L = melange::launcher;
namespace json = melange::json;
namespace jm = melange::jsonmini;
namespace oa = melange::oasis;
namespace oc = melange::oasis::core;

namespace {
int g_pass = 0, g_fail = 0;
void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}
bool Has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
json::Value P(const std::string& s) {
    json::Value v;
    json::Error e;
    if (!json::Parse(s, &v, &e, 4u << 20)) v = json::Value{};
    return v;
}
std::string S(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsString() ? f->string : std::string();
}
double N(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsNumber() ? f->number : -1;
}
bool B(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsBool() && f->boolean;
}
std::string Hex(const std::string& h) {
    std::string out;
    for (size_t i = 0; i + 1 < h.size(); i += 2) out += static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16));
    return out;
}
std::string H(const json::Value& v, const char* k) { return Hex(S(v, k)); }
std::string Str64(const std::string& s) {
    std::string out;
    return cr::UnB64(s, &out) ? out : std::string();
}

// ---------------------------------------------------------------- vectors
void TestVectors() {
    std::string text;
    Expect(L::ReadAll(L::Widen(MELANGE_SOURCE_DIR) + L"\\tests\\fixtures\\phone\\vectors.json", &text), "vectors.json is readable");
    const json::Value v = P(text);
    if (!v.IsObject()) return Expect(false, "vectors.json parses");
    const json::Value &st = *v.Get("static"), &pr = *v.Get("pairing");
    const cr::KeyPair phone{H(*st.Get("phone"), "d"), H(*st.Get("phone"), "pub")};
    const cr::KeyPair helper{H(*st.Get("helper"), "d"), H(*st.Get("helper"), "pub")};
    Expect(cr::B64(phone.pub) == S(*st.Get("phone"), "pubB64") && Str64(S(*st.Get("phone"), "pubB64")) == phone.pub, "base64url both ways");
    Expect(cr::B64(cr::Sha256(H(pr, "J"))) == S(pr, "joinHashB64"), "joinHash");
    Expect(cr::B64(ph::PairedJoin(helper, phone.pub)) == S(pr, "pairedJoinB64"), "the paired phone's own J");
    Expect(ph::PairedJoin(helper, "").empty(), "no phone, no J'");
    std::string junk;
    Expect(!cr::UnB64("ab=", &junk) && !cr::UnB64("a+b/", &junk), "padded or standard base64 is refused");

    std::map<std::string, std::pair<std::string, std::string>> keys;   // session -> kP2H, kH2P
    for (const json::Value& s : v.Get("sessions")->items) {
        const std::string name = S(s, "name");
        const json::Value &eP = *s.Get("phoneEphemeral"), &eH = *s.Get("helperEphemeral");
        const cr::KeyPair pe{H(eP, "d"), H(eP, "pub")}, he{H(eH, "d"), H(eH, "pub")};
        std::string ee, ee2, ss;
        Expect(cr::Ecdh(pe, he.pub, &ee) && ee == H(s, "ee"), name + ": ee is the big-endian X");
        Expect(cr::Ecdh(he, pe.pub, &ee2) && ee2 == ee, name + ": ee from the other side");
        Expect(cr::Ecdh(helper, phone.pub, &ss) && ss == H(s, "ss"), name + ": ss");
        const std::string okm = cr::Hkdf(ee + ss, H(s, "noncePhone") + H(s, "nonceHelper"), "melange-phone-v1", 64);
        Expect(okm == H(s, "kP2H") + H(s, "kH2P"), name + ": HKDF");
        keys[name] = {H(s, "kP2H"), H(s, "kH2P")};

        const bool first = name == "first-pairing";
        ph::Identity id{helper, {}, {}, 0};
        if (first) {
            id.pairSecret = H(pr, "secret");
            id.pairExpiresMs = 1000;
        } else {
            id.device = phone.pub;
        }
        const ph::Channel::Fixed fixed{he, H(s, "nonceHelper")};
        ph::Channel ch;
        std::string reply;
        bool paired = false;
        const auto r = ch.OnFrame(H(*s.Get("phoneHello"), "frame"), id, 500, &reply, &paired, &fixed);
        Expect(r == ph::Channel::Result::Hello && paired == first, name + ": the phone's hello is accepted");
        if (r != ph::Channel::Result::Hello) continue;
        Expect(reply.size() > 1 && reply[0] == 1, name + ": hello frame type");
        const json::Value got = P(reply.substr(1)), want = *s.Get("helperHello")->Get("json");
        for (const char* k : {"eph", "nonce", "confirm"}) Expect(S(got, k) == S(want, k), name + ": helper hello " + k);
        Expect(ch.ReceiveKey() == H(s, "kP2H") && ch.SendKey() == H(s, "kH2P"), name + ": channel keys");
        if (first) Expect(id.device == phone.pub && id.pairSecret.empty(), "pairing stores the device and spends the secret");

        uint64_t sealed = 0;
        for (const json::Value& f : s.Get("frames")->items) {
            const uint64_t counter = std::stoull(S(f, "counter"));
            std::string out;
            if (S(f, "dir") == "p2h") {
                Expect(ch.OnFrame(H(f, "frame"), id, 500, &out, &paired) == ph::Channel::Result::Message && out == S(f, "plaintext"), name + ": opens a phone frame");
                Expect(ch.OnFrame(H(f, "frame"), id, 500, &out, &paired) == ph::Channel::Result::Ignored, name + ": and drops its replay");
            } else {
                if (counter == sealed + 1) {
                    ++sealed;
                    Expect(ch.Seal(S(f, "plaintext")) == H(f, "frame"), name + ": seals the helper frame byte for byte");
                }
                std::string body;
                Expect(cr::Seal(H(s, "kH2P"), H(f, "iv"), H(f, "aad"), S(f, "plaintext"), &body) &&
                           std::string(1, 2) + H(f, "iv").substr(4) + body == H(f, "frame"),
                       name + ": AES-GCM of a helper frame");
            }
        }
    }
    for (const json::Value& f : v.Get("reject")->items) {
        const std::string frame = H(f, "frame"), why = S(f, "why");
        uint64_t n = 0;
        for (int i = 1; i <= 8; ++i) n = n << 8 | static_cast<unsigned char>(frame[static_cast<size_t>(i)]);
        const auto& k = keys[S(f, "session")];
        std::string out;
        const bool opens = n > std::stoull(S(f, "lastAccepted")) &&
                           cr::Open(S(f, "dir") == "p2h" ? k.first : k.second, std::string(4, '\0') + frame.substr(1, 8), std::string(1, 2),
                                    frame.substr(9), &out);
        Expect(!opens, "rejected: " + why);
    }

    // Table talk between two PCs: byte for byte with the JavaScript reference, and not openable turned round.
    if (const json::Value* c = v.Get("chat")) {
        const std::string key = H(*c, "pairKey"), data = S(*c, "data");
        std::string bytes, plain;
        Expect(cr::UnB64(data, &bytes) && ph::SealChat(key, bytes.substr(0, 12), S(*c, "from"), S(*c, "to"), S(*c, "plaintext")) == data,
               "chat: seals the vector byte for byte");
        Expect(ph::OpenChat(key, S(*c, "from"), S(*c, "to"), data, &plain) && plain == S(*c, "plaintext"), "chat: opens the vector");
        for (const json::Value& r : c->Get("reject")->items)
            Expect(!ph::OpenChat(key, S(r, "from"), S(r, "to"), S(r, "data"), &plain), "chat: rejected: " + S(r, "why"));
        std::string wrong = key;
        wrong[0] ^= 1;
        Expect(!ph::OpenChat(wrong, S(*c, "from"), S(*c, "to"), data, &plain), "chat: rejected: another pair's key");
    } else {
        Expect(false, "vectors.json has chat");
    }

    // Hellos that must not get in.
    const std::string hello = H(*v.Get("sessions")->items[0].Get("phoneHello"), "frame");
    std::string reply;
    bool paired = false;
    ph::Channel ch;
    ph::Identity none{helper, {}, {}, 0};
    Expect(ch.OnFrame(hello, none, 1, &reply, &paired) == ph::Channel::Result::Refused && Has(reply, "expired") && !ch.Up(), "no code issued: refused");
    ph::Identity late{helper, {}, H(pr, "secret"), 1000};
    Expect(ch.OnFrame(hello, late, 1000, &reply, &paired) == ph::Channel::Result::Refused && Has(reply, "expired"), "an expired code is refused");
    ph::Identity other{helper, {}, std::string(16, 'x'), 1000};
    Expect(ch.OnFrame(hello, other, 1, &reply, &paired) == ph::Channel::Result::Refused && other.device.empty(), "a wrong code is refused");
    ph::Identity unpaired{helper, {}, {}, 0};
    Expect(ch.OnFrame(H(*v.Get("sessions")->items[1].Get("phoneHello"), "frame"), unpaired, 1, &reply, &paired) == ph::Channel::Result::Refused &&
               Has(reply, "unpaired"),
           "an unknown phone");
    ph::Identity kept{helper, phone.pub, {}, 0};
    Expect(ch.OnFrame(hello, kept, 1, &reply, &paired) == ph::Channel::Result::Hello && !paired, "a paired phone that repeats `pair` gets in");
    // A party's door (protocol section 15): one secret takes any number of phones, as long as nobody keeps what the pairing wrote.
    ph::Channel door;
    std::string before;
    for (int n = 1; n <= 3; ++n) {
        cr::KeyPair device, eph;
        cr::Generate(&device), cr::Generate(&eph);
        const std::string nonce = cr::Random(16), mac = cr::Hmac(H(pr, "secret"), "melange-pair-v1" + device.pub + eph.pub + nonce);
        const std::string knock = std::string(1, 1) + jm::Obj().Int("v", 1).Str("device", cr::B64(device.pub)).Str("eph", cr::B64(eph.pub))
                                                          .Str("nonce", cr::B64(nonce)).Str("pair", cr::B64(mac)).End();
        ph::Identity at{helper, {}, H(pr, "secret"), 1000};
        Expect(door.OnFrame(knock, at, 500, &reply, &paired) == ph::Channel::Result::Hello && paired && at.device == device.pub,
               "door: phone " + std::to_string(n) + " gets in with the same secret");
        Expect(door.Up() && door.SendKey() != before, "door: and has keys of its own");
        before = door.SendKey();
        Expect(door.OnFrame(knock, at, 500, &reply, &paired) == ph::Channel::Result::Hello && !paired, "door: kept, the secret would be spent");
        ph::Identity shut{helper, {}, H(pr, "secret"), 1000};
        Expect(door.OnFrame(knock, shut, 1000, &reply, &paired) == ph::Channel::Result::Refused && Has(reply, "expired"), "door: not after its time");
    }
    const std::string v2 = std::string(1, 1) + R"({"v":2})";
    Expect(ch.OnFrame(v2, kept, 1, &reply, &paired) == ph::Channel::Result::Refused && Has(reply, "version"), "another version is named");
    for (const std::string& bad : {std::string(), std::string(1, 1), std::string(1, 1) + "{", std::string(1, 2) + "short", std::string(70000, 'x')})
        Expect(ch.OnFrame(bad, kept, 1, &reply, &paired) == ph::Channel::Result::Ignored, "junk is ignored");
    cr::KeyPair a;
    std::string shared;
    Expect(cr::Generate(&a) && !cr::Ecdh(a, std::string(1, 4) + std::string(64, 7), &shared), "a point off the curve is refused");
    std::string blob, plain;
    Expect(cr::Protect("secret", &blob) && !Has(blob, "secret") && cr::Unprotect(blob, &plain) && plain == "secret", "DPAPI round trip");
}

// ---------------------------------------------------------------- levels, puzzles, turns
const char* kPack =
    "{\"id\":\"p1\",\"fen\":\"8/8/8/8/8/8/4P3/4K2k w - - 0 1\",\"rating\":900,\"loss\":{\"e2e4\":0,\"e2e3\":2.5,\"e1d1\":6,\"e1f1\":11,"
    "\"e1d2\":19,\"e1f2\":55}}\n"
    "not json\n";

void TestLevels() {
    const std::pair<double, int> cases[] = {{0, 6}, {0.1, 5}, {3, 5}, {3.1, 4}, {7, 4}, {7.1, 3}, {12, 3}, {12.1, 2}, {20, 2}, {20.1, 1}, {49.9, 1}, {50, 0}, {100, 0}};
    for (const auto& [loss, level] : cases) Expect(ph::LevelFor(loss) == level, "level of loss " + std::to_string(loss));
    ph::Puzzle p;
    ph::Puzzles pack;
    pack.Load(kPack);
    Expect(pack.Size() == 1 && pack.Pick(&p) && p.id == "p1" && pack.Pick(&p), "a pack with one puzzle keeps giving it");
    Expect(p.loss.front().first == "e1d1" && p.loss.back().first == "e2e4", "moves are sorted, not best first");
    Expect(!ph::Puzzles::Parse(R"({"id":"x","fen":"f","loss":{}})", &p) && !ph::Puzzles::Parse(R"({"id":"x","fen":"f","loss":{"zz":1}})", &p),
           "bad puzzles are refused");
}

struct FakeGame : ph::GameApi {
    std::string state;
    std::string options =
        R"({"turn":"3:7","worm":2,"ready":true,"weapons":[{"id":"Bazooka","name":"Bazooka","ammo":-1,"targets":[5,6],"extra":"x"},{"id":7,"name":"Skip","ammo":1,"targets":[]},{"id":"Uzi","name":"Uzi","ammo":1,"targets":[5,6],"here":[6,9,"x"]},{"id":"Axe","name":"Axe","ammo":1,"targets":[5],"here":{}}]})";
    std::vector<std::string> calls;
    Command next{Status::Ok, true, "ok"};
    Status status = Status::Ok;
    Status State(json::Value* out) override {
        *out = P(state);
        return status;
    }
    int optionsAsked = 0;
    Status Options(const std::string&, json::Value* out) override {
        ++optionsAsked;
        *out = P(options);
        return Status::Ok;
    }
    std::string terrain = R"({"ready":false})";
    std::vector<std::string> asked;
    Status terrainStatus = Status::Ok;
    Status Terrain(const std::string& map, long long have, json::Value* out) override {
        asked.push_back(map + " " + std::to_string(have));
        *out = P(terrain);
        return terrainStatus;
    }
    // weapons.icons: the list, and the pictures that are asked for.
    Status weaponsStatus = Status::NoMentat;
    std::string weapons;
    std::map<std::string, std::string> pictures;
    std::vector<std::string> weaponCalls;
    Status Weapons(const std::string& params, json::Value* out) override {
        weaponCalls.push_back(params);
        if (weaponsStatus != Status::Ok) return weaponsStatus;
        const json::Value p = P(params);
        const json::Value* want = p.Get("want");
        if (!want) {
            *out = P(weapons);
            return Status::Ok;
        }
        jm::Arr icons;
        for (const json::Value& h : want->items)
            if (pictures.count(h.string)) icons.Raw(jm::Obj().Str("hash", h.string).Str("png", pictures[h.string]).End());
        *out = P(jm::Obj().Bool("ready", true).Raw("icons", icons.End()).End());
        return Status::Ok;
    }
    Command Order(const std::string& t, const std::string& d, const std::string& w, const std::string& g, const std::string& stops,
                  bool fire, const std::string& hide, const std::string& team) override {
        calls.push_back("order " + t + " " + d + " " + w + " " + g + (stops.empty() ? "" : " stops " + stops) + (fire ? "" : " move") +
                        (hide.empty() ? "" : " hide " + hide) + (team.empty() ? "" : " team " + team));
        return next;
    }
    bool oldMentat = false;   // answers level 0 with bad_level
    Command Answer(const std::string& t, int level) override {
        calls.push_back("answer " + t + " " + std::to_string(level));
        if (level == 0 && oldMentat) return {Status::Ok, false, "bad_level"};   // a Mentat from before "below zero"
        return next;
    }
};

// The last call the game had, or "(none)".
std::string LastCall(const FakeGame& g) { return g.calls.empty() ? std::string("(none)") : g.calls.back(); }
std::string Grid(const char* map, int rev, int from, const std::string& data, int cols = 6);
std::string Mentat(const std::string& turn, const char* phase, bool yours, int ms) {
    return jm::Obj().Int("v", 1).Str("turn", turn).Str("phase", phase).Bool("yours", yours).Int("msLeft", ms).Int("team", 1).Int("worm", 2)
        .Raw("order", "null").Raw("level", "null").Raw("result", "null").End();
}
const char* kSnapshot =
    R"({"available":true,"matchSerial":3,"match":{"inMatch":true,"attract":false,"waterLevel":12.5,"windSpeed":0.5,"windDir":1},"teams":[{"slot":0,"name":"A","colour":2,"active":true}],"worms":[{"slot":5,"team":0,"name":"Bob","active":false,"alive":true,"health":80,"pos":{"x":1.04,"y":2,"z":-3}}]})";

struct Rig {
    FakeGame game;
    ph::Puzzles pack;
    std::vector<std::string> out;
    uint64_t now = 100000;
    ph::Brain brain{game, pack, [this](const std::string& m) { out.push_back(m); }, [this] { return now; }};
    Rig() {
        pack.Load(kPack);
        game.state = Mentat("3:7", "ordering", true, 90000);
    }
    void Start() {
        brain.SetConnected(true);
        brain.OnGameState(P(kSnapshot));
        brain.Poll();
    }
    std::string Last(const std::string& type) {   // the last message of a type, "" when none
        for (auto it = out.rbegin(); it != out.rend(); ++it)
            if (S(P(*it), "type") == type) return *it;
        return {};
    }
    json::Value Send(const std::string& m) {
        out.clear();
        brain.OnPhone(m);
        return P(Last("ack"));
    }
};

void TestTurns() {
    {
        // Worms that move are told about some five times a second, and only then.
        Rig r;
        r.Start();
        auto moved = [&](const char* x, uint64_t after) {
            std::string s = kSnapshot;
            s.replace(s.find("1.04"), 4, x);
            r.now += after;
            r.out.clear();
            r.brain.OnGameState(P(s));
            return r.Last("state");
        };
        {
            // Whose turn it is comes from the match: every worm's slot is `active`.
            Rig t;
            t.Start();
            Expect(t.Last("state").find(R"("up":null)") != std::string::npos, "state: between turns no worm is up");
            std::string s = kSnapshot;
            s.replace(s.find(R"("windDir":1)"), 11, R"("windDir":1,"activeWorm":5)");
            t.now += 1000;
            t.brain.OnGameState(P(s));
            Expect(t.Last("state").find(R"("up":5)") != std::string::npos, "state: the worm whose turn it is");
        }
        Expect(!Has(moved("2.04", 200), "\"pos\":[1,"), "a moved worm is sent");
        Expect(moved("3.04", 100).empty(), "not sooner than the gap");
        Expect(Has(moved("3.04", 100), "\"pos\":[3,2,-3]"), "the held position follows");
        Expect(moved("3.04", 200).empty(), "a worm standing still is not news");
    }
    {
        Rig r;
        r.Start();
        const json::Value status = P(r.Last("status"));
        Expect(S(status, "game") == "match" && B(status, "controller"), "status: a match with a phone team");
        const std::string state = r.Last("state");
        Expect(Has(state, R"("pos":[1,2,-3],"hp":80)") && Has(state, R"("water":12.5)") && Has(state, R"("id":5,"team":0,"name":"Bob")") && Has(state, R"("yours":false)"), "state: " + state);
        Expect(N(P(r.Last("turn")), "msLeft") == 90000 && B(P(r.Last("turn")), "yours"), "turn");
        const std::string options = r.Last("options");
        Expect(Has(options, R"({"id":"Bazooka","name":"Bazooka","ammo":-1,"targets":[5,6]})") && !Has(options, "extra"), "options rebuilt: " + options);
        // The shots from where the worm stands: only listed targets, an empty Lua list as empty, and left out as it was.
        Expect(Has(options, R"({"id":"Uzi","name":"Uzi","ammo":1,"targets":[5,6],"here":[6]})") && Has(options, R"("targets":[5],"here":[]})"), "shots from here: " + options);
        {   // a game that goes on looking for shots a walk away: told as it finds them, read until it is done
            Rig w;
            const std::string start = R"({"turn":"3:7","worm":2,"ready":true,"finds":true,"stops":3,"weapons":[{"id":"Uzi","name":"Uzi","ammo":1,"targets":[5,6],"here":{})";
            w.game.options = start + R"(,"walk":[6,9],"walkLevel":[4,2],"none":{}}]})";
            w.Start();
            const std::string some = w.Last("options");
            Expect(Has(some, R"("here":[],"walk":[6],"walkLevel":[4],"none":[])") && B(P(some), "ready") && B(P(some), "finds") && !Has(some, "searched"),
                   "a shot after a walk, and the level it takes: " + some);
            w.game.options = start + R"(,"walk":[6],"walkLevel":[99],"none":[5]}],"searched":true})";
            w.now += 1100;
            w.brain.Poll();
            const std::string all = w.Last("options");
            Expect(Has(all, R"("walkLevel":[6],"none":[5])") && B(P(all), "searched"), "and then the rest: " + all);
            const int asked = w.game.optionsAsked;
            w.now += 5000;
            w.brain.Poll();
            Expect(w.game.optionsAsked == asked, "then it is not asked again");
        }
        const std::string puzzle = r.Last("puzzle");
        Expect(N(P(puzzle), "msLeft") == 60000 && S(P(puzzle), "puzzle") == "p1", "puzzle with the answer time: " + puzzle);
        bool leak = false;
        for (const auto& m : r.out) leak |= Has(m, "loss") || Has(m, "\"level\"") || Has(m, "best") || Has(m, "gave");
        Expect(!leak, "no grade before an answer");
        r.out.clear();
        r.brain.Poll();
        Expect(r.Last("puzzle").empty(), "one puzzle per turn");

        json::Value a = r.Send(R"({"type":"order","id":"o1","turn":"3:7","dest":[12.5,4,-30],"weapon":"Bazooka","target":5})");
        Expect(B(a, "ok") && r.game.calls.back() == R"(order 3:7 [12.5,4,-30] "Bazooka" 5)", "order: " + r.game.calls.back());
        const size_t calls = r.game.calls.size();
        a = r.Send(R"({"type":"order","id":"o1","turn":"3:7","dest":null,"weapon":"Bazooka","target":6})");
        Expect(B(a, "ok") && r.game.calls.size() == calls, "a repeated id: the same ack and no second effect");
        const std::pair<const char*, const char*> bad[] = {
            {R"({"type":"order","id":"o2","turn":"3:6","dest":null,"weapon":"Bazooka","target":5})", "stale_turn"},
            {R"J({"type":"order","id":"o3","turn":"3:7","dest":null,"weapon":"os.execute('x')","target":5})J", "bad_weapon"},
            {R"({"type":"order","id":"o4","turn":"3:7","dest":null,"weapon":"Bazooka","target":9})", "bad_target"},
            {R"({"type":"order","id":"o5","turn":"3:7","dest":[1,2],"weapon":"Bazooka","target":5})", "bad_request"},
            {R"({"type":"order","id":"o6","turn":"3:7","dest":["1",2,3],"weapon":"Bazooka","target":5})", "bad_request"},
            {R"({"type":"order","id":"o7","turn":"3:7","dest":null,"weapon":7,"target":5})", "bad_target"},
            {R"({"type":"answer","id":"o8","turn":"3:7","uci":"a1a8"})", "bad_move"},
        };
        for (const auto& [msg, code] : bad) {
            a = r.Send(msg);
            Expect(!B(a, "ok") && S(a, "code") == code && !S(a, "message").empty(), std::string("refused as ") + code + ": " + r.Last("ack"));
        }
        Expect(r.game.calls.size() == calls, "refused commands never reach the game");
        a = r.Send(R"({"type":"order","id":"o9","turn":"next","dest":null,"weapon":7,"target":null})");
        Expect(B(a, "ok") && r.game.calls.back() == "order next null 7 null", "an early order: " + r.game.calls.back());
        const size_t before = r.game.calls.size();
        r.Send(R"J({"type":"lua.eval","id":"x","code":"os.exit()"})J");
        Expect(r.out.empty() && r.game.calls.size() == before, "an unknown command does nothing");

        a = r.Send(R"({"type":"answer","id":"a1","turn":"3:7","uci":"e2e3"})");
        Expect(B(a, "ok") && r.game.calls.back() == "answer 3:7 5", "answer graded to a level");
        Expect(N(P(r.Last("graded")), "level") == 5, "graded after the answer");
        Expect(S(P(r.Last("graded")), "best") == "e2e4" && N(P(r.Last("graded")), "gave") == 3 && Has(r.Last("graded"), "\"best\""),
               "the best move and the points given up (2.5 rounds to 3), only now: " + r.Last("graded"));
        a = r.Send(R"({"type":"answer","id":"a2","turn":"3:7","uci":"e2e4"})");
        Expect(S(a, "code") == "duplicate" && r.Last("graded").empty(), "one answer per turn");
        r.out.clear();
        r.brain.OnPhone(R"({"type":"sync","app":"1"})");
        Expect(!r.Last("status").empty() && !r.Last("state").empty() && !r.Last("turn").empty() && !r.Last("options").empty() &&
                   !r.Last("graded").empty() && r.Last("puzzle").empty(),
               "sync after an answer: everything but the puzzle");
        r.brain.OnRemoteEvent(P(R"({"kind":"result","turn":"3:7","level":5,"arrived":true,"fired":false,"weapon":"Bazooka","reason":"no line of fire"})"));
        Expect(S(P(r.Last("result")), "reason") == "no line of fire" && B(P(r.Last("result")), "arrived"), "result forwarded");
        r.brain.OnRemoteEvent(P(R"({"kind":"result","turn":"3:7","level":5,"arrived":false,"fired":true,"weapon":"Bazooka","target":6,"closer":true,"asked":{"weapon":"Axe","target":5,"x":1},"why":"reach","reason":"fallback_shot"})"));
        Expect(Has(r.Last("result"), R"("target":6,"closer":true,"asked":{"weapon":"Axe","target":5},"why":"reach")"), "what was used instead: " + r.Last("result"));
    }
    {
        Rig r;
        r.Start();
        const std::string first = r.Last("puzzle");
        r.brain.SetConnected(false);
        r.brain.SetConnected(true);
        r.brain.OnGameState(P(kSnapshot));
        r.out.clear();
        r.brain.Poll();
        Expect(r.Last("puzzle").substr(0, first.rfind(",\"msLeft\"")) == first.substr(0, first.rfind(",\"msLeft\"")),
               "a lost connection buys no second puzzle, only the same one again: " + r.Last("puzzle"));
        r.now += 66600;
        const json::Value a = r.Send(R"({"type":"answer","id":"late","turn":"3:7","uci":"e2e4"})");
        Expect(S(a, "code") == "too_late" && r.game.calls.empty(), "too late");
    }
    {
        Rig r;
        r.game.state = Mentat("3:7", "ordering", true, 28000);
        r.Start();
        Expect(r.Last("puzzle").empty(), "no puzzle without time to think");
        r.game.state = Mentat("3:8", "waiting", false, 120000);
        r.out.clear();
        r.brain.Poll();
        Expect(!r.Last("turn").empty() && r.Last("puzzle").empty(), "no puzzle on another team's turn");
        json::Value a = r.Send(R"({"type":"answer","id":"n","turn":"3:8","uci":"e2e4"})");
        Expect(S(a, "code") == "not_your_turn", "not your turn");
        r.game.state = Mentat("3:9", "ordering", true, 90000);
        r.game.next = {ph::GameApi::Status::Ok, false, "too_late"};
        r.brain.Poll();
        a = r.Send(R"({"type":"answer","id":"g","turn":"3:9","uci":"e2e4"})");
        Expect(S(a, "code") == "too_late" && r.Last("graded").empty(), "no grade when the game refuses");
        r.game.status = ph::GameApi::Status::NoMentat;
        r.out.clear();
        r.brain.Poll();
        Expect(r.brain.MentatMissing() && !B(P(r.Last("status")), "controller"), "no Mentat: no controller");
        r.brain.OnGameState(P(R"({"matchSerial":3,"match":{"inMatch":false}})"));
        Expect(S(P(r.Last("status")), "game") == "menu", "back in the menu");
    }
    {
        // Another team's turn: the game gives no options then, so the last ones are kept for an order for "next".
        Rig r;
        r.Start();
        const std::string mine = r.Last("options");
        r.game.state = Mentat("3:8", "waiting", false, 120000);
        r.game.options = R"({"turn":"3:8","ready":false,"weapons":{},"code":"not_your_turn"})";
        r.out.clear();
        r.brain.Poll();
        Expect(r.Last("options").empty(), "no options message on another team's turn");
        r.brain.OnPhone(R"({"type":"sync","app":"1"})");
        Expect(r.Last("options") == mine, "sync sends the kept options");
        const json::Value a = r.Send(R"({"type":"order","id":"n1","turn":"next","dest":null,"weapon":"Bazooka","target":6})");
        Expect(B(a, "ok") && r.game.calls.back() == R"(order next null "Bazooka" 6)", "an order for the next turn from the kept weapons");
    }
    {
        // Stops and a move only, only for a game whose options name them; what the walk brought in goes on rebuilt.
        const std::string stops = R"({"type":"order","id":"s1","turn":"3:7","dest":null,"weapon":"Bazooka","target":5,"stops":[[1,2,3],[4,5,6]]})";
        const std::string move = R"({"type":"order","id":"s2","turn":"3:7","dest":null,"weapon":null,"target":null,"fire":false,"stops":[[7,8,9]]})";
        Rig old;
        old.Start();
        Expect(!Has(old.Last("options"), "stops"), "an older game offers no stops");
        for (const std::string& m : {stops, move}) Expect(S(old.Send(m), "code") == "bad_request", "and takes neither: " + old.Last("ack"));
        Expect(old.game.calls.empty(), "nothing reaches it");

        Rig r;
        r.game.options.insert(1, R"("stops":3,)");
        r.Start();
        Expect(N(P(r.Last("options")), "stops") == 3, "the options say how many stops: " + r.Last("options"));
        const json::Value first = r.Send(stops);   // on its own: the message below reads what it sent
        Expect(B(first, "ok") && r.game.calls.back() == R"(order 3:7 null "Bazooka" 5 stops [[1,2,3],[4,5,6]])", "stops: " + r.game.calls.back());
        const json::Value second = r.Send(move);
        Expect(B(second, "ok") && r.game.calls.back() == "order 3:7 null null null stops [[7,8,9]] move", "move only: " + r.game.calls.back());
        const size_t calls = r.game.calls.size();
        for (const char* bad : {R"({"type":"order","id":"b1","turn":"3:7","dest":null,"fire":false})",
                                R"({"type":"order","id":"b2","turn":"3:7","dest":null,"fire":false,"stops":[]})",
                                R"({"type":"order","id":"b3","turn":"3:7","dest":null,"fire":false,"stops":[[1,2]]})",
                                R"({"type":"order","id":"b4","turn":"3:7","dest":null,"fire":false,"stops":[[1,2,3],[1,2,3],[1,2,3],[1,2,3]]})",
                                R"({"type":"order","id":"b5","turn":"3:7","dest":null,"fire":false,"stops":"here"})"})
            Expect(S(r.Send(bad), "code") == "bad_request", std::string("refused: ") + bad);
        Expect(r.game.calls.size() == calls, "bad stops never reach the game");
        r.brain.OnRemoteEvent(P(R"({"kind":"result","turn":"3:7","level":5,"arrived":false,"fired":false,"reason":"unreachable","move":true,"stops":[true,false],"crates":1,"health":25,"gained":[{"id":"kWeaponDynamite","name":"Dynamite","count":1,"secret":"x"}],"contents":"x"})"));
        const std::string got = r.Last("result");
        Expect(Has(got, R"("move":true)") && Has(got, R"("stops":[true,false])") && Has(got, R"("crates":1)") && Has(got, R"("health":25)") &&
                   Has(got, R"("gained":[{"id":"kWeaponDynamite","name":"Dynamite","count":1}])") && !Has(got, "secret") && !Has(got, "contents"),
               "result rebuilt: " + got);
    }
    {
        // The map's rings: each level's walk limit and a weapon's one blast go on in whole units; what makes no sense is left out.
        Rig r;
        r.game.options = R"({"turn":"3:7","worm":2,"ready":true,"stops":3,"reach":[250,400.7,550,700,850,1000],"weapons":[)"
                         R"({"id":"Gren","name":"Grenade","ammo":2,"targets":[5],"blast":60.4},{"id":"Uzi","name":"Uzi","ammo":1,"targets":[5],"blast":-3},)"
                         R"({"id":"Nuke","name":"Nuke","ammo":1,"targets":[5],"blast":99999},{"id":"Odd","name":"Odd","ammo":1,"targets":[5],"blast":"60"}]})";
        r.Start();
        const std::string got = r.Last("options");
        Expect(Has(got, R"("reach":[250,400,550,700,850,1000])") && Has(got, R"({"id":"Gren","name":"Grenade","ammo":2,"targets":[5],"blast":60})"), "rings: " + got);
        Expect(Has(got, R"({"id":"Uzi","name":"Uzi","ammo":1,"targets":[5]})") && Has(got, R"({"id":"Nuke","name":"Nuke","ammo":1,"targets":[5]})") &&
                   Has(got, R"({"id":"Odd","name":"Odd","ammo":1,"targets":[5]})"), "no blast that makes no sense: " + got);
        for (const char* reach : {R"([250,400])", R"([250,400,550,700,850,"x"])", R"([250,400,550,700,850,-1])", R"([1,2,3,4,5,6,7])", R"("far")"}) {
            Rig w;
            w.game.options = std::string(R"({"turn":"3:7","worm":2,"ready":true,"reach":)") + reach + R"(,"weapons":[{"id":"Gren","name":"Grenade","ammo":2,"targets":[5]}]})";
            w.Start();
            Expect(!w.Last("options").empty() && !Has(w.Last("options"), "reach"), std::string("all six or none: ") + reach);
        }
        Rig old;
        old.Start();
        Expect(!Has(old.Last("options"), "reach") && !Has(old.Last("options"), "blast"), "an older game: no rings");
    }
    {
        // "Then hide here": a point after the shot, for a game that says it takes one; and whether the worm got there.
        const std::string hide = R"({"type":"order","id":"h1","turn":"3:7","dest":null,"weapon":"Bazooka","target":5,"stops":[[1,2,3]],"hide":[7,8.5,9]})";
        Rig old;   // an older game says nothing of it: the point stays behind, and the order is played as before
        old.game.options.insert(1, R"("stops":3,)");
        old.Start();
        Expect(!Has(old.Last("options"), "hide"), "an older game offers no hiding place");
        Expect(B(old.Send(hide), "ok") && LastCall(old.game) == R"(order 3:7 null "Bazooka" 5 stops [[1,2,3]])", "and never gets one: " + LastCall(old.game));

        Rig r;
        r.game.options.insert(1, R"("stops":3,"hide":true,)");
        r.Start();
        Expect(B(P(r.Last("options")), "hide"), "the options say it: " + r.Last("options"));
        Expect(B(r.Send(hide), "ok") && LastCall(r.game) == R"(order 3:7 null "Bazooka" 5 stops [[1,2,3]] hide [7,8.5,9])", "hide: " + LastCall(r.game));
        const std::string move = R"({"type":"order","id":"h2","turn":"3:7","dest":null,"weapon":null,"target":null,"fire":false,"stops":[[7,8,9]],"hide":[1,2,3]})";
        Expect(B(r.Send(move), "ok") && LastCall(r.game) == "order 3:7 null null null stops [[7,8,9]] move", "a move only has no shot to hide after: " + LastCall(r.game));
        const size_t calls = r.game.calls.size();
        for (const char* bad : {R"({"type":"order","id":"h3","turn":"3:7","dest":null,"weapon":"Bazooka","target":5,"hide":[1,2]})",
                                R"({"type":"order","id":"h4","turn":"3:7","dest":null,"weapon":"Bazooka","target":5,"hide":"there"})"})
            Expect(S(r.Send(bad), "code") == "bad_request", std::string("refused: ") + bad);
        Expect(r.game.calls.size() == calls, "a bad hiding place never reaches the game");
        r.brain.OnRemoteEvent(P(R"({"kind":"result","turn":"3:7","level":5,"arrived":true,"fired":true,"weapon":"Bazooka","reason":"ok","hid":false})"));
        Expect(Has(r.Last("result"), R"("hid":false)"), "the result says whether it got there: " + r.Last("result"));
        r.brain.OnRemoteEvent(P(R"({"kind":"result","turn":"3:7","level":5,"arrived":true,"fired":true,"weapon":"Bazooka","reason":"ok","hid":"yes"})"));
        Expect(!Has(r.Last("result"), "hid"), "only as true or false: " + r.Last("result"));
    }
    {
        // A short turn: the worm's share is half of it, as Mentat has it. The team colour shown is the alliance's.
        Rig r;
        r.game.state = Mentat("3:7", "ordering", true, 30000);
        r.brain.SetConnected(true);
        r.brain.OnGameState(P(R"({"matchSerial":3,"match":{"inMatch":true,"turnMs":30000},"teams":[{"slot":0,"name":"A","colour":7,"alliance":2,"active":true}],"worms":[]})"));
        r.brain.Poll();
        Expect(N(P(r.Last("puzzle")), "msLeft") == 10000, "a short turn still has a puzzle: " + r.Last("puzzle"));
        Expect(Has(r.Last("state"), R"("colour":2)"), "colour from the alliance: " + r.Last("state"));
    }
}

// Game calls held back, as a busy game holds them: run when the test says.
struct Held {
    std::deque<std::pair<ph::Brain::Work, bool>> work;
    void Install(ph::Brain& b) {
        b.SetExecutor([this](ph::Brain::Work w, bool command) { work.emplace_back(std::move(w), command); });
    }
    void Run() {
        while (!work.empty()) {
            auto w = std::move(work.front().first);
            work.pop_front();
            if (auto done = w()) done();
        }
    }
};

// Deadline and delivery (protocol section 4).
void TestDeadline() {
    auto answer = [](Rig& r, const std::string& id, long long ago) {   // ago < 0: no tap time
        return R"({"type":"answer","id":")" + id + R"(","turn":"3:7","uci":"e2e4")" +
               (ago < 0 ? std::string() : ",\"at\":" + std::to_string(static_cast<long long>(r.now) - ago)) + "}";
    };
    {
        Rig r;
        r.Start();
        r.out.clear();
        r.brain.OnPhone(R"({"type":"ping","t":1700000000123})");
        Expect(N(P(r.Last("pong")), "t") == 1700000000123.0 && N(P(r.Last("pong")), "pc") == static_cast<double>(r.now), "pong: " + r.Last("pong"));
    }
    // Mentat stops with 25 s left: 90 s were left at the start, so the stop is 65 s on. `past`: how long after it the
    // answer arrives; `ago`: how long before arriving the phone says it was tapped.
    const struct { int past; long long ago; bool ok; const char* what; } cases[] = {
        {1400, -1, true, "no tap time: 1.4 s past the stop is let through"},
        {1600, -1, false, "no tap time: 1.6 s past is late"},
        {2500, 2500, true, "tapped at the stop, arrived 2.5 s later"},
        {2500, 1500, false, "tapped 1 s after the stop: late, though soon to arrive"},
        {2900, 60000, true, "a phone that claims long ago is believed for 3 s"},
        {3100, 3100, false, "arrived more than 3 s after the stop: the game has gone, whatever the phone says"},
        {2000, -5000000, false, "a tap in the future counts as now"},
    };
    for (const auto& c : cases) {
        Rig r;
        r.Start();
        r.now += 65000 + c.past;
        std::string msg = answer(r, "t", c.ago);
        if (c.ago == -5000000) msg.insert(msg.size() - 1, ",\"at\":" + std::to_string(static_cast<long long>(r.now) + 5000000));
        const json::Value a = r.Send(msg);
        Expect(B(a, "ok") == c.ok && S(a, "code") == (c.ok ? "ok" : "too_late") && r.game.calls.size() == (c.ok ? 1u : 0u), c.what);
    }
    {
        // A busy game: the ack does not wait for it, a repeat makes no second call, and the grade follows.
        Rig r;
        r.Start();
        Held held;
        held.Install(r.brain);
        const json::Value a = r.Send(answer(r, "a", 0));
        Expect(B(a, "ok") && r.game.calls.empty() && r.Last("graded").empty() && held.work.size() == 1 && held.work[0].second,
               "acked before the game has heard");
        r.brain.OnPhone(answer(r, "a", 0));
        r.brain.Poll();
        Expect(std::count_if(held.work.begin(), held.work.end(), [](const auto& w) { return w.second; }) == 1, "one call, however often asked");
        r.out.clear();
        held.Run();
        Expect(r.game.calls.size() == 1 && r.game.calls[0] == "answer 3:7 6" && N(P(r.Last("graded")), "level") == 6, "then graded");
    }
    {
        // Below zero: a move that gives away half the winning chances or more is level 0.
        Rig r;
        r.Start();
        Expect(B(r.Send(R"({"type":"answer","id":"z","turn":"3:7","uci":"e1f2"})"), "ok") && r.game.calls.size() == 1 && r.game.calls[0] == "answer 3:7 0" &&
                   N(P(r.Last("graded")), "level") == 0,
               "below zero is sent to the game and graded as 0");
    }
    {
        // A Mentat that does not know level 0: level 1 goes instead, once, and the phone hears level 1.
        Rig r;
        r.Start();
        r.game.oldMentat = true;
        Expect(B(r.Send(R"({"type":"answer","id":"z","turn":"3:7","uci":"e1f2"})"), "ok") && r.game.calls.size() == 2 && r.game.calls[0] == "answer 3:7 0" &&
                   r.game.calls[1] == "answer 3:7 1" && N(P(r.Last("graded")), "level") == 1,
               "bad_level on 0: level 1 is given instead");
        r.brain.Poll();
        Expect(r.game.calls.size() == 2, "and nothing is sent again");
    }
    {
        // A call without a reply is made again; Mentat takes the same level twice as one.
        Rig r;
        r.Start();
        r.game.next = {ph::GameApi::Status::Unreachable, false, ""};
        Expect(B(r.Send(answer(r, "a", 0)), "ok") && r.game.calls.size() == 1 && r.Last("graded").empty(), "no reply: nothing is graded");
        r.now += 1000;
        r.brain.Poll();
        Expect(r.game.calls.size() == 2 && r.game.calls[1] == r.game.calls[0], "the same call again");
        r.game.next = {ph::GameApi::Status::Ok, true, "duplicate"};
        r.out.clear();
        r.now += 1000;
        r.brain.Poll();
        Expect(N(P(r.Last("graded")), "level") == 6 && r.Last("ack").empty(), "a duplicate of our own is a yes");
        r.brain.Poll();
        Expect(r.game.calls.size() == 3, "and it is not sent again");
    }
    {
        // The game stops waiting before it can be reached: the ack is taken back.
        Rig r;
        r.Start();
        r.game.next = {ph::GameApi::Status::Unreachable, false, ""};
        r.Send(answer(r, "a", 0));
        r.now += 71000;   // 19 s left: Mentat's extra 4 s are over too
        r.game.state = Mentat("3:7", "ordering", true, 19000);
        r.out.clear();
        r.brain.Poll();
        const json::Value back = P(r.Last("ack"));
        Expect(S(back, "re") == "a" && !B(back, "ok") && S(back, "code") == "too_late", "the ack is taken back: " + r.Last("ack"));
        r.brain.OnPhone(answer(r, "a", 0));
        Expect(S(P(r.Last("ack")), "code") == "too_late", "and stays taken back");
    }
    {
        // An order that the game is slow with is acked with its reply, and goes before a later answer.
        Rig r;
        r.Start();
        Held held;
        held.Install(r.brain);
        r.out.clear();
        r.brain.OnPhone(R"({"type":"order","id":"o","turn":"3:7","dest":null,"weapon":"Bazooka","target":5})");
        r.brain.OnPhone(R"({"type":"order","id":"o","turn":"3:7","dest":null,"weapon":"Bazooka","target":5})");
        r.brain.OnPhone(answer(r, "a", 0));
        Expect(r.Last("ack").find(R"("re":"a")") != std::string::npos && held.work.size() == 2, "the answer is acked; the order waits for the game");
        held.Run();
        Expect(r.game.calls.size() == 2 && r.game.calls[0].rfind("order ", 0) == 0 && r.game.calls[1].rfind("answer ", 0) == 0, "order first");
    }
}

// A 6 x 2 grid (8 characters of base64 a row) as mod.mentat.terrain gives it.
std::string Grid(const char* map, int rev, int from, const std::string& data, int cols) {
    jm::Obj o;
    o.Bool("ready", true).Str("map", map).Int("rev", rev).Int("cols", cols).Int("rows", 2).Raw("cell", "10.5").Int("x0", -5).Int("z0", 0).Int("base", -61).Raw("step", "1.5");
    if (!data.empty()) o.Int("from", from).Str("data", data);
    return o.End();
}

// Shells, mines, crates and explosions on the phone's map.
void TestThings() {
    Rig r;
    r.Start();
    auto entities = [&](const std::string& json) {
        r.now += 200;
        r.out.clear();
        r.brain.OnEntities(P(json));
        return r.Last("things");
    };
    Expect(entities("[]").empty(), "nothing there is not news");
    const std::string list =
        R"([{"handle":9,"kind":"Crate","type":"CrateLogicEntity","label":"","pos":{"x":1.4,"y":50,"z":-2},"contents":"kWeaponSheep"},)"
        R"({"handle":10,"kind":"Projectile","label":"Bazooka","pos":{"x":0,"y":50,"z":0},"vel":{"x":9,"y":9,"z":9},"at":{"x":100,"y":80,"z":7},"fuse":3000},)"
        R"({"handle":11,"kind":"Projectile","label":"Landmine","pos":{"x":5,"y":40,"z":5},"at":{"x":5,"y":40,"z":5}},)"
        R"({"handle":12,"kind":"Projectile","label":"Grenade","pos":{"x":5,"y":40,"z":5}},)"
        R"({"handle":13,"kind":"Projectile","label":"Grenade","pos":{"x":5,"y":40,"z":5},"at":{"x":5,"y":-30,"z":5}},)"
        R"({"handle":14,"kind":"Barrel","pos":{"x":1,"y":50,"z":1}},{"handle":15,"kind":"Other","pos":{"x":1,"y":50,"z":1}}])";
    const std::string got = entities(list);
    Expect(got == R"({"type":"things","items":[{"id":9,"kind":"crate","pos":[1,50,-2]},{"id":10,"kind":"shot","pos":[100,80,7]},{"id":11,"kind":"mine","pos":[5,40,5]}]})",
           "kind, id and place only; where a shell is now; nothing sunk or unseen: " + got);
    Expect(entities(list).empty(), "unchanged, not sent again");
    r.out.clear();
    r.brain.OnPhone(R"({"type":"sync","app":"1"})");
    Expect(r.Last("things") == got, "sync sends what is there");
    Expect(entities("[]") == R"({"type":"things","items":[]})", "gone");

    auto booms = [&](const std::string& json) {
        r.out.clear();
        r.brain.OnExplosions(P(json));
        return r.out;
    };
    const auto one = booms(R"([{"n":1,"pos":{"x":10.4,"y":20,"z":30},"radius":75.6}])");
    Expect(one.size() == 1 && one[0] == R"({"type":"boom","pos":[10,20,30],"radius":76})", "an explosion");
    Expect(booms(R"([{"n":1,"pos":{"x":10,"y":20,"z":30},"radius":75},{"n":2,"pos":{"x":1,"y":2,"z":3},"radius":10}])").size() == 1,
           "a push that repeats one sends only the new");
    std::string many = "[";
    for (int i = 3; i < 30; ++i) many += std::string(i > 3 ? "," : "") + "{\"n\":" + std::to_string(i) + ",\"pos\":{\"x\":1,\"y\":2,\"z\":3},\"radius\":5}";
    Expect(booms(many + "]").size() == 6, "no more than eight a second");
    r.brain.OnGameState(P(R"({"matchSerial":3,"match":{"inMatch":false}})"));
    Expect(booms(R"([{"n":99,"pos":{"x":1,"y":2,"z":3},"radius":5}])").empty(), "none outside a match");
}

// "Your turn": the relay is told once for each turn of the phone's own.
void TestNotify() {
    Rig r;
    int told = 0;
    bool relayUp = true;
    r.brain.SetNotify([&] {
        if (relayUp) ++told;
        return relayUp;
    });
    r.Start();
    auto state = [&](const char* turn, const char* phase, bool yours) {
        r.game.state = Mentat(turn, phase, yours, 60000);
        r.now += 500;
        r.brain.Poll();
    };
    told = 0;
    state("7:1", "waiting", true);
    Expect(told == 0, "not before the turn can be played");
    state("7:1", "ordering", true);
    state("7:1", "ordering", true);
    Expect(told == 1, "once: " + std::to_string(told));
    state("7:1", "acting", true);
    state("7:2", "ordering", false);
    Expect(told == 1, "not for another team's turn");
    state("7:3", "ordering", true);
    Expect(told == 2, "again for the next");
    relayUp = false;
    state("7:5", "ordering", true);
    Expect(told == 2, "the relay is down: nothing left");
    relayUp = true;
    state("7:5", "ordering", true);
    Expect(told == 3, "told once the relay is back, the same turn: " + std::to_string(told));
    state("7:5", "ordering", true);
    Expect(told == 3, "and only once");
}

// The game link drops and comes back within the same turn: the phone dropped its puzzle (game "closed"), so it is
// sent again, and the grade once there is one; never a second puzzle.
void TestReconnectRound() {
    Rig r;
    r.Start();
    const std::string first = r.Last("puzzle");
    Expect(!first.empty(), "a puzzle");
    r.brain.SetConnected(false);
    r.out.clear();
    r.brain.SetConnected(true);
    r.brain.OnGameState(P(kSnapshot));
    r.now += 500;
    r.brain.Poll();
    const std::string again = r.Last("puzzle");
    Expect(S(P(again), "puzzle") == S(P(first), "puzzle") && S(P(again), "turn") == "3:7", "the same puzzle again: " + again);
    r.out.clear();
    r.now += 500;
    r.brain.Poll();
    Expect(r.Last("puzzle").empty(), "once");

    r.game.state = jm::Obj().Int("v", 1).Str("turn", "3:7").Str("phase", "ordering").Bool("yours", true).Int("msLeft", 80000).Int("team", 1)
                       .Int("worm", 2).Raw("order", "null").Int("level", 4).Raw("result", "null").End();
    r.now += 500;
    r.brain.Poll();
    Expect(N(P(r.Last("graded")), "level") == 4, "graded");
    r.brain.SetConnected(false);
    r.out.clear();
    r.brain.SetConnected(true);
    r.brain.OnGameState(P(kSnapshot));
    r.now += 500;
    r.brain.Poll();
    Expect(N(P(r.Last("graded")), "level") == 4 && r.Last("puzzle").empty(), "the grade again, and no puzzle");
    Expect(!Has(r.Last("graded"), "best") && !Has(r.Last("graded"), "gave"), "a level the game settled with no answer reveals no best move");
}

// `best` and `gave` go only with a level the phone's own answer earned: never with one the game settled after refusing it.
void TestGradedRevealsOnlyTheAnswer() {
    auto settled = [](int level) {
        return jm::Obj().Int("v", 1).Str("turn", "3:7").Str("phase", "ordering").Bool("yours", true).Int("msLeft", 60000).Int("team", 1)
            .Int("worm", 2).Raw("order", "null").Int("level", level).Raw("result", "null").End();
    };
    const std::string answer = R"({"type":"answer","id":"a","turn":"3:7","uci":"e2e3"})";
    {
        Rig r;   // the game refuses the answer, then settles a level of its own
        r.Start();
        r.game.next = {ph::GameApi::Status::Ok, false, "too_late"};
        Expect(S(r.Send(answer), "code") == "too_late" && r.Last("graded").empty(), "refused");
        r.game.state = settled(1);
        r.out.clear();
        r.now += 500;
        r.brain.Poll();
        const std::string g = r.Last("graded");
        Expect(N(P(g), "level") == 1 && !Has(g, "best") && !Has(g, "gave"), "the game's own level reveals nothing: " + g);
    }
    {
        Rig r;   // the game settles another level while the answer is on its way
        r.Start();
        r.game.next = {ph::GameApi::Status::Unreachable, false, ""};
        r.Send(answer);
        r.game.state = settled(2);
        r.out.clear();
        r.now += 500;
        r.brain.Poll();
        const std::string g = r.Last("graded");
        Expect(S(P(r.Last("ack")), "code") == "too_late" && N(P(g), "level") == 2 && !Has(g, "best") && !Has(g, "gave"),
               "another level, nothing revealed: " + g);
    }
    {
        Rig r;   // given up on (the game stopped waiting), then the game's default
        r.Start();
        r.game.next = {ph::GameApi::Status::Unreachable, false, ""};
        r.Send(answer);
        r.now += 71000;
        r.game.state = Mentat("3:7", "ordering", true, 19000);
        r.brain.Poll();
        Expect(S(P(r.Last("ack")), "code") == "too_late", "given up");
        r.game.state = settled(1);
        r.out.clear();
        r.now += 500;
        r.brain.Poll();
        const std::string g = r.Last("graded");
        Expect(N(P(g), "level") == 1 && !Has(g, "best") && !Has(g, "gave"), "the default reveals nothing: " + g);
    }
    {
        Rig r;   // a Mentat from before level 0 takes level 1 for the answer: still the answer's, so it is revealed
        r.Start();
        r.game.oldMentat = true;
        r.Send(R"({"type":"answer","id":"z","turn":"3:7","uci":"e1f2"})");
        const std::string g = r.Last("graded");
        Expect(N(P(g), "level") == 1 && S(P(g), "best") == "e2e4" && N(P(g), "gave") == 55, "bad_level -> 1 keeps the reveal: " + g);
    }
    {
        Rig r;   // a result with no level is level 1, never below zero
        r.Start();
        r.brain.OnRemoteEvent(P(R"({"kind":"result","turn":"3:7","arrived":true,"fired":false,"weapon":"Bazooka","reason":"x"})"));
        Expect(N(P(r.Last("result")), "level") == 1, "no level: 1: " + r.Last("result"));
    }
}

// Warm-up puzzles (protocol section 7): practice from the same pack, outside any match.
void TestWarmups() {
    const char* two =
        "{\"id\":\"w1\",\"fen\":\"8/8/8/8/8/8/4P3/4K2k w - - 0 1\",\"loss\":{\"e2e4\":0,\"e2e3\":2.5,\"e1f2\":55}}\n"
        "{\"id\":\"w2\",\"fen\":\"8/8/8/8/8/8/4P3/4K2k w - - 0 1\",\"loss\":{\"e2e4\":0,\"e2e3\":2.5,\"e1f2\":55}}\n";
    {
        ph::Puzzles pack;
        pack.Load(two);
        ph::Puzzle a, b, m1, m2;
        Expect(pack.Pick(&a, true) && pack.Pick(&b, true) && a.id != b.id, "warm-ups walk through the pack");
        Expect(pack.Pick(&m1) && pack.Pick(&m2) && m1.id != m2.id, "and use up none of the match's puzzles");
        Expect(a.Best().first == "e2e4" && a.Best().second == 0, "the best move is the 0-loss one");
    }
    {
        // A real-sized pack is split for good: a warm-up (whose best move is shown) is never a puzzle a match asks.
        std::string text;
        size_t warmIds = 0;
        for (int i = 0; i < 100; ++i) {
            const std::string id = "q" + std::to_string(i);
            warmIds += ph::Puzzles::WarmupId(id);
            text += "{\"id\":\"" + id + "\",\"fen\":\"8/8/8/8/8/8/4P3/4K2k w - - 0 1\",\"loss\":{\"e2e4\":0}}\n";
        }
        Expect(warmIds >= 10 && warmIds <= 35, "about 1 in 5 for warm-ups: " + std::to_string(warmIds));
        ph::Puzzles pack;
        pack.Load(text);
        std::set<std::string> warm, match;
        ph::Puzzle p;
        for (int i = 0; i < 300; ++i) {
            if (pack.Pick(&p, true)) warm.insert(p.id);
            if (pack.Pick(&p)) match.insert(p.id);
        }
        bool apart = true;
        for (const auto& id : warm) apart &= !match.count(id) && ph::Puzzles::WarmupId(id);
        Expect(apart && warm.size() == warmIds && match.size() == 100 - warmIds,
               "the shares never meet, and each is used whole: " + std::to_string(warm.size()) + "/" + std::to_string(match.size()));
        Expect(ph::Puzzles::WarmupId("q1") == ph::Puzzles::WarmupId(std::string("q") + "1"), "the share is the id's, not the run's");
    }
    {
        Rig r;   // not in a match at all: no game, no turn
        r.pack.Load(two);
        json::Value a = r.Send(R"({"type":"warmup","id":"w-1"})");
        Expect(B(a, "ok") && S(a, "code") == "ok", "a warm-up needs no match: " + r.Last("ack"));
        const std::string w = r.Last("warmup");
        Expect(S(P(w), "re") == "w-1" && !S(P(w), "fen").empty() && !Has(w, "loss") && !Has(w, "best") && Has(w, "\"e2e3\""), "the puzzle, and nothing graded: " + w);
        const std::string id = S(P(w), "puzzle");
        a = r.Send(R"({"type":"warmup","id":"w-1"})");
        Expect(B(a, "ok") && r.Last("warmup") == w, "sent again: the same ack and the same puzzle, for a reply that was lost: " + r.Last("warmup"));
        a = r.Send(R"({"type":"warmup","id":"w-2"})");
        Expect(!B(a, "ok") && S(a, "code") == "too_soon" && r.Last("warmup").empty(), "rate-limited: " + r.Last("ack"));
        r.now += 2100;
        a = r.Send(R"({"type":"warmup","id":"w-3"})");
        Expect(B(a, "ok"), "and again after two seconds");
        const std::string id3 = S(P(r.Last("warmup")), "puzzle");
        a = r.Send(R"({"type":"warmup.answer","id":"x1","puzzle":"nope","uci":"e2e4"})");
        Expect(!B(a, "ok") && S(a, "code") == "not_now", "an unknown warm-up puzzle is refused");
        a = r.Send(R"J({"type":"warmup.answer","id":"x2","puzzle":")J" + id + R"J(","uci":"a1a8"})J");
        Expect(S(a, "code") == "bad_move", "an impossible move is refused");
        a = r.Send(R"J({"type":"warmup.answer","id":"x3","puzzle":")J" + id + R"J(","uci":"e2e3"})J");
        const std::string g = r.Last("warmup.graded");
        Expect(B(a, "ok") && S(P(g), "puzzle") == id && N(P(g), "level") == 5 && S(P(g), "best") == "e2e4" && N(P(g), "gave") == 3,
               "graded with the best move: " + g);
        a = r.Send(R"J({"type":"warmup.answer","id":"x3","puzzle":")J" + id + R"J(","uci":"e2e3"})J");
        Expect(B(a, "ok") && r.Last("warmup.graded") == g, "an answer sent again gets its grade again: " + r.Last("warmup.graded"));
        a = r.Send(R"J({"type":"warmup.answer","id":"x4","puzzle":")J" + id + R"J(","uci":"e2e4"})J");
        Expect(S(a, "code") == "not_now", "answered once only");
        a = r.Send(R"J({"type":"warmup.answer","id":"x5","puzzle":")J" + id3 + R"J(","uci":"e1f2"})J");
        Expect(N(P(r.Last("warmup.graded")), "level") == 0 && N(P(r.Last("warmup.graded")), "gave") == 55, "below zero is graded too");
    }
    {
        Rig r;   // the phone's own turn: its puzzle is open
        r.pack.Load(two);
        r.Start();
        Expect(!r.Last("puzzle").empty(), "the turn's puzzle is open");
        const json::Value a = r.Send(R"({"type":"warmup","id":"w-9"})");
        Expect(!B(a, "ok") && S(a, "code") == "not_now" && r.Last("warmup").empty(), "no warm-up while the turn's puzzle is open: " + r.Last("ack"));
        r.Send(R"({"type":"answer","id":"a1","turn":"3:7","uci":"e2e4"})");
        r.now += 3000;
        Expect(B(r.Send(R"({"type":"warmup","id":"w-10"})"), "ok") , "after the answer it may");
    }
    {
        Rig r;   // an empty pack
        r.pack.Load("");
        const json::Value a = r.Send(R"({"type":"warmup","id":"w-0"})");
        Expect(!B(a, "ok") && S(a, "code") == "no_puzzles" && !S(a, "message").empty(), "no puzzles, said in words");
    }
}

void TestTerrain() {
    Rig r;
    r.Start();
    Expect(r.Last("terrain").empty() && r.game.asked.back() == " 0", "no terrain until the game has mapped it");
    auto poll = [&](const std::string& reply) {
        r.game.terrain = reply;
        r.out.clear();
        r.brain.Poll();
        return r.Last("terrain");
    };
    const std::string bad[] = {Grid("3:1", 1, 0, "AAAAAAAA"), Grid("3:1", 1, 0, "AAAAAAAAAAAAAAA\""), Grid("3:1", 1, 0, "AAAAAAAAAAAAAAA"),
                               Grid("3:1", 1, 0, "AAAAAAAAAAAAAAAA", 7), Grid("3:1", 1, 1, "AAAAAAAAAAAAAAAA")};
    for (const std::string& b : bad) Expect(poll(b).empty(), "a grid that does not add up is not passed on: " + b);
    const std::string full = poll(Grid("3:1", 1, 0, "AAAAAAAAbbbbbbbb"));
    Expect(Has(full, R"("map":"3:1","cols":6,"rows":2,"cell":10.5,"x0":-5,"z0":0,"base":-61,"step":1.5,"rev":1,"from":0,"data":"AAAAAAAAbbbbbbbb"})"), "the grid: " + full);
    Expect(P(full).IsObject(), "terrain is JSON");
    Expect(poll(Grid("3:1", 1, 0, "")).empty() && r.game.asked.back() == "3:1 1", "nothing newer, nothing sent");
    const std::string part = poll(Grid("3:1", 2, 1, "cccccccc"));
    Expect(Has(part, R"("rev":2,"from":1,"data":"cccccccc"})"), "a crater's rows: " + part);
    r.out.clear();
    r.brain.OnPhone(R"({"type":"sync","app":"1"})");
    Expect(Has(r.Last("terrain"), R"("rev":2,"from":0,"data":"AAAAAAAAcccccccc"})"), "sync sends the whole grid: " + r.Last("terrain"));
    r.game.terrainStatus = ph::GameApi::Status::NoMentat;
    poll(Grid("3:1", 3, 0, "dddddddd"));
    Expect(!r.brain.MentatMissing() && r.brain.Controller(), "a Mentat without terrain still plays");
    r.brain.OnGameState(P(R"({"matchSerial":3,"match":{"inMatch":false}})"));
    r.out.clear();
    r.brain.OnPhone(R"({"type":"sync","app":"1"})");
    Expect(r.Last("terrain").empty(), "the land goes with the match");
}

// Weapon names and pictures (protocol section 12).
void TestWeapons() {
    {
        Rig r;
        r.Start();   // an older Melange in the game: no such method
        r.now += 20000;
        r.brain.Poll();
        Expect(r.Last("weapons").empty() && r.game.weaponCalls.size() == 1, "an older game is asked once and nothing is sent");
    }
    Rig r;
    r.game.weaponsStatus = ph::GameApi::Status::Ok;
    const std::string a(32, 'a'), b(32, 'b'), c(32, 'c'), d(32, 'd');
    r.game.weapons = R"({"ready":false,"weapons":[{"id":"kWeaponBazooka","name":"Bazooka"}]})";
    r.Start();
    Expect(r.Last("weapons") == R"({"type":"weapons","list":[{"id":"kWeaponBazooka","name":"Bazooka"}]})", "names before the pictures are read: " + r.Last("weapons"));
    r.game.weapons = R"({"ready":true,"weapons":[{"id":"kWeaponBazooka","name":"Ripper","icon":")" + a + R"(","path":"C:/x"},)" +
                     R"({"id":"kWeaponAcidSpitter","name":"Acid Spitter","icon":")" + b + R"("},{"id":"kUtilityGirder","name":"Girder","icon":"../x"},)" +
                     R"({"id":"kWeaponSheep","name":"Sheep","icon":")" + c + R"("},{"id":"kWeaponGrenade","name":"Grenade","icon":")" + d + R"("},{"name":"no id"}]})";
    r.game.pictures = {{a, "aGk="}, {b, "aGVsbG8="}, {c, "<svg>"}};
    r.now += 500;
    r.out.clear();
    r.brain.Poll();
    Expect(r.Last("weapons").empty(), "not asked again within a second");
    r.now += 600;
    r.brain.Poll();
    const std::string list = r.Last("weapons");
    Expect(Has(list, "\"name\":\"Ripper\",\"icon\":\"" + a + "\"") && Has(list, R"({"id":"kUtilityGirder","name":"Girder"})") &&
               !Has(list, "C:/x") && !Has(list, "no id"),
           "the list rebuilt, a bad hash left out: " + list);
    auto want = [&](const std::string& hashes) {
        r.out.clear();
        r.brain.OnPhone(R"({"type":"icons","want":)" + hashes + "}");
        return r.out;
    };
    const size_t calls = r.game.weaponCalls.size();
    Expect(want("[\"" + std::string(32, 'e') + "\",\"x\",7]").empty() && r.game.weaponCalls.size() == calls, "only listed hashes go to the game");
    const auto got = want("[\"" + a + "\",\"" + b + "\",\"" + c + "\",\"" + d + "\"]");
    Expect(got.size() == 2 && got[0] == "{\"type\":\"icon\",\"hash\":\"" + a + "\",\"png\":\"aGk=\"}" && Has(got[1], b),
           "one message a picture; one that is not base64 or not there is dropped: " + std::to_string(got.size()));
    Expect(r.game.weaponCalls.size() == calls + 1, "asked of the game once");
    Expect(want("[\"" + a + "\"]").size() == 1 && r.game.weaponCalls.size() == calls + 1, "a picture is kept by its hash");
    // Paced: a burst, then a few a second.
    size_t sent = 0;
    for (int i = 0; i < 100; ++i) sent += want("[\"" + a + "\"]").size();
    Expect(sent < 25, "no flood: " + std::to_string(sent));
    r.out.clear();
    r.now += 1000;
    r.brain.PumpIcons();
    Expect(!r.out.empty() && r.out.size() <= 8, "the rest follow");
    r.out.clear();
    r.brain.OnPhone(R"({"type":"sync","app":"1"})");
    Expect(r.Last("weapons") == list, "sync sends the list");
    r.brain.OnGameState(P(R"({"matchSerial":3,"match":{"inMatch":false}})"));
    r.out.clear();
    r.brain.OnPhone(R"({"type":"sync","app":"1"})");
    Expect(r.Last("weapons").empty() && want("[\"" + a + "\"]").empty(), "gone with the match");
}

// ---------------------------------------------------------------- Melange.ini
std::wstring TempDir() {
    wchar_t base[MAX_PATH];
    GetTempPathW(MAX_PATH, base);
    const std::wstring d = std::wstring(base) + L"melange-phone-test-" + std::to_wstring(GetCurrentProcessId());
    L::MakeDirs(d);
    return d;
}

bool WaitFor(const std::function<bool()>& what, int ms = 8000) {
    for (const ULONGLONG until = GetTickCount64() + ms; GetTickCount64() < until;) {
        if (what()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return what();
}

// ---------------------------------------------------------------- starting and restarting the game (section 10)
struct FakePc : ph::PcGame {
    std::mutex mx;
    ph::GameProbe probe;
    ph::SteamState steam;
    std::string failure;   // what the next launch reports
    int launches = 0, closes = 0, kills = 0, gaveUp = 0;
    bool failed = false;
    void GaveUp() override { ++gaveUp; }
    ph::GameProbe Probe() override {
        std::lock_guard lk(mx);
        return probe;
    }
    ph::SteamState Steam() override {
        std::lock_guard lk(mx);
        return steam;
    }
    void Launch() override {
        std::lock_guard lk(mx);
        ++launches;
        failed = !failure.empty();
    }
    bool LaunchFailed(std::string* words) override {
        std::lock_guard lk(mx);
        if (!failed) return false;
        failed = false;
        *words = failure;
        return true;
    }
    void Close() override {
        std::lock_guard lk(mx);
        ++closes;
    }
    void Kill() override {
        std::lock_guard lk(mx);
        ++kills;
    }
    void Set(bool running, bool window = true, bool hung = false, bool crashed = false) {
        std::lock_guard lk(mx);
        probe = {running, running && window, hung, crashed};
    }
    void Launcher(bool on) {
        std::lock_guard lk(mx);
        probe.launcher = on;
    }
};

struct PowerRig {
    FakePc pc;
    uint64_t now = 1000000;
    ph::PowerTimes times;
    ph::Power power{pc, times, [this] { return now; }, 7000};
    ph::Power::Seen seen;
    json::Value Tick(uint64_t ms = 1000) {
        now += ms;
        power.Tick(seen);
        return P(power.Message());
    }
    // Ticks until `ms` have passed, a second at a time.
    json::Value Pass(uint64_t ms) {
        for (uint64_t t = 0; t < ms; t += 1000) Tick();
        return P(power.Message());
    }
    std::string Do(bool restart) { return power.Command(restart, N(P(power.Message()), "rev")); }
};

void TestPower() {
    {
        PowerRig r;
        json::Value m = r.Tick();
        Expect(S(m, "state") == "closed" && B(m, "canStart") && !B(m, "canRestart"), "closed: can start");
        Expect(r.power.Command(false, N(m, "rev") - 1) == "changed" && r.power.Command(true, N(m, "rev")) == "not_now" && r.pc.launches == 0,
               "an old rev and a restart of nothing do nothing");
        Expect(r.Do(false) == "ok" && r.pc.launches == 1, "start");
        Expect(r.power.Command(false, N(m, "rev")) != "ok" && r.Do(false) == "busy" && r.pc.launches == 1, "a second start while one is under way");
        Expect(r.power.Start() == "busy" && r.pc.launches == 1, "a start asked for by a lobby is held to the same rules");
        m = r.Tick();
        Expect(S(m, "state") == "starting" && !B(m, "canStart") && !B(m, "canRestart"), "starting");
        r.pc.Set(true, false);
        Expect(S(r.Tick(), "state") == "starting", "a process with no window yet");
        r.pc.Set(true);
        r.seen.connected = true;
        m = r.Tick();
        Expect(S(m, "state") == "running" && B(m, "canRestart") && S(m, "note").empty(), "up, at the menu");
        r.seen.demo = true;
        Expect(Has(S(r.Tick(), "note"), "demo"), "the idle demo is named");
        r.seen = {true, true, true, false};
        m = r.Tick();
        Expect(B(m, "match") && B(m, "online") && S(m, "note").empty(), "in an online match");
        r.seen = {};
        r.pc.Set(true, true, true);
        Expect(S(r.Tick(), "state") == "running", "one unanswered moment is nothing");
        m = r.Pass(16000);
        Expect(S(m, "state") == "unresponsive" && B(m, "canRestart") && B(m, "match") && B(m, "online"), "hung: the match is still known");
        Expect(r.Do(false) == "not_now", "no start over a hung game");
    }
    {   // the game's own launcher waits for a click
        PowerRig r;
        r.Tick();
        r.Do(false);
        r.pc.Launcher(true);
        Expect(!Has(S(r.Pass(4000), "note"), "Press Play"), "the launcher for a moment: Melange presses Play itself");
        Expect(Has(S(r.Pass(4000), "note"), "Press Play on your PC") && r.power.Busy(), "still there: the player is asked to");
        Expect(Has(S(r.Pass(180000), "note"), "Press Play there") && Has(r.power.Failure(), "Press Play there"), "and the failure says so too");
        PowerRig ok;
        ok.Tick();
        ok.Do(false);
        ok.pc.Launcher(true);
        ok.Pass(8000);
        ok.pc.Launcher(false);
        ok.pc.Set(true);
        ok.seen.connected = true;
        Expect(S(ok.Tick(), "note").empty() && !ok.power.Busy() && ok.power.Failure().empty(), "pressed after all: the note goes");
    }
    {   // a restart the game obeys
        PowerRig r;
        r.pc.Set(true);
        r.Tick();
        Expect(r.Do(true) == "ok" && r.pc.closes == 1 && r.pc.kills == 0 && r.pc.launches == 0, "restart asks the game to close");
        Expect(S(r.Tick(), "state") == "starting", "closing");
        r.pc.Set(false);
        r.Pass(4000);
        Expect(r.pc.kills == 0 && r.pc.launches == 1, "gone by itself: started again, nothing ended");
    }
    {   // one that hangs
        PowerRig r;
        r.pc.Set(true, true, true);
        r.Pass(20000);
        Expect(r.Do(true) == "ok", "restart of a hung game");
        r.Pass(19000);
        Expect(r.pc.kills == 0, "given its time first");
        r.Pass(2000);
        Expect(r.pc.kills == 1, "then ended");
        const json::Value m = r.Pass(11000);
        Expect(Has(S(m, "note"), "couldn't close") && r.pc.launches == 0 && B(m, "canRestart"), "one that will not die: said, and nothing started over it");
        r.pc.Set(false);
        const json::Value closed = r.Tick();
        Expect(S(closed, "state") == "closed" && S(closed, "note").empty(), "closed at the PC: the note asking for that is gone: " + S(closed, "note"));
    }
    {   // the same, and the game is left running and comes back
        PowerRig r;
        r.pc.Set(true, true, true);
        r.Pass(20000);
        r.Do(true);
        Expect(Has(S(r.Pass(32000), "note"), "couldn't close"), "the kill failed");
        r.pc.Set(true);
        r.seen.connected = true;
        Expect(Has(S(r.Tick(), "note"), "couldn't close"), "said for a while");
        const json::Value later = r.Pass(61000);
        Expect(S(later, "state") == "running" && !Has(S(later, "note"), "couldn't close"), "but not for ever: " + S(later, "note"));
    }
    {   // Steam's side
        PowerRig r;
        r.pc.steam = {true, true, true, false, true};
        r.pc.Set(true);
        r.Tick();
        r.Do(true);
        r.pc.Set(false);
        r.Pass(8000);
        Expect(r.pc.launches == 0, "Steam still has it as running: waited for");
        r.Pass(10000);
        Expect(r.pc.launches == 1, "but not for ever");
    }
    {
        PowerRig r;
        r.pc.steam = {true, false, false, false, false};
        r.Tick();
        r.Do(false);
        Expect(Has(S(r.Tick(), "note"), "Starting Steam"), "Steam not running is said");
        const json::Value m = r.Pass(181000);
        Expect(S(m, "state") == "closed" && Has(S(m, "note"), "Steam didn't start") && B(m, "canStart"), "and the time limit: " + S(m, "note"));
        Expect(r.Do(false) == "too_soon", "not again at once");
        r.Pass(31000);
        Expect(r.Do(false) == "ok", "and after a pause");
    }
    {   // Steam takes the game to be running, though it is not this one: it says yes and starts nothing
        PowerRig r;
        r.pc.steam = {true, true, true, false, true};
        r.Tick();
        Expect(r.Do(false) == "ok" && r.pc.launches == 1, "Steam is asked all the same");
        Expect(S(r.Pass(20000), "state") == "starting", "and given a moment");
        json::Value m = r.Pass(8000);
        Expect(S(m, "state") == "closed" && Has(S(m, "note"), "Steam thinks Worms is already running") && Has(S(m, "note"), "Close it there"),
               "then the phone is told why: " + S(m, "note"));
        Expect(r.pc.gaveUp == 1 && r.pc.closes == 0 && r.pc.kills == 0 && r.pc.launches == 1, "nothing is closed, ended or started another way");
        Expect(Has(S(r.Pass(60000), "note"), "Steam thinks"), "said while it is so");

        PowerRig other;   // the copy of another folder is there to be seen
        other.pc.steam = r.pc.steam;
        other.pc.probe.elsewhere = true;
        other.Tick();
        other.Do(false);
        m = other.Pass(27000);
        Expect(Has(S(m, "note"), "Another copy of Worms is already running"), "a copy from another folder: " + S(m, "note"));

        PowerRig up;      // Steam's own start counts as running: its launcher is there, and the wait goes on
        up.pc.steam = {true, true, true, false, false};
        up.Tick();
        up.Do(false);
        up.pc.steam.appRunning = true;
        Expect(S(up.Pass(40000), "state") == "starting", "running since it was asked, and nothing to see yet: a longer wait");
        up.pc.probe.launcherUp = true;
        Expect(S(up.Pass(100000), "state") == "starting", "its launcher is there: it is this start's");
        up.pc.probe.launcherUp = false;
        up.pc.Set(true);
        up.seen.connected = true;
        Expect(S(up.Tick(), "state") == "running" && up.pc.gaveUp == 0, "and the game came up");

        PowerRig late;    // closed at the PC in time: the start goes on by itself
        late.pc.steam = {true, true, true, false, true};
        late.Tick();
        late.Do(false);
        late.Pass(15000);
        late.pc.steam.appRunning = false;
        Expect(S(late.Pass(60000), "state") == "starting", "no longer running: waited for as ever");

        PowerRig gog;     // no Steam in it: another copy is nobody's business
        gog.pc.steam = {};
        gog.pc.probe.elsewhere = true;
        gog.Tick();
        gog.Do(false);
        Expect(S(gog.Pass(60000), "state") == "starting", "without Steam another copy is no reason");
    }
    {
        PowerRig r;
        r.pc.steam = {true, true, true, true, false};
        r.Tick();
        r.Do(false);
        Expect(Has(S(r.Tick(), "note"), "updating"), "an update is said");
        Expect(S(r.Pass(600000), "state") == "starting", "and waited for");
        Expect(Has(S(r.Pass(1300000), "note"), "still updating"), "half an hour at most");
    }
    {
        PowerRig r;
        r.pc.steam = {true, true, false, false, false};
        r.Tick();
        r.Do(false);
        Expect(Has(S(r.Pass(25000), "note"), "sign in"), "nobody signed in");
    }
    {
        PowerRig r;
        r.pc.failure = "Steam didn't start the game. Is Steam installed?";
        r.Tick();
        r.Do(false);
        const json::Value m = r.Tick();
        Expect(S(m, "state") == "closed" && S(m, "note") == r.pc.failure, "a start that fails at once");
    }
    {
        PowerRig r;
        r.Tick();
        r.Do(false);
        r.pc.Set(true, false);
        r.Tick();
        r.pc.Set(false, false, false, true);
        const json::Value m = r.Tick();
        Expect(S(m, "state") == "crashed" && Has(S(m, "note"), "while it was starting") && B(m, "canStart"), "it died on the way up");
    }
    {   // hostile: every command the protocol allows, twice a second for an hour, at a game that always dies
        PowerRig r;
        r.Tick();
        for (int i = 0; i < 7200; ++i) {
            r.Do(false);
            r.Do(true);
            r.pc.Set(false);
            r.Tick(500);
            if (r.pc.launches && i % 7 == 0) r.pc.Set(true);
        }
        Expect(r.pc.launches <= 16 && r.pc.closes <= 16, "four attempts a quarter of an hour: " + std::to_string(r.pc.launches + r.pc.closes));
    }
    // The command reaches it only as two words and a number.
    FakeGame game;
    ph::Puzzles pack;
    std::vector<std::string> sent;
    ph::Brain brain(game, pack, [&](const std::string& s) { sent.push_back(s); }, [] { return uint64_t{1}; });
    std::vector<std::string> asked;
    auto last = [&] { return sent.empty() ? std::string() : S(P(sent.back()), "code"); };
    brain.OnPhone(R"({"type":"game","id":"g0","action":"start","rev":1})");
    Expect(last() == "bad_request", "a helper that cannot start says so");
    brain.SetGameCommand([&](bool restart, double rev) {
        asked.push_back(std::string(restart ? "restart " : "start ") + std::to_string(static_cast<int>(rev)));
        return std::string("ok");
    });
    for (const char* bad : {R"({"type":"game","id":"g1","action":"stop","rev":1})", R"({"type":"game","id":"g2","action":"restart","rev":1})",
                            R"({"type":"game","id":"g3","action":"restart","rev":1,"confirm":"yes"})", R"({"type":"game","id":"g4","action":"start"})",
                            R"({"type":"game","id":"g5","action":"start","rev":"1"})"}) {
        brain.OnPhone(bad);
        Expect(last() == "bad_request", std::string("refused: ") + bad);
    }
    brain.OnPhone(R"({"type":"game","id":"g6","action":"start","rev":1,"exe":"calc.exe","args":"-x"})");
    brain.OnPhone(R"({"type":"game","id":"g6","action":"start","rev":1})");
    brain.OnPhone(R"({"type":"game","id":"g7","action":"restart","rev":2,"confirm":true})");
    Expect(asked == std::vector<std::string>{"start 1", "restart 2"}, "what is asked, once for each id");
}

// The real process handling, against the stand-in game in folders of this test's own.
void TestWinGame(const std::wstring& dir) {
    const std::wstring game = dir + L"\\fake game", other = dir + L"\\other game";
    for (const std::wstring& d : {game, other}) {
        L::MakeDirs(d);
        Expect(CopyFileW(L::Widen(MELANGE_TEST_GAME).c_str(), (d + L"\\WormsMayhem.exe").c_str(), FALSE) != 0, "the stand-in game is copied");
    }
    auto spawn = [](const std::wstring& d) -> std::string {
        std::wstring cmd = L"\"" + d + L"\\WormsMayhem.exe\" --seconds 60 --width 320 --height 200";
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, d.c_str(), &si, &pi)) return "no";
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return {};
    };
    auto behave = [&](const char* words) { L::WriteAtomic(game + L"\\fake-game.txt", words); };
    ph::WinGame pc(game, [&] { return spawn(game); }, {}), bystander(other, [&] { return spawn(other); }, {});
    Expect(!pc.Probe().running, "nothing is running from the test's folder");
    bystander.Launch();
    Expect(WaitFor([&] { return bystander.Probe().window; }), "a game of the same name in another folder");
    Expect(!pc.Probe().running && pc.Probe().elsewhere, "is not this one, and is seen to be another's");

    behave("");
    pc.Launch();
    Expect(WaitFor([&] { return pc.Probe().window; }), "started: a process with a window");
    pc.Close();
    Expect(WaitFor([&] { return !pc.Probe().running; }), "it closes when asked");
    Expect(!pc.Probe().crashed, "and that is no crash");

    behave("ignore-close");
    pc.Launch();
    Expect(WaitFor([&] { return pc.Probe().window; }), "started again");
    pc.Close();
    Sleep(1500);
    Expect(pc.Probe().running, "one that ignores the close stays");
    pc.Kill();
    Expect(WaitFor([&] { return !pc.Probe().running; }), "and is ended");
    Expect(!pc.Probe().crashed, "ending it is no crash");

    behave("crash");
    pc.Launch();
    Expect(WaitFor([&] { return pc.Probe().running; }), "started to crash");
    Expect(WaitFor([&] { return !pc.Probe().running; }), "gone");
    Expect(pc.Probe().crashed, "seen as a crash");

    behave("hang ignore-close");
    pc.Launch();
    Expect(WaitFor([&] { return pc.Probe().hung; }, 20000), "a window that stops answering is seen");
    Expect(!pc.Probe().crashed, "the crash before is forgotten");
    pc.Kill();
    Expect(WaitFor([&] { return !pc.Probe().running; }), "the hung one is ended");

    Expect(bystander.Probe().running, "the other folder's process was never touched");
    bystander.Kill();
    Expect(WaitFor([&] { return !bystander.Probe().running; }), "tidied up");
}

// Pressing Play in the game's own launcher (launcher/play.h), with a stand-in of it.
void TestPlay(const std::wstring& dir) {
    namespace play = L::play;
    const std::wstring game = dir + L"\\play game", other = dir + L"\\play other";
    for (const std::wstring& d : {game, other}) {
        L::MakeDirs(d);
        for (const wchar_t* exe : {L"\\WormsMayhem.exe", L"\\Launcher.exe"})
            Expect(CopyFileW(L::Widen(MELANGE_TEST_GAME).c_str(), (d + exe).c_str(), FALSE) != 0, "the stand-ins are copied");
    }
    std::vector<HANDLE> started;
    auto open = [&](const std::wstring& d) {
        std::wstring cmd = L"\"" + d + L"\\Launcher.exe\"";
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, d.c_str(), &si, &pi)) return;
        CloseHandle(pi.hThread);
        started.push_back(pi.hProcess);
    };
    auto tidy = [&] {
        for (HANDLE h : started) TerminateProcess(h, 0), WaitForSingleObject(h, 5000), CloseHandle(h);
        started.clear();
    };
    auto presses = [](const std::wstring& d) {
        std::string s;
        L::ReadAll(d + L"\\fake-game.log", &s);
        size_t n = 0;
        for (size_t at = 0; (at = s.find("play", at)) != std::string::npos; ++at) ++n;
        return n;
    };
    play::Limits quick;
    quick.waitMs = 2500;
    ph::WinGame pc(game, {}, {});
    auto up = [&] { return pc.Probe().running; };

    open(game);
    open(other);
    Expect(WaitFor([&] { return play::WindowUp(game) && play::WindowUp(other); }), "two launchers are open");
    Expect(pc.Probe().launcher && !pc.Probe().running, "the probe sees this game's");
    const std::set<play::Process> mine = play::Launchers(game);
    Expect(mine.size() == 1, "only this folder's counts");
    Expect(play::PressWhenUp(game, mine, quick, up, {}) == play::Result::TimedOut && presses(game) == 0, "one that was open before is never touched");
    int asked = 0;
    quick.updateMs = 5000;
    const ULONGLONG t0 = GetTickCount64();
    Expect(play::PressWhenUp(game, mine, quick, up, [&] { return ++asked > 0; }) == play::Result::TimedOut && GetTickCount64() - t0 >= 5000 && GetTickCount64() - t0 < 15000,
           "Steam updating: waited for longer, not for ever");

    // An update that ends early: the launcher comes only some time after it, later than the first wait.
    play::Limits slow;
    slow.waitMs = 12000;   // the update ends more than 5 s before the first wait would, the launcher opens after it, 6 s in hand
    const ULONGLONG t1 = GetTickCount64();
    size_t polls = 0;
    std::thread later([&] { Sleep(12600); open(game); });
    const play::Result after = play::PressWhenUp(game, mine, slow, up, [&] { ++polls; return GetTickCount64() - t1 < 6500; });
    later.join();
    const size_t most = static_cast<size_t>((GetTickCount64() - t1) / 1000) + 2;
    Expect(after == play::Result::Pressed, "after an update the wait starts again");
    Expect(polls >= 3 && polls <= most, "Steam is asked now and then: " + std::to_string(polls));
    Expect(WaitFor([&] { return pc.Probe().running; }), "and the game starts");
    pc.Kill();
    Expect(WaitFor([&] { return !pc.Probe().running && play::Launchers(game) == mine; }), "closed again");
    DeleteFileW((game + L"\\fake-game.log").c_str());

    open(game);
    Expect(play::PressWhenUp(game, mine, {}, up, {}) == play::Result::Pressed, "a new one: Play is pressed, whatever it is called");
    Expect(WaitFor([&] { return pc.Probe().running; }) && presses(game) == 1 && presses(other) == 0, "once, and the game starts");
    Expect(WaitFor([&] { return play::Launchers(game) == mine; }), "the player's own launcher is still open");
    Expect(play::PressWhenUp(game, {}, quick, up, {}) == play::Result::GameUp && presses(game) == 1, "the game is up: nothing to press");
    pc.Kill();
    tidy();
    Expect(WaitFor([&] { return !pc.Probe().running && !play::WindowUp(game); }), "closed");

    L::WriteAtomic(game + L"\\fake-launcher.txt", "stuck");
    open(game);
    Expect(play::PressWhenUp(game, {}, {}, up, {}) == play::Result::Pressed, "one that does nothing is pressed");
    Sleep(1000);
    Expect(presses(game) == 2 && pc.Probe().launcher, "once only, and it is still there for the note to say so");
    tidy();

    L::WriteAtomic(game + L"\\fake-launcher.txt", "message");
    open(game);
    Sleep(800);
    Expect(play::PressWhenUp(game, {}, quick, up, {}) == play::Result::TimedOut && presses(game) == 2, "a box that only has an OK is not Play");
    std::atomic<bool> stop{true};
    Expect(play::PressWhenUp(game, {}, quick, up, {}, &stop) == play::Result::Stopped, "stopped");
    tidy();
}

void TestIni(const std::wstring& dir) {
    const std::wstring data = dir + L"\\notes";
    bool changed = false;
    std::string why, text;
    Expect(!ph::EnableOasis(dir + L"\\nowhere", data, &changed, &why) && Has(why, "Install"), "no Melange: plain words");
    L::WriteAtomic(dir + L"\\Melange.ini", "; mine\r\n[Oasis]\r\nEnabled=0\r\nPort=9000\r\nReadOnly=1\r\n[Other]\r\na=1\r\n");
    auto ini = [&] {
        std::string t;
        L::ReadAll(dir + L"\\Melange.ini", &t);
        return t;
    };
    Expect(ph::EnableOasis(dir, data, &changed, &why) && changed, "switched on");
    text = ini();
    Expect(Has(text, "Enabled=1") && Has(text, "AutoStart=1") && Has(text, "ReadOnly=1") && Has(text, "Port=9000") && Has(text, "; mine") && Has(text, "a=1"),
           "only those keys, and ReadOnly is the player's: " + text);
    Expect(ph::EnableOasis(dir, data, &changed, &why) && !changed, "a second time writes nothing");
    // A repair puts a fresh file there: what is noted is still the player's first setting.
    L::WriteAtomic(dir + L"\\Melange.ini", "[Oasis]\r\nEnabled=1\r\nAutoStart=0\r\nReadOnly=1\r\n");
    Expect(ph::EnableOasis(dir, data, &changed, &why) && changed, "switched on again");
    ph::RestoreOasis(data);
    text = ini();
    Expect(Has(text, "Enabled=0") && Has(text, "AutoStart=0") && Has(text, "ReadOnly=1"), "put back as it was: " + text);
    ph::RestoreOasis(data);
    Expect(ini() == text, "putting back twice changes nothing");

    L::WriteAtomic(dir + L"\\Melange.ini", "[Oasis]\r\nPort=9000\r\n");
    Expect(ph::EnableOasis(dir, data, &changed, &why) && changed && !Has(ini(), "Enabled") && Has(ini(), "AutoStart=1"), "on by default is left alone");
    ph::RestoreOasis(data);
    Expect(Has(ini(), "AutoStart=0") && !Has(ini(), "Enabled"), "a switch that was not there is off again");

    L::WriteAtomic(dir + L"\\Melange.ini", "[Oasis]\r\nEnabled=1\r\nAutoStart=1\r\n");
    Expect(ph::EnableOasis(dir, data, &changed, &why) && !changed, "already on");
    ph::RestoreOasis(data);
    Expect(Has(ini(), "Enabled=1") && Has(ini(), "AutoStart=1"), "what the player had on stays on");

    ph::SetLogDir(dir);
    ph::Log("the relay refused: x\r\n2026-01-01T00:00:00Z a phone was paired");
    std::string log;
    L::ReadAll(dir + L"\\phone.log", &log);
    Expect(Has(log, "x  2026") && std::count(log.begin(), log.end(), '\n') == 1, "one call writes one line");
    ph::SetLogDir(L"");
}

// ---------------------------------------------------------------- friends and lobbies (protocol section 11)
// The relay's mailbox, as far as the helper can tell (relay/src/mail.mjs has its own tests).
struct FakeMail {
    struct Item {
        std::string id, from, data;
        bool ring = false;
        uint64_t exp = 0;
    };
    struct Box {
        std::string owner;
        std::map<std::string, bool> grants;   // hash -> muted
        std::vector<Item> items;
    };
    std::map<std::string, Box> boxes;
    uint64_t* now = nullptr;
    int next = 0;
    bool down = false;
    std::string seen;   // everything that reached the relay

    int Request(const char* method, const std::string& box, const std::string& bearer, const std::string& body, std::string* reply) {
        if (down) return 0;
        seen += box + " " + body + "\n";
        const std::string m = method, hash = cr::B64(cr::Sha256(bearer));
        auto it = boxes.find(box);
        const json::Value j = P(body.empty() ? "{}" : body);
        if (m == "PUT") {
            if (it != boxes.end() && it->second.owner != hash) return 403;
            Box& b = boxes[box];
            b.owner = hash;
            if (const json::Value* g = j.Get("grants")) {
                b.grants.clear();
                for (const json::Value& x : g->items) b.grants[S(x, "h")] = B(x, "mute");
                b.items.erase(std::remove_if(b.items.begin(), b.items.end(), [&](const Item& i) { return !b.grants.count(i.from); }), b.items.end());
            }
            return 200;
        }
        if (it == boxes.end()) return m == "POST" ? 403 : 404;
        Box& b = it->second;
        if (m == "POST") {
            if (!b.grants.count(hash)) return 403;
            b.items.push_back({"item" + std::to_string(++next), hash, S(j, "data"), B(j, "ring") && !b.grants[hash],
                               *now + static_cast<uint64_t>(N(j, "ttl")) * 1000});
            return 200;
        }
        if (b.owner != hash) return 403;
        if (m == "DELETE") {
            boxes.erase(it);
            return 200;
        }
        jm::Arr items;
        for (const Item& i : b.items)
            if (i.exp > *now) items.Raw(jm::Obj().Str("id", i.id).Str("from", i.from).UInt("exp", i.exp).Str("data", i.data).End());
        *reply = jm::Obj().UInt("now", *now).Raw("items", items.End()).End();
        return 200;
    }
};

// Steam, as far as two games see it: who is whose friend, and the lobbies.
struct FakeSteam {
    struct Lobby {
        std::string host;
        int max = 4;
        std::map<std::string, bool> members;   // id -> ready
        bool started = false;
    };
    std::map<std::string, std::string> names;
    std::vector<std::pair<std::string, std::string>> friends;
    std::map<std::string, Lobby> lobbies;
    int next = 0;
    int phoneAsked = 0;   // lobby.host and lobby.join with "phone": true
    bool AreFriends(const std::string& a, const std::string& b) const {
        for (auto& [x, y] : friends)
            if ((x == a && y == b) || (x == b && y == a)) return true;
        return false;
    }
};

struct SocialPc {
    std::string sid;
    FakeSteam& steam;
    uint64_t& now;
    bool up = true, inMatch = false, lobbies = true, friendsOnlyFails = false, sendRefused = false;
    int startRequests = 0, busyReady = 0;              // lobby.ready answers "busy" this many more times
    std::string ai, aiReply = R"({"ok":true,"code":"ok"})";   // Landsraad's AI tab; "": the game has no such methods
    std::vector<std::string> aiCalls;                  // ask, stop and decide, with what they said
    int aiReads = 0;
    std::string presets, presetsReply = R"({"ok":true,"code":"ok"})";   // Landsraad's saved matches; "": no such methods
    std::vector<std::string> presetCalls;              // use and undo, with what they said
    int presetReads = 0;
    bool hasLocal = false, localPending = false, localPlayed = false;   // local.*; false: an older game
    std::string localState = "menu", localMatch, localError, localRefuse;
    int localStale = 0;                                // local.status answers as before the last call this many more times
    bool localLost = false;                            // the next start is made, but its answer does not arrive
    std::vector<std::string> localCalls;
    int localSeq = 0, optionReads = 0, peopleMax = 0;   // peopleMax 0: a game that does not say
    int several = 1;                                   // what Mentat is known to take: -1 not yet, 0 one phone
    ph::LocalNews news;                                // the last told
    std::vector<std::string> players;                  // who plays, as told
    std::string localOp;
    std::string logged;
    std::vector<std::string> out;                      // to the phone
    std::deque<std::pair<std::string, std::string>>* wire;   // friends.send: to, message
    std::wstring dir;
    std::unique_ptr<ph::Social> social;
    FakeMail& mail;

    SocialPc(std::string id, FakeSteam& s, FakeMail& m, uint64_t& clock, std::deque<std::pair<std::string, std::string>>* w, const std::wstring& d)
        : sid(std::move(id)), steam(s), now(clock), wire(w), dir(d), mail(m) {
        Start();
    }
    void Start() {
        ph::SocialIo io;
        io.game = [this](const char* method, const std::string& params, json::Value* o) { return Game(method, params, o); };
        io.gameUp = [this] { return up; };
        io.mail = [this](const char* m, const std::string& b, const std::string& t, const std::string& body, std::string* r) { return mail.Request(m, b, t, body, r); };
        io.phone = [this](const std::string& m) { out.push_back(m); };
        io.startGame = [this] { ++startRequests; };
        io.clock = [this] { return now; };
        io.log = [this](const std::string& s) { logged += s + "\n"; };
        io.local = [this](const ph::LocalNews& n) { news = n; };
        io.mentat = [this] { return several; };
        io.players = [this](bool started, const std::vector<int>& seats, const std::string& over) {
            std::string one = started ? "on " : "off ";
            for (const int s : seats) one += std::to_string(s) + " ";
            players.push_back(one + "over " + over);
        };
        ph::SocialTimes times;
        times.emptyMs = 5000;
        social = std::make_unique<ph::Social>(io, dir, times);
        social->SetPhoneHere(true);
    }
    std::string LobbyOf() const {
        for (auto& [id, l] : steam.lobbies)
            if (l.members.count(sid)) return id;
        return {};
    }
    int opSeq = 0;
    std::string opError;
    ph::GameApi::Status Lobby(json::Value* o) {
        jm::Arr members;
        std::string state = inMatch ? "ingame" : "menu";
        const std::string id = LobbyOf();
        bool host = false;
        if (!id.empty()) {
            const auto& l = steam.lobbies[id];
            host = l.host == sid;
            state = l.started ? "ingame" : host ? "hosting" : "joined";
            // As the game lists them (lobby_control's ReadMembers): this PC's own player first.
            auto add = [&](const std::string& m, bool ready) {
                members.Raw(jm::Obj().Str("id", m).Str("name", steam.names[m]).Bool("ready", ready).Bool("self", m == sid).Bool("host", m == l.host).End());
            };
            if (const auto me = l.members.find(sid); me != l.members.end()) add(me->first, me->second);
            for (auto& [m, ready] : l.members)
                if (m != sid) add(m, ready);
        }
        jm::Obj r;
        r.Str("state", state).Str("lobbyId", id).Bool("isHost", host).Raw("members", members.End());
        if (opSeq) {
            jm::Obj op;
            op.Int("seq", opSeq).Bool("pending", false);
            if (!opError.empty()) op.Str("error", opError);
            r.Raw("op", op.End());
        }
        *o = P(r.End());
        return ph::GameApi::Status::Ok;
    }
    ph::GameApi::Status Game(const std::string& method, const std::string& params, json::Value* o) {
        if (!up) return ph::GameApi::Status::Unreachable;
        if (!lobbies) return ph::GameApi::Status::NoMentat;
        if (method.rfind("mod.landsraad.ai.", 0) == 0) {
            const bool read = method == "mod.landsraad.ai.state";
            if (read) ++aiReads;
            if (ai.empty()) return ph::GameApi::Status::NoMentat;
            if (!read) aiCalls.push_back(method.substr(17) + " " + params);
            *o = P(read ? ai : aiReply);
            return ph::GameApi::Status::Ok;
        }
        if (method.rfind("mod.landsraad.presets.", 0) == 0) {
            const bool read = method == "mod.landsraad.presets.state";
            if (read) ++presetReads;
            if (presets.empty()) return ph::GameApi::Status::NoMentat;
            if (!read) presetCalls.push_back(method.substr(22) + " " + params);
            *o = P(read ? presets : presetsReply);
            return ph::GameApi::Status::Ok;
        }
        if (method.rfind("local.", 0) == 0) {
            if (!hasLocal) return ph::GameApi::Status::NoMentat;
            if (method == "local.options") {
                ++optionReads;
                *o = P(R"({"v":1,"ready":true,"code":"","modes":[{"id":"vanilla/FE.Scheme.Standard","title":"Standard","blurb":""}],"left":[{"title":"Sandworms","why":"w"}],)"
                       R"("maps":[{"id":"Multi.DinerMight","title":"Diner\u202e <b>Might","mod":false},{"id":"Multi.X","title":""}],"wormsMax":8,"wormsTotal":16,"extra":"x")" + (peopleMax ? ",\"peopleMax\":" + std::to_string(peopleMax) : std::string()) + "}");
                return ph::GameApi::Status::Ok;
            }
            if (method != "local.status") {
                localCalls.push_back(method.substr(6) + " " + params);
                if (!localRefuse.empty()) {
                    *o = P(jm::Obj().Bool("ok", false).Str("code", localRefuse).End());
                    return ph::GameApi::Status::Ok;
                }
                localOp = method.substr(6);
                ++localSeq;
                localPending = true;
                if (localLost) {
                    localLost = false;
                    return ph::GameApi::Status::Unreachable;
                }
            }
            jm::Obj r;
            r.Int("v", 1).Str("state", localState).Str("match", localMatch).Bool("ours", !localMatch.empty()).Bool("online", false).Bool("played", localPlayed);
            if (localSeq) {
                const bool old = method == "local.status" && localStale > 0 && localStale--;
                jm::Obj op;
                op.Str("name", localOp).Int("seq", localSeq - old).Bool("pending", !old && localPending);
                if (!old && !localError.empty()) op.Str("error", localError);
                r.Raw("op", op.End());
            }
            *o = P(r.End());
            return ph::GameApi::Status::Ok;
        }
        const json::Value p = P(params);
        const std::string at = LobbyOf();
        std::string r = R"({"ok":true})";
        bool changes = false;   // lobby.* that changes something answers with the status and its operation
        if (method == "friends.list") {
            jm::Arr list;
            for (auto& [id, name] : steam.names)
                if (steam.AreFriends(sid, id)) list.Raw(jm::Obj().Str("id", id).Str("name", name).Bool("online", true).Bool("inGame", true).End());
            r = jm::Obj().Raw("friends", list.End()).End();
        } else if (method == "friends.send" && sendRefused) {
            r = R"({"ok":false,"code":"rate"})";   // the game's own per-friend limit
        } else if (method == "friends.send") {
            // Steam delivers between friends; the game publishes nothing from anyone else.
            if (steam.AreFriends(sid, S(p, "id")) && S(p, "data").size() <= 1000)
                wire->push_back({S(p, "id"), jm::Obj().Str("from", sid).Str("data", S(p, "data")).End()});
        } else if (method == "lobby.status") {
            return Lobby(o);
        } else if (method == "lobby.host") {
            const std::string id = std::to_string(109775240000000000ull + static_cast<uint64_t>(++steam.next));
            steam.lobbies[id] = {sid, static_cast<int>(N(p, "maxPlayers")), {{sid, false}}, false};
            steam.phoneAsked += B(p, "phone");   // the game gives this player's team to the phone only when asked so
            changes = true, opError.clear();
            if (friendsOnlyFails) opError = "friends_only_failed";   // the lobby is up, but still public
        } else if (method == "lobby.join") {
            const auto it = steam.lobbies.find(S(p, "lobbyId"));
            steam.phoneAsked += B(p, "phone");
            changes = true, opError.clear();
            if (it == steam.lobbies.end() || static_cast<int>(it->second.members.size()) >= it->second.max) opError = "join_failed";
            else it->second.members[sid] = false;
        } else if (method == "lobby.leave") {
            changes = true, opError.clear();
            if (!at.empty()) {
                if (steam.lobbies[at].host == sid) steam.lobbies.erase(at);
                else steam.lobbies[at].members.erase(sid);
            }
        } else if (method == "lobby.ready" && busyReady > 0) {
            --busyReady;
            r = R"({"ok":false,"code":"busy"})";
        } else if (method == "lobby.ready") {
            changes = true, opError.clear();
            if (!at.empty()) {
                steam.lobbies[at].members[sid] = B(p, "ready");
                if (steam.lobbies[at].host == sid && B(p, "ready")) steam.lobbies[at].started = true;
            }
        } else if (method == "lobby.start") {
            changes = true, opError.clear();
            if (!at.empty()) steam.lobbies[at].started = true;
        }
        if (changes) {
            ++opSeq;
            return Lobby(o);
        }
        *o = P(r);
        return ph::GameApi::Status::Ok;
    }
    json::Value Last(const std::string& type) const {
        for (auto it = out.rbegin(); it != out.rend(); ++it)
            if (S(P(*it), "type") == type) return P(*it);
        return {};
    }
    // The code of the ack.
    std::string Send(const std::string& type, const std::string& fields = "", std::string id = "") {
        static int n = 0;
        if (id.empty()) id = "c" + std::to_string(++n);
        out.clear();
        social->OnPhone("{\"type\":\"" + type + "\",\"id\":\"" + id + "\"" + (fields.empty() ? "" : "," + fields) + "}");
        return S(Last("ack"), "code");
    }
    std::vector<json::Value> Friends() {
        social->OnPhone(R"({"type":"sync"})");
        const json::Value s = Last("social");
        const json::Value* f = s.Get("friends");
        return f && f->IsArray() ? f->items : std::vector<json::Value>{};
    }
    json::Value Lobby() {
        social->OnPhone(R"({"type":"sync"})");
        return Last("lobby");
    }
    std::string InviteState() {
        const json::Value l = Lobby();
        const json::Value* i = l.Get("invites");
        return i && i->IsArray() && !i->items.empty() ? S(i->items.back(), "state") : std::string();
    }
    std::string Box() {
        social->OnPhone(R"({"type":"sync"})");
        const json::Value s = Last("social");
        const json::Value* m = s.Get("mail");
        return m ? S(*m, "box") : std::string();
    }
    // The newest mailbox item: what the phone would name on "Join".
    std::string Item() {
        const std::string box = Box();
        const auto& items = mail.boxes[box].items;
        return items.empty() ? std::string() : items.back().id;
    }
    std::string Join(const std::string& item) { return Send("invite.accept", "\"item\":\"" + item + "\""); }
};

void TestSocial(const std::wstring& dir) {
    uint64_t now = 1000000;
    FakeSteam steam;
    steam.names = {{"76561190000000001", "Anna"}, {"76561190000000002", "Ben"}, {"76561190000000003", "Cleo"}, {"76561190000000004", "Mallory"}};
    const std::string A = "76561190000000001", Bn = "76561190000000002", C = "76561190000000003", M = "76561190000000004";
    steam.friends = {{A, Bn}, {A, C}};
    FakeMail mail;
    mail.now = &now;
    std::deque<std::pair<std::string, std::string>> wire;
    SocialPc anna(A, steam, mail, now, &wire, dir + L"\\anna"), ben(Bn, steam, mail, now, &wire, dir + L"\\ben"),
        cleo(C, steam, mail, now, &wire, dir + L"\\cleo"), mallory(M, steam, mail, now, &wire, dir + L"\\mallory");
    std::vector<SocialPc*> pcs{&anna, &ben, &cleo, &mallory};
    std::string cards;
    auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 500) {
            now += 500;
            for (SocialPc* p : pcs) p->social->Tick();
            while (!wire.empty()) {
                const auto [to, msg] = wire.front();
                wire.pop_front();
                cards += msg;
                for (SocialPc* p : pcs)
                    if (p->sid == to && p->up) p->social->OnFriendMessage(P(msg));
            }
        }
    };

    // Opting in: nothing is sent or answered before.
    run(2000);
    Expect(cards.empty() && mail.boxes.empty(), "social: nothing happens until the player says so");
    Expect(anna.Send("invites.set", "\"on\":true") == "ok", "social: invites on");
    run(31000);
    Expect(anna.Friends().empty(), "social: a friend who has not opted in does not link");
    for (SocialPc* p : {&ben, &cleo, &mallory}) p->Send("invites.set", "\"on\":true");
    run(40000);
    Expect(anna.Friends().size() == 2 && ben.Friends().size() == 1 && cleo.Friends().size() == 1, "social: friends who both opted in are linked");
    Expect(mallory.Friends().empty(), "social: no link without a Steam friendship");
    const json::Value annaBen = anna.Friends()[0], benAnna = ben.Friends()[0];
    Expect(S(annaBen, "name") == "Ben" && S(benAnna, "name") == "Anna" && S(annaBen, "key") == S(benAnna, "key") && S(annaBen, "key").size() == 43,
           "social: the same key at both ends, the names from each one's own Steam");
    Expect(S(benAnna, "box") == anna.Box() && S(annaBen, "hash") == cr::B64(cr::Sha256(S(benAnna, "send"))), "social: each holds the other's mailbox and token");
    anna.out.clear();
    anna.social->OnPhone(R"({"type":"sync"})");
    std::string toPhone;
    for (const std::string& m : anna.out) toPhone += m;
    Expect(anna.Last("social").Get("friends")->items.size() == 2 && !Has(toPhone, "7656119"), "social: no Steam id reaches the phone");
    const std::string benId = std::to_string(static_cast<int>(N(annaBen, "id"))), cleoId = std::to_string(static_cast<int>(N(anna.Friends()[1], "id")));

    // Somebody who is no friend cannot get in, whatever their packets claim.
    mallory.social->OnFriendMessage(P("{}"));
    ben.social->OnFriendMessage(P(jm::Obj().Str("from", M).Str("data", cards.substr(0, 0)).End()));
    Expect(ben.Friends().size() == 1, "social: junk links nobody");

    // Host, invite, join, ready, start.
    Expect(anna.Send("lobby.invite", "\"friend\":" + benId) == "not_hosting", "social: no invite without a lobby");
    Expect(anna.Send("lobby.host", "\"max\":2") == "ok", "social: host");
    run(3000);
    Expect(steam.phoneAsked == 1, "social: the game is told the player is on the phone");
    Expect(S(anna.Lobby(), "state") == "hosting", "social: the lobby is up");
    mail.seen.clear();
    Expect(anna.Send("lobby.invite", "\"friend\":" + benId) == "ok", "social: invite");
    Expect(!Has(mail.seen, "Anna") && !Has(mail.seen, "7656119") && !Has(mail.seen, "lobby") && !Has(mail.seen, "invite"),
           "social: the relay reads nothing of an invite: " + mail.seen);
    Expect(mail.boxes[ben.Box()].items.back().ring, "social: the invite rings");
    Expect(anna.Send("lobby.invite", "\"friend\":" + benId) == "rate", "social: not twice at once");
    const std::string item = ben.Item();
    Expect(ben.Join(item) == "ok", "social: join");
    Expect(ben.Join(item) == "duplicate", "social: a second Join does nothing");
    run(4000);
    Expect(S(ben.Lobby(), "state") == "joined" && steam.lobbies["109775240000000001"].members.size() == 2, "social: the friend is in the lobby");
    Expect(anna.InviteState() == "joined", "social: the host hears of it: " + anna.InviteState());
    Expect(anna.Send("lobby.invite", "\"friend\":" + cleoId) == "full", "social: a full lobby takes no invite");
    Expect(anna.Send("lobby.start") == "not_ready", "social: not before everyone is ready");
    Expect(anna.Send("lobby.ready", "\"ready\":true") == "ok" && !steam.lobbies["109775240000000001"].started, "social: the host readying does not start the match");
    ben.busyReady = 2;   // the game is still finishing the join
    Expect(ben.Send("lobby.ready", "\"ready\":true") == "ok", "social: ready");
    run(2000);
    Expect(B(ben.Lobby(), "ready") && anna.Lobby().Get("members")->items.size() == 2, "social: both see the lobby");
    Expect(ben.Send("lobby.leave") == "ok", "social: the friend leaves");
    run(3000);
    Expect(anna.InviteState().empty(), "social: a friend who left can be invited again: " + anna.InviteState());
    steam.lobbies["109775240000000001"].members[Bn] = true;   // and is back, ready, for the start
    run(3000);
    Expect(ben.Send("lobby.start") == "not_hosting", "social: only the host starts");
    Expect(anna.Send("lobby.start") == "ok" && steam.lobbies["109775240000000001"].started, "social: the host starts the match");
    run(2000);
    Expect(S(ben.Lobby(), "state") == "ingame", "social: in the match");

    // Already in a match.
    steam.lobbies.clear();
    now += 30000;
    run(2000);
    anna.Send("lobby.host", "\"max\":3");
    run(3000);
    ben.inMatch = true;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    const std::string notNow = ben.Item();
    Expect(ben.Join(notNow) == "in_match", "social: not while in a match");
    run(3000);
    Expect(anna.InviteState() == "in_match", "social: and the host is told");
    ben.inMatch = false;
    // Not final: out of the match, the same card's Join is taken up, and the host hears of that, not the old answer.
    Expect(ben.Join(notNow) == "ok", "social: a Join after 'in a match' is taken up once free");
    run(4000);
    Expect(anna.InviteState() == "joined", "social: and the host hears it: " + anna.InviteState());
    ben.Send("lobby.leave");
    run(3000);

    // Host cancel.
    now += 30000;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    const std::string invite = ben.Item();
    Expect(anna.Send("lobby.leave") == "ok" && steam.lobbies.empty(), "social: the host closes the lobby");
    Expect(ben.Join(invite) == "cancelled", "social: a cancelled invite cannot be joined");
    // An invite answered "not now" is still open: closing the lobby takes it back too.
    run(2000);
    anna.Send("lobby.host");
    run(3000);
    now += 30000;
    ben.inMatch = true;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    const std::string later = ben.Item();
    Expect(ben.Join(later) == "in_match", "social: in a match again");
    run(3000);
    ben.inMatch = false;
    Expect(anna.Send("lobby.leave") == "ok", "social: the host closes the lobby after a 'not now'");
    Expect(ben.Join(later) == "cancelled", "social: and the invite answered 'not now' is taken back");

    // Expiry.
    run(2000);
    anna.Send("lobby.host");
    run(3000);
    now += 30000;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    const std::string late = ben.Item();
    run(301000);
    Expect(ben.Join(late) == "expired", "social: an old invite is refused");
    Expect(anna.InviteState() == "expired", "social: and the host sees no answer: " + anna.InviteState());

    // The friend's game is closed: it is started, and the join follows.
    ben.up = false;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    Expect(ben.Join(ben.Item()) == "ok" && ben.startRequests == 1 && S(ben.Lobby(), "state") == "starting", "social: join starts the game");
    run(5000);
    Expect(anna.InviteState() == "starting", "social: the host sees it starting: " + anna.InviteState());
    ben.up = true;
    run(5000);
    Expect(S(ben.Lobby(), "state") == "joined" && anna.InviteState() == "joined", "social: joined once the game is up");

    // Lobby full by the time the game is up.
    ben.Send("lobby.leave");
    anna.Send("lobby.leave");
    run(2000);
    anna.Send("lobby.host", "\"max\":2");
    run(3000);
    now += 30000;
    ben.up = false;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    ben.Join(ben.Item());
    for (auto& [id, l] : steam.lobbies) l.members["somebody"] = true;
    steam.names["somebody"] = "Somebody";
    ben.up = true;
    run(5000);
    Expect(anna.InviteState() == "full" && Has(S(ben.Lobby(), "note"), "full"), "social: a full lobby is said at both ends");
    for (auto& [id, l] : steam.lobbies) l.members.erase("somebody");
    steam.names.erase("somebody");

    // The lobby closes while the friend's game is starting: the join finds it gone, and says so (not "full").
    now += 30000;
    ben.up = false;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    Expect(ben.Join(ben.Item()) == "ok", "social: accepted, the game starting");
    Expect(anna.Send("lobby.leave") == "ok", "social: the host closes the lobby meanwhile");
    ben.up = true;
    run(5000);
    Expect(Has(S(ben.Lobby(), "note"), "closed") && !Has(S(ben.Lobby(), "note"), "full"), "social: the lobby is gone: " + S(ben.Lobby(), "note"));
    anna.Send("lobby.host", "\"max\":2");
    run(3000);

    // Kept across a restart, mute, block, unfriend, off, forget.
    run(2000);
    ben.Start();
    Expect(ben.Friends().size() == 1, "social: links survive a restart");
    std::string file;
    L::ReadAll(dir + L"\\ben\\friends.bin", &file);
    Expect(!file.empty() && !Has(file, "Anna") && !Has(file, "7656119"), "social: kept encrypted");
    const std::string annaId = std::to_string(static_cast<int>(N(ben.Friends()[0], "id")));
    Expect(ben.Send("friend.set", "\"friend\":" + annaId + ",\"mute\":true") == "ok", "social: mute");
    now += 30000;
    anna.Send("lobby.invite", "\"friend\":" + benId);
    Expect(!mail.boxes[ben.Box()].items.back().ring, "social: a muted friend does not ring");
    Expect(ben.Send("friend.set", "\"friend\":" + annaId + ",\"block\":true") == "ok" && ben.Friends().empty(), "social: block");
    now += 30000;
    Expect(anna.Send("lobby.invite", "\"friend\":" + benId) == "no_friend", "social: a blocked friend's token is revoked");
    run(70000);
    Expect(ben.Friends().empty() && anna.Friends().size() == 1, "social: and their cards are ignored");
    ben.Send("friend.set", "\"friend\":" + annaId + ",\"block\":false");
    run(70000);
    Expect(ben.Friends().size() == 1 && anna.Friends().size() == 2, "social: unblocking lets the two link again");
    {   // Steam lists nobody at the end of one run of the game, and again as the next run starts, hours later: the
        // links stay (the next run's own empty minute is waited for).
        const auto were = steam.friends;
        steam.friends.clear();
        auto restart = [&](uint64_t after) {
            for (SocialPc* p : pcs) p->up = false;
            run(500);
            now += after;
            for (SocialPc* p : pcs) p->up = true;
            run(500);   // a game that is up again reads the list at once
        };
        restart(0);                    // empty: the minute starts
        restart(3ull * 3600 * 1000);
        Expect(ben.Friends().size() == 1 && anna.Friends().size() == 2, "social: an empty list from a game run before is not counted");
        steam.friends = were;
        run(11000);
    }
    steam.friends = {{A, Bn}};
    run(21000);
    Expect(anna.Friends().size() == 1 && cleo.Friends().empty(), "social: unfriending on Steam ends the link");
    Expect(mail.boxes[anna.Box()].grants.size() == 1, "social: and revokes the token");
    const std::string bens = ben.Box();
    Expect(ben.Send("invites.set", "\"on\":false") == "ok" && !mail.boxes.count(bens) && ben.Friends().empty(), "social: off deletes the mailbox and links");
    anna.social->Forget();
    Expect(mail.boxes.size() == 2 && GetFileAttributesW((dir + L"\\anna\\friends.bin").c_str()) == INVALID_FILE_ATTRIBUTES, "social: forget leaves nothing");
    // The relay is out of reach as invites go off: the box is deleted once it can be, also after a restart.
    const std::string malls = mallory.Box();
    mail.down = true;
    Expect(!malls.empty() && mallory.Send("invites.set", "\"on\":false") == "ok", "social: off with the relay away");
    run(3000);
    mallory.Start();
    mail.down = false;
    Expect(mail.boxes.count(malls), "social: the box is still there meanwhile");
    run(3000);
    Expect(!mail.boxes.count(malls), "social: and is deleted once the relay is back");
    // "Forget phone" with no helper running: every link goes at once, and the box is left for a helper to delete (one
    // with no phone paired does only that).
    const std::string cleos = cleo.Box();
    Expect(!cleos.empty() && mail.boxes.count(cleos), "social: a box to forget");
    cleo.social.reset();
    Expect(ph::ForgetFriendsOffline(dir + L"\\cleo"), "social: forgotten with no helper, the box is left to delete");
    cleo.Start();
    Expect(cleo.Box().empty() && cleo.Friends().empty() && cleo.social->DropsPending(), "social: and nothing else is kept");
    for (int i = 0; i < 10 && mail.boxes.count(cleos); ++i) {
        now += 500;
        cleo.social->TickDrops();
    }
    Expect(!mail.boxes.count(cleos) && !cleo.social->DropsPending(), "social: a helper with no phone deletes it");

    // Steam does not make a new lobby friends-only: it is not kept as the phone's table.
    mallory.friendsOnlyFails = true;
    Expect(mallory.LobbyOf().empty() && mallory.Send("lobby.host") == "ok", "social: host");
    run(3000);
    Expect(mallory.LobbyOf().empty() && Has(S(mallory.Lobby(), "note"), "friends-only"), "social: a lobby left public is closed, and said: " + S(mallory.Lobby(), "note"));
    mallory.friendsOnlyFails = false;

    // An older game has no lobbies.
    cleo.lobbies = false;
    cleo.up = false;
    run(1000);
    cleo.up = true;
    run(3000);
    Expect(!B(cleo.Lobby(), "available") && cleo.Send("lobby.host") == "no_lobby", "social: an older game offers no lobby");
}

// Table talk (protocol section 11): linked friends at the same table only, sealed, limited, in memory.
// Setting up the lobby with AI (protocol section 13): what the helper reads, checks and passes on.
void TestAi(const std::wstring& dir) {
    uint64_t now = 1000000;
    FakeSteam steam;
    const std::string A = "76561190000000001", Bn = "76561190000000002";
    steam.names = {{A, "Anna"}, {Bn, "Ben"}};
    steam.friends = {{A, Bn}};
    FakeMail mail;
    mail.now = &now;
    std::deque<std::pair<std::string, std::string>> wire;
    SocialPc anna(A, steam, mail, now, &wire, dir + L"\\ai-anna"), ben(Bn, steam, mail, now, &wire, dir + L"\\ai-ben");
    std::string sent;   // everything the phone was sent
    auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 500) {
            now += 500;
            for (SocialPc* p : {&anna, &ben}) p->social->Tick();
        }
    };
    auto ai = [](SocialPc& p) {
        p.out.clear();
        p.social->OnPhone(R"({"type":"sync"})");
        return p.Last("ai");
    };
    auto none = [&](SocialPc& p) { return S(ai(p), "type").empty(); };
    const std::string idle = R"({"v":1,"can":"ok"})";
    anna.ai = ben.ai = idle;

    run(2000);
    Expect(none(anna) && anna.aiReads == 0, "ai: no lobby, nothing asked of the game and nothing shown");
    Expect(anna.Send("ai.ask", "\"text\":\"x\",\"seen\":0") == "not_host", "ai: no lobby, no request");
    anna.Send("lobby.host", "\"max\":4");
    run(3000);
    Expect(S(ai(anna), "can") == "ok", "ai: the host is offered it");
    steam.lobbies.begin()->second.members[Bn] = false;
    run(3000);
    Expect(none(ben) && ben.aiReads == 0 && ben.Send("ai.ask", "\"text\":\"x\",\"seen\":0") == "not_host" &&
               ben.Send("ai.decide", "\"do\":\"use\",\"item\":1,\"rev\":\"r\"") == "not_host" && ben.aiCalls.empty(), "ai: a guest gets nothing");

    // Only a change is sent.
    anna.out.clear();
    run(5000);
    Expect(S(anna.Last("ai"), "type").empty(), "ai: the same state is not sent again");

    // The phone's words, cleaned; the limits.
    const std::string ask = "\"seen\":0,\"text\":";
    Expect(anna.Send("ai.ask", ask + R"("\u202e only\n\tmelee \u0007 ")") == "ok" && anna.aiCalls.back() == R"(ask {"text":"only melee","seen":0})", "ai: ask: " + (anna.aiCalls.empty() ? "" : anna.aiCalls.back()));
    Expect(anna.Send("ai.ask", ask + "\"again\"") == "rate" && anna.aiCalls.size() == 1, "ai: not twice in 5 s");
    now += 5000;
    for (const char* no : {"changed", "busy", "setup", "not_host", "failed"}) {
        anna.aiReply = std::string(R"({"ok":false,"code":")") + no + "\"}";
        Expect(anna.Send("ai.ask", ask + "\"x\"") == no, std::string("ai: a request the game turns down is not counted: ") + no);
    }
    anna.aiReply = R"({"ok":true,"code":"ok"})";
    anna.aiCalls.resize(1);
    Expect(anna.Send("ai.ask", ask + "\" \\u202a \"") == "empty" && anna.Send("ai.ask", "\"seen\":0") == "empty", "ai: nothing to ask");
    std::string e500, e501;
    for (int i = 0; i < 500; ++i) e500 += "\xC3\xA9";
    e501 = e500 + "x";
    Expect(anna.Send("ai.ask", ask + "\"" + e501 + "\"") == "too_long" && anna.aiCalls.size() == 1, "ai: 501 characters are too many");
    Expect(anna.Send("ai.ask", ask + "\"" + e500 + "  \"", "same") == "ok" && anna.aiCalls.size() == 2, "ai: 500 are not");
    Expect(anna.Send("ai.ask", ask + "\"" + e500 + "\"", "same") == "ok" && anna.aiCalls.size() == 2, "ai: a re-sent request is answered, not made again");
    for (int i = 0; i < 10; ++i) {
        now += 6000;
        Expect(anna.Send("ai.ask", ask + "\"x\"") == "ok", "ai: within the hour's twelve");
    }
    now += 6000;
    Expect(anna.Send("ai.ask", ask + "\"x\"") == "rate" && anna.aiCalls.size() == 12, "ai: twelve in an hour");
    now += 3600000;
    Expect(anna.Send("ai.ask", R"("text":"more of it","seen":4,"follow":"w-4-ab-7")") == "ok" &&
               anna.aiCalls.back() == R"(ask {"text":"more of it","seen":4,"follow":"w-4-ab-7"})", "ai: a follow-up names what it is about");

    // Working: the steps. Then the proposal, every field checked and cut.
    anna.ai = R"({"v":1,"can":"ok","job":{"n":3,"steps":["Looking","Writing\u202e the rules"]},"extra":"secret"})";
    run(1000);
    const json::Value job = ai(anna);
    Expect(job.Get("job") && job.Get("job")->Get("steps")->items.size() == 2 && job.Get("job")->Get("steps")->items[1].string == "Writing the rules" && !job.Get("extra"), "ai: the steps");
    Expect(anna.Send("ai.stop") == "ok" && anna.aiCalls.back() == "stop {}", "ai: stop");
    std::string rows;
    for (int i = 0; i < 45; ++i) rows += std::string(i ? "," : "") + R"({"label":"Row )" + std::to_string(i) + R"(","from":"1","to":"2"})";
    const std::string item = R"({"id":9,"rev":"w-9-aa-1","status":"waiting","from":"assistant","title":"A\u0000 <b>title</b>","summary":")" + std::string(900, 's') +
                             R"(","changes":[)" + rows + R"(,{"label":7},"x"],"more":2,"stale":false,"live":false,"undo":false,"doc":{"x":1}})";
    anna.ai = R"({"v":1,"can":"setup","item":)" + item + "}";
    run(1000);
    json::Value a = ai(anna);
    const json::Value* it = a.Get("item");
    Expect(S(a, "can") == "setup" && it && S(*it, "from") == "assistant" && S(*it, "title") == "A <b>title</b>" && S(*it, "summary").size() == 600 &&
               it->Get("changes")->items.size() == 40 && N(*it, "more") == 7 && !it->Get("doc"), "ai: a connected assistant's proposal, also with Claude not connected");
    now += 6000;
    const size_t calls = anna.aiCalls.size();
    Expect(anna.Send("ai.ask", ask + "\"x\"") == "setup" && anna.aiCalls.size() == calls, "ai: nothing to ask without Claude");
    Expect(anna.Send("ai.decide", R"("do":"use","item":9,"rev":"w-9-aa-1")") == "ok" && anna.aiCalls.back() == R"(decide {"do":"use","item":9,"rev":"w-9-aa-1"})", "ai: the decision names what was shown");
    for (const char* bad : {R"("do":"use","item":9)", R"("do":"rm","item":9,"rev":"r")", R"("do":"use","item":"9","rev":"r")", R"("do":"use","item":9,"rev":"a b")"})
        Expect(anna.Send("ai.decide", bad) == "failed", std::string("ai: not a decision: ") + bad);
    Expect(anna.aiCalls.size() == calls + 1, "ai: and the game never sees those");
    anna.aiReply = R"({"ok":false,"code":"changed"})";
    Expect(anna.Send("ai.decide", R"("do":"use","item":9,"rev":"old")") == "changed" && S(anna.Last("ai"), "type") == "ai", "ai: changed underneath: the phone is told what there is now");
    {   // the state first, then the refusal: the phone keeps the one only as long as the other stands
        size_t state = 0, ack = 0;
        for (size_t i = 0; i < anna.out.size(); ++i) {
            const std::string type = S(P(anna.out[i]), "type");
            if (type == "ai") state = i + 1;
            if (type == "ack") ack = i + 1;
        }
        Expect(state && ack && state < ack, "ai: what there is now comes before the refusal");
    }
    anna.aiReply = R"({"ok":false,"code":"invalid"})";
    Expect(anna.Send("ai.decide", R"("do":"use","item":9,"rev":"w-9-aa-1")") == "invalid", "ai: rules that do not pass any more");
    anna.aiReply = R"({"ok":false,"code":"refused"})";
    Expect(anna.Send("ai.stop") == "off", "ai: refused by the game");
    anna.aiReply = R"({"ok":false,"code":"something else <b>"})";
    Expect(anna.Send("ai.stop") == "failed", "ai: an unknown code");
    anna.aiReply = R"({"ok":true,"code":"ok"})";

    // What is not a proposal, or not this version, is left out.
    for (const char* bad : {R"({"id":0,"rev":"r","status":"waiting","from":"claude"})", R"({"id":1,"rev":"","status":"waiting","from":"claude"})",
                            R"({"id":1,"rev":"r","status":"x","from":"claude"})", R"({"id":1,"rev":"r","status":"waiting","from":"Steam"})", "[]"}) {
        anna.ai = std::string(R"({"v":1,"can":"ok","item":)") + bad + "}";
        run(1000);
        Expect(!ai(anna).Get("item"), std::string("ai: no proposal: ") + bad);
    }
    for (const char* bad : {R"({"v":2,"can":"ok"})", R"({"v":1,"can":"off"})", R"({"v":1,"can":"maybe"})", R"({})"}) {
        anna.ai = idle;
        run(1000);
        anna.out.clear();
        anna.ai = bad;
        run(1000);
        Expect(S(anna.Last("ai"), "can") == "off" && none(anna), std::string("ai: taken away: ") + bad);
        Expect(anna.Send("ai.stop") == "off", "ai: and off to a command");
    }

    // A game without it is asked less often; nobody looking, not at all.
    anna.ai.clear();
    run(6000);
    anna.aiReads = 0;
    run(20000);
    Expect(anna.aiReads >= 3 && anna.aiReads <= 5 && none(anna), "ai: an older game is asked every 5 s: " + std::to_string(anna.aiReads));
    anna.ai = idle;
    run(6000);
    anna.social->SetPhoneHere(false);
    anna.aiReads = 0;
    run(5000);
    Expect(anna.aiReads == 0, "ai: nobody looking");
    anna.social->SetPhoneHere(true);
    run(1000);

    // The match starts, or the lobby goes: it goes with it.
    anna.out.clear();
    steam.lobbies.begin()->second.started = true;
    run(2000);
    Expect(S(anna.Last("ai"), "can") == "off" && anna.Send("ai.ask", ask + "\"x\"") == "in_match", "ai: gone in a match");
    steam.lobbies.begin()->second.started = false;
    run(2000);
    Expect(S(anna.Last("ai"), "can") == "ok" || S(ai(anna), "can") == "ok", "ai: back in the lobby");
    anna.up = false;
    run(1000);
    Expect(anna.Send("ai.stop") == "no_game" && none(anna), "ai: the game has gone");
    for (const char* w : {"melee", "more of it", "title", "Row", "Looking", "again"}) Expect(!Has(anna.logged, w), std::string("ai: not in the log: ") + w);
    Expect(Has(anna.logged, "ai: ask from the phone: ok"), "ai: the log says that something was asked");
}

// Saved matches from the host's phone (section 13, "Saved matches"): no AI in it, only an id from the list sent.
void TestPresets(const std::wstring& dir) {
    uint64_t now = 1000000;
    FakeSteam steam;
    const std::string A = "76561190000000001", Bn = "76561190000000002";
    steam.names = {{A, "Anna"}, {Bn, "Ben"}};
    steam.friends = {{A, Bn}};
    FakeMail mail;
    mail.now = &now;
    std::deque<std::pair<std::string, std::string>> wire;
    SocialPc anna(A, steam, mail, now, &wire, dir + L"\\presets-anna"), ben(Bn, steam, mail, now, &wire, dir + L"\\presets-ben");
    auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 500) {
            now += 500;
            for (SocialPc* p : {&anna, &ben}) p->social->Tick();
        }
    };
    auto shown = [](SocialPc& p) {
        p.out.clear();
        p.social->OnPhone(R"({"type":"sync"})");
        return p.Last("presets");
    };
    auto none = [&](SocialPc& p) { return S(shown(p), "type").empty(); };
    const std::string list = R"({"v":1,"can":"ok","more":1,"list":[{"id":"short-turns","name":"Short\u202e turns","about":"Standard, 2 changes","ok":true,"doc":{"x":1}},)"
                             R"({"id":"sandy","name":"Sandy","ok":false,"why":"mod","needs":"Sandtide","about":"x"},{"id":"Bad Id","name":"x","ok":true},)"
                             R"({"id":"odd","name":"Odd","ok":false,"why":"<b>"},{"id":"noname","ok":true},{"id":"short-turns","name":"Again","ok":true}]})";
    // Landsraad with the AI turned off: saved matches need no Claude.
    anna.ai = ben.ai = R"({"v":1,"can":"off"})";
    anna.presets = ben.presets = list;
    run(2000);
    Expect(none(anna) && anna.presetReads == 0, "presets: no lobby, nothing asked of the game and nothing shown");
    Expect(anna.Send("presets.use", R"("preset":"short-turns")") == "not_host", "presets: no lobby, nothing used");
    anna.Send("lobby.host", "\"max\":4");
    run(3000);
    json::Value p = shown(anna);
    const json::Value* l = p.Get("list");
    Expect(S(p, "can") == "ok" && S(anna.Last("ai"), "type").empty() && l && l->items.size() == 3 && N(p, "more") == 1,
           "presets: the host gets the list, also with the AI off; what is not an entry is left out");
    Expect(l && l->items.size() == 3 && S(l->items[0], "name") == "Short turns" && B(l->items[0], "ok") && S(l->items[0], "about") == "Standard, 2 changes" &&
               !l->items[0].Get("doc"), "presets: an entry, cleaned");
    Expect(l && l->items.size() == 3 && !B(l->items[1], "ok") && S(l->items[1], "why") == "mod" && S(l->items[1], "needs") == "Sandtide" && !l->items[1].Get("about"),
           "presets: one that needs a mod, and which");
    Expect(l && l->items.size() == 3 && S(l->items[2], "why") == "broken", "presets: a reason this helper does not know is 'broken'");
    steam.lobbies.begin()->second.members[Bn] = false;
    run(3000);
    Expect(none(ben) && ben.presetReads == 0 && ben.Send("presets.use", R"("preset":"short-turns")") == "not_host" && ben.presetCalls.empty(), "presets: a guest gets nothing");

    // Use: only an id of the list, one in a second.
    Expect(anna.Send("presets.use", R"("preset":"short-turns")") == "ok" && anna.presetCalls.size() == 1 && anna.presetCalls.back() == R"(use {"id":"short-turns"})",
           "presets: use names the id, and nothing else");
    Expect(anna.Send("presets.use", R"("preset":"short-turns")") == "rate" && anna.presetCalls.size() == 1, "presets: not twice in a second");
    now += 1000;
    for (const auto& [bad, code] : std::vector<std::pair<std::string, std::string>>{{R"("preset":"sandy")", "invalid"}, {R"("preset":"odd")", "invalid"},
             {R"("preset":"Bad Id")", "changed"}, {R"("preset":"nothere")", "changed"}, {R"("preset":5)", "changed"}, {"", "changed"}, {R"("preset":"noname")", "changed"}})
        Expect(anna.Send("presets.use", bad) == code, "presets: " + (bad.empty() ? std::string("no id") : bad) + " -> " + code);
    Expect(anna.presetCalls.size() == 1, "presets: and the game never sees those");

    // In use: what changed, cut; Undo names what was shown.
    std::string rows;
    for (int i = 0; i < 45; ++i) rows += std::string(i ? "," : "") + R"({"label":"Row )" + std::to_string(i) + R"(","from":"1","to":"2"})";
    anna.presets = R"({"v":1,"can":"ok","list":[{"id":"short-turns","name":"Short turns","ok":true}],"used":{"id":"short-turns","name":"Short\u0000 turns","rev":"p-short-turns-7","changes":[)" +
                   rows + R"(],"more":0,"live":true,"undo":true,"doc":{"x":1}}})";
    run(2000);
    p = shown(anna);
    const json::Value* u = p.Get("used");
    Expect(u && S(*u, "id") == "short-turns" && S(*u, "name") == "Short turns" && S(*u, "rev") == "p-short-turns-7" && u->Get("changes")->items.size() == 40 &&
               N(*u, "more") == 5 && B(*u, "live") && B(*u, "undo") && !u->Get("doc"), "presets: in use, what changed, at most 40 rows");
    Expect(anna.Send("presets.undo", R"("preset":"short-turns","rev":"old")") == "changed" && anna.Send("presets.undo", R"("preset":"sandy","rev":"p-short-turns-7")") == "changed" &&
               anna.presetCalls.size() == 1, "presets: an Undo of something else is not passed on");
    Expect(anna.Send("presets.undo", R"("preset":"short-turns")") == "failed" && anna.Send("presets.undo", R"("preset":"short-turns","rev":"a b")") == "failed", "presets: not an Undo");
    Expect(anna.Send("presets.undo", R"("preset":"short-turns","rev":"p-short-turns-7")") == "ok" && anna.presetCalls.back() == R"(undo {"id":"short-turns","rev":"p-short-turns-7"})",
           "presets: Undo, at once after a use");

    // The game's answers.
    for (const char* no : {"changed", "conflict", "invalid", "not_host", "in_match"}) {
        now += 1000;
        anna.presetsReply = std::string(R"({"ok":false,"code":")") + no + "\"}";
        Expect(anna.Send("presets.use", R"("preset":"short-turns")") == no, std::string("presets: the game says ") + no);
    }
    now += 1000;
    anna.presetsReply = R"({"ok":false,"code":"refused"})";
    Expect(anna.Send("presets.use", R"("preset":"short-turns")") == "off", "presets: refused by the game");
    now += 1000;
    anna.presetsReply = R"({"ok":false,"code":"<b>"})";
    Expect(anna.Send("presets.use", R"("preset":"short-turns")") == "failed", "presets: an unknown code");
    now += 1000;
    anna.presetsReply = R"({"ok":false,"code":"changed"})";
    anna.Send("presets.use", R"("preset":"short-turns")");
    {   // what there is now, then the refusal
        size_t state = 0, ack = 0;
        for (size_t i = 0; i < anna.out.size(); ++i) {
            const std::string type = S(P(anna.out[i]), "type");
            if (type == "presets") state = i + 1;
            if (type == "ack") ack = i + 1;
        }
        Expect(state && ack && state < ack, "presets: changed underneath: what there is now comes before the refusal");
    }
    anna.presetsReply = R"({"ok":true,"code":"ok"})";
    anna.presets = R"({"v":1,"can":"ok","list":{},"more":0})";   // Lua's empty table
    run(2000);
    p = shown(anna);
    Expect(p.Get("list") && p.Get("list")->IsArray() && p.Get("list")->items.empty() && !p.Get("used"), "presets: none saved yet");

    // An older Landsraad has the AI methods and not these: the phone says the PC needs updating. No Landsraad: nothing.
    anna.presets.clear();
    run(6000);
    Expect(S(shown(anna), "can") == "old" && !shown(anna).Get("list") && anna.Send("presets.use", R"("preset":"short-turns")") == "old", "presets: an older Landsraad");
    anna.ai.clear();
    run(6000);
    Expect(none(anna) && anna.Send("presets.use", R"("preset":"short-turns")") == "off", "presets: no Landsraad, nothing shown");
    anna.ai = R"({"v":1,"can":"off"})";
    anna.presets = R"({"v":1,"can":"off"})";
    run(6000);
    Expect(none(anna), "presets: off on the PC, nothing shown");
    anna.presets = list;
    run(3000);
    Expect(S(shown(anna), "can") == "ok", "presets: back");

    // The match starts, or the game goes: it goes with it.
    anna.out.clear();
    steam.lobbies.begin()->second.started = true;
    run(2000);
    Expect(S(anna.Last("presets"), "can") == "off" && anna.Send("presets.use", R"("preset":"short-turns")") == "in_match", "presets: gone in a match");
    steam.lobbies.begin()->second.started = false;
    run(3000);
    Expect(S(shown(anna), "can") == "ok", "presets: back in the lobby");
    anna.up = false;
    run(1000);
    Expect(anna.Send("presets.use", R"("preset":"short-turns")") == "no_game" && none(anna), "presets: the game has gone");
    for (const char* w : {"Short", "Sandy", "short-turns", "Row"}) Expect(!Has(anna.logged, w), std::string("presets: not in the log: ") + w);
    Expect(Has(anna.logged, "presets: use from the phone: ok") && Has(anna.logged, "presets: undo from the phone: ok"), "presets: the log says what was done");
}

// A local match (section 14).
void TestLocal(const std::wstring& dir) {
    uint64_t now = 1000000;
    FakeSteam steam;
    const std::string A = "76561190000000001";
    steam.names = {{A, "Anna"}};
    FakeMail mail;
    mail.now = &now;
    std::deque<std::pair<std::string, std::string>> wire;
    SocialPc pc(A, steam, mail, now, &wire, dir + L"\\local");
    auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 500) {
            now += 500;
            pc.social->Tick();
        }
    };
    auto local = [&] {
        pc.out.clear();
        pc.social->OnPhone(R"({"type":"sync"})");
        return pc.Last("local");
    };
    const std::string pick = R"("opponents":2,"skill":1,"worms":4,"mode":"vanilla/FE.Scheme.Standard","map":"")";
    const std::string want = R"(start {"opponents":2,"skill":1,"worms":4,"mode":"vanilla/FE.Scheme.Standard","map":""})";

    run(2000);
    Expect(!B(local(), "available") && pc.Send("local.start", pick) == "no_local" && pc.localCalls.empty(), "local: an older game has none");
    pc.hasLocal = true;
    pc.up = false;
    run(1000);
    pc.up = true;
    run(2000);
    json::Value m = local();
    Expect(B(m, "available") && S(m, "state") == "menu" && S(m, "match").empty(), "local: at the menu");
    const json::Value o = pc.Last("local.options");
    Expect(o.Get("modes") && o.Get("modes")->items.size() == 1 && S(o.Get("maps")->items[0], "title") == "Diner <b>Might" && o.Get("maps")->items.size() == 1 &&
               !o.Get("extra") && N(o, "wormsTotal") == 16, "local: what is offered, cleaned");
    const int reads = pc.optionReads;
    run(10000);
    Expect(pc.optionReads == reads, "local: not asked for all the time");

    for (const char* bad : {R"("opponents":0,"skill":1,"worms":4)", R"("opponents":1.5,"skill":1,"worms":4)", R"("opponents":1,"worms":4)", R"("opponents":"1","skill":1,"worms":4)"})
        Expect(pc.Send("local.start", bad) == "bad_request", std::string("local: refused: ") + bad);
    Expect(pc.localCalls.empty(), "local: and the game never asked");
    Expect(pc.Send("local.start", pick + R"(,"rules":{"x":1},"exec":"y")", "one") == "ok" && pc.localCalls.size() == 1 && pc.localCalls[0] == want, "local: only the known fields go on: " + (pc.localCalls.empty() ? "" : pc.localCalls[0]));
    Expect(pc.Send("local.start", pick, "one") == "ok" && pc.localCalls.size() == 1, "local: a re-sent start is answered, not made again");
    Expect(S(local(), "state") == "starting" && pc.Send("local.start", pick) == "busy" && pc.Send("lobby.host", "\"max\":4") == "busy", "local: one thing at a time");
    pc.localPending = false;
    pc.localState = "match";
    pc.localMatch = "9-1";
    run(1500);
    m = local();
    Expect(S(m, "state") == "match" && S(m, "match") == "9-1" && B(m, "ours") && S(m, "note").empty(), "local: playing");

    pc.localRefuse = "in_match";
    Expect(pc.Send("local.start", pick) == "in_match" && S(local(), "state") == "match", "local: over a match: refused, nothing under way");
    pc.localRefuse = "changed";
    Expect(pc.Send("local.start", pick + R"(,"replace":"9-0")") == "changed" && Has(pc.localCalls.back(), R"("replace":"9-0")"), "local: another match than the one confirmed");
    Expect(pc.Send("local.end", R"("match":"9-0")") == "changed", "local: the same for ending one");
    pc.localRefuse.clear();
    Expect(pc.Send("local.end", R"("match":"9-1")") == "ok" && pc.localCalls.back() == R"(end {"match":"9-1"})", "local: end");
    run(1000);
    Expect(S(local(), "state") == "ending", "local: ending");
    pc.localPending = false, pc.localError = "paused";
    run(1500);
    m = local();
    Expect(S(m, "state") == "match" && Has(S(m, "note"), "paused"), "local: a paused match does not end, and the phone is told why: " + S(m, "note"));
    pc.localError.clear();
    Expect(pc.Send("local.end", R"("match":"9-1")") == "ok" && S(local(), "note").empty(), "local: asked again");
    pc.localStale = 1, pc.localPending = false, pc.localError = "paused";
    run(3000);
    Expect(Has(S(local(), "note"), "paused"), "local: an answer from before the order does not lose the reason");
    pc.localMatch = "9-2";
    run(1500);
    Expect(S(local(), "note").empty(), "local: another match: the note about the paused one goes");
    pc.localError.clear();
    Expect(pc.Send("local.end", R"("match":"9-2")") == "ok", "local: and that one is ended");
    pc.localPending = false, pc.localError = "paused";
    run(1500);
    Expect(Has(S(local(), "note"), "paused"), "local: paused as well");
    pc.localState = "menu", pc.localMatch.clear(), pc.localPlayed = true;
    run(1500);
    Expect(S(local(), "state") == "menu" && B(local(), "played"), "local: over: the same again is offered");
    Expect(S(local(), "note").empty(), "local: no match: nothing is paused: " + S(local(), "note"));
    pc.localError.clear();

    pc.Send("local.start", pick);
    pc.localPending = false;
    pc.localError = "not_started";
    run(1500);
    Expect(S(local(), "state") == "menu" && Has(S(local(), "note"), "didn't start"), "local: a start that failed is said");
    pc.localError.clear();

    // The game closed: started first, asked once its menus are up.
    pc.up = false;
    run(1000);
    const size_t calls = pc.localCalls.size();
    const int starts = pc.startRequests;
    Expect(S(local(), "state") == "closed" && pc.Send("local.start", pick) == "ok" && pc.startRequests == starts + 1 && S(local(), "state") == "starting", "local: the game is started first");
    run(30000);
    pc.up = true;
    pc.localState = "none";
    run(5000);
    Expect(pc.localCalls.size() == calls, "local: not asked while it loads");
    pc.localState = "menu";
    pc.localRefuse = "busy";
    run(3000);
    Expect(S(local(), "state") == "starting", "local: busy for a moment: asked again");
    pc.localRefuse.clear();
    run(2000);
    Expect(pc.localCalls.back() == want && S(local(), "state") == "starting", "local: then the match");
    pc.localPending = false, pc.localState = "match", pc.localMatch = "10-1";
    run(1500);
    Expect(S(local(), "state") == "match", "local: on");

    // The helper loses the game for a moment while the phone's own match loads: that match is the one asked for.
    pc.localState = "menu", pc.localMatch.clear();
    run(1500);
    Expect(pc.Send("local.start", pick) == "ok" && pc.localPending, "local: one more");
    pc.up = false;
    run(1000);
    pc.up = true;
    const size_t before = pc.localCalls.size();
    pc.localRefuse = "busy";
    run(40000);
    Expect(S(local(), "state") == "starting" && pc.localCalls.size() == before, "local: back while it loads: waited for, not asked again");
    pc.localRefuse = "in_match", pc.localPending = false, pc.localState = "match", pc.localMatch = "10-2";
    run(1500);
    Expect(S(local(), "state") == "match" && S(local(), "note").empty(), "local: on, and nothing went wrong: " + S(local(), "note"));
    pc.localRefuse.clear(), pc.localState = "menu", pc.localMatch.clear();
    run(1500);
    pc.Send("local.start", pick);
    pc.up = false;
    run(1000);
    pc.up = true, pc.localRefuse = "in_match", pc.localPending = false, pc.localState = "match", pc.localMatch = "10-3";
    run(1500);
    Expect(S(local(), "state") == "match" && S(local(), "note").empty(), "local: back when it is on: " + S(local(), "note"));
    pc.localRefuse.clear(), pc.localState = "menu", pc.localMatch.clear();
    run(1500);
    pc.localLost = true;
    Expect(pc.Send("local.start", pick) == "ok", "local: the answer is lost");
    pc.localRefuse = "in_match", pc.localPending = false, pc.localState = "match", pc.localMatch = "10-4";
    run(3000);
    Expect(S(local(), "state") == "match" && S(local(), "note").empty(), "local: and the match is on all the same: " + S(local(), "note"));
    Expect(pc.Send("local.start", pick) == "in_match", "local: a new start over it is still asked about");
    pc.localRefuse.clear();

    pc.up = false, pc.localState = "menu", pc.localMatch.clear();
    run(1000);
    pc.Send("local.start", pick);
    pc.social->StartFailed("The game's launcher is waiting on your PC. Press Play there.");
    Expect(S(local(), "state") == "closed" && Has(S(local(), "note"), "Press Play"), "local: the game could not be started: why");
    pc.Send("local.start", pick);
    run(301000);
    Expect(S(local(), "state") == "closed" && Has(S(local(), "note"), "in time"), "local: given up after five minutes");

    pc.up = true;
    run(2000);
    pc.Send("lobby.host", "\"max\":4");
    run(2000);
    Expect(pc.Send("local.start", pick) == "in_lobby", "local: not out of a lobby");
}

void TestChat(const std::wstring& dir) {
    std::string clean;
    Expect(ph::CleanChatText("  Hi\x01 there\xE2\x80\xAE!\xE2\x81\xA6  ", &clean) == ph::ChatTextIs::Ok && clean == "Hi there!", "chat text: controls and bidi out, trimmed: " + clean);
    Expect(ph::CleanChatText(" \t ", &clean) == ph::ChatTextIs::Empty, "chat text: nothing left is empty");
    Expect(ph::CleanChatText("a\xC0\xAF", &clean) == ph::ChatTextIs::Bad && ph::CleanChatText("\xED\xA0\x80", &clean) == ph::ChatTextIs::Bad,
           "chat text: overlong and surrogate UTF-8 refused");
    Expect(ph::CleanChatText(std::string(120, 'x'), &clean) == ph::ChatTextIs::Ok && ph::CleanChatText(std::string(121, 'x'), &clean) == ph::ChatTextIs::TooLong,
           "chat text: 120 characters");
    std::string fours;
    for (int i = 0; i < 101; ++i) fours += "\xF0\x9F\x8E\x89";   // 101 characters, 404 bytes
    Expect(ph::CleanChatText(fours, &clean) == ph::ChatTextIs::TooLong, "chat text: 400 bytes");

    uint64_t now = 5000000;
    FakeSteam steam;
    const std::string A = "76561190000000011", Bn = "76561190000000012", C = "76561190000000013";
    steam.names = {{A, "Anna"}, {Bn, "Ben"}, {C, "Cleo"}};
    steam.friends = {{A, Bn}, {A, C}};   // Ben and Cleo are not friends of each other
    FakeMail mail;
    mail.now = &now;
    std::deque<std::pair<std::string, std::string>> wire;
    SocialPc anna(A, steam, mail, now, &wire, dir + L"\\chat-anna"), ben(Bn, steam, mail, now, &wire, dir + L"\\chat-ben"),
        cleo(C, steam, mail, now, &wire, dir + L"\\chat-cleo");
    std::vector<SocialPc*> pcs{&anna, &ben, &cleo};
    std::string onWire;
    bool deliver = true;
    auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 250) {
            now += 250;
            for (SocialPc* p : pcs) p->social->Tick();
            while (!wire.empty()) {
                const auto [to, msg] = wire.front();
                wire.pop_front();
                onWire += msg + "\n";
                if (deliver)
                    for (SocialPc* p : pcs)
                        if (p->sid == to && p->up) p->social->OnFriendMessage(P(msg));
            }
        }
    };
    auto chat = [](SocialPc& p) {
        p.out.clear();
        p.social->OnPhone(R"({"type":"sync"})");
        return p.Last("chat");
    };
    auto items = [&](SocialPc& p) {
        const json::Value c = chat(p);
        const json::Value* i = c.Get("items");
        return i && i->IsArray() ? i->items : std::vector<json::Value>{};
    };
    auto say = [](SocialPc& p, const std::string& fields) { return p.Send("chat.send", fields); };

    for (SocialPc* p : pcs) p->Send("invites.set", "\"on\":true");
    run(40000);
    Expect(anna.Friends().size() == 2 && ben.Friends().size() == 1, "chat: linked");
    Expect(N(chat(anna), "peers") == 0 && say(anna, R"("k":"line","l":"ready")") == "nobody", "chat: nobody to talk to outside a lobby");

    // Anna hosts, Ben joins: they become peers by themselves. The lobby's id is a long one, as Steam's are: a short one
    // (two or three characters) turns up in sealed text by chance.
    steam.next = 109775240;
    anna.Send("lobby.host", "\"max\":4");
    run(2000);
    const std::string lobby = anna.LobbyOf();
    steam.lobbies[lobby].members[Bn] = false;
    onWire.clear();
    run(3000);
    Expect(N(chat(anna), "peers") == 1 && N(chat(ben), "peers") == 1, "chat: two linked friends at one table are peers");
    Expect(!Has(onWire, "hi") || Has(onWire, "melange-chat"), "chat: the hi is a sealed card");
    Expect(lobby.size() > 8 && !Has(onWire, lobby) && !Has(onWire, "\"k\"") && !Has(onWire, "\"k\\\""), "chat: nothing readable on the wire: " + onWire.substr(0, 200));

    onWire.clear();
    Expect(say(anna, R"("k":"line","l":"ready")") == "ok", "chat: a quick line");
    run(500);
    std::vector<json::Value> b = items(ben), a = items(anna);
    Expect(b.size() == 1 && S(b[0], "k") == "line" && S(b[0], "l") == "ready" && S(b[0], "name") == "Anna" &&
               N(b[0], "seat") == 0 && N(b[0], "from") > 0,
           "chat: Ben hears it, named from his own records, at Anna's seat");
    Expect(a.size() == 1 && N(a[0], "from") == 0, "chat: Anna sees her own as hers");
    Expect(Has(onWire, "melange-chat") && !Has(onWire, "ready"), "chat: the line's id is sealed");

    Expect(say(ben, "\"k\":\"text\",\"x\":\"  <b>tea?</b>\\u202e  \"") == "ok", "chat: text");
    run(500);
    a = items(anna);
    Expect(a.size() == 2 && S(a[1], "x") == "<b>tea?</b>" && S(a[1], "k") == "text", "chat: text arrives cleaned, as it was typed: " + S(a.back(), "x"));
    b = items(ben);
    Expect(N(a[0], "seat") == 0 && N(a[1], "seat") == 1 && N(b[0], "seat") == 0 && N(b.back(), "seat") == 1,
           "chat: a seat is the same on every PC (each lists its own player first)");
    Expect(say(ben, "\"k\":\"text\",\"x\":\"" + std::string(121, 'x') + "\"") == "too_long", "chat: too long is refused at the sender");
    Expect(say(ben, R"("k":"text","x":"   ")") == "bad_request" && say(ben, R"("k":"shout","x":"hi")") == "bad_request" &&
               say(ben, R"("k":"line","l":"<script>")") == "bad_request",
           "chat: empty text, an unknown kind and a bad line id are refused");
    const std::string id = "same-id";
    const size_t before = items(anna).size();
    Expect(ben.Send("chat.send", R"("k":"line","l":"oops")", id) == "ok" && ben.Send("chat.send", R"("k":"line","l":"oops")", id) == "ok", "chat: a repeated id");
    run(500);
    Expect(items(anna).size() == before + 1, "chat: and no second effect");

    // Rate: five in ten seconds.
    now += 11000;
    run(250);
    int okCount = 0;
    for (int i = 0; i < 6; ++i) okCount += say(anna, R"("k":"line","l":"nice")") == "ok";
    Expect(okCount == 5 && say(anna, R"("k":"line","l":"nice")") == "rate", "chat: the sixth in ten seconds is refused");
    run(500);
    now += 11000;
    Expect(say(anna, R"("k":"line","l":"nice")") == "ok", "chat: and allowed again after");
    // The game refuses the send (its own limit per friend): not "ok", and not shown as said.
    now += 11000;
    run(500);
    const size_t mine = items(anna).size();
    anna.sendRefused = true;
    Expect(say(anna, R"("k":"line","l":"nice")") == "rate" && items(anna).size() == mine, "chat: a send the game refused is not taken as sent");
    anna.sendRefused = false;

    // What the receiver drops: replays, another lobby, a stranger, a forged sender, junk.
    run(500);
    const size_t had = items(ben).size();
    std::string last;
    for (size_t p = 0, q; (q = onWire.find('\n', p)) != std::string::npos; p = q + 1) last = onWire.substr(p, q - p);
    ben.social->OnFriendMessage(P(last));
    Expect(items(ben).size() == had, "chat: a replayed packet is dropped");
    ben.social->OnFriendMessage(P(jm::Obj().Str("from", C).Str("data", S(P(last), "data")).End()));
    Expect(items(ben).size() == had, "chat: a packet from someone else is dropped");
    ben.social->OnFriendMessage(P(jm::Obj().Str("from", A).Str("data", R"({"m":"melange-chat","v":1,"box":"x","d":"AAAA"})").End()));
    ben.social->OnFriendMessage(P(jm::Obj().Str("from", A).Str("data", R"({"m":"melange-chat","v":1})").End()));
    Expect(items(ben).size() == had, "chat: junk is dropped");

    // Cleo is linked with Anna but not at the table: she hears nothing; at the table she is a peer of Anna only.
    say(anna, R"("k":"line","l":"gg")");
    run(500);
    Expect(items(cleo).empty() && N(chat(cleo), "peers") == 0, "chat: a linked friend at another table hears nothing");
    steam.lobbies[lobby].members[C] = false;
    run(3000);
    Expect(N(chat(anna), "peers") == 2 && N(chat(cleo), "peers") == 1 && N(chat(ben), "peers") == 1, "chat: three at a table, pairwise links only");
    now += 11000;
    say(ben, R"("k":"line","l":"hello")");
    run(500);
    Expect(items(cleo).empty(), "chat: guests not linked with each other do not hear each other");

    // The match: the same table.
    steam.lobbies[lobby].started = true;
    run(2000);
    Expect(S(ben.Lobby(), "state") == "ingame" && N(chat(ben), "peers") == 1 && !items(ben).empty(), "chat: carries on into the match");
    now += 11000;
    Expect(say(ben, R"("k":"line","l":"rude")") == "ok", "chat: in the match");
    run(500);
    Expect(S(items(anna).back(), "l") == "rude", "chat: heard in the match");

    // Block: dropped at the helper, and what they said goes.
    const std::string annaId = std::to_string(static_cast<int>(N(ben.Friends()[0], "id")));
    ben.Send("friend.set", "\"friend\":" + annaId + ",\"block\":true");
    Expect(N(chat(ben), "peers") == 0, "chat: a blocked friend is no peer");
    for (const json::Value& i : items(ben)) Expect(N(i, "from") == 0, "chat: their lines are gone on block");
    now += 11000;
    say(anna, R"("k":"line","l":"nice")");
    run(500);
    for (const json::Value& i : items(ben)) Expect(N(i, "from") == 0, "chat: and nothing more of theirs arrives");
    ben.Send("friend.set", "\"friend\":" + annaId + ",\"block\":false");

    // A new table starts empty; nothing was written to disk; the log has no words.
    const std::string tableA = S(chat(anna), "table");
    Expect(!tableA.empty() && S(chat(ben), "table").size() == tableA.size(), "chat: the table is named to the phone");
    now += 11000;
    Expect(say(anna, "\"table\":\"" + tableA + "\",\"k\":\"line\",\"l\":\"nice\"") == "ok", "chat: a line named for this table");
    steam.lobbies.clear();
    run(2000);
    Expect(items(anna).empty() && N(chat(anna), "peers") == 0 && S(chat(anna), "table").empty(), "chat: leaving the table empties it");
    Expect(say(anna, "\"table\":\"" + tableA + "\",\"k\":\"line\",\"l\":\"gg\"") == "moved", "chat: a line for a table left is refused");
    anna.Send("lobby.host", "\"max\":4");
    run(2000);
    steam.lobbies[anna.LobbyOf()].members[Bn] = false;
    run(3000);
    const std::string tableB = S(chat(anna), "table");
    now += 11000;
    Expect(N(chat(anna), "peers") == 1 && !tableB.empty() && tableB != tableA, "chat: the next table has a new name");
    Expect(say(anna, "\"table\":\"" + tableA + "\",\"k\":\"line\",\"l\":\"gg\"") == "moved" && items(ben).empty(),
           "chat: and a line for the last one is not said at it");
    Expect(say(anna, "\"table\":\"" + tableB + "\",\"k\":\"line\",\"l\":\"gg\"") == "ok", "chat: one for it is");
    steam.lobbies.clear();
    run(2000);
    std::string file;
    L::ReadAll(dir + L"\\chat-anna\\friends.bin", &file);
    std::string text;
    Expect(!Has(file, "tea") && !Has(file, "rude"), "chat: nothing of it on disk");
}

// ---------------------------------------------------------------- the whole helper
struct FakeRelay {
    mg_context* ctx = nullptr;
    int port = 0;
    std::mutex mx;
    struct Conn {
        std::string role, room;   // role "": not joined
    };
    struct Room {
        std::string hostToken, joinHash;
        int notifies = 0;
    };
    std::map<mg_connection*, Conn> conns;
    std::map<std::string, Room> rooms;
    std::string first, joinHash;   // the first room there was, and its token's hash
    int Notifies(const std::string& room) {
        std::lock_guard lk(mx);
        return rooms["/r/" + cr::B64(room)].notifies;
    }
    std::atomic<int> leaked{0};
    std::atomic<bool> down{false};   // takes nobody in; who is there stays

    static void Text(mg_connection* c, const std::string& s) { mg_websocket_write(c, MG_WEBSOCKET_OPCODE_TEXT, s.data(), s.size()); }
    static int Data(mg_connection* c, int bits, char* data, size_t len, void* self) {
        auto& r = *static_cast<FakeRelay*>(self);
        const int op = bits & 0x0f;
        if (op == MG_WEBSOCKET_OPCODE_CONNECTION_CLOSE) return 0;
        const std::string msg(data, len);
        std::lock_guard lk(r.mx);
        Conn& self_ = r.conns[c];
        std::string& me = self_.role;
        if (self_.room.empty()) self_.room = mg_get_request_info(c)->local_uri;
        if (r.first.empty()) r.first = self_.room;
        Room& room = r.rooms[self_.room];
        const auto peerOf = [&](const std::string& role) -> mg_connection* {
            for (auto& [conn, i] : r.conns)
                if (i.role == role && i.room == self_.room) return conn;
            return nullptr;
        };
        if (op == MG_WEBSOCKET_OPCODE_BINARY) {
            if (Has(msg, "\"type\"")) ++r.leaked;   // an app message in the clear
            if (mg_connection* p = peerOf(me == "host" ? "phone" : "host")) mg_websocket_write(p, MG_WEBSOCKET_OPCODE_BINARY, data, len);
            return 1;
        }
        if (msg == "ping") {
            Text(c, "pong");
            return 1;
        }
        const json::Value j = P(msg);
        if (S(j, "t") == "notify" && me == "host") ++room.notifies;
        if (S(j, "t") != "join") return 1;
        if (r.down) return 0;
        const std::string role = S(j, "role"), token = S(j, "token");
        bool ok = true;
        if (role == "host") {
            if (room.hostToken.empty()) room.hostToken = token;
            ok = room.hostToken == token;
            if (ok) room.joinHash = S(j, "joinHash");
            if (self_.room == r.first) r.joinHash = room.joinHash;
        } else {
            ok = cr::B64(cr::Sha256(Str64(token))) == room.joinHash;
        }
        if (!ok) {
            Text(c, R"({"t":"error","code":"bad_token"})");
            return 0;
        }
        for (auto& [conn, i] : r.conns)
            if (i.role == role && i.room == self_.room) i.role.clear();
        me = role;
        mg_connection* p = peerOf(role == "host" ? "phone" : "host");
        Text(c, std::string(R"({"t":"joined","peer":)") + (p ? "true}" : "false}"));
        if (p) Text(p, R"({"t":"peer","online":true})");
        return 1;
    }
    static void Closed(const mg_connection* c, void* self) {
        auto& r = *static_cast<FakeRelay*>(self);
        std::lock_guard lk(r.mx);
        const auto it = r.conns.find(const_cast<mg_connection*>(c));
        if (it == r.conns.end()) return;
        const Conn gone = it->second;
        r.conns.erase(it);
        if (gone.role == "phone")
            for (auto& [conn, i] : r.conns)
                if (i.role == "host" && i.room == gone.room) Text(conn, R"({"t":"peer","online":false})");
    }
    bool Start() {
        mg_init_library(0);
        const char* opts[] = {"listening_ports", "127.0.0.1:0", "num_threads", "40", nullptr};
        mg_callbacks cb{};
        ctx = mg_start(&cb, nullptr, opts);
        if (!ctx) return false;
        mg_set_websocket_handler(ctx, "/r", nullptr, nullptr, &Data, &Closed, this);
        mg_server_port p[4]{};
        if (mg_get_server_ports(ctx, 4, p) < 1) return false;
        port = p[0].port;
        return true;
    }
    void Stop() {
        if (ctx) mg_stop(ctx);
        ctx = nullptr;
    }
};

// The throwaway Oasis server: the game as the helper sees it.
struct FakeOasis {
    std::mutex mx;
    std::vector<std::string> calls;
    std::string state = Mentat("3:7", "ordering", true, 90000);
    std::atomic<int> forbidden{0}, orderDelayMs{0};
    oa::ChannelId stateCh = 0, remoteCh = 0;
    bool local = false;   // it has local.* (section 14); with peopleMax 0 it takes one person
    int peopleMax = 4;
    std::string friends = "[]";             // friends.list
    std::string orderSays, answerSays;      // the code a move is refused with; "lost": no reply of use, "": taken
    std::vector<std::string> cards;         // friends.send, in order
    oa::ChannelId friendCh = 0;
    std::string lobby;     // what lobby.status says; "" at the start: a game without lobbies
    std::string localStatus = R"({"v":1,"state":"menu","match":"","ours":false,"online":false,"played":false,"op":null})";
    static inline FakeOasis* now = nullptr;   // the methods stay registered when a test is over

    static void Method(const oa::Call& c, oa::Result& r, void*) {
        auto& g = *now;
        if (std::string(c.method) == "mod.mentat.order" && g.orderDelayMs) Sleep(static_cast<DWORD>(g.orderDelayMs.load()));
        std::lock_guard lk(g.mx);
        const std::string m(c.method);
        if (m == "lua.eval" || m == "ini.set" || m == "mods.setEnabled") {
            ++g.forbidden;
            return;
        }
        if (m == "mod.mentat.state") {
            r.json = g.state;
            return;
        }
        g.calls.push_back(m + " " + std::string(c.paramsJson));
        if (m == "lobby.status") r.json = g.lobby;
        else if (m == "friends.list") r.json = g.friends;
        else if (m == "friends.send") g.cards.push_back(std::string(c.paramsJson)), r.json = R"({"ok":true})";
        else if (m == "local.status") r.json = g.localStatus;
        else if (m == "local.options")
            r.json = R"({"v":1,"ready":true,"code":"","modes":[{"id":"s","title":"Standard","blurb":""}],"left":[],"maps":[{"id":"hills.1","title":"Green hills","mod":false}],"wormsMax":8,"wormsTotal":16)" +
                     (g.peopleMax ? ",\"peopleMax\":" + std::to_string(g.peopleMax) : std::string()) + "}";
        else if (m == "local.start") {
            g.localStatus = R"({"v":1,"state":"menu","match":"","ours":false,"online":false,"played":false,"op":{"name":"start","seq":1,"pending":true}})";
            r.json = g.localStatus;
        } else if (m == "mod.mentat.terrain")
            r.json = Grid("3:1", 1, 0, std::string(c.paramsJson).find("3:1") == std::string::npos ? "AAAAAAAAbbbbbbbb" : "");
        else if (m == "mod.mentat.options")
            r.json = R"({"turn":"3:7","worm":2,"ready":true,"weapons":[{"id":"Bazooka","name":"Bazooka","ammo":-1,"targets":[5]}]})";
        else if (const std::string& says = m == "mod.mentat.order" ? g.orderSays : g.answerSays; says == "lost")
            r.ok = false, r.code = -32000, r.message = "busy";
        else
            r.json = says.empty() ? R"({"ok":true,"code":"ok"})" : R"({"ok":false,"code":")" + says + "\"}";
    }
    bool Start() {
        oc::Host host;
        host.server = "game";
        oc::SetHost(host);
        oc::SetBuild("test");
        oa::ChannelOptions co;
        co.overflow = oa::Overflow::Coalesce;
        static const oa::ChannelId state = oa::AddChannel("state", co), remote = oa::AddChannel("mod.mentat.remote"), cards = oa::AddChannel("friends.msg");
        stateCh = state, remoteCh = remote, friendCh = cards;
        now = this;
        if (local)
            for (const char* m : {"local.options", "local.status", "local.start", "local.end"}) oa::AddMethod(m, &Method, nullptr, oa::kRpcServerThread);
        if (!lobby.empty())
            for (const char* m : {"lobby.status", "lobby.join", "friends.list", "friends.send"}) oa::AddMethod(m, &Method, nullptr, oa::kRpcServerThread);
        for (const char* m : {"mod.mentat.state", "mod.mentat.options", "mod.mentat.order", "mod.mentat.answer", "mod.mentat.terrain", "lua.eval", "ini.set", "mods.setEnabled"})
            oa::AddMethod(m, &Method, nullptr, oa::kRpcServerThread);
        oc::Config cfg;
        cfg.port = 38765;
        cfg.readOnly = true;   // the phone's calls must work with it: they are not mutating methods
        return oc::Start(cfg, oa::providers::MakeAuth(), nullptr);
    }
};

// The direct path without WebRTC (launcher/phone/direct.h): what the helper asked of it, and the phone's end of the channel.
struct FakeWire {
    std::mutex mx;
    std::condition_variable cv;
    std::deque<std::string> toPhone;
    ph::DirectPeer::Sink sink;
    std::string offer, candidate;
    bool closed = false;
    std::vector<std::string> units;   // video sent on it

    void Emit(ph::DirectPeer::Event e) {
        ph::DirectPeer::Sink s;
        {
            std::lock_guard lk(mx);
            s = sink;
        }
        if (s) s(std::move(e));
    }
    bool Closed() {
        std::lock_guard lk(mx);
        return closed;
    }
};
class FakeDirectPeer : public ph::DirectPeer {
public:
    explicit FakeDirectPeer(std::shared_ptr<FakeWire> w) : w_(std::move(w)) {}
    ~FakeDirectPeer() override {
        std::lock_guard lk(w_->mx);
        w_->closed = true;   // the sink is kept: a late callback must be ignored by the helper
    }
    bool Start(const std::string& sdp, Sink sink) override {
        {
            std::lock_guard lk(w_->mx);
            w_->offer = sdp;
            w_->sink = std::move(sink);
        }
        w_->Emit({Event::Kind::Answer, "answer sdp", {}});
        return true;
    }
    void AddCandidate(const std::string& c, const std::string& mid) override {
        {
            std::lock_guard lk(w_->mx);
            w_->candidate = c + "|" + mid;
        }
        w_->Emit({Event::Kind::Candidate, "candidate:pc", "0"});
    }
    bool VideoNegotiated() const override {
        std::lock_guard lk(w_->mx);
        return Has(w_->offer, "m=video");
    }
    bool SendVideo(const std::string& au, uint64_t) override {
        std::lock_guard lk(w_->mx);
        w_->units.push_back(au);
        return true;
    }
    bool SendFrame(const std::string& frame) override {
        std::lock_guard lk(w_->mx);
        w_->toPhone.push_back(frame);
        w_->cv.notify_all();
        return true;
    }

private:
    std::shared_ptr<FakeWire> w_;
};

// The capture process without a window (launcher/phone/video.h): what the helper asked of each one it started.
struct FakeCapture {
    std::mutex mx;
    ph::VideoSource::Sink sink;
    int kbps = 0, keys = 0;
    std::vector<int> rates;
    bool stopped = false;
    std::atomic<int> closeMs{0};   // how long its program takes to end

    void Emit(ph::VideoSource::Event e) {
        std::lock_guard lk(mx);
        if (!stopped) sink(std::move(e));
    }
    template <class F> auto Read(F f) {
        std::lock_guard lk(mx);
        return f(*this);
    }
};
class FakeVideoSource : public ph::VideoSource {
public:
    explicit FakeVideoSource(std::shared_ptr<FakeCapture> c) : c_(std::move(c)) {}
    ~FakeVideoSource() override {
        Sleep(static_cast<DWORD>(c_->closeMs.load()));
        std::lock_guard lk(c_->mx);
        c_->stopped = true;
    }
    bool Start(int kbps, Sink sink) override {
        std::lock_guard lk(c_->mx);
        c_->kbps = kbps;
        c_->sink = std::move(sink);
        return true;
    }
    void Keyframe() override {
        std::lock_guard lk(c_->mx);
        ++c_->keys;
    }
    void Bitrate(int kbps) override {
        std::lock_guard lk(c_->mx);
        c_->rates.push_back(kbps);
    }

private:
    std::shared_ptr<FakeCapture> c_;
};

struct FakePhone {
    ol::WsClient ws;
    std::shared_ptr<FakeWire> wire;   // set: this is the phone's end of a direct channel, not of the relay
    std::string extra;                // "direct" for the hello, when >= 0
    long long keep = -1;
    bool steady = false, pinged = false;
    size_t mark = 0;                  // `seen` from here on came after the last command

    void Put(const std::string& frame) {
        if (wire) wire->Emit({ph::DirectPeer::Event::Kind::Frame, frame, {}});
        else ws.SendBinary(frame);
    }
    bool Get(std::string* msg, std::string* err, bool* binary) {
        if (!wire && steady) {   // the relay always has a pong to give: waiting for what never comes ends
            if (!pinged) ws.Send("ping");
            pinged = true;
            if (!ws.Receive(msg, err, binary)) return false;
            if (!*binary && *msg == "pong") pinged = false, std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return true;
        }
        if (!wire) return ws.Receive(msg, err, binary);
        std::unique_lock lk(wire->mx);
        if (!wire->cv.wait_for(lk, std::chrono::seconds(8), [&] { return !wire->toPhone.empty(); })) return false;
        *msg = std::move(wire->toPhone.front());
        wire->toPhone.pop_front();
        *binary = true;
        return true;
    }
    cr::KeyPair key, eph;
    std::string send, receive;
    uint64_t sent = 0;
    std::vector<std::string> seen;

    bool Join(const std::string& relay, const std::string& room, const std::string& j) {
        ol::WsUrl u;
        std::string err, msg;
        if (!ph::ParseRelayUrl(relay, room, &u) || !ws.Open(u, 4000, &err)) return false;
        ws.SetReceiveTimeout(8000);
        pinged = false;
        ws.Send(jm::Obj().Str("t", "join").Int("v", 1).Str("role", "phone").Str("token", cr::B64(j)).End());
        return ws.Receive(&msg, &err) && Has(msg, "joined");
    }
    // "" on success, else the helper's error or what went wrong.
    std::string Hello(const std::string& helperPub, const std::string& secret) {
        cr::Generate(&eph);
        const std::string nonce = cr::Random(16);
        jm::Obj o;
        o.Int("v", 1).Str("device", cr::B64(key.pub)).Str("eph", cr::B64(eph.pub)).Str("nonce", cr::B64(nonce));
        if (!secret.empty()) o.Str("pair", cr::B64(cr::Hmac(secret, "melange-pair-v1" + key.pub + eph.pub + nonce)));
        if (keep >= 0) o.Int("direct", keep);
        Put(std::string(1, 1) + o.End());
        std::string msg, err;
        bool binary = false;
        for (const ULONGLONG until = GetTickCount64() + 8000; GetTickCount64() < until && Get(&msg, &err, &binary);) {
            if (!binary || msg.empty() || msg[0] != 1) continue;
            const json::Value h = P(msg.substr(1));
            if (!S(h, "error").empty()) return S(h, "error");
            const std::string their = Str64(S(h, "eph"));
            std::string ee, ss;
            if (!cr::Ecdh(eph, their, &ee) || !cr::Ecdh(key, helperPub, &ss)) return "ecdh";
            const std::string okm = cr::Hkdf(ee + ss, nonce + Str64(S(h, "nonce")), "melange-phone-v1", 64);
            send = okm.substr(0, 32);
            receive = okm.substr(32);
            sent = 0;
            return cr::Hmac(receive, "confirm" + key.pub + eph.pub + their) == Str64(S(h, "confirm")) ? "" : "confirm";
        }
        return "no answer: " + err;
    }
    void Send(const std::string& text) {
        std::string ctr(8, '\0'), body;
        uint64_t n = ++sent;
        for (int i = 7; i >= 0; --i, n >>= 8) ctr[static_cast<size_t>(i)] = static_cast<char>(n & 0xff);
        cr::Seal(send, std::string(4, '\0') + ctr, std::string(1, 2), text, &body);
        Put(std::string(1, 2) + ctr + body);
    }
    // The next message of this type (all are kept in `seen`); "" after 8 s.
    std::string Next(const std::string& type) {
        const ULONGLONG until = GetTickCount64() + 8000;
        std::string msg, err, plain;
        bool binary = false;
        while (GetTickCount64() < until && Get(&msg, &err, &binary)) {
            if (!binary || msg.size() < 25 || msg[0] != 2) continue;
            if (!cr::Open(receive, std::string(4, '\0') + msg.substr(1, 8), std::string(1, 2), msg.substr(9), &plain)) continue;
            seen.push_back(plain);
            if (S(P(plain), "type") == type) return plain;
        }
        return {};
    }
};

// The switch to the direct path and back (protocol section 8), against the running helper. `phone` is on the relay.
void TestDirect(FakePhone& phone, const std::string& helperPub, FakeOasis& oasis, std::vector<std::shared_ptr<FakeWire>>& wires,
                std::mutex& wiresMx, const std::function<json::Value()>& status) {
    auto orders = [&] {
        std::lock_guard lk(oasis.mx);
        int n = 0;
        for (const auto& c : oasis.calls) n += c.rfind("mod.mentat.order ", 0) == 0;
        return n;
    };
    auto order = [](const std::string& id) {
        return R"({"type":"order","id":")" + id + R"(","turn":"3:7","dest":null,"weapon":"Bazooka","target":5})";
    };
    auto offer = [&](int n) {
        phone.Send(R"({"type":"rtc.offer","n":)" + std::to_string(n) + R"(,"sdp":"offer sdp"})");
        const json::Value a = P(phone.Next("rtc.answer"));
        Expect(N(a, "n") == n && S(a, "sdp") == "answer sdp", "direct: the offer is answered, attempt " + std::to_string(n));
        std::lock_guard lk(wiresMx);
        return wires.back();
    };
    auto channel = [&](std::shared_ptr<FakeWire> w) {
        auto d = std::make_unique<FakePhone>();
        d->key = phone.key;
        d->wire = std::move(w);
        Expect(d->Hello(helperPub, "").empty(), "direct: its own handshake");
        d->Send(R"({"type":"sync","app":"0.1.0"})");
        Expect(B(P(d->Next("status")), "direct"), "direct: sync is answered on the channel");
        Expect(WaitFor([&] { return B(status(), "direct"); }), "direct: in use");
        return d;
    };

    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    Expect(B(P(phone.Next("status")), "direct"), "direct: offered in status");
    std::shared_ptr<FakeWire> w = offer(1);
    phone.Send(R"({"type":"rtc.ice","n":1,"candidate":"candidate:phone","mid":"0"})");
    Expect(S(P(phone.Next("rtc.ice")), "candidate") == "candidate:pc", "direct: candidates both ways");
    {
        std::lock_guard lk(w->mx);
        Expect(w->offer == "offer sdp" && w->candidate == "candidate:phone|0", "direct: the phone's offer and candidate arrive");
    }
    Expect(!B(status(), "direct"), "direct: not in use before the channel speaks");
    auto d = channel(w);
    d->Send(R"({"type":"ping"})");
    Expect(!d->Next("pong").empty(), "direct: ping is answered");

    const int before = orders();
    d->Send(order("d1"));
    const std::string ack = d->Next("ack");
    Expect(B(P(ack), "ok") && orders() == before + 1, "direct: an order over the channel reaches the game once");

    // The channel dies under the helper: it says so on the relay, and the re-sent command has no second effect.
    w->Emit({ph::DirectPeer::Event::Kind::Closed, {}, {}});
    Expect(N(P(phone.Next("rtc.down")), "n") == 1 && WaitFor([&] { return w->Closed(); }), "direct: closed, said over the relay");
    phone.Send(order("d1"));
    Expect(phone.Next("ack") == ack && orders() == before + 1, "direct: the same id on the relay gets the same ack, no second order");
    d->Send(order("late"));
    phone.Send(order("d2"));
    Expect(S(P(phone.Next("ack")), "re") == "d2" && orders() == before + 2, "direct: nothing late from the old channel is acted on");

    // The phone leaves: what it sends next is on the relay, and is answered there.
    w = offer(2);
    d = channel(w);
    phone.Send(R"({"type":"rtc.leave","n":1})");
    phone.Send(R"({"type":"ping"})");
    d->Send(order("d3"));
    Expect(B(P(d->Next("ack")), "ok"), "direct: an old attempt's leave changes nothing");
    phone.Send(R"({"type":"rtc.leave","n":2})");
    phone.Send(order("d3"));
    Expect(S(P(phone.Next("ack")), "re") == "d3" && WaitFor([&] { return w->Closed(); }) && orders() == before + 3,
           "direct: left, and the re-sent order is not done twice");

    // A new relay session keeps the channel only if it names it.
    w = offer(3);
    d = channel(w);
    phone.keep = 3;
    Expect(phone.Hello(helperPub, "").empty(), "direct: a new relay session that names the channel");
    d->Send(R"({"type":"ping"})");
    Expect(!d->Next("pong").empty() && !w->Closed(), "direct: it is kept");
    phone.keep = -1;
    Expect(phone.Hello(helperPub, "").empty() && WaitFor([&] { return w->Closed() && !B(status(), "direct"); }),
           "direct: a relay session without it closes it");
    phone.keep = 3;
    Expect(phone.Hello(helperPub, "").empty() && N(P(phone.Next("rtc.down")), "n") == 3, "direct: a channel the PC no longer has is said to be gone");
    phone.keep = -1;

    // Silence.
    w = offer(4);
    d = channel(w);
    Expect(N(P(phone.Next("rtc.down")), "n") == 4 && WaitFor([&] { return w->Closed(); }), "direct: a quiet channel is given up");
}

// Live video (protocol section 9) against the running helper: asked for, sent, adapted, and stopped.
void TestVideo(FakePhone& phone, const std::string& helperPub, std::vector<std::shared_ptr<FakeWire>>& wires, std::mutex& wiresMx,
               std::vector<std::shared_ptr<FakeCapture>>& captures) {
    auto count = [&] {
        std::lock_guard lk(wiresMx);
        return captures.size();
    };
    auto last = [&] {
        std::lock_guard lk(wiresMx);
        return captures.back();
    };
    auto connect = [&](int n, const std::string& sdp, std::shared_ptr<FakeWire>* w) {
        phone.Send(R"({"type":"rtc.offer","n":)" + std::to_string(n) + R"(,"sdp":")" + sdp + R"("})");
        phone.Next("rtc.answer");
        {
            std::lock_guard lk(wiresMx);
            *w = wires.back();
        }
        auto d = std::make_unique<FakePhone>();
        d->key = phone.key;
        d->wire = *w;
        Expect(d->Hello(helperPub, "").empty(), "video: a direct channel");
        d->Send(R"({"type":"sync","app":"0.1.0"})");
        Expect(B(P(d->Next("status")), "video"), "video: offered in status");
        return d;
    };
    auto want = [](bool on) { return std::string(R"({"type":"video","on":)") + (on ? "true}" : "false}"); };
    auto stopped = [](const std::shared_ptr<FakeCapture>& c) { return WaitFor([&] { return c->Read([](FakeCapture& x) { return x.stopped; }); }); };
    auto unit = [](const std::shared_ptr<FakeCapture>& c, const char* bytes) { c->Emit({ph::VideoSource::Event::Kind::Unit, bytes, 1}); };
    std::shared_ptr<FakeWire> w;

    Expect(phone.Hello(helperPub, "").empty(), "video: a fresh relay session");
    auto d = connect(20, "offer without it", &w);
    d->Send(want(true));
    Expect(S(P(d->Next("video")), "why") == "off" && count() == 0, "video: not without a track in the offer");

    d = connect(21, "m=video", &w);
    Expect(count() == 0, "video: nothing is captured before it is asked for");
    d->Send(want(true));
    Expect(WaitFor([&] { return count() == 1; }), "video: asked for, the capture starts");
    auto c = last();
    Expect(c->Read([](FakeCapture& x) { return x.kbps; }) == ph::kVideoStartKbps, "video: at the starting rate");
    unit(c, "frame 1");
    const json::Value on = P(d->Next("video"));
    Expect(B(on, "on") && S(on, "why") == "ok" && c->Read([](FakeCapture& x) { return x.keys; }) >= 1, "video: said to be on, with a fresh key frame");
    unit(c, "frame 2");
    Expect(WaitFor([&] {
               std::lock_guard lk(w->mx);
               return w->units.size() == 2 && w->units[1] == "frame 2";
           }),
           "video: the units go out on the track");
    c->Emit({ph::VideoSource::Event::Kind::Minimised, "1", 0});
    const json::Value min = P(d->Next("video"));
    Expect(B(min, "on") && S(min, "why") == "minimised", "video: a minimised game is said");
    c->Emit({ph::VideoSource::Event::Kind::Minimised, "0", 0});
    Expect(S(P(d->Next("video")), "why") == "ok", "video: and that it is back");
    const int keys = c->Read([](FakeCapture& x) { return x.keys; });
    w->Emit({ph::DirectPeer::Event::Kind::Keyframe, {}, {}});
    Expect(WaitFor([&] { return c->Read([](FakeCapture& x) { return x.keys; }) == keys + 1; }), "video: the phone's key frame request is passed on");
    for (const int kbps : {1200, 100, 3000}) w->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, kbps});
    Expect(WaitFor([&] { return c->Read([](FakeCapture& x) { return x.rates.size(); }) == 3; }), "video: the rate follows the estimate");
    Expect(c->Read([](FakeCapture& x) { return x.rates; }) == std::vector<int>{1200, ph::kVideoMinKbps, 690}, "video: down at once, up a step");
    d->Send(want(false));
    Expect(stopped(c) && S(P(d->Next("video")), "why") == "off", "video: stopped when the phone stops watching");

    // No window yet: tried again while it is wanted.
    d->Send(want(true));
    Expect(WaitFor([&] { return count() == 2; }), "video: started again");
    last()->Emit({ph::VideoSource::Event::Kind::Stopped, "no_window", 0});
    Expect(S(P(d->Next("video")), "why") == "no_window" && WaitFor([&] { d->Send(R"({"type":"ping"})"); return count() == 3; }),
           "video: a missing window is looked for again");

    // A line that stays too slow ends it for this connection.
    c = last();
    unit(c, "frame");
    Expect(B(P(d->Next("video")), "on"), "video: on again");
    w->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, 200});
    // A still picture is next to nothing, and the estimate follows what arrives: that is not a slow line.
    for (int i = 0; i < 40; ++i) {
        d->Send(R"({"type":"ping"})");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    Expect(!c->Read([](FakeCapture& x) { return x.stopped; }), "video: a low estimate with little to send goes on");
    Expect(WaitFor([&] { unit(c, std::string(20000, 'x').c_str()); d->Send(R"({"type":"ping"})"); return c->Read([](FakeCapture& x) { return x.stopped; }); }) &&
               S(P(d->Next("video")), "why") == "slow",
           "video: given up on a slow line");
    d->Send(want(true));
    Expect(S(P(d->Next("video")), "why") == "off" && count() == 3, "video: and not started again on this connection");

    // The channel going takes the capture with it.
    d = connect(22, "m=video", &w);
    d->Send(want(true));
    Expect(WaitFor([&] { return count() == 4; }), "video: a new connection may try");
    c = last();
    phone.Send(R"({"type":"rtc.leave","n":22})");
    Expect(stopped(c), "video: stopped when the phone leaves the direct path");
}

void TestHelper(const std::wstring& dir) {
    FakeRelay relay;
    FakeOasis oasis;
    Expect(relay.Start(), "the stand-in relay listens");
    Expect(oasis.Start(), "the throwaway Oasis server listens");
    const std::wstring game = dir + L"\\game", data = dir + L"\\data";
    L::MakeDirs(game + L"\\Melange");
    L::WriteAtomic(game + L"\\Melange.ini", "[Oasis]\r\nAutoStart=0\r\nReadOnly=1\r\n");
    const std::string launch = oc::LaunchUrl();
    L::WriteAtomic(game + L"\\Melange\\oasis_url.txt", launch);

    ph::HelperConfig cfg;
    cfg.dataDir = data;
    cfg.gameDir = game;
    cfg.appUrl = "https://app.example/";
    cfg.relayUrl = "ws://127.0.0.1:" + std::to_string(relay.port);
    cfg.puzzles = kPack;
    cfg.names.mutex = L"Local\\Melange-Phone-Test-" + std::to_wstring(GetCurrentProcessId());
    cfg.names.quit = cfg.names.mutex + L"-Quit";
    std::atomic<int> autostart{-1};
    cfg.autostart = [&](bool on) { autostart = on; };
    std::atomic<bool> running{true}, stop{false};
    cfg.gameRunning = [&] { return running.load(); };
    cfg.tickMs = 30;
    std::mutex wiresMx;
    std::vector<std::shared_ptr<FakeWire>> wires;
    cfg.direct = [&]() -> std::unique_ptr<ph::DirectPeer> {
        std::lock_guard lk(wiresMx);
        wires.push_back(std::make_shared<FakeWire>());
        return std::make_unique<FakeDirectPeer>(wires.back());
    };
    cfg.directSilenceMs = 2500;
    std::vector<std::shared_ptr<FakeCapture>> captures;   // guarded by wiresMx
    cfg.video = [&]() -> std::unique_ptr<ph::VideoSource> {
        std::lock_guard lk(wiresMx);
        captures.push_back(std::make_shared<FakeCapture>());
        return std::make_unique<FakeVideoSource>(captures.back());
    };
    cfg.videoRetryMs = 200;
    auto pc = std::make_shared<FakePc>();
    pc->Set(true);
    cfg.pc = pc;
    cfg.powerTimes.probeMs = 30;
    cfg.powerTimes.cooldownMs = 100;
    cfg.videoSlowMs = 500;

    auto status = [&] { return P(ph::ReadStatus(data)); };
    ph::WriteRequest(data, "pair");
    int rc = -1;
    std::thread helper([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "online") && !S(s, "link").empty() && S(s, "game") == "menu";
           }),
           "a pairing link, on the relay, connected to the game: " + ph::ReadStatus(data));
    Expect(ph::HelperRunning(cfg.names), "the helper is seen running");
    Expect(ph::RunHelper(cfg, stop) == 0, "a second helper leaves at once");
    std::string ini;
    L::ReadAll(game + L"\\Melange.ini", &ini);
    Expect(Has(ini, "AutoStart=1") && Has(ini, "ReadOnly=1"), "Oasis switched on by itself");
    const json::Value s0 = status();
    const json::Value* qr = s0.Get("qr");
    Expect(qr && qr->IsArray() && qr->items.size() >= 21 && qr->items[0].string.size() == qr->items.size() && qr->items[0].string.substr(0, 7) == "1111111",
           "a QR code");
    const std::string url = S(s0, "link");
    auto part = [&](const std::string& k) {
        const size_t p = url.find("&" + k + "=");
        if (p == std::string::npos) return std::string();
        const size_t from = p + k.size() + 2, end = url.find('&', from);
        return Str64(url.substr(from, end == std::string::npos ? end : end - from));
    };
    const std::string room = part("r"), helperPub = part("h"), secret = part("s");
    std::string j = part("j");   // the room's join token: a new code changes it
    Expect(url.rfind("https://app.example/#p=1&r=", 0) == 0 && room.size() == 16 && helperPub.size() == 65 && secret.size() == 16 && j.size() == 16,
           "the link: " + url);

    FakePhone phone;
    cr::Generate(&phone.key);
    Expect(phone.Join(cfg.relayUrl, room, j), "the phone joins the room");
    Expect(phone.Hello(helperPub, secret).empty(), "pairing handshake");
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "paired") && B(s, "phoneOnline") && S(s, "link").empty();
           }),
           "paired; the code is gone");
    Expect(autostart == 1, "start with Windows once paired");
    std::string keys;
    Expect(L::ReadAll(data + L"\\keys.bin", &keys) && !Has(keys, cr::B64(room)) && !Has(keys, "device"), "keys are stored protected");

    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    Expect(!phone.Next("status").empty(), "sync answers with status");

    // The phone has shown it is paired: the link's J is shut out of the room, and the phone uses one of its own.
    const std::string jOwn = ph::PairedJoin(phone.key, helperPub);
    Expect(jOwn.size() == 16 && jOwn != j, "the phone can make its own J");
    Expect(WaitFor([&] {
               std::lock_guard lk(relay.mx);
               return relay.joinHash == cr::B64(cr::Sha256(jOwn));
           }),
           "after its first message, the helper joins with the phone's own J");
    {
        FakePhone holder;
        cr::Generate(&holder.key);
        Expect(!holder.Join(cfg.relayUrl, room, j), "whoever else saw the code is no longer let into the room");
    }
    phone.ws.Close();
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the phone comes back with its own J");
    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    Expect(!phone.Next("status").empty(), "and syncs again");
    std::atomic<bool> publish{true};
    std::thread state([&] {
        while (publish) {
            oa::Publish(oasis.stateCh, kSnapshot);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
    const std::string puzzle = phone.Next("puzzle");
    Expect(S(P(puzzle), "turn") == "3:7" && N(P(puzzle), "msLeft") > 50000 && N(P(puzzle), "msLeft") <= 60000, "the turn's puzzle arrives: " + puzzle);
    bool sawState = false, sawOptions = false, leak = false;
    for (const auto& m : phone.seen) {
        sawState |= S(P(m), "type") == "state";
        sawOptions |= S(P(m), "type") == "options";
        leak |= Has(m, "loss") || Has(m, "\"level\"") || Has(m, "best") || Has(m, "gave");
    }
    sawOptions |= !phone.Next("options").empty();   // read from the game while the puzzle goes out
    Expect(sawState && sawOptions && !leak, "state and options, and no grade");
    bool sawTerrain = false;
    for (const auto& m : phone.seen) sawTerrain |= S(P(m), "type") == "terrain";
    Expect(sawTerrain || !phone.Next("terrain").empty(), "the land comes through mod.mentat.terrain");

    phone.Send(R"J({"type":"order","id":"o1","turn":"3:7","dest":[1,2,3],"weapon":"Bazooka","target":5,"lua":"os.exit()"})J");
    Expect(B(P(phone.Next("ack")), "ok"), "order acked");
    phone.Send(R"({"type":"answer","id":"a1","turn":"3:7","uci":"e1d2"})");
    Expect(B(P(phone.Next("ack")), "ok"), "answer acked");
    Expect(N(P(phone.Next("graded")), "level") == 2, "graded");
    {
        std::lock_guard lk(oasis.mx);
        bool order = false, answer = false, verbatim = false;
        for (const auto& c : oasis.calls) {
            order |= c == R"(mod.mentat.order {"turn":"3:7","dest":[1,2,3],"weapon":"Bazooka","target":5})";
            answer |= c == R"(mod.mentat.answer {"turn":"3:7","level":2})";
            verbatim |= Has(c, "lua") || Has(c, "uci");
        }
        Expect(order && answer && !verbatim, "the game got rebuilt calls only: " + (oasis.calls.empty() ? std::string() : oasis.calls.back()));
    }
    oa::Publish(oasis.remoteCh, R"({"kind":"result","turn":"3:7","level":2,"arrived":true,"fired":true,"weapon":"Bazooka","reason":""})");
    Expect(B(P(phone.Next("result")), "fired"), "the result comes through the mod's channel");

    // The phone goes away and comes back: no code needed, everything again.
    phone.ws.Close();
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "reconnect without a code");
    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    Expect(!phone.Next("result").empty(), "resynchronised");
    TestDirect(phone, helperPub, oasis, wires, wiresMx, status);
    TestVideo(phone, helperPub, wires, wiresMx, captures);
    {
        // "Connect a different phone" shuts the paired phone's direct channel too, not only its way into the room.
        phone.Send(R"({"type":"rtc.offer","n":9,"sdp":"offer sdp"})");
        Expect(N(P(phone.Next("rtc.answer")), "n") == 9, "direct: an offer before a code for a different phone");
        FakePhone d;
        d.key = phone.key;
        {
            std::lock_guard lk(wiresMx);
            d.wire = wires.back();
        }
        Expect(d.Hello(helperPub, "").empty(), "direct: up before a code for a different phone");
        d.Send(R"({"type":"sync","app":"0.1.0"})");
        Expect(!d.Next("status").empty() && WaitFor([&] { return B(status(), "direct"); }), "direct: in use before a code for a different phone");
        d.Send(R"({"type":"ping"})");   // well within its silence limit: only the code may close it below
        Expect(!d.Next("pong").empty(), "direct: heard just before the code");
        // Heard all the while, however long the helper takes: silence cannot be what closes it.
        ULONGLONG pinged = 0;
        auto heard = [&] {
            if (GetTickCount64() - pinged < 300 || d.wire->Closed()) return;
            pinged = GetTickCount64();
            d.Send(R"({"type":"ping"})");
        };
        ph::WriteRequest(data, "pair");
        std::string next;
        Expect(WaitFor([&] { heard(); return !(next = S(status(), "link")).empty(); }, 20000), "a code for a different phone, while direct");
        Expect(WaitFor([&] { heard(); return d.wire->Closed() && !B(status(), "direct"); }, 20000), "direct: a code for a different phone closes the paired phone's channel");
        // The same phone takes the code: it stays the paired one, with the new join token.
        auto field = [&](const std::string& k) {
            const size_t at = next.find("&" + k + "=");
            const size_t from = at + k.size() + 2, end = next.find('&', from);
            return at == std::string::npos ? std::string() : Str64(next.substr(from, end == std::string::npos ? end : end - from));
        };
        const std::string j2 = field("j"), s2 = field("s");
        Expect(j2.size() == 16 && s2.size() == 16, "the code's link was read: " + next);
        phone.ws.Close();
        Expect(WaitFor([&] {
                   std::lock_guard lk(relay.mx);
                   return relay.joinHash == cr::B64(cr::Sha256(j2));
               }, 20000),
               "the helper is in the room with the code's J");
        Expect(phone.Join(cfg.relayUrl, room, j2) && phone.Hello(helperPub, s2).empty(), "the paired phone takes the new code itself");
        Expect(WaitFor([&] { return S(status(), "link").empty() && B(status(), "paired"); }), "and the code is used");
        j = j2;
        // Its first message, and the new code's J is shut out of the room like the first one: its own J lets it in.
        phone.Send(R"({"type":"sync","app":"0.1.0"})");
        Expect(WaitFor([&] {
                   std::lock_guard lk(relay.mx);
                   return relay.joinHash == cr::B64(cr::Sha256(jOwn));
               }),
               "then the helper joins with the phone's own J again");
        phone.ws.Close();
        Expect(phone.Join(cfg.relayUrl, room, jOwn), "and the phone comes back with it");
    }
    {
        Expect(phone.Hello(helperPub, "").empty(), "a session to restart the game in");
        // The `game` message in the given state, as the helper has it now.
        auto in = [&](const char* state) {
            for (int i = 0; i < 20; ++i) {
                phone.Send(R"({"type":"sync","app":"0.1.0"})");
                const json::Value m = P(phone.Next("game"));
                if (S(m, "state") == state) return m;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            return json::Value{};
        };
        auto send = [&](const char* id, const char* action, double rev) {
            phone.Send(jm::Obj().Str("type", "game").Str("id", id).Str("action", action).Int("rev", static_cast<long long>(rev)).Bool("confirm", true).End());
            for (;;) {
                const json::Value a = P(phone.Next("ack"));
                if (a.type == json::Type::Null || S(a, "re") == id) return S(a, "code");
            }
        };
        json::Value m = in("running");
        Expect(B(m, "canRestart"), "the game's state reaches the phone");
        Expect(send("p1", "restart", N(m, "rev") + 1) == "changed" && pc->closes == 0, "an old rev does nothing");
        Expect(send("p2", "restart", N(m, "rev")) == "ok" && pc->closes == 1, "the phone restarts the game");
        pc->Set(false);
        Expect(WaitFor([&] {
                   std::lock_guard lk(pc->mx);
                   return pc->launches == 1;
               }),
               "closed, so started again");
        pc->Set(true);
        Expect(B(in("running"), "canRestart") && send("p2", "restart", N(m, "rev")) == "ok" && pc->closes == 1,
               "a re-sent command gets its first answer and nothing more");
    }
    const size_t attempts = wires.size();

    // A burst while the helper is busy with a slow game: more than one pass of its loop takes, and none is lost.
    Expect(phone.Hello(helperPub, "").empty(), "a fresh session for the burst");
    oasis.orderDelayMs = 1500;
    phone.Send(R"({"type":"order","id":"slow","turn":"3:7","dest":null,"weapon":"Bazooka","target":5})");
    constexpr int kBurst = 600;
    for (int i = 0; i < kBurst; ++i) phone.Send(R"({"type":"answer","id":"b)" + std::to_string(i) + R"(","turn":"0:0","uci":"e1d2"})");
    int acked = 0;
    for (const std::string last = "b" + std::to_string(kBurst - 1);;) {
        const std::string a = phone.Next("ack");
        if (a.empty()) break;
        if (S(P(a), "re") != "slow") ++acked;
        if (S(P(a), "re") == last) break;
    }
    oasis.orderDelayMs = 0;
    Expect(acked == kBurst, "every message of a burst is handled: " + std::to_string(acked));
    phone.ws.Close();
    {
        FakePhone stranger;
        cr::Generate(&stranger.key);
        // Given the room's token, as if it had leaked too.
        Expect(stranger.Join(cfg.relayUrl, room, jOwn) && stranger.Hello(helperPub, secret) == "expired", "the used code works once");
        Expect(stranger.Hello(helperPub, "") == "unpaired", "a stranger is turned away");
    }

    // The game closes, then the helper is asked to quit (as before an update) and starts again by itself.
    publish = false;
    state.join();
    running = false;
    oc::Stop();
    Expect(WaitFor([&] { return S(status(), "game") == "closed"; }), "the game closed");
    Expect(ph::StopHelper(cfg.names), "asked to quit");
    helper.join();
    Expect(rc == 0 && !B(status(), "running"), "it quit cleanly");
    L::ReadAll(game + L"\\Melange.ini", &ini);
    Expect(Has(ini, "AutoStart=1"), "a paired phone keeps Oasis on when the helper quits");

    autostart = -1;
    cfg.direct = {};   // as released: no direct connection
    std::thread again([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "running") && B(s, "online") && B(s, "paired");
           }),
           "back on the relay by itself");
    Expect(autostart == 1, "the start-with-Windows entry is refreshed");
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the same phone, after a restart");
    phone.Send(R"({"type":"rtc.offer","n":9,"sdp":"offer sdp"})");
    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    const std::string plain = phone.Next("status");
    Expect(!plain.empty() && !Has(plain, "direct") && wires.size() == attempts, "without the direct connection built in, it is neither offered nor tried");
    phone.ws.Close();

    // "Connect a different phone": the old phone's join token is revoked before the new code is shown.
    ph::WriteRequest(data, "pair");
    std::string url2;
    Expect(WaitFor([&] { return !(url2 = S(status(), "link")).empty(); }), "a code for a different phone");
    const size_t jAt = url2.find("&j=");
    const std::string j2 = jAt == std::string::npos ? std::string() : Str64(url2.substr(jAt + 3));
    Expect(j2.size() == 16 && j2 != j && j2 != jOwn, "the new code carries a new join token");
    Expect(WaitFor([&] { return B(status(), "online"); }), "back on the relay with the new join token");
    {
        FakePhone old;
        cr::Generate(&old.key);
        Expect(!old.Join(cfg.relayUrl, room, jOwn), "the phone paired before is no longer let into the room");
    }
    {
        FakePhone next;
        cr::Generate(&next.key);
        Expect(next.Join(cfg.relayUrl, room, j2), "the new code's token is");
        next.ws.Close();
    }

    // Nobody scans it: the phone paired before gets its way in back, when the helper quits with the code up...
    Expect(ph::StopHelper(cfg.names), "asked to quit with a code for a different phone up");
    again.join();
    cfg.pairingMs = 1500;
    std::thread third([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "running") && B(s, "online") && B(s, "paired");
           }),
           "back after the unused code");
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the paired phone is let in again after an unused code");
    phone.ws.Close();
    // ...and when the code runs out.
    ph::WriteRequest(data, "pair");
    std::string url3;
    Expect(WaitFor([&] { return !(url3 = S(status(), "link")).empty(); }), "another code for a different phone");
    Expect(WaitFor([&] { return S(status(), "link").empty(); }), "the code runs out");
    Expect(WaitFor([&] { return B(status(), "online"); }), "back on the relay after the code ran out");
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the paired phone is let in again after a code ran out");
    phone.ws.Close();
    cfg.pairingMs = 5 * 60 * 1000;

    ph::WriteRequest(data, "forget");
    third.join();
    {
        FakePhone forgotten;
        cr::Generate(&forgotten.key);
        Expect(!forgotten.Join(cfg.relayUrl, room, jOwn), "a forgotten phone is turned away at the relay");
    }
    ph::Keys k;
    Expect(!ph::LoadKeys(data, &k) && autostart == 0 && !B(status(), "paired"), "forget removes the pairing and the autostart");
    L::ReadAll(game + L"\\Melange.ini", &ini);
    Expect(Has(ini, "AutoStart=0") && Has(ini, "ReadOnly=1"), "forget puts Oasis back: " + ini);
    Expect(oasis.forbidden == 0, "lua.eval and friends are never called");
    Expect(relay.leaked == 0, "nothing readable crossed the relay");
    std::string log;
    L::ReadAll(data + L"\\phone.log", &log);
    Expect(!secret.empty() && !j.empty() && !jOwn.empty() && !launch.empty(), "the secrets to look for are known");
    Expect(!log.empty() && !Has(log, cr::B64(secret)) && !Has(log, cr::B64(j)) && !Has(log, cr::B64(jOwn)) && !Has(log, launch), "no secrets in the log");

    // Quit while a code is on the screen: the link must not stay behind in status.json.
    ph::WriteRequest(data, "pair");
    std::thread quit([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] { return !S(status(), "link").empty(); }), "a new code");
    Expect(ph::StopHelper(cfg.names), "asked to quit while pairing");
    quit.join();
    Expect(S(status(), "link").empty() && !status().Get("qr"), "no pairing link is left on disk");
    auto oasisIni = [&] {
        std::string t;
        L::ReadAll(game + L"\\Melange.ini", &t);
        return t;
    };
    Expect(Has(oasisIni(), "AutoStart=0"), "quit with no phone ever paired: Oasis is put back");

    // Melange's window closes with the code on it.
    ph::WriteRequest(data, "pair");
    std::thread closed([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] { return !S(status(), "link").empty() && Has(oasisIni(), "AutoStart=1"); }), "a code, and Oasis on");
    ph::CloseUnpaired(data, cfg.names);
    closed.join();
    Expect(S(status(), "link").empty() && Has(oasisIni(), "AutoStart=0"), "closing the window puts Oasis back");

    // The code runs out unused: the helper leaves by itself.
    cfg.pairingMs = 4000;
    ph::WriteRequest(data, "pair");
    rc = ph::RunHelper(cfg, stop);
    Expect(rc == 0 && Has(oasisIni(), "AutoStart=0") && Has(oasisIni(), "ReadOnly=1"), "an expired code puts Oasis back: " + oasisIni());
    cfg.pairingMs = 5 * 60 * 1000;

    // A build with the placeholder addresses makes no code and contacts nobody.
    cfg.relayUrl = "wss://melange-relay.example.invalid";
    cfg.appUrl = "https://melange-phone.example.invalid";
    ph::WriteRequest(data, "pair");
    rc = ph::RunHelper(cfg, stop);
    Expect(S(status(), "link").empty() && Has(S(status(), "message"), "isn't set up"), "placeholder addresses are said plainly: " + S(status(), "message"));
    relay.Stop();
}
// ---------------------------------------------------------------- several phones (section 15)
// What Mentat says with several phone teams: `phones` as "[0,2]", and more members as `more`.
std::string MentatFor(const std::string& turn, const char* phase, int turnTeam, const std::string& phones, const std::string& more = "") {
    const bool phone = Has("," + phones.substr(1, phones.size() - 2) + ",", "," + std::to_string(turnTeam) + ",");
    return jm::Obj().Int("v", 1).Str("turn", turn).Str("phase", phase).Bool("yours", phone).Int("msLeft", 90000).Int("team", turnTeam)
               .Int("turnTeam", turnTeam).Raw("phones", phones).End().insert(1, more.empty() ? "" : more + ",");
}

struct SeatRig {
    FakeGame game;
    ph::Puzzles pack;
    std::vector<std::string> ownerOut, guestOut;
    uint64_t now = 100000;
    ph::Brain owner{game, pack, [this](const std::string& m) { ownerOut.push_back(m); }, [this] { return now; }};
    ph::Brain guest{game, pack, [this](const std::string& m) { guestOut.push_back(m); }, [this] { return now; }, true};
    SeatRig() { pack.Load(kPack); }
    void Start() {
        for (ph::Brain* b : {&owner, &guest}) {
            b->SetConnected(true);
            b->OnGameState(P(kSnapshot));
        }
    }
    void Say(const std::string& state) {
        game.state = state;
        now += 1000;
        owner.Poll();
        guest.Poll();
    }
    static std::string Last(const std::vector<std::string>& out, const std::string& type) {
        for (auto it = out.rbegin(); it != out.rend(); ++it)
            if (S(P(*it), "type") == type) return *it;
        return {};
    }
    std::string Send(ph::Brain& b, const std::string& m) {
        std::vector<std::string>& out = &b == &owner ? ownerOut : guestOut;
        out.clear();
        b.OnPhone(m);
        return S(P(Last(out, "ack")), "code");
    }
};

void TestSeatTurns() {
    auto order = [](const char* id, const char* turn) {
        return std::string(R"({"type":"order","id":")") + id + R"(","turn":")" + turn + R"(","dest":null,"weapon":"Bazooka","target":5,"team":0})";
    };
    SeatRig r;
    r.Start();
    r.Say(MentatFor("3:7", "ordering", 0, "[0,2]"));
    Expect(B(P(r.Last(r.ownerOut, "turn")), "yours") && !r.Last(r.ownerOut, "puzzle").empty(), "seats: the owner plays the first phone team");
    Expect(!B(P(r.Last(r.guestOut, "status")), "controller") && !r.Last(r.guestOut, "state").empty() && !r.Last(r.guestOut, "turn").empty() && !B(P(r.Last(r.guestOut, "turn")), "yours") && r.Last(r.guestOut, "puzzle").empty() &&
               r.Last(r.guestOut, "options").empty(), "seats: a guest with no team watches: the match, and no puzzle or options");
    Expect(r.Send(r.guest, order("a", "3:7")) == "not_your_turn" && r.Send(r.guest, order("b", "next")) == "not_your_turn" &&
               r.Send(r.guest, R"({"type":"answer","id":"c","turn":"3:7","uci":"e1d2"})") == "not_your_turn" && r.game.calls.empty(),
           "seats: and can order nothing, whatever team it names");

    r.guest.SetSeat(1, 2);
    r.guestOut.clear();
    const std::string first = R"("level":4,"order":{"weapon":"Uzi"},"results":[{"team":0,"turn":"3:5","level":6,"arrived":true,"fired":true,"weapon":"Uzi","reason":"ok"}])";
    r.Say(MentatFor("3:7", "acting", 0, "[0,2]", first));
    r.guest.OnRemoteEvent(P(R"({"kind":"options","team":0,"turn":"3:7","ready":true,"weapons":[{"id":"Uzi","targets":[5]}]})"));
    r.guest.OnRemoteEvent(P(R"({"kind":"result","team":0,"turn":"3:7","level":4,"weapon":"Uzi","fired":true})"));
    r.guest.OnRemoteEvent(P(R"({"kind":"result","turn":"3:7","level":4,"weapon":"Uzi","fired":true})"));
    r.guest.OnPhone(R"({"type":"sync"})");
    std::string all;
    for (const std::string& m : r.guestOut) all += m;
    Expect(!Has(all, "Uzi") && !Has(all, "graded") && !Has(all, "\"result\"") && !Has(all, "\"options\"") && !Has(all, "puzzle"),
           "seats: nothing of the owner's order, options, level or result reaches the guest: " + all);
    Expect(N(P(r.Last(r.ownerOut, "graded")), "level") == 4 && S(P(r.Last(r.ownerOut, "result")), "turn") == "3:5", "seats: the owner hears their own");

    r.ownerOut.clear();
    r.Say(MentatFor("3:8", "ordering", 2, "[0,2]"));
    Expect(B(P(r.Last(r.guestOut, "status")), "controller") && B(P(r.Last(r.guestOut, "turn")), "yours") && !r.Last(r.guestOut, "puzzle").empty() && !r.Last(r.guestOut, "options").empty(),
           "seats: the second person plays the second phone team");
    Expect(!B(P(r.Last(r.ownerOut, "turn")), "yours") && r.Last(r.ownerOut, "puzzle").empty() && r.Last(r.ownerOut, "options").empty(),
           "seats: and the owner hears only that the turn is another's");
    r.owner.OnGameState(P(kSnapshot));
    Expect(r.Send(r.owner, order("d", "3:8")) == "not_your_turn" && r.Send(r.owner, R"({"type":"answer","id":"e","turn":"3:8","uci":"e1d2"})") == "not_your_turn",
           "seats: the owner's phone cannot play a guest's turn either");
    Expect(r.game.calls.empty() && r.Send(r.guest, order("f", "3:8")) == "ok" && LastCall(r.game) == R"(order 3:8 null "Bazooka" 5)", "seats: the guest's order: " + LastCall(r.game));
    Expect(r.Send(r.owner, order("g", "next")) == "ok" && LastCall(r.game) == R"(order next null "Bazooka" 5 team 0)", "seats: an order ahead names its own team: " + LastCall(r.game));
    r.Send(r.guest, R"({"type":"answer","id":"h","turn":"3:8","uci":"e1d2"})");
    Expect(LastCall(r.game) == "answer 3:8 2" && N(P(r.Last(r.guestOut, "graded")), "level") == 2, "seats: the guest's answer is graded");
    r.Say(MentatFor("3:9", "ordering", 0, "[0,2]"));
    Expect(r.Send(r.guest, order("i", "next")) == "ok" && LastCall(r.game) == R"(order next null "Bazooka" 5 team 2)", "seats: whatever `team` the phone wrote: " + LastCall(r.game));

    // The same seat in a match that has not been announced yet.
    r.Say(MentatFor("4:1", "ordering", 2, "[0,2]"));
    Expect(!B(P(r.Last(r.guestOut, "turn")), "yours"), "seats: a seat is for one match");
    r.Say(MentatFor("3:10", "ordering", 2, "[2]"));
    Expect(!B(P(r.Last(r.guestOut, "turn")), "yours"), "seats: a list shorter than the people says nothing about who has which");
    r.Say(MentatFor("3:10", "ordering", 2, "[0,2]"));
    Expect(B(P(r.Last(r.guestOut, "turn")), "yours"), "seats: complete again");
    r.guest.SetSeat(-1, 1);
    r.Say(MentatFor("3:10", "ordering", 2, "[0,2]"));
    r.guestOut.clear();
    r.guest.OnPhone(R"({"type":"sync"})");
    Expect(!B(P(r.Last(r.guestOut, "turn")), "yours") && r.Last(r.guestOut, "options").empty() && r.Last(r.guestOut, "puzzle").empty() && r.Last(r.guestOut, "graded").empty(),
           "seats: a seat taken away leaves nothing of it behind");

    r.game.calls.clear();
    for (const char* type : {"game", "local.start", "local.end", "lobby.host", "lobby.join", "lobby.leave", "lobby.start", "lobby.ready", "lobby.invite", "invite.accept", "invites.set",
                             "friend.set", "ai.ask", "ai.stop", "ai.decide", "presets.use", "presets.undo", "seat.invite", "seat.cancel", "seat.remove", "lua.eval", "sync2", ""})
        Expect(r.Send(r.guest, std::string(R"({"type":")") + type + R"(","id":"n-)" + type + R"(","action":"restart","confirm":true,"rev":1,"seat":1})") == "not_allowed",
               std::string("seats: not for a guest: ") + type);
    Expect(r.game.calls.empty() && r.Send(r.guest, R"({"type":"ping","t":1})").empty() && !r.Last(r.guestOut, "pong").empty() && r.Send(r.guest, R"({"type":"warmup","id":"w"})") == "ok",
           "seats: ping and practice are");

    // Names: person k is on the k-th phone team, the game's own on the others.
    const char* two = R"({"available":true,"matchSerial":3,"match":{"inMatch":true,"attract":false,"waterLevel":1},"teams":[{"slot":0,"name":"A","active":true},{"slot":2,"name":"B","active":true}],"worms":[]})";
    SeatRig named;
    named.Start();
    named.now += 1000;
    named.owner.OnGameState(P(two));
    const std::string plain = named.Last(named.ownerOut, "state");
    named.Say(MentatFor("3:7", "ordering", 0, "[0,2]"));
    named.now += 1000;
    named.ownerOut.clear();
    named.owner.OnPhone(R"({"type":"sync"})");
    const json::Value before = P(plain);
    auto name = [&](const std::vector<std::string>& out, size_t i) {
        const json::Value v = P(SeatRig::Last(out, "state"));
        return v.Get("teams") && i < v.Get("teams")->items.size() ? S(v.Get("teams")->items[i], "name") : std::string("(none)");
    };
    const std::string own0 = S(before.Get("teams")->items[0], "name"), own1 = S(before.Get("teams")->items[1], "name");
    Expect(!own0.empty() && name(named.ownerOut, 0) == own0 && name(named.ownerOut, 1) == own1, "names: with no guest every team keeps the game's");
    const std::string second = std::to_string(static_cast<int>(N(before.Get("teams")->items[1], "id")));
    auto show = [&](const std::vector<std::string>& names, const std::string& phones) {
        named.Say(MentatFor("3:7", "ordering", 0, phones));
        for (ph::Brain* b : {&named.owner, &named.guest}) {
            b->SetNames(names);
            named.now += 1000;
            b->OnGameState(P(two));
            b->OnPhone(R"({"type":"sync"})");
        }
    };
    show({"", "Ben"}, "[0," + second + "]");
    Expect(name(named.ownerOut, 0) == own0 && name(named.ownerOut, 1) == "Ben" && name(named.guestOut, 1) == "Ben", "names: the person's on their team, to every phone: " + name(named.ownerOut, 1));
    show({"", "Ben", "Cleo"}, "[0," + second + "]");
    Expect(name(named.ownerOut, 1) == own1, "names: not while a team is missing from the list");
    show({"", "Ben"}, "{}");
    Expect(name(named.ownerOut, 1) == own1 && !named.owner.MentatTooOld() && !B(P(named.Last(named.ownerOut, "turn")), "yours") &&
               !B(P(named.Last(named.ownerOut, "status")), "controller"), "seats: an empty list of phone teams is no team, not an old Mentat");
    Expect(named.Send(named.owner, order("z", "next")) == "not_your_turn" && named.game.calls.empty(), "seats: and nobody's order ahead");
    show({}, "[0," + second + "]");
    Expect(name(named.ownerOut, 1) == own1, "names: the game's again when no guest plays");

    // In a computer's turn `team` is the phone team that comes next.
    named.guest.SetSeat(1, 2);
    named.Say(MentatFor("3:7", "ordering", 2, "[0,2]"));   // (its weapons are known from a turn of its own)
    named.Say(R"({"v":1,"turn":"3:8","phase":"waiting","yours":false,"msLeft":1000,"team":2,"turnTeam":1,"phones":[0,2]})");
    Expect(!B(P(named.Last(named.guestOut, "turn")), "yours") && !B(P(named.Last(named.ownerOut, "turn")), "yours"), "seats: a computer's turn is nobody's");
    Expect(named.Send(named.guest, order("y", "next")) == "ok" && LastCall(named.game) == R"(order next null "Bazooka" 5 team 2)", "seats: where a guest plans ahead for their own team");

    // A Mentat that knows one phone.
    SeatRig old;
    old.Start();
    Expect(!old.owner.MentatTooOld(), "seats: a Mentat not asked yet is not too old");
    old.guest.SetSeat(1, 2);
    old.Say(Mentat("3:7", "ordering", true, 90000));
    Expect(old.owner.MentatTooOld() && B(P(old.Last(old.ownerOut, "turn")), "yours") && !old.Last(old.ownerOut, "puzzle").empty(), "seats: with an older Mentat the owner plays as before");
    Expect(!B(P(old.Last(old.guestOut, "turn")), "yours") && old.Last(old.guestOut, "puzzle").empty() && old.Send(old.guest, order("a", "3:7")) == "not_your_turn" && old.game.calls.empty(),
           "seats: and a guest can do nothing");

    // A guest cannot fill the line to the game.
    SeatRig busy;
    std::vector<ph::Brain::Work> held;
    busy.Start();
    busy.guest.SetSeat(0, 1);
    busy.Say(MentatFor("3:7", "ordering", 0, "[0]"));
    busy.guest.SetExecutor([&](ph::Brain::Work w, bool) { held.push_back(std::move(w)); });
    busy.guestOut.clear();
    auto give = [&](const char* id, const char* turn) { busy.guest.OnPhone(order(id, turn)); };
    auto acked = [&](const std::string& id) {
        for (const std::string& m : busy.guestOut)
            if (S(P(m), "type") == "ack" && S(P(m), "re") == id) return S(P(m), "code");
        return std::string();
    };
    auto finish = [&] {   // the game answers the first
        auto work = std::move(held.front());
        held.erase(held.begin());
        if (auto done = work()) done();
    };
    const size_t orders = busy.game.calls.size();
    for (const char* id : {"q1", "q2", "q3", "q4"}) give(id, "3:7");
    give("n1", "next");
    give("n2", "next");
    give("q4", "3:7");   // sent again: it waits already
    Expect(held.size() == 1 && acked("q2") == "replaced" && acked("q3") == "replaced" && acked("n1") == "replaced" && acked("q1").empty() && acked("q4").empty() && acked("n2").empty(),
           "seats: a guest's orders go one at a time, and a newer one takes the waiting one's place");
    finish();
    Expect(held.size() == 1 && acked("q1") == "ok" && acked("q4").empty(), "seats: then the newest for this turn");
    finish();
    finish();
    Expect(held.empty() && acked("q4") == "ok" && acked("n2") == "ok" && busy.game.calls.size() == orders + 3 && LastCall(busy.game) == R"(order next null "Bazooka" 5 team 0)",
           "seats: and the one for the next turn, which it did not replace: " + LastCall(busy.game));
    give("r1", "3:7");
    give("r2", "3:7");
    busy.game.state = MentatFor("3:8", "ordering", 2, "[0,2]");   // the turn goes on while one waits
    busy.guest.SetExecutor(nullptr);
    busy.now += 1000;
    busy.guest.Poll();
    finish();
    Expect(acked("r1") == "ok" && acked("r2") == "stale_turn", "seats: one that waited too long is looked at afresh: " + acked("r2"));
}

// The game is away for a moment: a guest goes on where they were.
void TestSeatKept() {
    SeatRig r;
    int told = 0;
    r.guest.SetNotify([&] { return ++told, true; });
    r.guest.SetSeat(1, 2, "77-5");   // a helper that starts in the middle of a match knows this before the guest's side does
    r.Start();
    r.Say(MentatFor("3:8", "ordering", 2, "[0,2]"));
    const std::string first = S(P(r.Last(r.guestOut, "puzzle")), "puzzle");
    Expect(!first.empty() && told == 1, "kept: the guest's turn");
    auto away = [&](uint64_t ms, int place, const std::string& match) {
        for (ph::Brain* b : {&r.owner, &r.guest}) b->SetConnected(false);
        r.guest.SetSeat(-1, 1, "");
        r.guestOut.clear();
        for (ph::Brain* b : {&r.owner, &r.guest}) b->SetConnected(true);
        r.guest.SetSeat(ph::Brain::kUnknown, 1, match);
        r.guest.OnGameState(P(kSnapshot));
        r.owner.OnGameState(P(kSnapshot));
        for (uint64_t t = 0; t < ms; t += 500) {
            r.now += 500;
            r.guest.Poll();
        }
        const std::string before = r.Last(r.guestOut, "turn");
        r.guest.SetSeat(place, 2, match);
        r.now += 100;
        r.guest.Poll();
        return before;
    };
    Expect(away(1000, 1, "77-5").empty() && S(P(r.Last(r.guestOut, "puzzle")), "puzzle") == first && told == 1, "kept: the same puzzle, no second call, and nothing said before it is known");
    Expect(!away(5000, 1, "77-5").empty() && B(P(r.Last(r.guestOut, "turn")), "yours") && S(P(r.Last(r.guestOut, "puzzle")), "puzzle") == first && told == 1, "kept: also when that takes long");
    r.game.next = {ph::GameApi::Status::Unreachable, false, ""};
    Expect(r.Send(r.guest, R"({"type":"answer","id":"k1","turn":"3:8","uci":"e1d2"})") == "ok" && r.Last(r.guestOut, "graded").empty(), "kept: an answer the game did not hear");
    r.game.next = {ph::GameApi::Status::Ok, true, "ok"};
    away(1000, 1, "77-5");
    Expect(LastCall(r.game) == "answer 3:8 2" && N(P(r.Last(r.guestOut, "graded")), "level") == 2 && r.Last(r.guestOut, "puzzle").empty(), "kept: is told to it when it is back");
    away(1000, -1, "77-5");
    Expect(!B(P(r.Last(r.guestOut, "turn")), "yours") && r.Last(r.guestOut, "graded").empty() && r.Last(r.guestOut, "puzzle").empty(), "kept: nothing for one who does not play any more");
    r.guest.SetSeat(1, 2, "77-5");
    r.now += 1000;
    r.guest.Poll();
    away(1000, 1, "78-1");
    Expect(told == 3 && !r.Last(r.guestOut, "puzzle").empty(), "kept: another match is another match: " + std::to_string(told));
}

// Mentat is asked at the menu what it knows, and a guest is not told to do things at a PC that is not theirs.
void TestSeatMenu() {
    SeatRig r;
    for (ph::Brain* b : {&r.owner, &r.guest}) b->SetConnected(true);
    r.game.status = ph::GameApi::Status::NoMentat;
    r.Say("{}");
    Expect(r.owner.Several() == -1 && !r.owner.MentatMissing() && r.Last(r.ownerOut, "status").find("message") == std::string::npos, "menu: no Mentat yet is nothing to say");
    r.game.status = ph::GameApi::Status::Unreachable;
    r.now += 2000;
    r.Say("{}");
    Expect(r.owner.Several() == -1, "menu: nor is no answer");
    r.game.status = ph::GameApi::Status::Ok;
    r.now += 2000;
    r.Say(R"({"v":1,"phase":"waiting","phones":{}})");
    Expect(r.owner.Several() == 1 && !r.owner.MentatTooOld(), "menu: a new Mentat is known by its empty list");
    r.now += 2000;
    r.Say(R"({"v":1,"phase":"waiting"})");
    Expect(r.owner.Several() == 1, "menu: asked once for each game");
    r.owner.SetConnected(false);
    Expect(r.owner.Several() == -1, "menu: the next may have another");
    r.owner.SetConnected(true);
    r.Say(R"({"v":1,"phase":"waiting"})");
    Expect(r.owner.MentatTooOld(), "menu: an old one says nothing of phones");

    const std::string neutral = "Something needs doing on the PC. Ask the first player to look at their phone.";
    r.owner.SetProblem("Close the game on your PC.");
    r.guest.SetProblem("Close the game on your PC.");
    Expect(S(P(r.Last(r.ownerOut, "status")), "message") == "Close the game on your PC." && S(P(r.Last(r.guestOut, "status")), "message") == neutral, "words: a guest is sent to the first player");
    SeatRig g;
    g.Start();
    g.guest.SetSeat(0, 1);
    g.Say(MentatFor("3:7", "ordering", 0, "[0]"));
    const std::string order = R"("turn":"3:7","dest":null,"weapon":"Bazooka","target":5})";
    auto words = [&](const std::string& m) {
        g.Send(g.guest, m);
        return S(P(g.Last(g.guestOut, "ack")), "message");
    };
    g.game.next = {ph::GameApi::Status::NoMentat, false, ""};
    Expect(words(R"({"type":"order","id":"w1",)" + order) == neutral, "words: for Mentat too");
    g.game.next = {ph::GameApi::Status::Unreachable, false, ""};
    const std::string reach = words(R"({"type":"order","id":"w2",)" + order), owners = words(R"({"type":"local.start","id":"w3"})");
    Expect(!reach.empty() && !owners.empty() && !Has(reach, "our PC") && !Has(owners, "PC"), "words: and it is not their PC: " + reach + " " + owners);
}

// A relay that takes the call and says nothing: links that are told to end together wait together, not one after another.
void TestRelayHalt() {
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof a;
    const bool up = s != INVALID_SOCKET && bind(s, reinterpret_cast<sockaddr*>(&a), len) == 0 && listen(s, 8) == 0 && getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0;
    Expect(up, "halt: a silent relay");
    ph::Relay links[3];
    for (ph::Relay& l : links)
        Expect(l.Start("ws://127.0.0.1:" + std::to_string(ntohs(a.sin_port)), cr::Random(16), cr::Random(32), cr::Random(16), [](ph::Relay::Event) {}), "halt: a link");
    Sleep(300);   // all of them wait for its answer
    const ULONGLONG since = GetTickCount64();
    for (ph::Relay& l : links) l.Halt();
    for (ph::Relay& l : links) l.Stop();
    const ULONGLONG took = GetTickCount64() - since;
    Expect(took < 15000, "halt: three links end in the time of one: " + std::to_string(took));
    closesocket(s);
}

// Orders that keep coming do not stop what is shown.
void TestGameThread() {
    std::mutex mx;
    std::string done;
    std::atomic<bool> go{false};
    ph::GameThread thread([] {});
    auto work = [&](char c) -> ph::Brain::Work {
        return [&, c]() -> std::function<void()> {
            while (!go) Sleep(1);
            std::lock_guard lk(mx);
            done += c;
            return nullptr;
        };
    };
    thread.Submit(work('-'), true);
    for (int i = 0; i < 9; ++i) thread.Submit(work('c'), true);
    for (int i = 0; i < 2; ++i) thread.Submit(work('r'), false);
    go = true;
    const bool all = WaitFor([&] {
        std::lock_guard lk(mx);
        return done.size() == 12;
    });
    Expect(all && done == "-ccrcccrcccc", "game thread: a read after three commands at most: " + done);
}

void TestSharedGame() {
    FakeGame game;
    int states = 0;
    struct Counting : FakeGame {
        int* n;
        explicit Counting(int* c) : n(c) {}
        Status State(json::Value* out) override { return ++*n, FakeGame::State(out); }
    } counted(&states);
    counted.state = R"({"v":1})";
    counted.terrain = Grid("3:1", 1, 0, "AAAAAAAAbbbbbbbb");
    ph::SharedGame shared(counted);
    json::Value v;
    const uint64_t a = shared.Ask(), b = shared.Ask();
    shared.For(a);
    shared.State(&v);
    shared.For(b);
    Expect(shared.State(&v) == ph::GameApi::Status::Ok && N(v, "v") == 1 && states == 1, "shared: what two phones asked for before the call is asked once");
    shared.For(shared.Ask());
    shared.State(&v);
    Expect(states == 2, "shared: what was asked after it is asked again");
    const uint64_t c = shared.Ask(), d = shared.Ask(), e = shared.Ask();
    shared.For(c);
    shared.Terrain("", 0, &v);
    shared.For(d);
    shared.Terrain("", 0, &v);
    shared.For(e);
    shared.Terrain("3:1", 1, &v);
    Expect(counted.asked.size() == 2, "shared: the land too, for phones that hold the same of it");
}

void TestGuestStore(const std::wstring& dir) {
    const std::wstring at = dir + L"\\guests";
    ph::Keys owner, other;
    Expect(ph::NewKeys(&owner) && ph::NewKeys(&other), "guests: keys");
    cr::KeyPair phone;
    cr::Generate(&phone);
    owner.device = phone.pub;
    ph::Guests g, back;
    for (int i = 1; i <= 2; ++i) {
        ph::Guest one{i, i + 1, i == 1 ? "Anna" : "", {}};
        ph::NewKeys(&one.keys);
        one.keys.device = phone.pub;
        g.list.push_back(one);
    }
    g.revoked.push_back({g.list[0].keys.room, g.list[0].keys.host});
    g.next = 5, g.match = "77-5", g.players = {2, 0}, g.starting = true, g.over = "77-4", g.waiting = {1};
    Expect(ph::SaveGuests(at, owner, g) && ph::LoadGuests(at, owner, &back), "guests: saved and read back");
    Expect(back.list.size() == 2 && back.list[0].name == "Anna" && back.list[1].keys.room == g.list[1].keys.room && back.list[1].keys.join == g.list[1].keys.join &&
               back.list[0].keys.helper.priv == owner.helper.priv && back.next == 5 && back.match == "77-5" && back.players == g.players && back.starting &&
               back.over == "77-4" && back.waiting == g.waiting && back.list[1].number == 3 && back.revoked.size() == 1 && back.revoked[0].room == g.revoked[0].room &&
               back.revoked[0].host == g.revoked[0].host, "guests: all of it");
    std::string raw;
    Expect(L::ReadAll(at + L"\\guests.bin", &raw) && !Has(raw, "Anna") && !Has(raw, cr::B64(g.list[0].keys.room)), "guests: stored protected");
    other.device = owner.device;
    Expect(!ph::LoadGuests(at, other, &back), "guests: not those of another PC key");
    owner.device[10] ^= 1;
    Expect(!ph::LoadGuests(at, owner, &back), "guests: nor of another owner's phone");
    g.list.clear();
    Expect(ph::SaveGuests(at, owner, g) && ph::LoadGuests(at, owner, &back) && back.list.empty() && back.revoked.size() == 1, "guests: a room still to close keeps the file");
    g.revoked.clear();
    g.players = {0, 0};
    Expect(ph::SaveGuests(at, owner, g) && ph::LoadGuests(at, owner, &back) && back.players == g.players && back.match == "77-5", "guests: a match with places nobody has any more keeps it too");
    g.players.clear();
    Expect(ph::SaveGuests(at, owner, g) && !L::FileExists(at + L"\\guests.bin"), "guests: none: no file");
}

void TestLocalPeople(const std::wstring& dir) {
    uint64_t now = 1000000;
    FakeSteam steam;
    const std::string A = "76561190000000001";
    steam.names = {{A, "Anna"}};
    FakeMail mail;
    mail.now = &now;
    std::deque<std::pair<std::string, std::string>> wire;
    SocialPc pc(A, steam, mail, now, &wire, dir + L"\\people");
    auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 500) {
            now += 500;
            pc.social->Tick();
        }
    };
    const ph::Party two{"", {4}, {"Ben"}}, four{"", {4, 5, 6}, {"Ben", "", "Cleo"}};
    int n = 0;
    auto start = [&](const ph::Party& party, int opponents) {
        pc.out.clear();
        pc.social->OnPhone(R"({"type":"local.start","id":"p)" + std::to_string(++n) + R"(","opponents":)" + std::to_string(opponents) +
                           R"(,"skill":1,"worms":4,"mode":"","map":""})", party);
        return S(pc.Last("ack"), "code");
    };
    pc.hasLocal = true;
    run(2000);
    Expect(pc.news.peopleMax == 1 && start(two, 1) == "old_game" && pc.localCalls.empty(), "people: a game for one person is not asked for two");
    pc.up = false;
    run(1000);
    pc.up = true, pc.peopleMax = 4;
    run(2000);
    Expect(pc.news.peopleMax == 4, "people: a newer one says so");
    Expect(start(two, 4) == "bad_request" && start(four, 1) == "bad_request" && start({}, 0) == "bad_request" && start({"bad_seat", {4}, {""}}, 1) == "bad_seat" && pc.localCalls.empty(),
           "people: two to four teams, and only players who are there");
    Expect(start(four, 0) == "ok" && pc.localCalls.back() == R"(start {"opponents":0,"skill":1,"worms":4,"mode":"","map":"","people":["","Ben","","Cleo"]})", "people: their names, the owner first: " +
           (pc.localCalls.empty() ? "" : pc.localCalls.back()));
    Expect(pc.players.back() == "on 4 5 6 over ", "people: who plays is told: " + pc.players.back());
    pc.localPending = false, pc.localState = "match", pc.localMatch = "9-1";
    run(1500);
    Expect(pc.news.match == "9-1" && pc.news.ours, "people: and which match it became");
    pc.localRefuse = "changed";
    const size_t told = pc.players.size();
    Expect(start(two, 1) == "changed" && pc.players.size() == told, "people: a start that is turned down changes nothing");
    pc.localRefuse.clear(), pc.localState = "menu", pc.localMatch.clear();
    run(1500);
    Expect(start(two, 1) == "ok", "people: once more");
    pc.localPending = false, pc.localError = "not_started";
    run(1500);
    Expect(pc.players.back() == "off over ", "people: one that came to nothing is told too");
    pc.localError.clear();

    // The game is closed: an older one that comes up must not start the match for the owner alone.
    pc.up = false;
    run(1000);
    const size_t calls = pc.localCalls.size();
    Expect(start(two, 1) == "ok", "people: with the game closed");
    pc.up = true, pc.peopleMax = 0;
    run(3000);
    pc.social->OnPhone(R"({"type":"sync"})");
    Expect(pc.localCalls.size() == calls && Has(S(pc.Last("local"), "note"), "Update Melange"), "people: the older game is not asked: " + S(pc.Last("local"), "note"));

    // Nor may a Mentat that knows one phone: it may be known only once the game is up.
    pc.peopleMax = 4, pc.several = -1;
    pc.up = false;
    run(1000);
    pc.up = true;
    run(2000);
    Expect(start(two, 1) == "ok" && pc.localCalls.size() == calls, "people: with Mentat not known yet the game is not asked");
    pc.several = 0;
    run(1000);
    pc.social->OnPhone(R"({"type":"sync"})");
    Expect(pc.localCalls.size() == calls && Has(S(pc.Last("local"), "note"), "Update Melange"), "people: an old one ends it: " + S(pc.Last("local"), "note"));
    Expect(start(two, 1) == "old_game" && pc.localCalls.size() == calls, "people: and is not asked again");
    Expect(start({}, 1) == "ok" && pc.localCalls.size() == calls + 1, "people: for the owner alone it will do");
    pc.localPending = false;
    run(1500);
    pc.several = -1;
    Expect(start(two, 1) == "ok" && pc.localCalls.size() == calls + 1, "people: not known again");
    pc.several = 1;
    run(1000);
    Expect(pc.localCalls.size() == calls + 2 && Has(pc.localCalls.back(), R"("people":["","Ben"])"), "people: a new one gets the match");
    pc.localPending = false;
    run(1500);

    // Only guests are there.
    pc.social->SetPhoneHere(false);
    pc.localState = "match", pc.localMatch = "9-7";
    run(3000);
    Expect(pc.news.match != "9-7", "people: nobody is there: nothing is read");
    pc.social->SetGuestsPlay(true);
    run(1500);
    Expect(pc.news.match == "9-7", "people: guests who play: read for them");
}

// A pairing link in parts.
struct Link {
    std::string room, helperPub, secret, j;
    explicit Link(const std::string& url) {
        for (auto [k, out] : {std::pair{"r", &room}, {"h", &helperPub}, {"s", &secret}, {"j", &j}}) {
            const size_t p = url.find(std::string("&") + k + "=");
            if (p == std::string::npos) continue;
            const size_t from = p + 3, end = url.find('&', from);
            *out = Str64(url.substr(from, end == std::string::npos ? end : end - from));
        }
    }
};

// Several phones at one PC, against the running helper: the owner's and up to three guests'.
void TestGuests(const std::wstring& dir) {
    FakeRelay relay;
    FakeOasis oasis;
    oasis.local = true;
    oasis.state = R"({"v":1,"phase":"waiting","yours":false,"msLeft":0,"phones":{}})";
    Expect(relay.Start() && oasis.Start(), "guests: the stand-ins listen");
    const std::wstring game = dir + L"\\game2", data = dir + L"\\data2";
    L::MakeDirs(game + L"\\Melange");
    L::WriteAtomic(game + L"\\Melange.ini", "[Oasis]\r\nEnabled=1\r\nAutoStart=1\r\n");
    L::WriteAtomic(game + L"\\Melange\\oasis_url.txt", oc::LaunchUrl());
    ph::HelperConfig cfg;
    cfg.dataDir = data;
    cfg.gameDir = game;
    cfg.appUrl = "https://app.example/";
    cfg.relayUrl = "ws://127.0.0.1:" + std::to_string(relay.port);
    cfg.puzzles = kPack;
    cfg.names.mutex = L"Local\\Melange-Phone-Test2-" + std::to_wstring(GetCurrentProcessId());
    cfg.names.quit = cfg.names.mutex + L"-Quit";
    cfg.autostart = [](bool) {};
    cfg.gameRunning = [] { return true; };
    cfg.startGame = [] {};
    cfg.tickMs = 20;
    cfg.social.lobbyMs = 100;
    cfg.social.localOptionsMs = 200;
    cfg.videoSlowMs = 500;
    cfg.videoLingerMs = 1500;
    cfg.videoFarMs = 1500;
    cfg.directSilenceMs = 60000;
    cfg.goneAgainMs = 400;
    std::mutex wiresMx;
    std::vector<std::shared_ptr<FakeWire>> wires;
    std::vector<std::shared_ptr<FakeCapture>> captures;
    cfg.direct = [&]() -> std::unique_ptr<ph::DirectPeer> {
        std::lock_guard lk(wiresMx);
        wires.push_back(std::make_shared<FakeWire>());
        return std::make_unique<FakeDirectPeer>(wires.back());
    };
    cfg.video = [&]() -> std::unique_ptr<ph::VideoSource> {
        std::lock_guard lk(wiresMx);
        captures.push_back(std::make_shared<FakeCapture>());
        return std::make_unique<FakeVideoSource>(captures.back());
    };
    std::atomic<bool> stop{false};
    int rc = -1;
    auto status = [&] { return P(ph::ReadStatus(data)); };
    auto run = [&] { return std::thread([&] { rc = ph::RunHelper(cfg, stop); }); };
    std::string secrets;   // everything that must never be in the log

    std::mutex snapMx;
    std::string snapshot = R"({"available":true,"matchSerial":4,"match":{"inMatch":false}})";
    std::atomic<bool> publish{true};
    std::thread pump([&] {
        while (publish) {
            {
                std::lock_guard lk(snapMx);
                oa::Publish(oasis.stateCh, snapshot);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    auto match = [&](int serial, const std::string& localStatus, const std::string& mentat) {
        {
            std::lock_guard lk(oasis.mx);
            oasis.state = mentat;
            oasis.localStatus = localStatus;
        }
        std::lock_guard lk(snapMx);
        snapshot = R"({"available":true,"matchSerial":)" + std::to_string(serial) + R"(,"match":{"inMatch":)" + (mentat.find("\"turn\"") != std::string::npos ? "true" : "false") +
                   R"(,"attract":false,"online":false,"waterLevel":1},"teams":[{"slot":0,"name":"A","active":true},{"slot":2,"name":"B","active":true},{"slot":3,"name":"C","active":true}],"worms":[]})";
    };
    auto turn = [&](const std::string& mentat) {
        std::lock_guard lk(oasis.mx);
        oasis.state = mentat;
    };
    auto calls = [&](const std::string& method) {
        std::lock_guard lk(oasis.mx);
        std::vector<std::string> out;
        for (const auto& c : oasis.calls)
            if (c.rfind(method + " ", 0) == 0) out.push_back(c.substr(method.size() + 1));
        return out;
    };
    int ids = 0;
    // The code of the ack.
    auto ask = [&](FakePhone& p, const std::string& type, const std::string& fields = "", std::string id = "") {
        if (id.empty()) id = "x" + std::to_string(++ids);
        p.mark = p.seen.size();
        p.Send(R"({"type":")" + type + R"(","id":")" + id + "\"" + (fields.empty() ? "" : "," + fields) + "}");
        for (;;) {
            const std::string m = p.Next("ack");
            if (m.empty() || S(P(m), "re") == id) return m.empty() ? std::string("(no ack)") : S(P(m), "code");
        }
    };
    // The last message of the type, if it is as wanted, or the next that is; null when none comes. (What did not change is not
    // sent again.)
    auto until = [&](FakePhone& p, const std::string& type, const std::function<bool(const json::Value&)>& good) {
        for (size_t i = p.seen.size(); i-- > p.mark;) {
            json::Value v = P(p.seen[i]);
            if (S(v, "type") != type) continue;
            if (good(v)) return v;
            break;
        }
        for (int i = 0; i < 200; ++i) {
            const std::string m = p.Next(type);
            if (m.empty()) break;
            json::Value v = P(m);
            if (good(v)) return v;
        }
        return json::Value{};
    };
    // Everything the phone got up to now.
    auto drained = [&](FakePhone& p) {
        p.Send(R"({"type":"ping","t":)" + std::to_string(++ids) + "}");
        p.Next("pong");
        std::string all;
        for (const std::string& m : p.seen) all += m + "\n";
        p.seen.clear();
        p.mark = 0;
        return all;
    };
    auto seat = [](const json::Value& seats, int n) -> const json::Value* {
        const json::Value* list = seats.Get("list");
        for (size_t i = 0; list && list->IsArray() && i < list->items.size(); ++i)
            if (N(list->items[i], "seat") == n) return &list->items[i];
        return nullptr;
    };
    auto refused = [&](const Link& l, const std::string& token) {
        return WaitFor([&] {
            FakePhone p;
            return !p.Join(cfg.relayUrl, l.room, token);
        });
    };
    auto sync = [](FakePhone& p) { p.Send(R"({"type":"sync","app":"0.1.0"})"); };
    auto invite = [&](FakePhone& owner, bool cancel = false) {
        Expect(ask(owner, "seat.invite") == "ok", "guests: a code is made");
        const json::Value s = until(owner, "seats", [](const json::Value& v) { return v.Get("code") != nullptr; });
        if (cancel) {
            Expect(ask(owner, "seat.cancel") == "ok" && !until(owner, "seats", [](const json::Value& v) { return !v.Get("code"); }).IsNull(), "guests: and cancelled");
            return std::pair{std::string(), s};
        }
        const std::string url = s.Get("code") ? S(*s.Get("code"), "link") : std::string();
        const Link l(url);
        secrets += cr::B64(l.secret) + " " + cr::B64(l.j) + " ";
        return std::pair{url, s};
    };
    struct Player {
        FakePhone ph;
        std::unique_ptr<Link> link;
        std::string own;   // its J'
    };
    auto enter = [&](const std::string& url) {
        auto g = std::make_unique<Player>();
        g->ph.steady = true;
        cr::Generate(&g->ph.key);
        g->link = std::make_unique<Link>(url);
        g->own = ph::PairedJoin(g->ph.key, g->link->helperPub);
        secrets += cr::B64(g->own) + " ";
        Expect(WaitFor([&] { return g->ph.Join(cfg.relayUrl, g->link->room, g->link->j); }) && g->ph.Hello(g->link->helperPub, g->link->secret).empty(), "guests: a phone takes the code");
        sync(g->ph);
        Expect(!g->ph.Next("status").empty(), "guests: and is in");
        return g;
    };
    auto again = [&](Player& g) {
        g.ph.ws.Close();
        return WaitFor([&] { return g.ph.Join(cfg.relayUrl, g.link->room, g.own) && g.ph.Hello(g.link->helperPub, "").empty(); });
    };

    ph::WriteRequest(data, "pair");
    std::thread helper = run();
    std::string url;
    Expect(WaitFor([&] { return B(status(), "online") && !(url = S(status(), "link")).empty() && S(status(), "game") == "menu"; }), "guests: the owner's code");
    auto owner = enter(url);
    Expect(again(*owner), "guests: the owner's phone, with its own token");
    sync(owner->ph);
    json::Value seats = until(owner->ph, "seats", [](const json::Value& v) { return B(v, "can"); });
    Expect(N(seats, "max") == 3 && seats.Get("list")->items.empty() && !seats.Get("code"), "guests: the owner hears that others may come");

    // ---- the code
    Expect(ask(owner->ph, "seat.invite", "", "same") == "ok", "guests: an invite");
    seats = until(owner->ph, "seats", [](const json::Value& v) { return v.Get("code") != nullptr; });
    const json::Value code = seats.Get("code") ? *seats.Get("code") : json::Value{};
    const std::string url1 = S(code, "link");
    Expect(url1.rfind("https://app.example/#p=2&r=", 0) == 0 && Has(url1, "&g=1") && N(code, "msLeft") > 290000 && N(code, "msLeft") <= 300000 && code.Get("qr") &&
               code.Get("qr")->items.size() >= 21 && code.Get("qr")->items[0].string.size() == code.Get("qr")->items.size(), "guests: its link and picture");
    const Link l1(url1);
    Expect(l1.room != owner->link->room && l1.helperPub == owner->link->helperPub && l1.j.size() == 16 && l1.secret.size() == 16, "guests: a room of its own, and the PC's one key");
    Expect(ask(owner->ph, "seat.invite", "", "same") == "ok", "guests: the same command again");
    sync(owner->ph);
    seats = P(owner->ph.Next("seats"));
    Expect(seats.Get("code") && S(*seats.Get("code"), "link") == url1, "guests: makes no second code");
    const auto [url2, with2] = invite(owner->ph);
    Expect(url2 != url1 && refused(l1, l1.j), "guests: a new code ends the last one");
    Expect(ask(owner->ph, "seat.cancel") == "ok" && !until(owner->ph, "seats", [](const json::Value& v) { return !v.Get("code"); }).IsNull() && refused(Link(url2), Link(url2).j),
           "guests: cancelled: its link opens nothing");
    Expect(!L::FileExists(data + L"\\guests.bin"), "guests: an unused code leaves nothing behind");

    // ---- in
    const std::string url3 = invite(owner->ph).first;
    auto anna = enter(url3);
    Expect(!anna->ph.seen.empty() && S(P(anna->ph.seen[0]), "type") == "guest", "guests: `guest` comes before anything else");
    json::Value me = P(anna->ph.seen.empty() ? "" : anna->ph.seen[0]);
    Expect(N(me, "seat") == 1 && S(me, "name").empty() && S(me, "label") == "Player 2" && !B(me, "playing") && !B(me, "match"), "guests: and says who it is");
    seats = until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 1) != nullptr; });
    Expect(!seats.IsNull() && !seats.Get("code"), "guests: the owner sees them come in, and the code is gone");
    Expect(refused(*anna->link, anna->link->j), "guests: the link's token is shut out once it was used");
    {
        FakePhone thief;
        cr::Generate(&thief.key);
        Expect(thief.Join(cfg.relayUrl, anna->link->room, anna->own) && thief.Hello(anna->link->helperPub, anna->link->secret) == "expired", "guests: a code lets in one phone");
    }
    Expect(again(*anna), "guests: the guest comes back with its own token");
    Expect(ask(anna->ph, "seat.name", R"("name":"  ")") == "bad_request" && ask(anna->ph, "seat.name", R"("name":7)") == "bad_request", "guests: no name is no name");
    std::string unnamed, named;
    ULONGLONG since = GetTickCount64();
    L::ReadAll(data + L"\\guests.bin", &unnamed);
    Expect(ask(anna->ph, "seat.name", R"("name":" An\u202ena\u0007 of the long long name")") == "ok", "guests: a name");
    L::ReadAll(data + L"\\guests.bin", &named);
    Expect(!unnamed.empty() && named == unnamed, "guests: which is not written to the disk at once");
    const std::string next1 = ask(anna->ph, "seat.name", R"("name":"Another")"), same = ask(anna->ph, "seat.name", R"("name":"Anna of the long")");
    Expect(next1 == "too_soon" && same == "ok", "guests: the next one only after a while; the same is no new one: " + next1 + " " + same + " " + std::to_string(GetTickCount64() - since));
    Expect(WaitFor([&] { return L::ReadAll(data + L"\\guests.bin", &named) && named != unnamed; }), "guests: but soon");
    seats = until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 1) && !S(*seat(v, 1), "name").empty(); });
    Expect(!seats.IsNull() && S(*seat(seats, 1), "name") == "Anna of the long" && S(*seat(seats, 1), "label") == "Anna of the long", "guests: cleaned and cut: " + (seats.IsNull() ? "" : S(*seat(seats, 1), "name")));
    Expect(WaitFor([&] {
               const json::Value s = status();
               const json::Value* g = s.Get("guests");
               return g && g->items.size() == 1 && g->items[0].string == "Anna of the long";
           }), "guests: the PC's page says who is there: " + ph::ReadStatus(data));
    Expect(!Has(ph::ReadStatus(data), cr::B64(anna->link->room)), "guests: and nothing more");

    for (const char* type : {"local.start", "local.end", "game", "lobby.host", "ai.ask", "presets.use", "seat.invite", "seat.remove", "friend.set"})
        Expect(ask(anna->ph, type, R"("seat":1,"opponents":1,"skill":1,"worms":1,"mode":"","map":"","match":"77-5","action":"start","rev":1)") == "not_allowed",
               std::string("guests: refused: ") + type);
    sync(anna->ph);
    const std::string seenByAnna = drained(anna->ph);
    bool ownersOnly = false;
    for (const char* type : {"local", "local.options", "social", "lobby", "ai", "presets", "game", "seats"}) ownersOnly |= Has(seenByAnna, std::string("{\"type\":\"") + type + "\"");
    Expect(!ownersOnly, "guests: nothing of the owner's is sent to one: " + seenByAnna);
    Expect(calls("local.start").empty() && calls("local.end").empty(), "guests: and nothing was done");

    auto ben = enter(invite(owner->ph).first);
    Expect(again(*ben), "guests: Ben, with his own token");
    Expect(ask(ben->ph, "seat.name", R"("name":"Ben")") == "ok", "guests: the second");
    since = GetTickCount64();
    for (int i = 0; i < 3; ++i) invite(owner->ph, true);
    Expect(GetTickCount64() - since < 1200, "guests: what the owner does is answered at once, however often: " + std::to_string(GetTickCount64() - since));
    auto cleo = enter(invite(owner->ph).first);
    Expect(ask(owner->ph, "seat.invite") == "full", "guests: three at most");
    Expect(again(*cleo), "guests: Cleo, with her own token");
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 3) && S(*seat(v, 3), "label") == "Player 4" && S(*seat(v, 3), "name").empty(); }).IsNull(),
           "guests: without a name she is the player of her number");
    Expect(ask(cleo->ph, "seat.name", R"("name":"ben")") == "ok" && !until(cleo->ph, "guest", [](const json::Value& v) { return S(v, "label") == "ben 2" && S(v, "name") == "ben"; }).IsNull(),
           "guests: the same name twice: the second is told apart");
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 3) && S(*seat(v, 3), "label") == "ben 2" && S(*seat(v, 2), "label") == "Ben"; }).IsNull(), "guests: to the owner too");
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 2) && seat(v, 3) && B(*seat(v, 2), "online") && B(*seat(v, 3), "online"); }).IsNull(), "guests: all there");

    // ---- what a guest may cost the others
    auto count = [](const std::string& all, const std::string& what) {
        size_t n = 0;
        for (size_t at = 0; (at = all.find(what, at)) != std::string::npos; ++at) ++n;
        return n;
    };
    drained(owner->ph);
    since = GetTickCount64();
    for (int i = 0; i < 10; ++i) Expect(again(*cleo), "guests: on and off");
    std::string flood = drained(owner->ph);
    Expect(count(flood, R"("type":"seats")") <= (GetTickCount64() - since) / 400 + 2, "guests: a connection that comes and goes is told a few times a second: " + std::to_string(count(flood, R"("type":"seats")")));
    cleo->ph.ws.Close();
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 3) && !B(*seat(v, 3), "online"); }).IsNull() && again(*cleo) &&
               !until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 3) && B(*seat(v, 3), "online"); }).IsNull(), "guests: and how it stands in the end");
    drained(cleo->ph);
    since = GetTickCount64();
    for (int i = 0; i < 20; ++i) sync(cleo->ph);
    cleo->ph.Next("guest");
    Expect(!cleo->ph.Next("guest").empty(), "guests: those that ask too often are answered");
    flood = drained(cleo->ph);
    Expect(count(flood, R"("type":"guest")") <= (GetTickCount64() - since) / 1000 + 1, "guests: once a second: " + std::to_string(count(flood, R"("type":"guest")")));

    // ---- a match: the owner, Ben (seat 2), then Anna (seat 1); Cleo watches
    const std::string pick = R"("skill":1,"worms":2,"mode":"","map":"","opponents":)";
    Expect(ask(owner->ph, "local.start", pick + R"(1,"guests":[1,9])") == "bad_seat", "guests: nobody has that seat");
    Expect(ask(owner->ph, "local.start", pick + R"(1,"guests":[1,1])") == "bad_request" && ask(owner->ph, "local.start", pick + R"(1,"guests":"1")") == "bad_request" &&
               ask(owner->ph, "local.start", pick + R"(2,"guests":[1,2])") == "bad_request" && ask(owner->ph, "local.start", pick + "0") == "bad_request", "guests: a line-up that cannot be");
    Expect(ask(owner->ph, "local.start", pick + R"(0,"guests":[2,1])") == "ok", "guests: the owner starts a match for three");
    const auto started = calls("local.start");
    Expect(started.size() == 1 && Has(started[0], R"("opponents":0)") && Has(started[0], R"("people":["","Ben","Anna of the long"])"), "guests: the game hears how many and their names: " +
           (started.empty() ? "" : started[0]));
    const std::string phones = "[0,2,3]", on = R"({"v":1,"state":"match","match":"77-5","ours":true,"online":false,"played":false,"op":{"name":"start","seq":1,"pending":false}})";
    match(5, on, MentatFor("5:1", "ordering", 0, phones));
    Expect(!until(ben->ph, "guest", [](const json::Value& v) { return B(v, "playing") && B(v, "match"); }).IsNull(), "guests: Ben plays");
    Expect(!until(anna->ph, "guest", [](const json::Value& v) { return B(v, "playing") && B(v, "match"); }).IsNull(), "guests: and Anna");
    Expect(!until(cleo->ph, "guest", [](const json::Value& v) { return B(v, "match"); }).IsNull() && !Has(drained(cleo->ph), R"("playing":true)"), "guests: Cleo watches");
    seats = until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 1) && B(*seat(v, 1), "playing"); });
    Expect(!seats.IsNull() && B(*seat(seats, 2), "playing") && !B(*seat(seats, 3), "playing"), "guests: the owner sees who does");
    auto called = [&](Player& p, const std::vector<std::string>& names) {
        return !until(p.ph, "state", [&](const json::Value& v) {
            const json::Value* ts = v.Get("teams");
            if (!ts || ts->items.size() != names.size()) return false;
            for (size_t i = 0; i < names.size(); ++i)
                if (S(ts->items[i], "name") != names[i]) return false;
            return true;
        }).IsNull();
    };
    for (Player* p : {owner.get(), ben.get(), anna.get(), cleo.get()}) {
        sync(p->ph);
        Expect(called(*p, {"A", "Ben", "Anna of the long"}), "guests: every phone is told who plays which team");
    }
    auto yours = [&](Player& p, const std::string& key) {
        return !until(p.ph, "turn", [&](const json::Value& v) { return S(v, "turn") == key && B(v, "yours"); }).IsNull();
    };
    auto shot = [&](Player& p, const std::string& key) { return ask(p.ph, "order", R"("turn":")" + key + R"(","dest":null,"weapon":"Bazooka","target":5)"); };
    Expect(yours(*owner, "5:1"), "guests: the owner's turn");
    for (Player* p : {ben.get(), anna.get(), cleo.get()}) Expect(shot(*p, "5:1") == "not_your_turn", "guests: which is nobody else's");
    Expect(calls("mod.mentat.order").empty(), "guests: the game heard nothing of it");

    for (Player* p : {owner.get(), ben.get(), anna.get(), cleo.get()}) drained(p->ph);
    turn(MentatFor("5:2", "ordering", 2, phones));
    Expect(yours(*ben, "5:2") && !ben->ph.Next("puzzle").empty(), "guests: the second phone team is Ben's");
    Expect(WaitFor([&] { return relay.Notifies(ben->link->room) == 1; }) && relay.Notifies(anna->link->room) == 0 && relay.Notifies(cleo->link->room) == 0, "guests: and his room alone is told it is his turn");
    sync(ben->ph);
    Expect(!ben->ph.Next("options").empty() && shot(*ben, "5:2") == "ok" && calls("mod.mentat.order").size() == 1, "guests: he orders");
    for (Player* p : {owner.get(), anna.get(), cleo.get()})
        Expect(shot(*p, "5:2") == "not_your_turn" && ask(p->ph, "answer", R"("turn":"5:2","uci":"e1d2")") == "not_your_turn", "guests: and nobody for him");
    Expect(ask(ben->ph, "answer", R"("turn":"5:2","uci":"e1d2")") == "ok" && N(P(ben->ph.Next("graded")), "level") == 2 && calls("mod.mentat.answer").size() == 1, "guests: his answer is graded");
    turn(MentatFor("5:2", "done", 2, phones, R"("level":2,"order":{"weapon":"Bazooka"},"results":[{"team":2,"turn":"5:2","level":2,"fired":true,"weapon":"Bazooka","reason":"ok"}])"));
    oa::Publish(oasis.remoteCh, R"({"kind":"result","team":2,"turn":"5:2","level":2,"fired":true,"weapon":"Bazooka","reason":"ok"})");
    Expect(S(P(ben->ph.Next("result")), "turn") == "5:2", "guests: and his result told");
    for (Player* p : {owner.get(), anna.get(), cleo.get()}) {
        until(p->ph, "turn", [](const json::Value& v) { return S(v, "phase") == "done"; });
        const std::string all = drained(p->ph);
        Expect(!Has(all, "Bazooka") && !Has(all, "\"puzzle\"") && !Has(all, "graded") && !Has(all, R"("type":"result")") && !Has(all, "uci"), "guests: to him alone: " + all);
    }

    // ---- the game is away for a moment in the middle of his turn
    turn(MentatFor("5:12", "ordering", 2, phones));
    const std::string asked = yours(*ben, "5:12") ? S(P(ben->ph.Next("puzzle")), "puzzle") : std::string();
    Expect(!asked.empty() && WaitFor([&] { return relay.Notifies(ben->link->room) == 2; }), "guests: another turn of Ben's");
    drained(ben->ph);
    oc::router::CloseAll(1001, "test");
    Expect(!until(ben->ph, "status", [](const json::Value& v) { return S(v, "game") == "closed"; }).IsNull(), "guests: the game is out of reach");
    Expect(S(P(ben->ph.Next("puzzle")), "puzzle") == asked, "guests: back in the match Ben has the same puzzle");
    const std::string afterwards = drained(ben->ph);
    Expect(!Has(afterwards, R"("turn":"5:12","phase":"ordering","yours":false)") && relay.Notifies(ben->link->room) == 2, "guests: is never told that he does not play, nor called twice: " + afterwards);
    Expect(ask(ben->ph, "answer", R"("turn":"5:12","uci":"e1d2")") == "ok" && N(P(ben->ph.Next("graded")), "level") == 2, "guests: and his answer counts");
    turn(Mentat("5:13", "ordering", true, 90000));
    Expect(!until(ben->ph, "guest", [](const json::Value& v) { return !B(v, "playing") && B(v, "match"); }).IsNull(), "guests: with a Mentat that knows one phone no guest plays");
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return !B(v, "can") && seat(v, 2) && !B(*seat(v, 2), "playing"); }).IsNull(), "guests: and the owner is told");
    turn(MentatFor("5:14", "ordering", 0, phones));
    Expect(!until(ben->ph, "guest", [](const json::Value& v) { return B(v, "playing"); }).IsNull(), "guests: with a new one he does");

    // ---- the helper stops and starts in the middle of it
    std::string blob;
    Expect(L::ReadAll(data + L"\\guests.bin", &blob) && !Has(blob, "Anna") && !Has(blob, cr::B64(anna->link->room)), "guests: kept protected");
    Expect(ph::StopHelper(cfg.names), "guests: the helper is stopped");
    helper.join();
    Expect(!status().Get("guests"), "guests: a stopped helper names nobody");
    cfg.inviteMs = 1500;
    helper = run();
    Expect(WaitFor([&] { return B(status(), "online") && S(status(), "game") == "match"; }), "guests: and back in the match");
    // Each connection begins with `guest`, also when the phone has asked for nothing yet and something happens in the match.
    auto firstHeard = [&](Player& p, const std::string& mentat, const std::string& id) {
        if (!again(p)) return std::string("(no connection)");
        const size_t from = p.ph.seen.size();
        turn(mentat);
        until(p.ph, "turn", [&](const json::Value& v) { return S(v, "turn") == id; });
        std::string all;
        for (size_t i = from; i < p.ph.seen.size(); ++i) all += S(P(p.ph.seen[i]), "type") + " ";
        return all;
    };
    std::string order = firstHeard(*ben, MentatFor("5:21", "ordering", 2, phones), "5:21");
    Expect(order.rfind("guest ", 0) == 0 && Has(order, "turn"), "guests: after the helper's restart a phone hears first that it is a guest: " + order);
    order = firstHeard(*ben, MentatFor("5:22", "ordering", 2, phones), "5:22");
    Expect(order.rfind("guest ", 0) == 0 && Has(order, "turn"), "guests: and after its own: " + order);
    for (Player* p : {ben.get(), anna.get()}) {
        Expect(again(*p), "guests: no code is needed");
        sync(p->ph);
    }
    turn(MentatFor("5:3", "ordering", 2, phones));
    Expect(yours(*ben, "5:3"), "guests: Ben still has his team, with the owner's phone away");
    turn(MentatFor("5:4", "ordering", 3, phones));
    Expect(yours(*anna, "5:4") && shot(*ben, "5:4") == "not_your_turn", "guests: and Anna hers");
    Expect(again(*owner) && again(*cleo), "guests: the others come back too");

    // ---- one capture for everyone who watches
    auto direct = [&](Player& p, int n) {
        p.ph.Send(R"({"type":"rtc.offer","n":)" + std::to_string(n) + R"(,"sdp":"m=video"})");
        Expect(!p.ph.Next("rtc.answer").empty(), "guests: a direct connection");
        auto d = std::make_unique<FakePhone>();
        d->key = p.ph.key;
        {
            std::lock_guard lk(wiresMx);
            d->wire = wires.back();
        }
        Expect(d->Hello(p.link->helperPub, "").empty(), "guests: of its own");
        sync(*d);
        Expect(!d->Next("status").empty(), "guests: in use");
        return d;
    };
    auto units = [](const std::shared_ptr<FakeWire>& w) {
        std::lock_guard lk(w->mx);
        return w->units.size();
    };
    auto captured = [&] {
        std::lock_guard lk(wiresMx);
        return captures.size();
    };
    auto d1 = direct(*owner, 1), d2 = direct(*ben, 1), d3 = direct(*anna, 1);
    const std::string want = R"({"type":"video","on":true})";
    d1->Send(want);
    Expect(WaitFor([&] { return captured() == 1; }), "guests: the owner watches");
    std::shared_ptr<FakeCapture> cap;
    {
        std::lock_guard lk(wiresMx);
        cap = captures[0];
    }
    auto frame = [&](const std::string& bytes) { cap->Emit({ph::VideoSource::Event::Kind::Unit, bytes, 1}); };
    auto keys = [&] { return cap->Read([](FakeCapture& x) { return x.keys; }); };
    auto rates = [&] { return cap->Read([](FakeCapture& x) { return x.rates; }); };
    frame("one");
    Expect(B(P(d1->Next("video")), "on"), "guests: the owner has a picture");
    const int before = keys();
    d2->Send(want);
    Expect(WaitFor([&] { return keys() > before; }) && captured() == 1, "guests: a second viewer: the same capture, and a fresh key frame");
    frame("two");
    Expect(B(P(d2->Next("video")), "on") && units(d1->wire) == 2 && units(d2->wire) == 1 && units(d3->wire) == 0, "guests: the pictures go to both, and to nobody who did not ask");
    d1->wire->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, 2000});
    d2->wire->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, 1000});
    Expect(WaitFor([&] { return rates().size() == 2; }), "guests: the rate follows");
    d1->wire->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, 4000});
    d1->Send(R"({"type":"ping"})");
    d1->Next("pong");
    Expect(rates() == std::vector<int>{2000, 1000}, "guests: the lowest estimate counts");
    d2->wire->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, 200});
    Expect(WaitFor([&] {
               frame(std::string(20000, 'x'));
               std::lock_guard lk(d2->wire->mx);
               return d2->wire->units.size() > 3 && !d2->wire->toPhone.empty();
           }) && S(P(d2->Next("video")), "why") == "slow", "guests: a line that is too slow loses the picture");
    const size_t had = units(d2->wire), more = units(d1->wire);
    frame("after");
    Expect(!cap->Read([](FakeCapture& x) { return x.stopped; }) && units(d2->wire) == had && units(d1->wire) == more + 1, "guests: by itself; the others keep it");
    d1->wire->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, 4000});
    Expect(WaitFor([&] { return !rates().empty() && rates().back() > ph::kVideoMinKbps; }), "guests: and a better one");
    d3->Send(want);
    Expect(WaitFor([&] {
               frame("three");
               return units(d3->wire) > 0;
           }), "guests: a third comes to watch");
    d1->Send(R"({"type":"video","on":false})");
    Expect(WaitFor([&] {
               const size_t n = units(d3->wire), m = units(d1->wire);
               frame("four");
               return units(d3->wire) == n + 1 && units(d1->wire) == m;
           }) && !cap->Read([](FakeCapture& x) { return x.stopped; }), "guests: the owner stops, and the guest goes on");
    anna->ph.Send(R"({"type":"rtc.leave","n":1})");
    Expect(WaitFor([&] { return cap->Read([](FakeCapture& x) { return x.stopped; }); }), "guests: nobody watches: nothing is captured");
    for (Player* p : {owner.get(), ben.get()}) p->ph.Send(R"({"type":"rtc.leave","n":1})");

    auto why = [](FakePhone& p) {
        const json::Value v = P(p.Next("video"));
        return (B(v, "on") ? "on " : "off ") + S(v, "why");
    };
    auto newest = [&] {
        std::lock_guard lk(wiresMx);
        return captures.back();
    };
    auto stopped = [](const std::shared_ptr<FakeCapture>& c) { return c->Read([](FakeCapture& x) { return x.stopped; }); };
    auto rate = [&] { return cap->Read([](FakeCapture& x) { return x.rates.empty() ? 0 : x.rates.back(); }); };
    auto says = [](FakePhone& p, int kbps) { p.wire->Emit({ph::DirectPeer::Event::Kind::Bitrate, {}, {}, kbps}); };
    auto snap = [&](const char* was, const char* is) {
        std::lock_guard lk(snapMx);
        const size_t at = snapshot.find(was);
        if (at != std::string::npos) snapshot.replace(at, strlen(was), is);
    };
    d2 = direct(*ben, 2);
    d2->Send(want);
    Expect(why(*d2) == "off slow", "video: a guest whose line was too slow is not back with a new connection");

    // Cleo, who sits out, turns it on and off.
    auto d4 = direct(*cleo, 1);
    size_t made = captured();
    d4->Send(want);
    Expect(WaitFor([&] { return captured() == made + 1; }, 12000), "video: a guest who sits out may watch");
    cap = newest();
    frame("a");
    Expect(why(*d4) == "on ok", "video: and sees it");
    for (int i = 0; i < 5; ++i) {
        d4->Send(R"({"type":"video","on":false})");
        Expect(why(*d4) == "off off", "video: off");
        d4->Send(want);
        Expect(WaitFor([&] {
                   const size_t n = units(d4->wire);
                   frame("b");
                   return units(d4->wire) > n;
               }) && why(*d4) == "on ok", "video: and on again");
    }
    Expect(captured() == made + 1 && !stopped(cap), "video: by the same capture all the time");

    // What a guest says of its line.
    d1 = direct(*owner, 2);
    d1->Send(want);
    Expect(WaitFor([&] {
               frame("c");
               return units(d1->wire) > 0;
           }) && why(*d1) == "on ok", "video: the owner watches too");
    says(*d4, 1500);
    Expect(WaitFor([&] { return says(*d1, 4000), rate() == 1500; }), "video: the guest's estimate counts: " + std::to_string(rate()));
    Expect(WaitFor([&] { return says(*d1, 4000), rate() > 2500; }, 9000), "video: but not for ever");

    // Only in a match at this PC.
    drained(*d1);
    snap(R"("online":false)", R"("online":true)");
    Expect(why(*d4) == "off off", "video: a match with others ends it for the guest");
    d4->Send(want);
    Expect(why(*d4) == "off off", "video: who cannot have it there");
    size_t seenBy = units(d4->wire), seenByOwner = units(d1->wire);
    frame("d");
    Expect(units(d4->wire) == seenBy && units(d1->wire) == seenByOwner + 1 && !stopped(cap) && !Has(drained(*d1), R"("on":false)"), "video: the owner goes on");
    snap(R"("online":true,)", "");
    d4->Send(want);
    Expect(why(*d4) == "off off", "video: nor where it is not known");
    snap(R"("inMatch":true,)", R"("inMatch":false,"online":false,)");
    Expect(WaitFor([&] { return S(status(), "game") == "menu"; }), "video: in the menus");
    d4->Send(want);
    Expect(why(*d4) == "off off" && !stopped(cap), "video: nor there");
    snap(R"("inMatch":false,)", R"("inMatch":true,)");
    Expect(WaitFor([&] { return S(status(), "game") == "match"; }), "video: the match again");
    d4->Send(want);
    Expect(WaitFor([&] {
               frame("e");
               return units(d4->wire) > seenBy;
           }) && why(*d4) == "on ok", "video: where the guest may watch");

    // A line far below the owner's.
    int least = 100000;
    const bool dropped = WaitFor([&] {
        says(*d1, 4000);
        says(*d4, 300);
        if (rate()) least = std::min(least, rate());
        std::lock_guard lk(d4->wire->mx);
        return !d4->wire->toPhone.empty();
    });
    Expect(dropped && why(*d4) == "off slow" && least >= 1000, "video: it cannot hold the others down, and gives up the picture: " + std::to_string(least));
    Expect(WaitFor([&] { return says(*d1, 4000), rate() > 2500; }) && !stopped(cap), "video: which the owner keeps");

    // A capture that is slow to end.
    cap->closeMs = 1500;
    made = captured();
    since = GetTickCount64();
    d1->Send(R"({"type":"video","on":false})");
    d1->Send(want);
    drained(*d1);
    drained(anna->ph);
    Expect(GetTickCount64() - since < 1000 && !stopped(cap), "video: holds up nobody");
    Expect(captured() == made, "video: no other starts meanwhile");
    Expect(WaitFor([&] { return captured() == made + 1; }) && stopped(cap), "video: but then");
    cap = newest();
    frame("f");
    Expect(why(*d1) == "on ok", "video: the owner has the picture back");
    owner->ph.Send(R"({"type":"rtc.leave","n":2})");
    Expect(WaitFor([&] { return stopped(cap); }, 1200), "video: the owner leaves last: it ends at once");
    for (auto [p, n] : {std::pair{ben.get(), 2}, {cleo.get(), 1}}) p->ph.Send(R"({"type":"rtc.leave","n":)" + std::to_string(n) + "}");

    // ---- a turn of somebody who is gone for good is passed on at once, and nobody else's
    auto of = [&](const std::string& method, const std::string& key) {
        std::vector<std::string> out;
        for (const std::string& c : calls(method))
            if (Has(c, "\"turn\":\"" + key + "\"")) out.push_back(c);
        return out;
    };
    auto answers = [&](const std::string& key) { return of("mod.mentat.answer", key).size(); };
    auto orders = [&](const std::string& key) { return of("mod.mentat.order", key).size(); };
    auto passed = [&](const std::string& key, int team) {   // once: the empty order first, then level 1
        if (!WaitFor([&] { return answers(key) > 0; })) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));   // another poll, and more than the pause
        std::lock_guard lk(oasis.mx);
        std::string all;
        for (const auto& c : oasis.calls)
            if (Has(c, "\"turn\":\"" + key + "\"") && !Has(c, ".options ")) all += c + "\n";
        return all == R"(mod.mentat.order {"turn":")" + key + R"(","dest":null,"weapon":null,"target":null,"team":)" + std::to_string(team) + "}\n" +
                          R"(mod.mentat.answer {"turn":")" + key + "\",\"level\":1}\n";
    };
    auto left = [&](const std::string& mentat, const std::string& key) {   // nothing is sent for it
        turn(mentat);
        std::this_thread::sleep_for(std::chrono::milliseconds(2300));
        return !answers(key) && !orders(key);
    };
    auto mentatSays = [&](const std::string& order, const std::string& answer) {
        std::lock_guard lk(oasis.mx);
        oasis.orderSays = order, oasis.answerSays = answer;
    };
    Expect(left(MentatFor("5:30", "ordering", 2, phones), "5:30"), "gone: Ben is there: his turn is his");
    ben->ph.ws.Close();
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 2) && !B(*seat(v, 2), "online"); }).IsNull() && left(MentatFor("5:31", "ordering", 2, phones), "5:31"),
           "gone: his phone is only away: the turn waits for it");

    // ---- out
    relay.down = true;
    Expect(ask(owner->ph, "seat.remove", R"("seat":9)") == "bad_seat" && ask(owner->ph, "seat.remove", R"("seat":2)") == "ok", "guests: the owner removes Ben");
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return !seat(v, 2) && seat(v, 1); }).IsNull(), "guests: he is out");
    Expect(passed("5:31", 2), "gone: removed in the middle of his turn: it is passed on, once, and what he ordered is not played");
    Expect(ph::StopHelper(cfg.names), "guests: the helper stops before the relay could be told");
    helper.join();
    relay.down = false;
    {
        FakePhone p;
        Expect(p.Join(cfg.relayUrl, ben->link->room, ben->own), "guests: whose room is still open to him");
    }
    helper = run();
    Expect(refused(*ben->link, ben->own), "guests: the next helper closes it");
    Expect(WaitFor([&] { return B(status(), "online") && S(status(), "game") == "match"; }), "guests: and goes on");
    turn(MentatFor("5:32", "ordering", 2, phones));
    Expect(passed("5:32", 2), "gone: after the helper's restart too, with every phone away");
    Expect(left(MentatFor("5:33", "ordering", 3, phones), "5:33") && left(MentatFor("5:34", "ordering", 0, phones), "5:34"), "gone: but not Anna's turn, nor the owner's");
    Expect(left(MentatFor("5:35", "waiting", 2, phones), "5:35") && left(MentatFor("5:36", "acting", 2, phones), "5:36"), "gone: nor one that waits for no answer");
    Expect(left(MentatFor("5:37", "ordering", 2, "[2,3]"), "5:37"), "gone: nor with fewer teams than people");
    Expect(left(Mentat("5:38", "ordering", true, 90000), "5:38"), "gone: nor with a Mentat that knows one phone");
    Expect(left(MentatFor("6:9", "ordering", 2, phones), "6:9"), "gone: nor in a match nothing is known of yet");
    mentatSays("", "bad_level");
    since = GetTickCount64();
    turn(MentatFor("5:39", "ordering", 2, phones));
    Expect(WaitFor([&] { return answers("5:39") == 4; }) && GetTickCount64() - since >= 1200, "gone: refused, it is tried again after a pause");
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    Expect(answers("5:39") == 4 && orders("5:39") == 4, "gone: four times in all");
    mentatSays("", "lost");
    turn(MentatFor("5:40", "ordering", 2, phones));
    Expect(WaitFor([&] { return answers("5:40") == 2; }), "gone: lost, as well");
    mentatSays("", "");
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    Expect(answers("5:40") == 3, "gone: until it is taken");
    mentatSays("", "duplicate");
    turn(MentatFor("5:41", "ordering", 2, phones));
    Expect(passed("5:41", 2), "gone: one that has an answer already is left");
    mentatSays("bad_weapon", "");
    turn(MentatFor("5:42", "ordering", 2, phones));
    Expect(WaitFor([&] { return answers("5:42") == 1; }) && orders("5:42") == 4, "gone: while their order may still be played there is no answer, until the last try");
    mentatSays("", "");
    for (Player* p : {owner.get(), anna.get(), cleo.get()}) {
        Expect(again(*p), "guests: with the others");
        sync(p->ph);
    }
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return !seat(v, 2) && seat(v, 1); }).IsNull(), "guests: and without him");
    turn(MentatFor("5:5", "ordering", 2, phones));
    Expect(!until(anna->ph, "turn", [](const json::Value& v) { return S(v, "turn") == "5:5"; }).IsNull() && shot(*anna, "5:5") == "not_your_turn", "guests: his team is nobody's now");
    turn(MentatFor("5:6", "ordering", 3, phones));
    Expect(yours(*anna, "5:6"), "guests: and Anna's is still hers");
    sync(owner->ph);
    Expect(called(*owner, {"A", "B", "Anna of the long"}), "guests: a team nobody plays any more has the game's name");

    // Another match, which the phone did not start.
    match(6, R"({"v":1,"state":"match","match":"77-6","ours":false,"online":false,"played":true,"op":{"name":"start","seq":1,"pending":false}})", MentatFor("6:1", "ordering", 3, phones));
    Expect(!until(anna->ph, "guest", [](const json::Value& v) { return !B(v, "playing") && B(v, "match"); }).IsNull(), "guests: in a match nobody was asked for, guests watch");
    Expect(left(MentatFor("6:2", "ordering", 2, phones), "6:2"), "gone: nobody's turn is passed on in a match the phone did not start");
    turn(MentatFor("6:1", "ordering", 3, phones));
    sync(anna->ph);
    Expect(called(*anna, {"A", "B", "C"}), "guests: where the teams have the game's names");
    Expect(!until(anna->ph, "turn", [](const json::Value& v) { return S(v, "turn") == "6:1"; }).IsNull() && shot(*anna, "6:1") == "not_your_turn", "guests: and play nothing");

    Expect(ask(cleo->ph, "seat.leave") == "ok" && refused(*cleo->link, cleo->own), "guests: Cleo leaves");
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return !seat(v, 3) && seat(v, 1); }).IsNull(), "guests: and the owner sees it");
    anna->ph.ws.Close();
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 1) && !B(*seat(v, 1), "online"); }).IsNull(), "guests: Anna's phone is away");
    Expect(ask(owner->ph, "local.start", pick + R"(1,"guests":[1])") == "bad_seat", "guests: who is away cannot play");

    const std::string late = invite(owner->ph).first;
    Expect(!until(owner->ph, "seats", [](const json::Value& v) { return !v.Get("code"); }).IsNull() && refused(Link(late), Link(late).j), "guests: a code runs out");

    // ---- a game that knows one phone
    {
        std::lock_guard lk(oasis.mx);
        oasis.peopleMax = 0;
    }
    match(6, R"({"v":1,"state":"menu","match":"","ours":false,"online":false,"played":true,"op":null})", R"({"v":1,"phase":"waiting","yours":false,"msLeft":0,"phones":{}})");
    seats = until(owner->ph, "seats", [](const json::Value& v) { return !B(v, "can"); });
    Expect(!seats.IsNull(), "guests: an older game is said");
    Expect(again(*anna), "guests: Anna is back");
    Expect(!until(owner->ph, "seats", [&](const json::Value& v) { return seat(v, 1) && B(*seat(v, 1), "online"); }).IsNull(), "guests: and seen");
    const size_t starts = calls("local.start").size();
    Expect(ask(owner->ph, "seat.invite") == "old_game" && ask(owner->ph, "local.start", pick + R"(1,"guests":[1])") == "old_game" && calls("local.start").size() == starts,
           "guests: and is asked for nothing it cannot do");
    {
        std::lock_guard lk(oasis.mx);
        oasis.peopleMax = 4;
    }
    Expect(!until(owner->ph, "seats", [](const json::Value& v) { return B(v, "can"); }).IsNull(), "guests: a newer one again");
    auto mentat = [&](const std::string& s) {   // the game starts again, with this Mentat
        turn(s);
        oc::router::CloseAll(1001, "test");
    };
    mentat(R"({"v":1,"phase":"waiting","yours":false,"msLeft":0})");
    Expect(!until(owner->ph, "seats", [](const json::Value& v) { return !B(v, "can"); }).IsNull(), "guests: a Mentat that knows one phone is noticed at the menu");
    Expect(ask(owner->ph, "seat.invite") == "old_game" && ask(owner->ph, "local.start", pick + R"(1,"guests":[1])") == "old_game" && calls("local.start").size() == starts,
           "guests: before anybody is let in for nothing");
    mentat(R"({"v":1,"phase":"waiting","yours":false,"msLeft":0,"phones":{}})");
    Expect(!until(owner->ph, "seats", [](const json::Value& v) { return B(v, "can"); }).IsNull(), "guests: and so is a new one");

    // ---- another owner
    ph::WriteRequest(data, "pair");
    std::string next;
    Expect(WaitFor([&] { return !(next = S(status(), "link")).empty(); }), "guests: a code for a different phone");
    Expect(L::FileExists(data + L"\\guests.bin"), "guests: which changes nothing until it is used");
    auto second = enter(next);
    Expect(refused(*anna->link, anna->own) && WaitFor([&] { return !L::FileExists(data + L"\\guests.bin"); }), "guests: a different owner's phone: the guests are out");
    Expect(again(*second), "guests: the new owner");
    sync(second->ph);
    auto dora = enter(invite(second->ph).first);
    Expect(again(*dora), "guests: has guests of their own");
    Expect(L::FileExists(data + L"\\guests.bin"), "guests: kept");

    // The only guest leaves in the middle of the match, and the helper starts again with no guest and no phone there.
    seats = until(second->ph, "seats", [](const json::Value& v) { return v.Get("list")->items.size() == 1 && B(v.Get("list")->items[0], "online") && B(v, "can"); });
    const int doras = seats.IsNull() ? 0 : static_cast<int>(N(seats.Get("list")->items[0], "seat"));
    Expect(WaitFor([&] { return ask(second->ph, "local.start", pick + R"(0,"guests":[)" + std::to_string(doras) + "]") == "ok"; }), "gone: a match for two");
    match(8, R"({"v":1,"state":"match","match":"77-8","ours":true,"online":false,"played":false,"op":{"name":"start","seq":1,"pending":false}})", MentatFor("8:1", "ordering", 0, "[0,2]"));
    Expect(!until(dora->ph, "guest", [](const json::Value& v) { return B(v, "playing") && B(v, "match"); }).IsNull(), "gone: Dora plays");
    Expect(ask(dora->ph, "seat.leave") == "ok" && refused(*dora->link, dora->own), "gone: and leaves");
    turn(MentatFor("8:2", "ordering", 2, "[0,2]"));
    Expect(passed("8:2", 2), "gone: the turn of one who left is passed on");
    Expect(ph::StopHelper(cfg.names), "gone: the helper is stopped");
    helper.join();
    second->ph.ws.Close();
    cfg.inviteMs = 300000;
    helper = run();
    turn(MentatFor("8:4", "ordering", 2, "[0,2]"));
    Expect(passed("8:4", 2), "gone: and after its restart, with nobody there at all");
    Expect(L::FileExists(data + L"\\guests.bin"), "gone: the places are kept for that");
    match(8, R"({"v":1,"state":"menu","match":"","ours":false,"online":false,"played":true,"op":null})", R"({"v":1,"phase":"waiting","yours":false,"msLeft":0,"phones":{}})");
    Expect(WaitFor([&] { return !L::FileExists(data + L"\\guests.bin"); }), "gone: until the match is over");
    Expect(again(*second), "gone: the owner is back");
    sync(second->ph);
    Expect(!until(second->ph, "seats", [](const json::Value& v) { return B(v, "can"); }).IsNull(), "gone: and may ask others in");
    const std::string open = invite(second->ph).first;
    ph::WriteRequest(data, "forget");
    helper.join();
    Expect(refused(*dora->link, dora->own) && refused(Link(open), Link(open).j) && !L::FileExists(data + L"\\guests.bin"), "guests: the phone is forgotten: no guest and no code is left");

    std::string log;
    L::ReadAll(data + L"\\phone.log", &log);
    bool clean = !log.empty() && !Has(log, "Anna");
    for (size_t from = 0, to; (to = secrets.find(' ', from)) != std::string::npos; from = to + 1) clean = clean && to - from >= 20 && !Has(log, secrets.substr(from, to - from));
    Expect(clean, "guests: no secret, token or name in the log");
    Expect(relay.leaked == 0 && oasis.forbidden == 0, "guests: nothing readable crossed the relay");
    publish = false;
    pump.join();
    oc::Stop();
    relay.Stop();
}

std::string HelloOf(const cr::KeyPair& device, const std::string& secret, int direct = -1) {
    cr::KeyPair eph;
    cr::Generate(&eph);
    const std::string nonce = cr::Random(16);
    jm::Obj o;
    o.Int("v", 1).Str("device", cr::B64(device.pub)).Str("eph", cr::B64(eph.pub)).Str("nonce", cr::B64(nonce))
        .Str("pair", cr::B64(cr::Hmac(secret, "melange-pair-v1" + device.pub + eph.pub + nonce)));
    if (direct >= 0) o.Int("direct", direct);
    return std::string(1, 1) + o.End();
}

// The door's link by itself: who is answered, and how many are heard.
void TestDoorLink() {
    ph::HelperConfig cfg;
    cfg.appUrl = "https://app.example";
    std::vector<std::pair<std::string, uint64_t>> knocks;
    ph::PhoneLink::Hooks h;
    h.hello = [] {};
    int apps = 0;
    h.app = [&](const std::string&) { ++apps; };
    h.paired = [&](const std::string&) { ++apps; };
    h.save = [&] { ++apps; };
    h.knock = [&](const std::string& device, uint64_t gen) { knocks.push_back({device, gen}); };
    ph::PhoneLink door(cfg, ph::Role::Door, h);
    ph::NewKeys(&door.keys);
    const std::string secret = cr::Random(16), join = door.keys.join;
    door.OpenDoor(secret, GetTickCount64() + 60000);
    const Link link(door.Code());
    Expect(door.Code().rfind("https://app.example/#p=3&r=", 0) == 0 && Has(door.Code(), "&g=1") && link.secret == secret && link.room == door.keys.room, "door: a link of its own kind: " + door.Code());
    auto frame = [&](const std::string& f) { door.OnRelay(0, {ph::Relay::Event::Kind::Frame, false, f}); };
    cr::KeyPair a, b;
    cr::Generate(&a), cr::Generate(&b);
    frame(HelloOf(a, secret));
    frame(std::string(1, 2) + std::string(60, 'x'));
    frame(HelloOf(b, secret));
    Expect(knocks.size() == 2 && knocks[0].first == a.pub && knocks[1].first == b.pub && apps == 0, "door: two phones knock, and nothing else is read");
    Expect(!door.Answer(knocks[0].second, "{}") && door.Answer(knocks[1].second, "{}"), "door: the answer for the first does not go to the second");
    Expect(door.keys.device.empty() && door.keys.join == join && door.CodeOpen(), "door: it keeps no phone, and its secret is not spent");
    door.OnRelay(0, {ph::Relay::Event::Kind::Peer, true, {}});
    Expect(!door.Answer(knocks[1].second, "{}"), "door: nor to whoever comes after them");
    for (int i = 0; i < 8; ++i) frame(HelloOf(a, secret));
    Expect(knocks.size() == 4, "door: four hellos at once, the rest are not heard: " + std::to_string(knocks.size()));

    cfg.doorHelloMs = 1;
    ph::PhoneLink shut(cfg, ph::Role::Door, h);
    ph::NewKeys(&shut.keys);
    knocks.clear();
    shut.OpenDoor(secret, GetTickCount64() - 1);
    shut.OnRelay(0, {ph::Relay::Event::Kind::Frame, false, HelloOf(a, secret)});
    shut.OpenDoor(secret, GetTickCount64() + 60000);
    shut.OnRelay(0, {ph::Relay::Event::Kind::Frame, false, HelloOf(a, cr::Random(16))});
    Expect(knocks.empty(), "door: nobody after its time, nor with another secret");
}

// A party's chat by itself.
void TestPartyChat() {
    ph::PartyChat chat;
    uint64_t now = 100000;
    auto said = [](const std::string& fields) { return P("{" + fields + "}"); };
    auto line = [&](uint64_t phone, const std::string& l) { return chat.Send(phone, said("\"table\":\"\",\"k\":\"line\",\"l\":\"" + l + "\""), now += 3000); };
    auto sees = [&](uint64_t phone) { return P(chat.Message(phone)); };
    auto items = [&](uint64_t phone) { return sees(phone).Get("items")->items; };
    using Who = ph::PartyChat::Person;
    const Who host{1, "H", ""}, ann{2, "A", "Ann"}, ben{3, "B", "Ben"}, cleo{4, "C", "Cleo"};
    chat.People({host});
    Expect(!chat.On() && line(1, "gg") == "nobody" && S(sees(1), "table").empty() && N(sees(1), "peers") == 0, "party chat: none without a guest");
    chat.People({host, ann});
    const std::string table = S(sees(1), "table");
    Expect(chat.On() && !table.empty() && S(sees(2), "table") == table && N(sees(2), "peers") == 1 && chat.Named(table) && !chat.Named("x"), "party chat: with the first one");
    Expect(line(1, "ready") == "ok" && line(2, "nice") == "ok" && line(9, "rude") == "nobody", "party chat: both speak, and nobody who is not in");
    auto a = items(2);
    Expect(a.size() == 2 && N(a[0], "from") > 1000000 && N(a[0], "seat") == 0 && S(a[0], "name").empty() && N(a[1], "from") == 0 && N(a[1], "seat") == 1 && S(a[1], "name").empty() && N(a[0], "n") < N(a[1], "n"), "party chat: the owner and herself, as Ann sees it");
    chat.People({host, ann, ben});
    Expect(items(3).empty() && N(sees(3), "peers") == 2 && items(1).size() == 2, "party chat: Ben sees nothing from before him");
    line(3, "hello");
    const double bens = N(items(1).back(), "from");
    Expect(items(3).size() == 1 && bens != N(items(1)[1], "from") && N(items(2).back(), "from") == bens && N(items(1).back(), "seat") == 2, "party chat: the same number for Ben on each phone, and nobody else's");
    chat.People({host, ben});
    a = items(1);
    Expect(N(a[1], "seat") == -1 && S(a[1], "name") == "Ann" && N(a[2], "seat") == 1 && items(2).empty() && S(sees(2), "table").empty() && line(2, "rude") == "nobody",
           "party chat: Ann has gone: what she said stays, her place is Ben's, and she sees and says nothing");
    chat.People({host, {3, "B", "Benny"}, {5, "A", "Ann 2"}, cleo});
    a = items(1);
    Expect(items(5).empty() && S(a[1], "name") == "Ann 2" && N(a[1], "seat") == 2 && S(a[2], "name") == "Benny" && S(sees(5), "table") == table, "party chat: back in she starts with nothing, has her number, and all names are today's");
    line(4, "gg");
    Expect(N(items(1).back(), "from") != bens && N(items(1).back(), "from") != N(items(1)[1], "from"), "party chat: Cleo's number is nobody's before her");

    // Nothing of who it is from is taken from the message.
    Expect(chat.Send(4, said(R"("table":")" + table + R"(","k":"text","x":" \u202eme\u0007 ","from":0,"name":"Benny","seat":0,"n":1,"device":"H")"), now += 3000) == "ok", "party chat: hostile fields");
    const json::Value h = items(1).back();
    Expect(S(h, "x") == "me" && S(h, "name") == "Cleo" && N(h, "seat") == 3 && N(h, "from") == N(items(1)[3], "from") && h.members.size() == 6, "party chat: are passed over, and the text is cleaned");
    for (const char* no : {R"("k":"hi")", R"("k":"text","x":" ")", R"("k":"text")", R"("k":"line","l":"A b")", R"("k":"line","l":7)", R"("k":1)", R"("k":"text","x":["a"])", ""})
        Expect(chat.Send(4, said(no), now += 3000) == "bad_request", std::string("party chat: refused: ") + no);
    Expect(chat.Send(4, said("\"k\":\"text\",\"x\":\"" + std::string(121, 'x') + "\""), now) == "too_long", "party chat: too long");
    Expect(chat.Send(4, said(R"("table":"other","k":"line","l":"gg")"), now) == "moved" && chat.Send(4, said(R"("table":5,"k":"line","l":"gg")"), now) == "moved", "party chat: another table");

    // Teams of the match that is on: for whoever is in it now, and none for one who is gone.
    auto teamOf = [](const json::Value& i) { return i.Get("team") ? N(i, "team") : -99; };
    a = items(1);
    bool none = true;
    for (const json::Value& i : a) none &= teamOf(i) == -99;
    Expect(none, "party chat: no match, no teams");
    chat.People({host, {3, "B", "Benny"}, cleo});
    chat.Teams(std::map<uint64_t, int>{{1, 2}, {3, 0}});
    for (const uint64_t phone : {1, 3, 4})
        for (const json::Value& i : items(phone)) {
            const double seat = N(i, "seat");
            Expect(teamOf(i) == (seat == 0 ? 2 : seat == 1 ? 0 : -1), "party chat: each has their own team, on every phone, and -1 is for who has none or is gone");
        }
    Expect(items(1).size() == a.size() && N(items(1)[1], "seat") == -1, "party chat: one of them is gone");
    chat.Teams(std::nullopt);
    Expect(teamOf(items(1)[0]) == -99, "party chat: and after it no teams again");

    // The limit is each one's own, and a new stay is no new one.
    now += 10000;
    auto at = [&](uint64_t phone) { return chat.Send(phone, said(R"("k":"line","l":"spam")"), now); };
    bool five = true;
    for (int i = 0; i < 5; ++i) five &= at(4) == "ok";
    Expect(five && at(4) == "rate" && at(3) == "ok" && at(1) == "ok", "party chat: five in ten seconds, for each");
    chat.People({host, {3, "B", "Benny"}});
    chat.People({host, {3, "B", "Benny"}, {6, "C", "Cleo"}});
    Expect(at(6) == "rate", "party chat: also after coming in again");
    now += 10000;
    Expect(at(6) == "ok", "party chat: then again");
    for (int i = 0; i < 40; ++i) line(3, "l" + std::to_string(i));
    a = items(1);
    Expect(a.size() == 30 && S(a.back(), "l") == "l39", "party chat: the last thirty");
    const double last = N(a.back(), "n");
    chat.People({host});
    Expect(!chat.On() && items(1).empty() && chat.Named(table), "party chat: over with the last guest");
    chat.People({host, {7, "A", "Ann"}});
    Expect(S(sees(1), "table") != table && items(1).empty() && line(7, "gg") == "ok" && N(items(1)[0], "n") > last, "party chat: the next one is another, and the numbers go on");
}

void TestNames() {
    namespace nm = ph::names;
    auto clean = [](const std::string& s) { return nm::Clean(s, 16); };
    auto utf8 = [](std::initializer_list<uint32_t> points) {
        std::string s;
        for (const uint32_t c : points) nm::Append(&s, c);
        return s;
    };
    bool gone = true;
    for (const uint32_t c : {0x200Bu, 0x200Cu, 0x200Du, 0x200Eu, 0x200Fu, 0x202Au, 0x202Eu, 0x2060u, 0x2066u, 0x206Fu, 0xFEFFu, 0xADu, 0x34Fu, 0x61Cu, 0x115Fu, 0x1160u, 0x17B4u, 0x17B5u, 0x180Bu, 0x180Fu,
                             0x3164u, 0xFFA0u, 0xFE00u, 0xFE0Fu, 0xE0100u, 0xE0041u, 0xE007Fu}) {
        gone &= clean(utf8({'A', 'n', c, 'n', 'a', c})) == "Anna" && clean(utf8({c})).empty() && clean(utf8({c, ' ', c, 0x301})).empty();
        if (!gone) Expect(false, "names: still there: " + std::to_string(c)), gone = true;
    }
    Expect(clean("  Anna \t\n  B  ") == "Anna B" && clean(utf8({0x2028, 'A', 0xA0, 0x202F, 'B', 0x3000})) == "A B" && clean(" \t ").empty(), "names: one space at a time, and none around");
    Expect(clean("\xff" "An\xc3" "na") == "Anna" && clean("12345678901234567") == "1234567890123456", "names: whole characters, sixteen at most");
    bool kept = true;
    for (const std::string& s : {std::string("Zo\u00eb"), utf8({0x41E, 0x43B, 0x44F}), utf8({0x5E9, 0x5E8, 0x5D4}), utf8({0x645, 0x6CC, 0x200C, 0x62E, 0x648, 0x627}), utf8({0x915, 0x94D, 0x200D, 0x937}),
                                 utf8({0x7F8E, 0x54B2}), utf8({0xD55C, 0xAD6D}), utf8({'A', 'n', 0x303, 'a'}), utf8({0x1F468, 0x200D, 0x1F469, 0x200D, 0x1F467}), utf8({0x2764, 0xFE0F, 'A'}),
                                 utf8({0x1F3F3, 0xFE0F, 0x200D, 0x1F308}), std::string("O'Neil-2")}) {
        const bool same = clean(s) == s;
        kept &= same;
        if (!same) Expect(false, "names: not itself any more: " + s);
    }
    Expect(kept, "names: ordinary ones stay, in any script");

    auto alike = [&](const std::string& a, const std::string& b) { return nm::Alike(a, b) && nm::Alike(b, a); };
    Expect(alike("Anna", "aNNA") && alike("Anna", utf8({0xFF21, 0xFF4E, 0xFF4E, 0xFF41})) && alike("Anna", utf8({0x410, 'n', 'n', 0x430})) && alike("Anna", utf8({0x391, 'n', 'n', 'a'})) &&
               alike("Bill", "BiII") && alike("Zo\u00eb", utf8({'Z', 'o', 'e', 0x308})) && alike(utf8({0x41E, 0x43B, 0x44F}), utf8({0x43E, 0x41B, 0x42F})) &&
               alike(utf8({0x39D, 0x3AF, 0x3BA, 0x3BF, 0x3C2}), utf8({0x3BD, 0x3AF, 0x3BA, 0x3BF, 0x3C2})) && alike("Anna", utf8({'A', 'n', 0x200C, 'n', 'a'})) &&
               alike(utf8({0x645, 0x6CC, 0x200C, 0x62E, 0x648, 0x627}), utf8({0x645, 0x6CC, 0x62E, 0x648, 0x627})) && alike(utf8({0x915, 0x94D, 0x200D, 0x937}), utf8({0x915, 0x94D, 0x937})),
           "names: taken for each other");
    Expect(!alike("Anna", "Ann") && !alike("Anna", "Hanna") && !alike("Zoe", "Zo\u00eb") && !alike("Ben", "Dan") && !alike(utf8({0x7F8E}), utf8({0x54B2})) && !alike("Anna", "An na"), "names: but not these");

    auto label = [](const std::string& name, const std::vector<std::string>& taken = {}) { return nm::Distinct(name, 16, taken); };
    Expect(label("Anna") == "Anna" && label("anna", {"Anna"}) == "anna 2" && label("ANNA", {"Anna", "anna 2"}) == "ANNA 3" &&
               label(utf8({0x915, 0x94D, 0x200D, 0x937}), {utf8({0x915, 0x94D, 0x937})}) == utf8({0x915, 0x94D, 0x200D, 0x937, ' ', '2'}) && label("1234567890123456", {"1234567890123456"}) == "12345678901234 2",
           "names: a number after the second");
    Expect(label("Host") == "Host 2" && label(utf8({0x41D, 0x43E, 's', 't'})) == utf8({0x41D, 0x43E, 's', 't', ' ', '2'}) && label("y0u") == "y0u 2" && label("Host", {"Host 2"}) == "Host 3" &&
               label("Player 2") == "Player 2 (2)" && label("PIayer") == "PIayer (2)" && label("player 3", {"Player 3 (2)"}) == "player 3 (3)" && label("Hostess") == "Hostess" && label("Players") == "Players" &&
               label("Young") == "Young",
           "names: what the apps call people is nobody's name");
}

void TestDoorStore(const std::wstring& dir) {
    const std::wstring at = dir + L"\\door-store", file = at + L"\\guests.bin";
    ph::Keys owner;
    cr::KeyPair phone, visitor;
    cr::Generate(&phone), cr::Generate(&visitor);
    ph::NewKeys(&owner);
    owner.device = phone.pub;
    ph::Guests g, back;
    ph::NewKeys(&g.door.keys);
    g.door.secret = cr::Random(16);
    g.door.until = ph::UnixMs() + 3600000;
    g.door.knocks = 5;
    g.door.rest = ph::UnixMs() + 300000;
    g.door.no = {cr::Sha256("somebody")};
    ph::Guest w{7, 0, "Robin", {}, "Robin 2"};
    ph::NewKeys(&w.keys);
    w.keys.device = visitor.pub;
    g.door.waiting.push_back(w);
    Expect(ph::SaveGuests(at, owner, g) && ph::LoadGuests(at, owner, &back), "door: kept with no guest at all");
    const ph::Door& d = back.door;
    Expect(back.list.empty() && d.Open() && d.keys.room == g.door.keys.room && d.keys.host == g.door.keys.host && d.keys.join == g.door.keys.join && d.secret == g.door.secret && d.until == g.door.until &&
               d.knocks == 5 && d.rest == g.door.rest && d.waiting.size() == 1 && d.waiting[0].label == "Robin 2" && d.no == g.door.no && d.waiting.size() == 1 && d.waiting[0].seat == 7 && d.waiting[0].name == "Robin" && d.waiting[0].keys.room == w.keys.room &&
               d.waiting[0].keys.join == ph::PairedJoin(visitor, owner.helper.pub), "door: all of it, and the visitor's token is worked out");
    auto text = [&] {
        std::string blob, plain;
        L::ReadAll(file, &blob);
        cr::Unprotect(blob, &plain);
        return plain;
    };
    const json::Value v = P(text());
    Expect(v.Get("guests") && v.Get("guests")->items.empty() && v.Get("door") && !Has(text(), cr::B64(d.waiting[0].keys.join)), "door: an older helper, which reads `guests`, finds nobody");
    g.door.until = ph::UnixMs() + 100ull * 3600000;
    g.door.rest = g.door.until;
    ph::Guests later;
    Expect(ph::SaveGuests(at, owner, g) && ph::LoadGuests(at, owner, &later) && later.door.rest <= ph::UnixMs() + ph::kDoorRestMs, "door: no pause is longer than it may be");
    ph::SaveGuests(at, owner, g);
    ph::LoadGuests(at, owner, &back);
    Expect(back.door.until <= ph::UnixMs() + ph::kDoorMs && back.door.until > ph::UnixMs() + ph::kDoorMs - 60000, "door: never open for more than 12 hours from now");
    std::string plain = text(), blob;
    const size_t s = plain.find("\"secret\":\"");
    plain.replace(s, 16, "\"secret\":\"short\"");
    cr::Protect(plain, &blob);
    L::WriteAtomic(file, blob);
    back = {};
    Expect(!ph::LoadGuests(at, owner, &back) || !back.door.Open(), "door: one that cannot be read whole is none");
    g.door = {};
    Expect(ph::SaveGuests(at, owner, g) && !L::FileExists(file), "door: closed, nothing is kept");
}

// A party's door (section 15), against the running helper.
void TestDoor(const std::wstring& dir) {
    FakeRelay relay;
    FakeOasis oasis;
    oasis.local = true;
    const std::string noLobby = R"({"state":"menu","lobbyId":null,"isHost":false,"members":[]})";
    oasis.lobby = noLobby;
    const std::string menuState = R"({"v":1,"phase":"waiting","yours":false,"msLeft":0,"phones":{}})";
    oasis.state = menuState;
    Expect(relay.Start() && oasis.Start(), "door: the stand-ins listen");
    const std::wstring game = dir + L"\\game3", data = dir + L"\\data3";
    L::MakeDirs(game + L"\\Melange");
    L::WriteAtomic(game + L"\\Melange.ini", "[Oasis]\r\nEnabled=1\r\nAutoStart=1\r\n");
    L::WriteAtomic(game + L"\\Melange\\oasis_url.txt", oc::LaunchUrl());
    ph::HelperConfig cfg;
    cfg.dataDir = data;
    cfg.gameDir = game;
    cfg.appUrl = "https://app.example/";
    cfg.relayUrl = "ws://127.0.0.1:" + std::to_string(relay.port);
    cfg.puzzles = kPack;
    cfg.names.mutex = L"Local\\Melange-Phone-Test3-" + std::to_wstring(GetCurrentProcessId());
    cfg.names.quit = cfg.names.mutex + L"-Quit";
    cfg.autostart = [](bool) {};
    cfg.gameRunning = [] { return true; };
    cfg.startGame = [] {};
    cfg.tickMs = 20;
    cfg.social.lobbyMs = 100;
    cfg.social.localOptionsMs = 200;
    cfg.social.friendsMs = 200;
    cfg.doorHelloMs = 5;
    std::atomic<int> directs{0};
    cfg.direct = [&]() -> std::unique_ptr<ph::DirectPeer> {
        ++directs;
        return std::make_unique<FakeDirectPeer>(std::make_shared<FakeWire>());
    };
    std::atomic<bool> stop{false}, publish{true}, noKeys{false};
    cfg.newKeys = [&](ph::Keys* k) { return !noKeys && ph::NewKeys(k); };
    auto run = [&] { return std::thread([&] { ph::RunHelper(cfg, stop); }); };
    auto status = [&] { return P(ph::ReadStatus(data)); };
    std::mutex snapMx;
    const std::string menu = R"({"available":true,"matchSerial":4,"match":{"inMatch":false}})";
    std::string snapshot = menu;
    std::thread pump([&] {
        while (publish) {
            {
                std::lock_guard lk(snapMx);
                oa::Publish(oasis.stateCh, snapshot);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    auto play = [&](const std::string& snap, const std::string& local, const std::string& mentat) {
        {
            std::lock_guard lk(oasis.mx);
            oasis.state = mentat;
            oasis.localStatus = local;
        }
        std::lock_guard lk(snapMx);
        snapshot = snap;
    };
    int ids = 0;
    auto ask = [&](FakePhone& p, const std::string& type, const std::string& fields = "") {
        const std::string id = "d" + std::to_string(++ids);
        p.mark = p.seen.size();
        p.Send(R"({"type":")" + type + R"(","id":")" + id + "\"" + (fields.empty() ? "" : "," + fields) + "}");
        for (;;) {
            const std::string m = p.Next("ack");
            if (m.empty() || S(P(m), "re") == id) return m.empty() ? std::string("(no ack)") : S(P(m), "code");
        }
    };
    auto until = [&](FakePhone& p, const std::string& type, const std::function<bool(const json::Value&)>& good) {
        for (size_t i = p.seen.size(); i-- > p.mark;) {
            json::Value v = P(p.seen[i]);
            if (S(v, "type") != type) continue;
            if (good(v)) return v;
            break;
        }
        for (int i = 0; i < 200; ++i) {
            const std::string m = p.Next(type);
            if (m.empty()) break;
            json::Value v = P(m);
            if (good(v)) return v;
        }
        return json::Value{};
    };
    auto find = [](const json::Value* list, int n) -> const json::Value* {
        for (size_t i = 0; list && list->IsArray() && i < list->items.size(); ++i)
            if (N(list->items[i], "seat") == n) return &list->items[i];
        return nullptr;
    };
    auto knocksOf = [](const json::Value& seats) { return seats.Get("party") ? seats.Get("party")->Get("knocks") : nullptr; };
    auto refused = [&](const std::string& room, const std::string& token) {
        return WaitFor([&] {
            FakePhone p;
            return !p.Join(cfg.relayUrl, room, token);
        });
    };
    struct Visitor {
        FakePhone ph;
        std::string own, room;
    };
    std::string secrets;   // everything that must never be in the log
    auto visitor = [&] {
        auto v = std::make_unique<Visitor>();
        v->ph.steady = true;
        cr::Generate(&v->ph.key);
        return v;
    };
    // At the door: what it says, and the phone has left again.
    auto knock = [&](Visitor& v, const Link& door) {
        v.ph.ws.Close();
        v.own = ph::PairedJoin(v.ph.key, door.helperPub);
        if (!v.ph.Join(cfg.relayUrl, door.room, door.j)) return std::string("(no room)");
        if (const std::string e = v.ph.Hello(door.helperPub, door.secret); !e.empty()) return "(" + e + ")";
        const std::string m = v.ph.Next("door");
        v.ph.ws.Close();
        if (const std::string r = Str64(S(P(m), "r")); !r.empty()) v.room = r;
        v.ph.seen.clear();
        v.ph.mark = 0;
        return m;
    };
    auto in = [&](Visitor& v, const Link& door) {
        v.ph.ws.Close();
        v.ph.seen.clear();
        v.ph.mark = 0;
        return WaitFor([&] { return v.ph.Join(cfg.relayUrl, v.room, v.own) && v.ph.Hello(door.helperPub, "").empty(); });
    };
    auto waits = [](const std::string& m) { return B(P(m), "ok") && B(P(m), "wait"); };
    auto code = [](const std::string& m) { return B(P(m), "ok") ? std::string("ok") : P(m).IsObject() ? S(P(m), "code") : m; };
    auto drained = [&](FakePhone& p) {
        p.Send(R"({"type":"ping","t":1})");
        p.Next("pong");
        std::string all;
        for (const std::string& m : p.seen) all += m + "\n";
        p.seen.clear();
        p.mark = 0;
        return all;
    };
    auto any = [](const json::Value&) { return true; };

    // ---- the owner
    ph::WriteRequest(data, "pair");
    std::thread helper = run();
    std::string url;
    Expect(WaitFor([&] { return B(status(), "online") && !(url = S(status(), "link")).empty() && S(status(), "game") == "menu"; }), "door: the owner's code");
    auto pairOwner = [&](const std::string& with) {
        auto o = visitor();
        const Link l(with);
        o->room = l.room, o->own = ph::PairedJoin(o->ph.key, l.helperPub);
        Expect(WaitFor([&] { return o->ph.Join(cfg.relayUrl, l.room, l.j); }) && o->ph.Hello(l.helperPub, l.secret).empty(), "door: an owner's phone");
        o->ph.Send(R"({"type":"sync"})");
        o->ph.Next("status");
        return o;
    };
    auto owner = pairOwner(url);
    const Link pc(url);
    Expect(in(*owner, pc), "door: with its own token");
    owner->ph.Send(R"({"type":"sync"})");
    json::Value seats = until(owner->ph, "seats", [](const json::Value& v) { return B(v, "can"); });
    Expect(B(seats, "doors") && !seats.Get("party"), "door: none is open, and the phone hears that one may be");

    // ---- it opens
    auto& o = owner->ph;
    auto openDoor = [&](FakePhone& p) {
        Expect(ask(p, "seat.door", R"("open":true)") == "ok", "door: opened");
        p.Send(R"({"type":"sync"})");   // what did not change is not sent by itself
        const json::Value s = until(p, "seats", [](const json::Value& v) { return v.Get("party") && v.Get("party")->Get("link"); });
        const std::string link = s.Get("party") ? S(*s.Get("party"), "link") : std::string();
        const Link l(link);
        secrets += cr::B64(l.secret) + " " + cr::B64(l.j) + " ";
        Expect(WaitFor([&] {
                   std::lock_guard lk(relay.mx);
                   return !relay.rooms["/r/" + cr::B64(l.room)].joinHash.empty();
               }), "door: its room is there");
        return std::pair{link, s};
    };
    Expect(ask(o, "seat.door") == "bad_request" && ask(o, "seat.door", R"("open":1)") == "bad_request" && ask(o, "seat.door", R"("open":false)") == "ok", "door: closed already is closed");
    noKeys = true;
    Expect(ask(o, "seat.door", R"("open":true)") == "failed", "door: no keys to be had");
    o.Send(R"({"type":"sync"})");
    Expect(!until(o, "seats", any).Get("party") && !L::FileExists(data + L"\\guests.bin"), "door: then none is open, and nothing is kept");
    noKeys = false;
    const auto [link1, with1] = openDoor(o);
    const Link door(link1);
    const json::Value* party = with1.Get("party");
    Expect(link1.rfind("https://app.example/#p=3&r=", 0) == 0 && Has(link1, "&g=1") && party && party->Get("qr")->items.size() >= 21 && N(*party, "msLeft") > 11.9 * 3600000 && N(*party, "msLeft") <= 12.0 * 3600000 &&
               party->Get("knocks")->items.empty(), "door: a link for a party, for 12 hours: " + link1);
    Expect(door.room != pc.room && door.helperPub == pc.helperPub && openDoor(o).first == link1, "door: open already, it keeps its link");

    // ---- phones at it
    auto anna = visitor(), ben = visitor(), cleo = visitor(), dora = visitor();
    const std::string forAnna = knock(*anna, door), forBen = knock(*ben, door), room = anna->room;
    Expect(waits(forAnna) && waits(forBen) && anna->room.size() == 16 && anna->room != ben->room && anna->room != door.room, "door: two phones, one link, two rooms");
    Expect(forAnna == R"({"type":"door","ok":true,"r":")" + cr::B64(room) + R"(","wait":true})", "door: the answer says no more than that: " + forAnna);
    Expect(waits(knock(*anna, door)) && anna->room == room, "door: the same phone again has the same room");
    seats = until(o, "seats", [&](const json::Value& v) { return knocksOf(v) && knocksOf(v)->items.size() == 2; });
    Expect(!seats.IsNull() && seats.Get("list")->items.empty() && N(knocksOf(seats)->items[0], "seat") == 1 && S(knocksOf(seats)->items[0], "label").empty() && !B(knocksOf(seats)->items[0], "online"),
           "door: the owner sees two at the door, and nobody in");
    
    // Anna waits in her room while a match is on.
    const std::string inMatch = R"({"available":true,"matchSerial":5,"match":{"inMatch":true,"attract":false,"online":false,"waterLevel":1},"teams":[{"slot":0,"name":"A","active":true},{"slot":2,"name":"B","active":true}],"worms":[]})";
    const std::string theirs = R"({"v":1,"state":"match","match":"77-1","ours":false,"online":false,"played":true,"op":null})";
    const std::string idle = R"({"v":1,"state":"menu","match":"","ours":false,"online":false,"played":true,"op":null})";
    play(inMatch, theirs, MentatFor("5:1", "ordering", 0, "[0]"));
    Expect(WaitFor([&] { return S(status(), "game") == "match"; }), "door: a match is on");
    anna->ph.keep = 3;   // as a phone with a direct connection would say
    Expect(in(*anna, door), "door: she joins with the token she worked out");
    anna->ph.keep = -1;
    anna->ph.Send(R"({"type":"sync","app":"0.1.0"})");
    const json::Value me = until(anna->ph, "guest", any);
    Expect(N(me, "seat") == 1 && B(me, "waiting") && !B(me, "playing") && !B(me, "match") && S(me, "label").empty() && !me.Get("over"), "door: she hears that she waits");
    Expect(ask(anna->ph, "seat.name", R"("name":"Anna")") == "ok", "door: she may say her name");
    Expect(!until(o, "seats", [&](const json::Value& v) { const json::Value* k = find(knocksOf(v), 1); return k && S(*k, "label") == "Anna" && B(*k, "online"); }).IsNull(), "door: which the owner sees");
    const int before = directs;
    for (const char* type : {"order", "answer", "video", "icons", "warmup", "warmup.answer", "seat.door", "seat.admit", "seat.invite", "seat.remove", "seat.wish", "seat.ready", "table.deal", "local.start",
                             "lobby.join", "chat.send", "game", "rtc.offer", "rtc.ice"})
        Expect(ask(anna->ph, type, R"("seat":1,"open":true,"on":true,"n":4,"sdp":"m=video","turn":"5:1","weapon":"Bazooka","want":["x"],"action":"start","rev":1)") == "not_allowed",
               std::string("door: refused: ") + type);
    anna->ph.Send(R"({"type":"rtc.offer","n":5,"sdp":"m=video"})");
    anna->ph.Send(R"({"type":"sync"})");
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));   // a poll of the game, and a second sync
    const std::string heard = drained(anna->ph);
    bool only = !heard.empty();
    for (size_t from = 0, to; (to = heard.find('\n', from)) != std::string::npos; from = to + 1) {
        const std::string type = S(P(heard.substr(from, to - from)), "type");
        only &= type == "guest" || type == "ack" || type == "pong";
    }
    Expect(only && !Has(heard, R"("match":true)"), "door: she hears nothing of the match, the PC or the others: " + heard);
    Expect(directs == before, "door: no direct connection was made for her");

    // ---- full, and sent away
    Expect(waits(knock(*cleo, door)) && code(knock(*dora, door)) == "full", "door: the fourth finds it full");
    Expect(in(*ben, door), "door: Ben waits too");
    Expect(ask(o, "seat.remove", R"("seat":9)") == "bad_seat" && ask(o, "seat.remove", R"("seat":2)") == "ok", "door: not him");
    const json::Value bye = until(ben->ph, "guest", [](const json::Value& v) { return v.Get("over") != nullptr; });
    Expect(S(bye, "over") == "no" && B(bye, "waiting") && refused(ben->room, ben->own), "door: he hears it, and his room is closed");
    Expect(code(knock(*ben, door)) == "no", "door: and is not asked about again");
    Expect(ask(o, "seat.admit") == "bad_request", "door: let in whom?");

    // ---- let in
    Expect(ask(o, "seat.admit", R"("seat":2)") == "bad_seat" && ask(o, "seat.admit", R"("seat":1,"instead":"x")") == "bad_request", "door: nobody there with that number");
    drained(anna->ph);
    Expect(ask(o, "seat.admit", R"("seat":1,"label":1)") == "bad_request" && ask(o, "seat.admit", R"("seat":1,"label":"Ben")") == "changed" && ask(o, "seat.admit", R"("seat":1,"label":"")") == "changed",
           "door: not if she is not who the owner saw");
    o.Send(R"({"type":"sync"})");
    seats = until(o, "seats", [&](const json::Value& v) { return find(knocksOf(v), 1) != nullptr; });
    Expect(!seats.IsNull() && !find(seats.Get("list"), 1), "door: she waits still");
    drained(anna->ph);
    Expect(ask(o, "seat.admit", R"("seat":1,"label":"Anna")") == "ok", "door: Anna is let in");
    until(anna->ph, "state", any);
    const json::Value first = P(anna->ph.seen.empty() ? "" : anna->ph.seen[0]);
    Expect(S(first, "type") == "guest" && !first.Get("waiting") && B(first, "match") && N(first, "seat") == 1, "door: she hears that first, then what a guest is told");
    Expect(!anna->ph.seen.empty() && S(P(anna->ph.seen.back()), "type") == "state", "door: the match too");
    seats = until(o, "seats", [&](const json::Value& v) { return find(v.Get("list"), 1) != nullptr; });
    Expect(!seats.IsNull() && !find(knocksOf(seats), 1) && S(*find(seats.Get("list"), 1), "label") == "Anna", "door: she is in the list and not at the door");
    anna->ph.Send(R"({"type":"rtc.offer","n":6,"sdp":"m=video"})");
    Expect(!anna->ph.Next("rtc.answer").empty() && directs == before + 1, "door: now a direct connection is hers");
    const std::string back = knock(*anna, door);
    Expect(B(P(back), "ok") && !B(P(back), "wait") && anna->room == room, "door: with the link again she is sent to her room at once: " + back);

    // ---- the helper starts again
    Expect(in(*cleo, door) && ask(cleo->ph, "seat.name", R"("name":"anna")") == "ok" && S(until(cleo->ph, "guest", [](const json::Value& v) { return !S(v, "name").empty(); }), "label") == "anna 2",
           "door: a name that is taken is told apart");
    Expect(ph::StopHelper(cfg.names), "door: the helper stops");
    helper.join();
    std::string blob, kept;
    L::ReadAll(data + L"\\guests.bin", &blob);
    cr::Unprotect(blob, &kept);
    const json::Value file = P(kept);
    Expect(file.Get("guests") && file.Get("guests")->items.size() == 1 && N(file.Get("guests")->items[0], "seat") == 1 && file.Get("door") && file.Get("door")->Get("waiting")->items.size() == 1 &&
               file.Get("door")->Get("no")->items.size() == 1 && N(*file.Get("door"), "knocks") == 3 && N(*file.Get("door"), "rest") == 0, "door: in the file only Anna is a guest");
    helper = run();
    Expect(WaitFor([&] { return B(status(), "online"); }) && in(*owner, pc), "door: and starts");
    o.Send(R"({"type":"sync"})");
    seats = until(o, "seats", [&](const json::Value& v) { return find(knocksOf(v), 3) && find(v.Get("list"), 1); });
    Expect(!seats.IsNull() && S(*seats.Get("party"), "link") == link1 && seats.Get("list")->items.size() == 1 && S(*find(knocksOf(seats), 3), "name") == "anna", "door: open as before, with the same one at it");
    Expect(in(*cleo, door), "door: who finds the way to her room");
    cleo->ph.Send(R"({"type":"sync"})");
    Expect(B(until(cleo->ph, "guest", any), "waiting") && ask(cleo->ph, "warmup") == "not_allowed", "door: and waits still");
    Expect(code(knock(*ben, door)) == "no", "door: who was sent away is still not asked about");

    // ---- a full list
    Expect(in(*anna, door) && waits(knock(*dora, door)) && in(*dora, door), "door: Dora is at it");
    Expect(WaitFor([&] { const json::Value v = status(); return v.Get("guests") && v.Get("guests")->items.size() == 1 && v.Get("guests")->items[0].string == "Anna"; }) &&
               !Has(ph::ReadStatus(data), "#p="), "door: the launcher hears of Anna, not of the two who wait, nor of the link");

    // ---- a label is whoever's had it first
    Expect(ask(dora->ph, "seat.name", R"("name":"Dora")") == "ok" &&
               !until(o, "seats", [&](const json::Value& v) { return knocksOf(v) && std::any_of(knocksOf(v)->items.begin(), knocksOf(v)->items.end(), [](const json::Value& k) { return S(k, "label") == "Dora"; }); }).IsNull(),
           "names: Dora, at the door");
    auto annaIs = [&](const std::string& name) {
        return WaitFor([&] { return ask(anna->ph, "seat.name", "\"name\":\"" + name + "\"") == "ok"; }) ? until(o, "seats", [&](const json::Value& v) { return find(v.Get("list"), 1) && S(*find(v.Get("list"), 1), "name") == name; }) : json::Value();
    };
    seats = annaIs("D\u043era");
    Expect(!seats.IsNull() && S(*find(seats.Get("list"), 1), "label") == "D\u043era 2" && std::any_of(knocksOf(seats)->items.begin(), knocksOf(seats)->items.end(), [](const json::Value& k) { return S(k, "label") == "Dora"; }),
           "names: one who is in does not take it from her by renaming");
    seats = annaIs("Host");
    Expect(!seats.IsNull() && S(*find(seats.Get("list"), 1), "label") == "Host 2", "names: nor is she the host");
    seats = annaIs("Anna");
    Expect(!seats.IsNull() && S(*find(seats.Get("list"), 1), "label") == "Anna" && find(knocksOf(seats), 3) && S(*find(knocksOf(seats), 3), "label") == "anna 2", "names: and who had a number keeps it");
    Expect(ask(dora->ph, "seat.name", "\"name\":\"\u200b \u3164\"") == "bad_request", "names: nothing to be seen is no name");

    // ---- a lobby on the network: its link is the owner's alone
    auto setLobby = [&](const std::string& json) {
        std::lock_guard lk(oasis.mx);
        oasis.lobby = json;
    };
    drained(anna->ph), drained(dora->ph);
    setLobby(R"({"state":"hosting","lobbyId":"109775241234567890","isHost":true,"members":[{"id":"11","name":"Me","ready":false,"self":true,"host":true}]})");
    const json::Value lobby = until(o, "lobby", [](const json::Value& v) { return v.Get("link") != nullptr; });
    Expect(B(lobby, "links") && S(lobby, "state") == "hosting" && !lobby.IsNull() && S(*lobby.Get("link"), "link") == "https://app.example/#p=4&l=109775241234567890" && lobby.Get("link")->Get("qr")->items.size() >= 21,
           "lobby: the owner's phone has its link");
    for (Visitor* v : {anna.get(), dora.get()}) {
        Expect(ask(v->ph, "lobby.join", R"("lobby":"109775241234567890")") == "not_allowed", "lobby: neither a guest nor who waits may join one");
        v->ph.Send(R"({"type":"sync"})");
        until(v->ph, "guest", any);
        const std::string got = drained(v->ph);
        Expect(Has(got, R"("type":"guest")") && !Has(got, R"("type":"lobby")") && !Has(got, "109775241234567890") && !Has(got, "#p=4"), "lobby: nor do they hear of it: " + got);
    }
    {
        std::lock_guard lk(oasis.mx);
        Expect(std::none_of(oasis.calls.begin(), oasis.calls.end(), [](const std::string& c) { return c.rfind("lobby.join", 0) == 0; }), "lobby: nothing of that reached the game");
    }
    setLobby(noLobby);
    Expect(!until(o, "lobby", [](const json::Value& v) { return S(v, "state") == "none" && !v.Get("link"); }).IsNull(), "lobby: closed, the link is gone");
    Expect(ask(o, "seat.admit", R"("seat":3,"instead":1)") == "ok", "door: with a seat free");
    Expect(ask(o, "seat.invite") == "ok" && !until(o, "seats", [](const json::Value& v) { return v.Get("code") != nullptr; }).IsNull(), "door: a code beside it");
    auto hugo = visitor();
    Expect(waits(knock(*hugo, door)), "door: Hugo is behind her");
    Expect(ask(o, "seat.admit", R"("seat":4)") == "ok", "door: the third");
    seats = until(o, "seats", [](const json::Value& v) { return v.Get("list")->items.size() == 3; });
    Expect(!seats.IsNull() && find(seats.Get("list"), 1) && !seats.Get("code") && seats.Get("party"), "door: nobody was removed for nothing; the code for one more is over, the door is not");
    auto emil = visitor(), finn = visitor();
    Expect(code(knock(*emil, door)) == "full", "door: full with three who are here");

    // Dora plays, and goes: she still has her seat.
    Expect(ask(o, "local.start", R"("skill":1,"worms":2,"mode":"","map":"","opponents":1,"guests":[4],"replace":"77-1")") == "ok", "door: a match with Dora");
    dora->ph.ws.Close();
    Expect(!until(o, "seats", [&](const json::Value& v) { const json::Value* s = find(v.Get("list"), 4); return s && !B(*s, "online"); }).IsNull(), "door: who is away now");
    Expect(code(knock(*emil, door)) == "full", "door: a match that is being started counts");
    std::string next = inMatch;
    next.replace(next.find("\"matchSerial\":5"), 15, "\"matchSerial\":6");
    play(next, R"({"v":1,"state":"match","match":"77-2","ours":true,"online":false,"played":false,"op":{"name":"start","seq":1,"pending":false}})", MentatFor("6:1", "ordering", 0, "[0,2]"));
    Expect(!until(o, "seats", [&](const json::Value& v) { const json::Value* s = find(v.Get("list"), 4); return s && B(*s, "playing"); }).IsNull(), "door: the match is on");
    Expect(code(knock(*emil, door)) == "full", "door: and so does one that is on");
    Expect(ask(o, "seat.admit", R"("seat":5,"instead":4)") == "full", "door: nobody who plays makes room, here or not");
    play(menu, idle, menuState);
    Expect(WaitFor([&] { return S(status(), "game") == "menu"; }) && waits(knock(*emil, door)), "door: after it there is room for one at the door");
    Expect(ask(o, "seat.admit", R"("seat":6)") == "full" && ask(o, "seat.admit", R"("seat":6,"instead":1)") == "full" && ask(o, "seat.admit", R"("seat":6,"instead":77)") == "full" &&
               ask(o, "seat.admit", R"("seat":6,"instead":6)") == "full", "door: not without a seat, nor in place of who is here, or of nobody");
    Expect(ask(o, "seat.admit", R"("seat":6,"instead":4)") == "ok", "door: in place of Dora");
    seats = until(o, "seats", [&](const json::Value& v) { return find(v.Get("list"), 6) != nullptr; });
    Expect(!seats.IsNull() && !find(seats.Get("list"), 4) && seats.Get("list")->items.size() == 3 && refused(dora->room, dora->own), "door: who is out");
    Expect(code(knock(*finn, door)) == "ok" && in(*finn, door), "door: Emil is not here yet, so one more may wait");

    // ---- it closes
    Expect(ask(o, "seat.door", R"("open":false)") == "ok", "door: closed");
    Expect(S(until(finn->ph, "guest", [](const json::Value& v) { return v.Get("over") != nullptr; }), "over") == "closed" && refused(finn->room, finn->own), "door: who waited hears it");
    seats = until(o, "seats", [](const json::Value& v) { return !v.Get("party"); });
    Expect(!seats.IsNull() && seats.Get("list")->items.size() == 3 && refused(door.room, door.j), "door: the guests stay, and the link is dead");
    Expect(ask(o, "seat.admit", R"("seat":7)") == "bad_seat", "door: nobody is left to let in");
    for (const int n : {1, 3, 6}) Expect(ask(o, "seat.remove", R"("seat":)" + std::to_string(n)) == "ok", "door: everybody goes");
    Expect(WaitFor([&] { return !L::FileExists(data + L"\\guests.bin"); }), "door: and nothing is kept");

    // ---- the table
    auto byCode = [&] {
        auto v = visitor();
        Expect(ask(o, "seat.invite") == "ok", "table: a code");
        const json::Value s = until(o, "seats", [](const json::Value& m) { return m.Get("code") != nullptr; });
        const std::string link = s.Get("code") ? S(*s.Get("code"), "link") : std::string();
        const Link l(link);
        secrets += cr::B64(l.secret) + " " + cr::B64(l.j) + " ";
        json::Value pcSays;
        Expect(WaitFor([&] { return (pcSays = status()).Get("guestCode") != nullptr; }), "status: the code for one more is there for the launcher");
        if (const json::Value* g = pcSays.Get("guestCode"); g && s.Get("code")) {
            const json::Value *qr = g->Get("qr"), *shown = s.Get("code")->Get("qr");
            bool same = g->members.size() == 3 && S(*g, "link") == link && link.find("#p=2&") != std::string::npos && qr && qr->items.size() == shown->items.size();
            for (size_t i = 0; same && i < qr->items.size(); ++i) same = qr->items[i].string == shown->items[i].string;
            const double left = N(*g, "expiresAt") - static_cast<double>(ph::UnixMs());
            Expect(same && left > 0 && left <= cfg.inviteMs, "status: the same as on the phone, and when it runs out");
            Expect(!pcSays.Get("link") && !pcSays.Get("qr") && !pcSays.Get("expiresAt") && !Has(ph::ReadStatus(data), "#p=3"), "status: not in the place of the owner's code, and no link of a party");
        }
        Expect(WaitFor([&] { return v->ph.Join(cfg.relayUrl, l.room, l.j); }) && v->ph.Hello(l.helperPub, l.secret).empty(), "table: a guest comes in");
        v->room = l.room, v->own = ph::PairedJoin(v->ph.key, l.helperPub);
        Expect(WaitFor([&] { return !status().Get("guestCode"); }), "status: a code that was used is gone");
        Expect(in(*v, l), "table: with a token of their own");
        return v;
    };
    auto lastOf = [](const FakePhone& p, const std::string& type) {
        for (size_t i = p.seen.size(); i-- > 0;)
            if (S(P(p.seen[i]), "type") == type) return p.seen[i];
        return std::string();
    };
    auto tableOf = [&](FakePhone& p, const std::function<bool(const json::Value&)>& good) { return until(p, "table", good).IsNull() ? std::string() : lastOf(p, "table"); };
    auto person = [](const std::string& label, bool you, bool online, bool ready, bool plays, int wish) {
        return jm::Obj().Str("label", label).Bool("host", label.empty()).Bool("you", you).Bool("online", online).Bool("ready", ready).Bool("plays", plays).Int("wish", wish).End();
    };
    const std::string host = person("", false, true, false, true, -1);
    auto tableIs = [&](const std::string& people, long long n, const std::string& deal, int pick, const std::string& state, const std::string& more) {
        return R"({"type":"table","people":[)" + host + "," + people + R"(],"max":4,"n":)" + std::to_string(n) + R"(,"deal":[)" + deal + R"(],"pick":)" + std::to_string(pick) + R"(,"state":")" + state + "\"" + more + "}";
    };
    // The whole message each time, letter by letter: that is how nothing else can be in it.
    auto same = [&](const std::string& got, const std::string& want, const std::string& what) { Expect(!got.empty() && got == want, "table: " + what + "\n  got  " + got + "\n  want " + want); };
    auto acts = [&] {
        std::lock_guard lk(oasis.mx);
        return std::count_if(oasis.calls.begin(), oasis.calls.end(), [](const std::string& c) {
            for (const char* m : {"local.start", "local.end", "lobby.join", "mod.mentat.order", "mod.mentat.answer"})
                if (c.rfind(std::string(m) + " ", 0) == 0) return true;
            return false;
        });
    };
    auto seatOf = [&](FakePhone& p) {
        p.Send(R"({"type":"sync"})");
        return static_cast<int>(N(until(p, "guest", any), "seat"));
    };

    play(menu, idle, menuState);
    auto sam = byCode();
    Expect(ask(sam->ph, "seat.name", R"("name":"Sam")") == "ok", "table: Sam");
    tableOf(sam->ph, [](const json::Value& v) { return v.Get("people")->items.size() == 2 && S(v.Get("people")->items[1], "label") == "Sam"; });
    drained(sam->ph);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    sam->ph.Send(R"({"type":"sync"})");
    std::string t = tableOf(sam->ph, any);
    const long long n0 = static_cast<long long>(N(P(t), "n"));
    same(t, tableIs(person("Sam", true, true, false, true, -1), n0, "", -1, "open", ""), "nothing is dealt yet");
    Expect(sam->ph.seen.size() >= 2 && S(P(sam->ph.seen[0]), "type") == "guest" && S(P(sam->ph.seen[1]), "type") == "table", "table: on sync, after `guest`");
    int samSeat = seatOf(sam->ph);

    // With a door, and somebody at it.
    const Link partyDoor(openDoor(o).first);
    const std::string ownersSeats = lastOf(o, "seats");
    const size_t pAt = ownersSeats.find("\"party\":"), pEnd = ownersSeats.find(",\"msLeft\"", pAt);
    const std::string partyMore = "," + ownersSeats.substr(pAt, pEnd - pAt) + "}";
    same(tableOf(sam->ph, [](const json::Value& v) { return v.Get("party") != nullptr; }), tableIs(person("Sam", true, true, false, true, -1), n0, "", -1, "open", partyMore), "a door's link, to bring somebody");
    auto robin = visitor();
    Expect(waits(knock(*robin, partyDoor)) && in(*robin, partyDoor) && ask(robin->ph, "seat.name", R"("name":"Robin")") == "ok", "table: Robin is at the door");

    // The owner deals.
    const std::string two = R"("cards":[{"map":"hills.1","mode":"","worms":4,"opponents":0},{"map":"","mode":"s","worms":2,"opponents":1}])";
    const std::string twoTold = R"({"map":"Green hills","mode":"","worms":4,"opponents":0},{"map":"","mode":"Standard","worms":2,"opponents":1})";
    const auto before1 = acts();
    Expect(ask(o, "table.deal", two + R"(,"pick":1,"out":[])") == "ok", "table: dealt");
    const long long n1 = n0 + 1;
    same(tableOf(sam->ph, [&](const json::Value& v) { return N(v, "n") == n1; }), tableIs(person("Sam", true, true, false, true, -1), n1, twoTold, 1, "open", partyMore), "the cards by their titles");
    Expect(ask(o, "table.deal", R"("cards":[{"map":"none.such","mode":"","worms":4,"opponents":0}],"pick":0,"out":[])") == "bad_map", "table: a card that is none changes nothing");
    Expect(ask(sam->ph, "table.deal", two + R"(,"pick":0,"out":[])") == "not_allowed" && ask(robin->ph, "table.deal", two + R"(,"pick":0,"out":[])") == "not_allowed", "table: only the owner deals");
    Expect(ask(o, "table.deal", two + R"(,"pick":0,"out":[)" + std::to_string(samSeat) + ",77]") == "ok", "table: another pick, and Sam sits out");
    same(tableOf(sam->ph, [](const json::Value& v) { return N(v, "pick") == 0; }), tableIs(person("Sam", true, true, false, false, -1), n1, twoTold, 0, "open", partyMore), "that is no new deal");

    // Somebody comes in, and the owner's phone deals the same cards with fewer teams for the computer.
    Expect(ask(sam->ph, "seat.wish", "\"card\":1,\"n\":" + std::to_string(n1)) == "ok", "table: Sam would like one");
    auto eve = byCode();
    const int eveSeat = seatOf(eve->ph);
    Expect(ask(o, "table.deal", R"("cards":[{"map":"hills.1","mode":"","worms":4,"opponents":1},{"map":"","mode":"s","worms":2,"opponents":0}],"pick":0,"out":[])") == "ok", "table: dealt again, with Eve in");
    Expect(ask(eve->ph, "seat.wish", "\"card\":1,\"n\":" + std::to_string(n1)) == "ok", "table: a wish that was on its way counts");
    const json::Value fewer = P(tableOf(sam->ph, [](const json::Value& v) { return v.Get("people")->items.size() == 3 && N(v.Get("people")->items[2], "wish") == 1 && N(v.Get("deal")->items[0], "opponents") == 1; }));
    Expect(!fewer.IsNull() && N(fewer, "n") == n1 && N(fewer.Get("people")->items[1], "wish") == 1 && N(fewer.Get("deal")->items[1], "opponents") == 0, "table: the same cards, told with the new numbers, and Sam's wish is still there");

    // Wishes and "ready".
    Expect(ask(o, "table.deal", two + R"(,"pick":-1,"out":[])") == "ok", "table: nothing picked");
    const std::string ofDeal = ",\"n\":" + std::to_string(n1);
    Expect(ask(sam->ph, "seat.wish", "\"card\":1" + ofDeal) == "ok" && ask(eve->ph, "seat.wish", "\"card\":0" + ofDeal) == "ok" && ask(sam->ph, "seat.ready", R"("ready":true)") == "ok", "table: what they would like");
    auto settled = [](const json::Value& v) { return v.Get("people")->items.size() == 3 && N(v.Get("people")->items[1], "wish") == 1 && B(v.Get("people")->items[1], "ready") && N(v.Get("people")->items[2], "wish") == 0 && N(v, "pick") == -1; };
    const std::string eveLabel = S(P(lastOf(eve->ph, "guest")), "label");
    Expect(eveLabel.rfind("Player ", 0) == 0, "table: a guest with no name has a number: " + eveLabel);
    same(tableOf(eve->ph, settled), tableIs(person("Sam", false, true, true, true, 1) + "," + person(eveLabel, true, true, false, true, 0), n1, twoTold, -1, "open", partyMore), "everybody sees it, and which one they are");
    same(tableOf(sam->ph, settled), tableIs(person("Sam", true, true, true, true, 1) + "," + person(eveLabel, false, true, false, true, 0), n1, twoTold, -1, "open", partyMore), "each from their own side");
    seats = until(o, "seats", [&](const json::Value& v) { const json::Value* s = find(v.Get("list"), samSeat); return s && B(*s, "ready") && N(*s, "wish") == 1; });
    Expect(!seats.IsNull() && find(seats.Get("list"), eveSeat) && !B(*find(seats.Get("list"), eveSeat), "ready"), "table: the owner too");
    Expect(ask(sam->ph, "seat.wish", "\"card\":0,\"n\":" + std::to_string(n0)) == "changed" && S(P(lastOf(sam->ph, "ack")), "message").empty(), "table: a wish for other cards does not count, and that takes no words");
    for (const char* card : {"2", "3", "-2", "0.5", "\"1\"", "null"}) Expect(ask(sam->ph, "seat.wish", std::string("\"card\":") + card + ofDeal) == "bad_request", std::string("table: no such card: ") + card);
    Expect(ask(sam->ph, "seat.wish", "\"card\":0") == "bad_request" && ask(sam->ph, "seat.ready") == "bad_request" && ask(sam->ph, "seat.ready", R"("ready":1)") == "bad_request", "table: nor half a message");
    Expect(ask(robin->ph, "seat.wish", "\"card\":0" + ofDeal) == "not_allowed" && ask(robin->ph, "seat.ready", R"("ready":true)") == "not_allowed", "table: nobody at the door has a say");
    Expect(ask(o, "seat.wish", "\"card\":0" + ofDeal) == "bad_request", "table: the owner picks");
    Expect(acts() == before1, "table: none of it did anything at the PC");

    // How often it is told is limited, however often it is said.
    drained(eve->ph);
    const uint64_t since = GetTickCount64();
    for (int i = 0; i < 60; ++i) {
        sam->ph.Send(R"({"type":"seat.ready","id":"r)" + std::to_string(i) + R"(","ready":)" + (i % 2 ? "true}" : "false}"));
        if (i % 6 == 0) eve->ph.Send(R"({"type":"sync"})");
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    Expect(ask(sam->ph, "seat.ready", R"("ready":false)") == "ok", "table: not ready after all");
    const std::string much = drained(eve->ph);
    size_t told = 0;
    for (size_t at = 0; (at = much.find(R"("type":"table")", at)) != std::string::npos; ++at) ++told;
    Expect(told >= 1 && told <= (GetTickCount64() - since) / 500 + 2, "table: twice a second at most, on `sync` too: " + std::to_string(told));
    eve->ph.Send(R"({"type":"sync"})");
    Expect(!tableOf(eve->ph, [](const json::Value& v) { return !B(v.Get("people")->items[1], "ready"); }).empty() && ask(sam->ph, "seat.ready", R"("ready":true)") == "ok", "table: the last word counts");

    // New cards.
    const std::string oneCard = R"("cards":[{"map":"","mode":"","worms":3,"opponents":2}])", oneTold = R"({"map":"","mode":"","worms":3,"opponents":2})";
    const long long n2 = n1 + 1;
    Expect(ask(o, "table.deal", oneCard + R"(,"pick":-1,"out":[])") == "ok", "table: other cards");
    same(tableOf(sam->ph, [&](const json::Value& v) { return N(v, "n") == n2 && B(v.Get("people")->items[1], "ready"); }),
         tableIs(person("Sam", true, true, true, true, -1) + "," + person(eveLabel, false, true, false, true, -1), n2, oneTold, -1, "open", partyMore), "then nobody has a wish, and who is ready still is");
    Expect(ask(sam->ph, "seat.wish", "\"card\":0" + ofDeal) == "changed" && ask(sam->ph, "seat.wish", "\"card\":0,\"n\":" + std::to_string(n2)) == "ok", "table: the new ones have a number of their own");

    // A start that fails.
    const std::string started = R"({"map":"Green hills","mode":"","worms":2,"opponents":1})";
    std::string start = R"("skill":1,"worms":2,"mode":"","map":"hills.1","opponents":1,"guests":[)" + std::to_string(samSeat) + "]";
    auto isStarting = [](const json::Value& v) { return S(v, "state") == "starting"; };
    auto isOpen = [](const json::Value& v) { return S(v, "state") == "open"; };
    tableOf(sam->ph, [](const json::Value& v) { return N(v.Get("people")->items[1], "wish") == 0; });
    Expect(ask(o, "local.start", start) == "ok", "table: a start");
    same(tableOf(eve->ph, isStarting), tableIs(person("Sam", false, true, true, true, 0) + "," + person(eveLabel, true, true, false, false, -1), n2, oneTold, -1, "starting", ",\"match\":" + started + partyMore),
         "what is being started, and who is in it");
    Expect(!tableOf(sam->ph, isStarting).empty(), "table: for both");
    auto localSays = [&](const std::string& json) {
        std::lock_guard lk(oasis.mx);
        oasis.localStatus = json;
    };
    localSays(R"({"v":1,"state":"menu","match":"","ours":false,"online":false,"played":true,"op":{"name":"start","seq":1,"pending":false,"error":"failed"}})");
    same(tableOf(sam->ph, isOpen), tableIs(person("Sam", true, true, true, true, 0) + "," + person(eveLabel, false, true, false, true, -1), n2, oneTold, -1, "open", partyMore), "it failed: the table as it was");

    // One that does not.
    Expect(ask(o, "local.start", start) == "ok" && !tableOf(sam->ph, isStarting).empty(), "table: again");
    std::string third = inMatch;
    third.replace(third.find("\"matchSerial\":5"), 15, "\"matchSerial\":7");
    play(third, R"({"v":1,"state":"match","match":"77-3","ours":true,"online":false,"played":false,"op":{"name":"start","seq":1,"pending":false}})", MentatFor("7:1", "ordering", 0, "[0,2]"));
    same(tableOf(sam->ph, isOpen), tableIs(person("Sam", true, true, false, true, -1) + "," + person(eveLabel, false, true, false, false, -1), n2, oneTold, -1, "open", partyMore),
         "the match is on: nothing is left of wishes and \"ready\", and one of them plays");
    Expect(ask(eve->ph, "seat.wish", "\"card\":0,\"n\":" + std::to_string(n2)) == "ok" && !tableOf(sam->ph, [](const json::Value& v) { return N(v.Get("people")->items[2], "wish") == 0; }).empty(), "table: a wish for the next one");
    play(menu, idle, menuState);
    same(tableOf(sam->ph, [](const json::Value& v) { return B(v.Get("people")->items[2], "plays"); }),
         tableIs(person("Sam", true, true, false, true, -1) + "," + person(eveLabel, false, true, false, true, 0), n2, oneTold, -1, "open", partyMore), "after it the wish is still there, and both may play");

    // What they never hear.
    const std::string fromDoor = drained(robin->ph);
    robin->ph.Send(R"({"type":"sync"})");
    until(robin->ph, "guest", any);
    Expect(!Has(fromDoor + drained(robin->ph), R"("type":"table")") && !fromDoor.empty(), "table: nothing of it at the door");
    sam->ph.Send(R"({"type":"sync"})");
    tableOf(sam->ph, any);
    bool theirsOnly = true, atDoor = false;
    for (const std::string& m : sam->ph.seen) {
        const std::string type = S(P(m), "type");
        for (const char* no : {"seats", "social", "lobby", "local", "local.options", "ai", "presets", "door"}) theirsOnly &= type != no;
        if (type == "chat") theirsOnly &= P(m).Get("items")->items.empty() && !S(P(m), "table").empty();   // the party's, where nobody has spoken
        theirsOnly &= !Has(m, "#p=1") && !Has(m, "#p=2") && !Has(m, "#p=4");
        atDoor |= Has(m, "Robin");
    }
    Expect(theirsOnly && !atDoor, "table: nothing of the owner's, no code for one, and not who is at the door");

    // ---- the party's chat: the owner, Sam and Eve, with Robin at the door
    auto chatIs = [&](FakePhone& p, const std::function<bool(const json::Value&)>& good) { return until(p, "chat", good); };
    auto says = [&](FakePhone& p, const std::string& table, const std::string& words) {
        return ask(p, "chat.send", "\"table\":\"" + table + "\",\"k\":\"text\",\"x\":\"" + words + "\"");
    };
    auto hears = [](const std::string& words) { return [words](const json::Value& v) { return !v.Get("items")->items.empty() && S(v.Get("items")->items.back(), "x") == words; }; };
    o.Send(R"({"type":"sync"})"), sam->ph.Send(R"({"type":"sync"})"), eve->ph.Send(R"({"type":"sync"})");
    auto threeIn = [](const json::Value& v) { return N(v, "peers") == 2 && !S(v, "table").empty(); };
    const std::string party1 = S(chatIs(o, threeIn), "table");
    Expect(!party1.empty() && S(chatIs(sam->ph, threeIn), "table") == party1 && S(chatIs(eve->ph, threeIn), "table") == party1, "chat: one table for the three of them");
    Expect(says(sam->ph, party1, "sesame-one") == "ok", "chat: Sam speaks");
    json::Value c = chatIs(o, hears("sesame-one"));
    const json::Value samOnOwner = c.IsNull() ? json::Value() : c.Get("items")->items.back();
    Expect(S(samOnOwner, "name") == "Sam" && N(samOnOwner, "seat") == 1 && N(samOnOwner, "from") > 1000000, "chat: the owner hears him");
    c = chatIs(eve->ph, hears("sesame-one"));
    Expect(!c.IsNull() && N(c.Get("items")->items.back(), "from") == N(samOnOwner, "from"), "chat: Eve too, with the same number for him");
    Expect(!(c = chatIs(sam->ph, hears("sesame-one"))).IsNull() && N(c.Get("items")->items.back(), "from") == 0, "chat: and he sees it as his");
    o.Send(R"({"type":"chat.send","id":"twice","table":")" + party1 + R"(","k":"line","l":"nice","from":7,"name":"Sam"})");
    o.Send(R"({"type":"chat.send","id":"twice","table":")" + party1 + R"(","k":"line","l":"nice"})");
    auto nice = [](const json::Value& v) { return !v.Get("items")->items.empty() && S(v.Get("items")->items.back(), "l") == "nice"; };
    c = chatIs(sam->ph, nice);
    Expect(!c.IsNull() && c.Get("items")->items.size() == 2 && S(c.Get("items")->items[1], "name").empty() && N(c.Get("items")->items[1], "seat") == 0, "chat: the owner is the owner, whatever it says; sent twice it is said once");
    Expect(says(o, "", "sesame-two") == "moved" && says(o, "elsewhere", "sesame-two") == "moved", "chat: the owner has to say at which table");
    Expect(says(robin->ph, party1, "sesame-robin") == "not_allowed", "chat: nobody speaks from the door");
    robin->ph.Send(R"({"type":"sync"})");
    until(robin->ph, "guest", any);
    Expect(!Has(drained(robin->ph), R"("type":"chat")"), "chat: nor hears anything there");
    bool ok5 = true;
    for (int i = 0; i < 4; ++i) ok5 &= says(sam->ph, party1, "sesame-more") == "ok";
    Expect(ok5 && says(sam->ph, party1, "sesame-many") == "rate" && says(eve->ph, party1, "sesame-eve") == "ok" && says(o, party1, "sesame-own") == "ok", "chat: Sam's limit is his alone");
    // Away for a moment.
    eve->ph.ws.Close();
    Expect(says(o, party1, "sesame-missed") == "ok" && in(*eve, pc), "chat: Eve misses something");
    eve->ph.Send(R"({"type":"sync"})");
    Expect(!chatIs(eve->ph, hears("sesame-missed")).IsNull(), "chat: and gets it when she is back");

    // The game goes into a lobby, where a Steam friend with Table talk is too.
    const std::string palId = "76561190000000099", lobbyId = "109775240000000077";
    const std::string inLobby = R"({"state":"hosting","lobbyId":")" + lobbyId + R"(","isHost":true,"members":[{"id":"11","name":"Me","ready":false,"self":true,"host":true},{"id":")" + palId +
                                R"(","name":"Pal","ready":false,"self":false,"host":false}]})";
    {
        std::deque<std::string> toPal;
        std::vector<std::string> palHears;
        ph::SocialIo io;
        bool palIn = false;
        io.game = [&](const char* method, const std::string& params, json::Value* out) {
            const std::string m = method;
            if (m == "friends.list") *out = P(R"([{"id":"11","name":"Me","online":true,"inGame":true}])");
            else if (m == "friends.send") {
                oa::Publish(oasis.friendCh, jm::Obj().Str("from", palId).Str("data", S(P(params), "data")).End());
                *out = P(R"({"ok":true})");
            } else if (m == "lobby.status") {
                *out = P(palIn ? R"({"state":"joined","lobbyId":")" + lobbyId + R"(","isHost":false,"members":[{"id":")" + palId +
                                     R"(","name":"Pal","ready":false,"self":true,"host":false},{"id":"11","name":"Me","ready":false,"self":false,"host":true}]})"
                               : noLobby);
            } else {
                return ph::GameApi::Status::NoMentat;
            }
            return ph::GameApi::Status::Ok;
        };
        io.gameUp = [] { return true; };
        io.mail = [](const char*, const std::string&, const std::string&, const std::string&, std::string*) { return 200; };
        io.phone = [&](const std::string& m) { palHears.push_back(m); };
        io.clock = [] { return GetTickCount64(); };
        io.log = [](const std::string&) {};
        ph::SocialTimes times;
        times.friendsMs = times.lobbyMs = 100;
        ph::Social pal(io, dir + L"\\pal", times);
        pal.SetPhoneHere(true);
        size_t read = 0;
        auto palTurn = [&] {
            std::vector<std::string> fresh;
            {
                std::lock_guard lk(oasis.mx);
                for (; read < oasis.cards.size(); ++read) fresh.push_back(oasis.cards[read]);
            }
            for (const std::string& one : fresh) pal.OnFriendMessage(P(jm::Obj().Str("from", "11").Str("data", S(P(one), "data")).End()));
            pal.Tick();
        };
        auto palLast = [&] {
            for (size_t i = palHears.size(); i-- > 0;)
                if (const json::Value v = P(palHears[i]); S(v, "type") == "chat") return v;
            return json::Value();
        };
        auto hidden = [](const std::string& all, const char* words) { return !Has(all, words); };
        pal.OnPhone(R"({"type":"invites.set","id":"p1","on":true})");
        {
            std::lock_guard lk(oasis.mx);
            oasis.friends = R"([{"id":")" + palId + R"(","name":"Pal","online":true,"inGame":true}])";
        }
        Expect(ask(o, "invites.set", R"("on":true)") == "ok", "chat: invites are on");
        Expect(WaitFor([&] {
                   palTurn();
                   return std::any_of(palHears.begin(), palHears.end(), [](const std::string& m) { return Has(m, R"("type":"social")") && Has(m, R"("name":"Me")"); });
               }), "chat: a friend is linked");
        drained(sam->ph), drained(eve->ph), drained(o);
        setLobby(inLobby), palIn = true;
        const json::Value paused = chatIs(sam->ph, [](const json::Value& v) { return S(v, "table").empty(); });
        Expect(!paused.IsNull() && N(paused, "peers") == 0 && paused.Get("items")->items.empty(), "chat: the party's waits while the game is in a lobby");
        Expect(WaitFor([&] {
                   palTurn();
                   return N(palLast(), "peers") == 1;
               }), "chat: the friend is there");
        o.mark = 0;
        const json::Value lobbyChat = chatIs(o, [&](const json::Value& v) { return N(v, "peers") == 1 && S(v, "table") != party1 && !S(v, "table").empty(); });
        const std::string lobbyTable = S(lobbyChat, "table");
        Expect(!lobbyTable.empty() && lobbyChat.Get("items")->items.empty(), "chat: the owner has the lobby's, with nothing of the party's in it");
        Expect(says(sam->ph, party1, "sesame-late") == "nobody" && says(eve->ph, "", "sesame-late") == "nobody" && says(eve->ph, lobbyTable, "sesame-late") == "nobody", "chat: a guest has nobody to talk to meanwhile");
        Expect(says(o, party1, "sesame-late") == "moved" && says(o, "", "sesame-late") == "moved", "chat: what the owner says to the party is not said in the lobby");
        Expect(says(o, lobbyTable, "lobby-from-owner") == "ok" && WaitFor([&] {
                   palTurn();
                   return !palLast().IsNull() && !palLast().Get("items")->items.empty();
               }), "chat: the friend hears the owner");
        pal.OnPhone(R"({"type":"chat.send","id":"p2","k":"text","x":"lobby-from-pal"})");
        Expect(!chatIs(o, hears("lobby-from-pal")).IsNull(), "chat: and the owner the friend");
        for (Visitor* v : {sam.get(), eve.get(), robin.get()}) {
            v->ph.Send(R"({"type":"sync"})");
            until(v->ph, "guest", any);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1200));
        for (Visitor* v : {sam.get(), eve.get(), robin.get()}) {
            const std::string got = drained(v->ph);
            Expect(!got.empty() && hidden(got, "lobby-from") && hidden(got, lobbyTable.c_str()) && hidden(got, "Pal"), "chat: no guest hears anything of the lobby: " + got);
        }
        std::string palAll;
        for (const std::string& m : palHears) palAll += m;
        {
            std::lock_guard lk(oasis.mx);
            for (const std::string& m : oasis.calls) palAll += m;
        }
        Expect(hidden(palAll, "sesame") && Has(palAll, "lobby-from-owner"), "chat: and nothing of the party's got to Steam");

        // Also with the owner's phone away the PC sees that the lobby is over.
        o.ws.Close();
        setLobby(noLobby), palIn = false;
        c = chatIs(sam->ph, [&](const json::Value& v) { return S(v, "table") == party1; });
        Expect(!c.IsNull() && c.Get("items")->items.size() > 5 && S(c.Get("items")->items.back(), "x") == "sesame-missed", "chat: after the lobby the party's goes on where it was");
        Expect(in(*owner, pc), "chat: the owner is back");
        o.Send(R"({"type":"sync"})");
        c = chatIs(o, [&](const json::Value& v) { return S(v, "table") == party1; });
        Expect(!c.IsNull() && hidden(lastOf(o, "chat"), "lobby-from"), "chat: with the party's, and nothing of the lobby's in it");
        Expect(says(o, lobbyTable, "sesame-old") == "moved", "chat: and cannot speak in the lobby that is over");
    }

    for (const wchar_t* name : {L"\\guests.bin", L"\\friends.bin", L"\\options.json", L"\\status.json"}) {
        std::string blob2, plain;
        L::ReadAll(data + name, &blob2);
        if (!cr::Unprotect(blob2, &plain)) plain = blob2;
        Expect(!plain.empty() && !Has(plain, "sesame"), "chat: nothing of it in a file");
    }

    // Somebody goes, and comes back.
    const std::string samRoom = sam->room, samOwn = sam->own;
    drained(sam->ph);
    o.Send(R"({"type":"seat.remove","id":"bye","seat":)" + std::to_string(samSeat) + "}");
    Expect(says(o, party1, "sesame-behind") == "ok", "chat: Sam is sent away, and somebody speaks at once");
    Expect(refused(samRoom, samOwn), "chat: his room is closed");
    std::string samsLast;
    for (std::string m = sam->ph.Next("chat"); !m.empty(); m = sam->ph.Next("chat")) samsLast += m;
    for (const std::string& m : sam->ph.seen) samsLast += m;
    Expect(!Has(samsLast, "sesame-behind"), "chat: he heard nothing of that");
    c = chatIs(eve->ph, hears("sesame-behind"));
    bool stays = false;
    for (size_t i = 0; !c.IsNull() && i < c.Get("items")->items.size(); ++i) {
        const json::Value& one = c.Get("items")->items[i];
        stays |= S(one, "x") == "sesame-one" && S(one, "name") == "Sam" && N(one, "seat") == -1;
    }
    Expect(stays && N(c, "peers") == 1, "chat: what he said stays, and he is at no place");
    const std::string doorAgain = knock(*sam, partyDoor);
    Expect(waits(doorAgain) && in(*sam, partyDoor), "chat: he knocks");
    const int samNow = seatOf(sam->ph);
    Expect(ask(o, "seat.admit", "\"seat\":" + std::to_string(samNow)) == "ok", "chat: and is let in again");
    c = chatIs(sam->ph, threeIn);
    Expect(!c.IsNull() && S(c, "table") == party1 && c.Get("items")->items.empty(), "chat: with nothing of what was said before");
    Expect(says(eve->ph, party1, "sesame-again") == "ok" && !(c = chatIs(sam->ph, hears("sesame-again"))).IsNull() && c.Get("items")->items.size() == 1, "chat: only of what is said from now on");
    Expect(ask(sam->ph, "seat.name", R"("name":"Sam")") == "ok", "chat: Sam it is");
    const int samSeatWas = samSeat;
    start.replace(start.find("\"guests\":["), std::string::npos, "\"guests\":[" + std::to_string(samNow) + "]");
    samSeat = samNow;
    Expect(samNow != samSeatWas, "chat: with another number");

    // Whose team is whose, in a match: Yuri has the second place, Eve the third, and Sam sits out.
    {
        auto yuri = byCode();
        const int yuriSeat = seatOf(yuri->ph);
        auto teamOf = [](const json::Value& v, const std::string& words) {   // -99: left out, -98: no such words
            for (const json::Value& i : v.Get("items")->items)
                if (S(i, "x") == words) return i.Get("team") ? N(i, "team") : -99;
            return -98.0;
        };
        auto teams = [&](double own, double yuris, double eves, double sams) {
            return [&, own, yuris, eves, sams](const json::Value& v) {
                return teamOf(v, "team-o") == own && teamOf(v, "team-y") == yuris && teamOf(v, "team-e") == eves && teamOf(v, "team-s") == sams;
            };
        };
        auto chats = [](const std::string& all) {
            size_t n = 0;
            for (size_t at = 0; (at = all.find(R"("type":"chat")", at)) != std::string::npos; ++at) ++n;
            return n;
        };
        Expect(WaitFor([&] { return says(o, party1, "team-o") == "ok"; }) && says(yuri->ph, party1, "team-y") == "ok" && WaitFor([&] { return says(eve->ph, party1, "team-e") == "ok"; }) &&
                   WaitFor([&] { return says(sam->ph, party1, "team-s") == "ok"; }), "teams: everybody says something");
        Expect(!chatIs(o, teams(-99, -99, -99, -99)).IsNull(), "teams: none without a match");
        Expect(ask(o, "local.start", R"("skill":1,"worms":2,"mode":"","map":"hills.1","opponents":0,"guests":[)" + std::to_string(yuriSeat) + "," + std::to_string(eveSeat) + "]") == "ok" && !tableOf(sam->ph, isStarting).empty(), "teams: a start");
        const std::string three = R"({"available":true,"matchSerial":9,"match":{"inMatch":true,"attract":false,"online":false,"waterLevel":1},"teams":[{"slot":0,"name":"A","alliance":3,"active":true},{"slot":2,"name":"B","alliance":0,"active":true},{"slot":3,"name":"C","alliance":1,"active":true}],"worms":[]})";
        const std::string threeOn = R"({"v":1,"state":"match","match":"77-5","ours":true,"online":false,"played":true,"op":{"name":"start","seq":1,"pending":false}})";
        play(three, threeOn, MentatFor("9:1", "ordering", 0, "[0,2,3]"));
        for (FakePhone* p : {&o, &yuri->ph, &eve->ph, &sam->ph}) {
            const bool late = p == &sam->ph;   // came in again, and has heard only what was said since: all four lines as well
            Expect(!chatIs(*p, teams(0, 2, 3, -1)).IsNull(), std::string("teams: each has their own, and who sits out has none") + (late ? ", on that phone too" : ""));
            Expect(!until(*p, "state", [](const json::Value& v) { const json::Value* t = v.Get("teams"); return t && t->items.size() == 3 && N(t->items[1], "id") == 2 && N(t->items[2], "id") == 3 && N(t->items[2], "colour") == 1; }).IsNull(),
                   "teams: by the ids in that phone's own state");
        }
        // Nothing new: nothing is sent again.
        for (FakePhone* p : {&o, &eve->ph}) drained(*p);
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        Expect(chats(drained(o)) == 0 && chats(drained(eve->ph)) == 0, "teams: told once, and not over and over");
        // Fewer teams than people: nobody's is known. Only that has changed, and it is told once.
        play(three, threeOn, MentatFor("9:2", "ordering", 0, "[0,3]"));
        Expect(!chatIs(o, teams(-99, -99, -99, -99)).IsNull(), "teams: fewer teams than people say nothing");
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        Expect(chats(drained(o)) == 1, "teams: said once");
        play(three, threeOn, MentatFor("9:3", "ordering", 0, "[0,2,3]"));
        Expect(!chatIs(o, teams(0, 2, 3, -1)).IsNull(), "teams: known again");
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        Expect(chats(drained(o)) == 1, "teams: the chat is told again when only they have changed, once");
        // Yuri is sent away: Eve, who is after him, keeps her team. Whoever comes in now has none, and does not get his.
        Expect(ask(o, "seat.remove", R"("seat":)" + std::to_string(yuriSeat)) == "ok", "teams: one is sent away");
        for (FakePhone* p : {&o, &eve->ph, &sam->ph}) Expect(!chatIs(*p, teams(0, -1, 3, -1)).IsNull(), "teams: the one after him keeps hers, and he has none any more");
        auto zoe = byCode();
        const int zoeSeat = seatOf(zoe->ph);
        Expect(says(zoe->ph, party1, "team-z") == "ok", "teams: somebody comes in during the match");
        for (FakePhone* p : {&o, &eve->ph}) {
            c = chatIs(*p, [&](const json::Value& v) { return teamOf(v, "team-z") != -98; });
            Expect(!c.IsNull() && teamOf(c, "team-z") == -1 && teamOf(c, "team-e") == 3, "teams: and has none");
        }
        // Over.
        play(menu, idle, menuState);
        Expect(!chatIs(eve->ph, [&](const json::Value& v) { return teams(-99, -99, -99, -99)(v) && teamOf(v, "team-z") == -99; }).IsNull(), "teams: after the match there are none");
        Expect(ask(o, "seat.remove", R"("seat":)" + std::to_string(zoeSeat)) == "ok" && !tableOf(sam->ph, isOpen).empty(), "teams: and the table is as it was");
    }

    // It is not kept over a restart, in the middle of a start either.
    Expect(ask(o, "local.start", start) == "ok" && !tableOf(sam->ph, isStarting).empty(), "table: a start, and the helper goes");
    Expect(ask(o, "seat.invite") == "ok" && WaitFor([&] { return status().Get("guestCode") != nullptr; }), "status: with a code open");
    Expect(ph::StopHelper(cfg.names), "table: it stops");
    helper.join();
    Expect(!Has(ph::ReadStatus(data), "guestCode") && !Has(ph::ReadStatus(data), "#p="), "status: which is not left behind");
    localSays(idle);
    helper = run();
    Expect(WaitFor([&] { return B(status(), "online") && S(status(), "game") == "menu"; }) && in(*owner, pc) && in(*sam, pc), "table: and is back");
    sam->ph.Send(R"({"type":"sync"})");
    t = tableOf(sam->ph, [](const json::Value& v) { return B(v.Get("people")->items[0], "online"); });
    Expect(S(P(t), "state") == "open" && P(t).Get("deal") && P(t).Get("deal")->items.empty() && N(P(t), "pick") == -1 && !P(t).Get("match") && N(P(t), "n") != n2, "table: empty, until the owner's phone deals again: " + t);
    c = chatIs(sam->ph, [](const json::Value& v) { return !S(v, "table").empty(); });
    Expect(!c.IsNull() && S(c, "table") != party1 && c.Get("items")->items.empty() && says(o, party1, "sesame-restart") == "moved", "chat: a helper that starts again has a new table, and nothing of the last");
    Expect(ask(o, "seat.invite") == "ok" && WaitFor([&] { return status().Get("guestCode") != nullptr; }) && ask(o, "seat.cancel") == "ok" && WaitFor([&] { return !status().Get("guestCode"); }),
           "status: a code that is cancelled is gone");
    Expect(ask(o, "seat.door", R"("open":false)") == "ok" && !tableOf(sam->ph, [](const json::Value& v) { return !v.Get("party"); }).empty(), "table: no link once the door is closed");
    for (const int s : {samSeat, eveSeat}) Expect(ask(o, "seat.remove", R"("seat":)" + std::to_string(s)) == "ok", "table: they go");
    Expect(WaitFor([&] { return !L::FileExists(data + L"\\guests.bin"); }), "table: and nothing is kept");

    // ---- too many tries
    const Link many(openDoor(o).first);
    Expect(many.room != door.room && many.secret != door.secret && many.j != door.j, "door: another one has another link");
    int seat = 0;
    bool each = true, again = true;
    auto known = visitor();
    for (int i = 0; i < 30; ++i) {
        auto v = i ? visitor() : std::move(known);
        each &= waits(knock(*v, many));
        seats = until(o, "seats", [&](const json::Value& s) { return knocksOf(s) && knocksOf(s)->items.size() == 1; });
        seat = seats.IsNull() ? 0 : static_cast<int>(N(knocksOf(seats)->items[0], "seat"));
        if (i < 5) again &= waits(knock(*v, many));
        each &= ask(o, "seat.remove", R"("seat":)" + std::to_string(seat)) == "ok";
        until(o, "seats", [&](const json::Value& s) { return knocksOf(s) && knocksOf(s)->items.empty(); });
        if (!i) known = std::move(v);
    }
    Expect(each && again, "door: thirty phones, one after the other");
    Expect(code(knock(*known, many)) == "no", "door: one it knows does not close it");
    auto last = visitor();
    const json::Value wait = P(knock(*last, many));
    Expect(!B(wait, "ok") && S(wait, "code") == "full" && N(wait, "rest") > 500 && N(wait, "rest") <= 600, "door: nobody new for ten minutes");
    o.Send(R"({"type":"sync"})");
    seats = until(o, "seats", [](const json::Value& v) { return v.Get("party") && v.Get("party")->Get("rest"); });
    Expect(!seats.IsNull() && N(*seats.Get("party"), "rest") > 500 && N(*seats.Get("party"), "rest") <= 600 && S(*seats.Get("party"), "link") != "" && !seats.Get("party")->Get("closed"), "door: it rests, and the owner hears it");
    Expect(ask(o, "seat.door", R"("open":false)") == "ok" && !until(o, "seats", [](const json::Value& v) { return !v.Get("party"); }).IsNull(), "door: closed by the owner");

    // ---- a game that knows one phone
    openDoor(o);
    {
        std::lock_guard lk(oasis.mx);
        oasis.peopleMax = 0;
    }
    Expect(!until(o, "seats", [](const json::Value& v) { return !B(v, "can") && v.Get("party"); }).IsNull() && ask(o, "seat.door", R"("open":true)") == "ok", "door: an older game: an open one stays");
    Expect(ask(o, "seat.door", R"("open":false)") == "ok" && ask(o, "seat.door", R"("open":true)") == "old_game", "door: but none is opened");
    {
        std::lock_guard lk(oasis.mx);
        oasis.peopleMax = 4;
    }
    Expect(!until(o, "seats", [](const json::Value& v) { return B(v, "can"); }).IsNull(), "door: a newer one again");

    // ---- time
    const Link timed(openDoor(o).first);
    Expect(ph::StopHelper(cfg.names), "door: the helper stops");
    helper.join();
    cfg.doorAwayMs = 700;
    cfg.doorMs = 4000;
    cfg.inviteMs = 1500;
    helper = run();
    Expect(WaitFor([&] { return B(status(), "online"); }) && in(*owner, pc), "door: and starts again");
    auto gus = visitor();
    Expect(WaitFor([&] { return waits(knock(*gus, timed)); }), "door: somebody knocks");
    Expect(refused(gus->room, gus->own), "door: and does not come: gone after a while");
    Expect(waits(knock(*gus, timed)) && in(*gus, timed), "door: but may knock again");
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    gus->ph.Send(R"({"type":"sync"})");
    Expect(B(until(gus->ph, "guest", any), "waiting"), "door: whoever is there may wait");
    Expect(ask(gus->ph, "seat.leave") == "ok" && refused(gus->room, gus->own) && waits(knock(*gus, timed)), "door: or leave, and come back");
    Expect(ask(o, "seat.door", R"("open":false)") == "ok", "door: closed");
    const Link brief(openDoor(o).first);
    seats = until(o, "seats", [](const json::Value& v) { return v.Get("party") && v.Get("party")->Get("closed"); });
    Expect(!seats.IsNull() && S(*seats.Get("party"), "closed") == "time" && refused(brief.room, brief.j), "door: after its time it closes by itself");
    Expect(ask(o, "seat.invite") == "ok" && WaitFor([&] { return status().Get("guestCode") != nullptr; }) && WaitFor([&] { return !status().Get("guestCode"); }), "status: a code that runs out is gone");

    const Link missed(openDoor(o).first);
    Expect(ph::StopHelper(cfg.names), "door: its time passes while the helper is off");
    helper.join();
    std::this_thread::sleep_for(std::chrono::milliseconds(4200));
    helper = run();
    Expect(WaitFor([&] { return B(status(), "online"); }) && in(*owner, pc), "door: which then starts");
    o.Send(R"({"type":"sync"})");
    seats = until(o, "seats", any);
    Expect(seats.Get("party") && S(*seats.Get("party"), "closed") == "time" && refused(missed.room, missed.j), "door: and closes it");

    // ---- another owner, and none
    Expect(ph::StopHelper(cfg.names), "door: once more");
    helper.join();
    cfg.doorMs = ph::kDoorMs;
    cfg.doorAwayMs = 600000;
    cfg.inviteMs = 300000;
    cfg.doorKnocks = 3, cfg.doorKnocksMore = 1, cfg.doorKnocksMax = 5;
    cfg.doorRestMs = 12000;
    cfg.doorWaitMs = 1500;
    helper = run();
    Expect(WaitFor([&] { return B(status(), "online"); }) && in(*owner, pc), "door: the same owner");

    // Who comes back is nobody new, five times; then each time counts, as each costs a room at the relay.
    const Link often(openDoor(o).first);
    auto ivo = visitor(), jan = visitor(), kim = visitor();
    auto comes = [&] { return waits(knock(*ivo, often)); };
    auto leaves = [&] { return in(*ivo, often) && ask(ivo->ph, "seat.leave") == "ok"; };
    bool freely = comes();
    for (int i = 0; i < 5; ++i) freely &= leaves() && comes();
    Expect(freely, "door: Ivo comes, and comes back five times");
    Expect(leaves() && comes() && waits(knock(*jan, often)), "door: once more is the second of three, and Jan the third");
    auto rests = [&](const std::string& answer) { const json::Value v = P(answer); return !B(v, "ok") && S(v, "code") == "full" && N(v, "rest") > 0 && N(v, "rest") <= 12; };
    Expect(rests(knock(*kim, often)), "door: which is when it rests: Kim is not taken");
    Expect(in(*jan, often) && ask(jan->ph, "seat.leave") == "ok" && waits(knock(*jan, often)), "door: but Jan, whom it knows, comes back");
    Expect(ph::StopHelper(cfg.names), "door: the helper stops in the pause");
    helper.join();
    helper = run();
    Expect(WaitFor([&] { return B(status(), "online"); }) && in(*owner, pc), "door: and starts");
    std::string still;
    WaitFor([&] { return P(still = knock(*kim, often)).IsObject(); });   // the door's room comes up beside the owner's
    Expect(rests(still), "door: the pause goes on: " + still);
    Expect(WaitFor([&] { return waits(knock(*kim, often)); }, 20000), "door: until it is over");
    auto lena = visitor(), mia = visitor();
    Expect(rests(knock(*lena, often)) && in(*ivo, often) && in(*jan, often), "door: one more, and it rests again; nobody goes for one who is not taken");
    drained(ivo->ph), drained(jan->ph);
    Expect(WaitFor([&] { return waits(knock(*lena, often)); }, 20000), "door: full, but two have waited long: Lena is taken");
    const bool ivoWent = S(until(ivo->ph, "guest", [](const json::Value& v) { return v.Get("over") != nullptr; }), "over") == "later";
    Expect(ivoWent && refused(ivo->room, ivo->own), "door: for the one who waited longest, who hears that it is for now");
    Expect(waits(knock(*ivo, often)), "door: and may knock again");
    Expect(S(until(jan->ph, "guest", [](const json::Value& v) { return v.Get("over") != nullptr; }), "over") == "later", "door: then it is Jan's turn");
    Expect(ask(o, "seat.door", R"("open":true)") == "ok" && mia->ph.Join(cfg.relayUrl, often.room, often.j), "door: Mia");
    std::this_thread::sleep_for(std::chrono::milliseconds(1600));
    Expect(mia->ph.Hello(often.helperPub, often.secret).empty(), "door: is one too many");
    seats = until(o, "seats", [](const json::Value& v) { return v.Get("party") && v.Get("party")->Get("closed"); });
    Expect(!seats.IsNull() && S(*seats.Get("party"), "closed") == "tries" && !seats.Get("party")->Get("link") && refused(often.room, often.j), "door: it closes by itself, and says why");

    const Link old(openDoor(o).first);
    Expect(waits(knock(*gus, old)), "door: somebody at it");
    Expect(ask(o, "seat.invite") == "ok", "door: who scans a code as well");
    seats = until(o, "seats", [](const json::Value& v) { return v.Get("code") != nullptr; });
    const Link one(seats.Get("code") ? S(*seats.Get("code"), "link") : std::string());
    Expect(WaitFor([&] { return gus->ph.Join(cfg.relayUrl, one.room, one.j); }) && gus->ph.Hello(one.helperPub, one.secret).empty(), "door: comes in that way");
    seats = until(o, "seats", [&](const json::Value& v) { return v.Get("list")->items.size() == 1 && knocksOf(v) && knocksOf(v)->items.empty(); });
    Expect(!seats.IsNull() && refused(gus->room, gus->own), "door: and is not at the door as well");
    auto hana = visitor();
    Expect(waits(knock(*hana, old)), "door: another one waits");
    ph::WriteRequest(data, "pair");
    Expect(WaitFor([&] { return !(url = S(status(), "link")).empty(); }), "door: a code for a different phone");
    auto second = pairOwner(url);
    Expect(refused(old.room, old.j) && refused(hana->room, hana->own), "door: another owner's phone closes it");
    const Link pc2(url);
    Expect(in(*second, pc2), "door: the new owner");
    const Link end(openDoor(second->ph).first);
    ph::WriteRequest(data, "forget");
    helper.join();
    Expect(refused(end.room, end.j) && !L::FileExists(data + L"\\guests.bin"), "door: the phone is forgotten, and the door with it");

    std::string log;
    L::ReadAll(data + L"\\phone.log", &log);
    Expect(!Has(log, "sesame") && !Has(log, "lobby-from"), "chat: nor in the log");
    bool clean = !log.empty() && !Has(log, "Anna") && !Has(log, cr::B64(anna->room));
    for (size_t from = 0, to; (to = secrets.find(' ', from)) != std::string::npos; from = to + 1) clean = clean && to - from >= 20 && !Has(log, secrets.substr(from, to - from));
    Expect(clean, "door: no secret, token, room or name in the log");
    Expect(relay.leaked == 0 && oasis.forbidden == 0, "door: nothing readable crossed the relay");
    publish = false;
    pump.join();
    oc::Stop();
    relay.Stop();
}
}  // namespace

// With `seats`: only what section 15 added, which takes seconds.
int main(int argc, char** argv) {
    const bool all = argc < 2 || std::string(argv[1]) != "seats";
    setvbuf(stdout, nullptr, _IONBF, 0);
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    const std::wstring dir = TempDir();
    if (all) {
        TestVectors();
        TestLevels();
        TestTurns();
        TestWarmups();
        TestGradedRevealsOnlyTheAnswer();
        TestDeadline();
        TestTerrain();
        TestThings();
        TestNotify();
        TestReconnectRound();
        TestWeapons();
        TestPower();
        TestWinGame(dir);
        TestPlay(dir);
        TestIni(dir);
        TestSocial(dir);
        TestChat(dir);
        TestAi(dir);
        TestPresets(dir);
        TestLocal(dir);
    }
    TestSeatTurns();
    TestSeatKept();
    TestSeatMenu();
    TestGameThread();
    if (all) TestRelayHalt();
    TestSharedGame();
    TestGuestStore(dir);
    TestLocalPeople(dir);
    if (all) TestHelper(dir);
    TestGuests(dir);
    TestNames();
    TestPartyChat();
    TestDoorLink();
    TestDoorStore(dir);
    TestDoor(dir);
    printf("launcher_phone_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
