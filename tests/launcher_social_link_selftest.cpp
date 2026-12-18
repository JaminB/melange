// A link to a lobby and a party's table (docs/phone-protocol.md sections 11 and 15), as src/launcher/phone/social*.cpp does
// them. The game, Steam and the relay are made up here: nothing is started and nobody is reached.
#include <windows.h>

#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "launcher/phone/brain.h"
#include "launcher/phone/puzzles.h"
#include "launcher/phone/social.h"
#include "launcher/util.h"
#include "tools/decimal.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace ph = melange::launcher::phone;
namespace L = melange::launcher;
namespace json = melange::json;
namespace jm = melange::jsonmini;
using Status = ph::GameApi::Status;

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
    if (!json::Parse(s, &v, &e)) v = json::Value{};
    return v;
}
std::string S(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsString() ? f->string : std::string();
}
bool B(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsBool() && f->boolean;
}

const std::string kMe = "11", kBen = "22", kStranger = "33";
const std::string kLobby = "109775241234567890", kOther = "109775241234567891";
const std::string kWraps = "18556519314626707456", kWrapped = "109775240917155840";   // 2^64 apart
const std::string kQuiet = "Steam didn't say who your friends are, so Melange left that lobby. Check that Steam is online on your PC, then try again.";
const std::string kNote = "Couldn't join. This works between Steam friends, and only while the lobby is open.";
const std::string kOptions =
    R"({"v":1,"ready":true,"code":"","modes":[{"id":"crates","title":"Crate rush","blurb":""}],"left":[],)"
    R"("maps":[{"id":"hills.1","title":"Green\u202e\n hills","mod":false},{"id":"nameless","title":""}],"wormsMax":8,"wormsTotal":16,"peopleMax":4})";

// As a game from before the check read an id: it wraps round.
std::string Wrap(const std::string& id) {
    uint64_t n = 0;
    for (const char c : id) n = n * 10 + static_cast<uint64_t>(c - '0');
    return std::to_string(n);
}

// One PC: its game, and the lobbies there are at Steam.
struct Pc {
    std::wstring dir;
    uint64_t now = 1000000;
    bool up = true, hasLobbies = true;
    std::map<std::string, std::string> open{{kLobby, kBen}};   // lobby -> host
    std::string in, state = "menu", local = "menu", match;
    bool slow = false;        // an operation stays under way until Done()
    std::string joining, error, refuse;
    std::string leads;        // a join ends here, whatever it was for
    bool pending = false;
    int seq = 0, starts = 0;
    std::string friends = R"([{"id":"22","name":"Ben","online":true,"inGame":true}])";
    bool friendsFail = false;
    std::string options = kOptions;
    std::vector<std::string> calls, events;   // what changes the game; what the helper hears, in order with the acks
    std::vector<ph::TableNews> news;
    std::vector<std::string> out;
    std::string logged, appUrl = "https://app.example";
    int mails = 0;
    std::unique_ptr<ph::Social> social;

    explicit Pc(const std::wstring& d) : dir(d) { Start(); }
    void Start() {
        ph::SocialIo io;
        io.game = [this](const char* m, const std::string& p, json::Value* o) { return Game(m, p, o); };
        io.gameUp = [this] { return up; };
        io.mail = [this](const char*, const std::string&, const std::string&, const std::string&, std::string*) { return ++mails, 0; };
        io.phone = [this](const std::string& m) {
            out.push_back(m);
            if (S(P(m), "type") == "ack") events.push_back("ack");
        };
        io.startGame = [this] { ++starts; };
        io.clock = [this] { return now; };
        io.log = [this](const std::string& s) { logged += s + "\n"; };
        io.appUrl = appUrl;
        io.table = [this](const ph::TableNews& n) {
            news.push_back(n);
            events.push_back(n.kind == ph::TableNews::Kind::Deal ? "deal" : "match");
        };
        io.players = [this](bool started, const std::vector<int>&, const std::string&) { events.push_back(started ? "players" : "off"); };
        social = std::make_unique<ph::Social>(io, dir);
        social->SetPhoneHere(true);
    }
    void Done() {
        pending = false;
        if (joining.empty()) return;
        if (open.count(joining)) in = joining, state = "joined";
        else error = "join_failed";
        joining.clear();
    }
    Status Game(const std::string& m, const std::string& params, json::Value* o) {
        if (!up) return Status::Unreachable;
        if (m.rfind("mod.", 0) == 0) return Status::NoMentat;
        if (m == "friends.list") {
            *o = P(friends);
            return friendsFail ? Status::Unreachable : Status::Ok;
        }
        if (m == "local.options") {
            *o = P(options);
            return Status::Ok;
        }
        if (m == "local.status" || m == "local.start") {
            if (m == "local.start") calls.push_back(m);
            *o = P(jm::Obj().Int("v", 1).Str("state", local).Str("match", match).Raw("op", "null").End());
            return Status::Ok;
        }
        if (!hasLobbies) return Status::NoMentat;
        if (m != "lobby.status") {
            calls.push_back(m + " " + params);
            if (pending || !refuse.empty()) {
                *o = P(R"({"ok":false,"code":")" + (pending ? "busy" : refuse) + R"("})");
                return Status::Ok;
            }
            ++seq, pending = true, error.clear();
            if (m == "lobby.join") joining = leads.empty() ? Wrap(S(P(params), "lobbyId")) : leads;
            if (m == "lobby.host") in = kOther, state = "hosting", open[kOther] = kMe;
            if (m == "lobby.leave") in.clear(), state = "menu";
            if (!slow) Done();
        }
        jm::Arr members;
        if (!in.empty()) {
            const std::string host = open[in];
            members.Raw(jm::Obj().Str("id", kMe).Str("name", "Me").Bool("ready", false).Bool("self", true).Bool("host", host == kMe).End());
            if (!host.empty() && host != kMe)
                members.Raw(jm::Obj().Str("id", host).Str("name", "Host").Bool("ready", false).Bool("self", false).Bool("host", true).End());
        }
        jm::Obj r;
        r.Str("state", state).Bool("isHost", state == "hosting").Raw("members", members.End());
        if (!in.empty()) r.Str("lobbyId", in);
        else r.Raw("lobbyId", "null");
        if (seq) {
            jm::Obj op;
            op.Int("seq", seq).Bool("pending", pending);
            if (!error.empty()) op.Str("error", error);
            r.Raw("op", op.End());
        }
        *o = P(r.End());
        return Status::Ok;
    }
    void Run(int ms) {
        for (int t = 0; t < ms; t += 500) {
            now += 500;
            social->Tick();
        }
    }
    json::Value Last(const std::string& type) const {
        for (auto it = out.rbegin(); it != out.rend(); ++it)
            if (json::Value v = P(*it); S(v, "type") == type) return v;
        return {};
    }
    std::string Raw(const std::string& message) {
        out.clear();
        social->OnPhone(message);
        return S(Last("ack"), "code");
    }
    std::string Send(const std::string& type, const std::string& fields) {
        static int n = 0;
        return Raw("{\"type\":\"" + type + "\",\"id\":\"c" + std::to_string(++n) + "\"" + (fields.empty() ? "" : "," + fields) + "}");
    }
    std::string Join(const std::string& lobby) { return Send("lobby.join", "\"lobby\":\"" + lobby + "\""); }
    json::Value Lobby() {
        social->OnPhone(R"({"type":"sync"})");
        return Last("lobby");
    }
    std::string State() { return S(Lobby(), "state"); }
    std::string Note() { return S(Lobby(), "note"); }
    int Calls(const std::string& method) const {
        int n = 0;
        for (const std::string& c : calls) n += c.rfind(method, 0) == 0;
        return n;
    }
};

void TestDecimal() {
    uint64_t n = 7;
    for (const char* bad : {"", " 1", "1 ", "+1", "-1", "0x1", "1.0", "1e3", "12a", "18446744073709551616", "18446744073709551620", "99999999999999999999", "18556519314626707456",
                            "000000000000000000001"})
        Expect(!melange::ParseU64(bad, &n) && n == 7, std::string("decimal: refused: ") + bad);
    Expect(melange::ParseU64("0", &n) && n == 0 && melange::ParseU64("18446744073709551615", &n) && n == UINT64_MAX && melange::ParseU64(kWrapped, &n) && std::to_string(n) == kWrapped,
           "decimal: all that fits");
    Expect(Wrap(kWraps) == kWrapped, "decimal: what it is there for");
}

void TestLink(const std::wstring& dir) {
    Pc pc(dir + L"\\link");
    pc.Run(2000);
    Expect(B(pc.Lobby(), "links") && !pc.Lobby().Get("link"), "link: no lobby, no link");
    pc.slow = true;
    Expect(pc.Send("lobby.host", "\"max\":4") == "ok", "link: host");
    pc.Run(2000);
    Expect(pc.State() == "starting" && !pc.Lobby().Get("link"), "link: none while the lobby may still be public");
    pc.Done();
    pc.slow = false;
    pc.Run(1500);
    const json::Value m = pc.Lobby();
    const json::Value* link = m.Get("link");
    Expect(S(m, "state") == "hosting" && B(m, "host") && link && S(*link, "link") == "https://app.example/#p=4&l=" + kOther, "link: the lobby's id and nothing else");
    const json::Value* qr = link ? link->Get("qr") : nullptr;
    bool rows = qr && qr->IsArray() && qr->items.size() >= 21;
    for (size_t i = 0; rows && i < qr->items.size(); ++i)
        rows = qr->items[i].string.size() == qr->items.size() && qr->items[i].string.find_first_not_of("01") == std::string::npos;
    Expect(rows, "link: and a code to scan, rows of 0 and 1");
    pc.state = "ingame";
    pc.Run(1500);
    Expect(!pc.Lobby().Get("link"), "link: gone once the match is on");
    pc.state = "hosting";
    pc.Run(1500);
    Expect(pc.Lobby().Get("link") != nullptr, "link: there again");
    pc.Send("lobby.leave", "");
    pc.Run(1500);
    Expect(!pc.Lobby().Get("link"), "link: gone with the lobby");
    pc.in = kLobby, pc.state = "joined";
    pc.Run(1500);
    Expect(pc.State() == "joined" && !pc.Lobby().Get("link"), "link: none for somebody else's lobby");
    pc.in = "not-a-number", pc.state = "hosting";
    pc.Run(1500);
    Expect(!pc.Lobby().Get("link"), "link: none without a Steam id");

    Pc bare(dir + L"\\bare");
    bare.appUrl.clear();
    bare.Start();
    bare.Run(1000);
    bare.Send("lobby.host", "\"max\":4");
    bare.Run(1500);
    Expect(bare.State() == "hosting" && !B(bare.Lobby(), "links") && !bare.Lobby().Get("link"), "link: a helper with no address for the app offers none");
}

const char* kStart = R"("opponents":1,"skill":1,"worms":4,"mode":"","map":"")";

void TestJoin(const std::wstring& dir) {
    {
        Pc pc(dir + L"\\join");
        pc.Run(1000);
        for (const char* bad : {R"("lobby":"")", R"("lobby":"12a")", R"("lobby":"109775241234567890123")", R"("lobby":109775241234567890)", R"("lobby":"-1")",
                                R"("lobby":" 1")", R"("lobby":null)", R"("lobby":["1"])", R"("lobby":"1\u0000")", "\"x\":1", R"("lobby":"18556519314626707456")", R"("lobby":"18446744073709551616")",
                                R"("lobby":"0")"})
            Expect(pc.Send("lobby.join", bad) == "bad_request", std::string("join: refused: ") + bad);
        Expect(pc.calls.empty() && pc.State() == "none", "join: and the game never asked");
        // Refusals do not count: this is the first.
        const std::string one = R"({"type":"lobby.join","id":"one","lobby":")" + kLobby + "\"}";
        Expect(pc.Raw(one) == "ok", "join: ok, with the invites switch off");
        Expect(pc.Calls("lobby.join") == 1 && Has(pc.calls.back(), kLobby) && Has(pc.calls.back(), R"("phone":true)"), "join: the game is asked");
        Expect(pc.Raw(one) == "ok" && pc.Calls("lobby.join") == 1, "join: a repeated command gets its ack again");
        pc.Run(1500);
        Expect(pc.State() == "joined" && pc.Note().empty(), "join: in the friend's lobby");
        pc.Run(5000);
        Expect(pc.State() == "joined" && pc.Calls("lobby.leave") == 0, "join: and stays");
        Expect(pc.Join(kLobby) == "duplicate" && B(pc.Last("ack"), "ok"), "join: already there");
        Expect(pc.Join("00" + kLobby) == "duplicate", "join: the same number, written with noughts in front");
        Expect(pc.Join(kOther) == "busy", "join: in another lobby");
        pc.state = "ingame";
        Expect(pc.Join(kLobby) == "in_match" && pc.Join(kOther) == "in_match", "join: in a match");
        pc.in.clear(), pc.state = "menu", pc.local = "match", pc.match = "9-1";
        Expect(pc.Join(kLobby) == "in_match", "join: a local match counts");
        pc.local = "menu", pc.match.clear();
        Expect(pc.Join(kLobby) == "ok", "join: and once it is over it does not");
        Expect(pc.mails == 0, "join: nobody is replied to");
        Expect(!Has(pc.logged, kLobby) && !Has(pc.logged, kBen), "join: no id in the log");
    }
    {
        Pc pc(dir + L"\\closed");
        pc.up = false;
        pc.Run(1000);
        Expect(pc.Join(kLobby) == "ok" && pc.starts == 1 && pc.State() == "starting", "closed: the game is started");
        Expect(pc.Join(kLobby) == "duplicate" && pc.Join(kOther) == "busy" && pc.starts == 1, "closed: the same is under way, another has to wait");
        Expect(pc.Send("local.start", kStart) == "busy", "closed: no local match meanwhile");
        pc.Run(60000);
        pc.up = true;
        pc.Run(3000);
        Expect(pc.State() == "joined" && pc.in == kLobby && pc.Calls("lobby.join") == 1, "closed: and joins once it is up");
    }
    {
        Pc pc(dir + L"\\late");
        pc.up = false;
        pc.Run(1000);
        pc.Join(kLobby);
        pc.Run(301000);
        Expect(pc.State() == "none" && pc.Note() == kNote, "late: given up after five minutes: " + pc.Note());
        pc.up = true;
        pc.Run(3000);
        Expect(pc.calls.empty(), "late: and not joined any more");
        pc.in = kLobby, pc.state = "joined";
        pc.Run(3000);
        Expect(pc.Calls("lobby.leave") == 0, "late: somebody who then joins at the PC stays there");
    }
    {
        Pc pc(dir + L"\\busy");
        pc.up = false;
        pc.Run(1000);
        pc.Send("local.start", kStart);
        Expect(pc.Join(kLobby) == "busy", "busy: a local match is being started");
    }
    {
        Pc pc(dir + L"\\old");
        pc.hasLobbies = false;
        pc.Run(1500);
        Expect(pc.Join(kLobby) == "no_lobby", "old: a game without lobbies");
    }
}

void TestRate(const std::wstring& dir) {
    Pc pc(dir + L"\\rate");
    pc.Run(1000);
    auto again = [&](int ms) {
        pc.Send("lobby.leave", "");
        pc.Run(ms);
        return pc.Join(kLobby);
    };
    Expect(pc.Join(kLobby) == "ok", "rate: one");
    Expect(again(1000) == "rate" && again(1000) == "rate", "rate: one in five seconds");
    Expect(again(3000) == "ok", "rate: a refused one does not count");
    for (int i = 3; i <= 6; ++i) Expect(again(5000) == "ok", "rate: number " + std::to_string(i));
    Expect(again(5000) == "rate" && again(60000) == "rate", "rate: six in ten minutes");
    Expect(again(600000) == "ok", "rate: then again");
}

void TestFailed(const std::wstring& dir) {
    Pc pc(dir + L"\\failed");
    pc.open.clear();
    pc.Run(1000);
    Expect(pc.Join(kLobby) == "ok", "failed: taken");
    pc.Run(2000);
    Expect(pc.State() == "none" && pc.Note() == kNote && pc.state == "menu", "failed: back at the menu, and said: " + pc.Note());
    pc.Run(5000);
    Expect(pc.Calls("lobby.join") == 1, "failed: not tried again by itself");
    pc.open[kLobby] = kBen;
    Expect(pc.Join(kLobby) == "ok", "failed: the player may");
    pc.Run(6000);
    Expect(pc.State() == "joined" && pc.Note().empty(), "failed: and then it works, with the note gone");
    pc.Send("lobby.leave", "");
    pc.Run(1500);

    pc.refuse = "refused";
    Expect(pc.Join(kLobby) == "ok", "refused: the game turns it down");
    pc.Run(32000);
    Expect(pc.State() == "none" && pc.Note() == kNote, "refused: given up after half a minute");
    pc.refuse.clear();

    for (const char* error : {"wrong_menu", "timeout"}) {
        pc.slow = true;
        Expect(pc.Join(kLobby) == "ok", std::string("failed: asked: ") + error);
        pc.Run(1000);
        pc.joining.clear(), pc.pending = false, pc.error = error;
        pc.Run(1500);
        Expect(pc.State() == "none" && pc.Note() == kNote, std::string("failed: ") + error);
        pc.Run(6000);
    }
}

void TestStranger(const std::wstring& dir) {
    {
        Pc pc(dir + L"\\stranger");
        pc.open[kLobby] = kStranger;
        pc.Run(1000);
        pc.Join(kLobby);
        pc.Run(1500);
        Expect(pc.in.empty() && pc.Calls("lobby.leave") == 1, "stranger: the lobby is left");
        bool shown = false;
        for (const std::string& m : pc.out) shown = shown || S(P(m), "state") == "joined";
        Expect(!shown, "stranger: never shown as a lobby one is in");
        Expect(pc.State() == "none" && pc.Note() == kNote, "stranger: and said: " + pc.Note());
        Expect(!Has(pc.logged, kLobby) && !Has(pc.logged, kStranger) && Has(pc.logged, "no Steam friend"), "stranger: logged without an id");
    }
    {   // the game takes its time
        Pc pc(dir + L"\\slow");
        pc.open[kLobby] = kStranger;
        pc.Run(1000);
        pc.slow = true;
        pc.Join(kLobby);
        pc.Run(3000);
        Expect(pc.State() == "starting" && pc.Calls("lobby.leave") == 0, "slow: the join is waited for");
        pc.Done();
        pc.refuse = "busy";
        pc.Run(3000);
        Expect(pc.in == kLobby && pc.State() == "starting" && pc.Calls("lobby.leave") > 1, "slow: leaving is asked for until it is done");
        pc.refuse.clear();
        pc.Run(1500);
        Expect(pc.in.empty() && pc.State() == "none" && pc.Note() == kNote, "slow: then it is left");
    }
    {   // the game is in another lobby than the link named: the check is for that one
        for (const bool friendly : {false, true}) {
            Pc pc(dir + L"\\elsewhere");
            pc.open[kWrapped] = friendly ? kBen : kStranger;
            pc.leads = kWrapped;
            pc.Run(1000);
            Expect(pc.Join(kLobby) == "ok", "elsewhere: taken");
            pc.Run(3000);
            if (friendly) Expect(pc.in == kWrapped && pc.State() == "joined", "elsewhere: a friend's, and it stays");
            else Expect(pc.in.empty() && pc.State() == "none" && pc.Note() == kNote, "elsewhere: a stranger's, and it is left");
        }
    }
    for (const char* list : {"[]", R"({"friends":{}})", "fail"}) {   // Steam is not ready
        Pc pc(dir + L"\\unknown");
        const std::string were = pc.friends;
        pc.open[kLobby] = kStranger;
        if (std::string(list) == "fail") pc.friendsFail = true;
        else pc.friends = list;
        pc.Run(1000);
        pc.Join(kLobby);
        pc.Run(50000);
        Expect(pc.State() == "joined" && pc.Calls("lobby.leave") == 0, std::string("unknown: waited for: ") + list);
        pc.Run(15000);
        Expect(pc.in.empty() && pc.State() == "none" && pc.Note() == kQuiet, std::string("unknown: but not for ever: ") + list);
        Expect(!Has(pc.logged, kLobby) && Has(pc.logged, "does not say"), std::string("unknown: logged without an id: ") + list);
        pc.friends = were, pc.friendsFail = false;
        pc.open[kOther] = kBen;
        Expect(pc.Join(kOther) == "ok", std::string("unknown: and again: ") + list);
        pc.Run(90000);
        Expect(pc.in == kOther && pc.State() == "joined", std::string("unknown: a friend's is no such case: ") + list);
    }
    for (const bool friendly : {false, true}) {   // Steam answers in time
        Pc pc(dir + L"\\soon");
        const std::string were = pc.friends;
        pc.open[kLobby] = friendly ? kBen : kStranger;
        pc.friends = "[]";
        pc.Run(1000);
        pc.Join(kLobby);
        pc.Run(30000);
        pc.friends = were;
        pc.Run(1500);
        if (friendly) pc.Run(60000);
        Expect(friendly ? pc.State() == "joined" : pc.in.empty() && pc.Note() == kNote, "soon: read again until it does");
    }
    {   // the player thinks better of it while the game is on its way in
        Pc pc(dir + L"\\cancel");
        pc.open[kLobby] = kStranger;
        pc.Run(1000);
        pc.slow = true;
        pc.Join(kLobby);
        pc.Run(1000);
        Expect(pc.Send("lobby.leave", "") == "ok" && pc.State() == "none" && pc.Note().empty(), "cancel: ended, and nothing went wrong");
        pc.Run(60000);
        pc.open[kOther] = kBen;
        Expect(pc.Join(kOther) == "busy", "cancel: another link waits until the game is done with the first");
        pc.slow = false;
        pc.Done();
        pc.Run(1500);
        Expect(pc.in.empty() && pc.State() == "none", "cancel: a game that turns up there all the same is taken out");
        pc.Run(40000);
        pc.in = kLobby, pc.state = "joined";
        pc.Run(3000);
        Expect(pc.in == kLobby, "cancel: later it is the player's own business");
    }
    {   // a lobby joined at the PC itself is none of this
        Pc pc(dir + L"\\own");
        pc.open[kLobby] = kStranger;
        pc.in = kLobby, pc.state = "joined";
        pc.Run(5000);
        Expect(pc.in == kLobby && pc.Join(kLobby) == "duplicate", "own: joined at the PC");
        pc.Run(5000);
        Expect(pc.in == kLobby, "own: stays");
    }
}

std::string Cards(const std::string& card, int n = 1, int pick = 0, const std::string& out = "") {
    std::string s = "\"cards\":[";
    for (int i = 0; i < n; ++i) s += (i ? "," : "") + card;
    return s + "],\"pick\":" + std::to_string(pick) + ",\"out\":[" + out + "]";
}
const std::string kCard = R"({"map":"hills.1","mode":"crates","worms":4,"opponents":0})", kSurprise = R"({"map":"","mode":"","worms":8,"opponents":3})";

void TestDeal(const std::wstring& dir) {
    Pc pc(dir + L"\\deal");
    Expect(ph::Social::Handles("table.deal") && ph::Social::Handles("lobby.join"), "deal: both are this class's");
    pc.up = false;
    pc.Run(500);
    Expect(pc.Send("table.deal", Cards(kCard)) == "no_game" && pc.Send("table.deal", Cards(kSurprise)) == "no_game", "deal: nothing known yet");
    Expect(pc.Send("table.deal", Cards("", 0, -1, "4")) == "ok" && pc.news.size() == 1 && pc.news[0].cards.empty() && pc.news[0].out == std::vector<int>{4},
           "deal: no cards need no maps");
    pc.up = true;
    pc.Run(1500);
    pc.news.clear(), pc.events.clear();
    Expect(pc.Send("table.deal", "\"cards\":[" + kCard + "," + kSurprise + R"(],"pick":1,"out":[4,9])") == "ok", "deal: taken");
    Expect(pc.events == std::vector<std::string>({"deal", "ack"}), "deal: told before its ack");
    const ph::TableNews n = pc.news.empty() ? ph::TableNews{} : pc.news.back();
    Expect(n.cards.size() == 2 && n.cards[0].map == "Green hills" && n.cards[0].mode == "Crate rush" && n.cards[0].worms == 4 && n.cards[0].opponents == 0 &&
               n.cards[1].map.empty() && n.cards[1].mode.empty() && n.cards[1].worms == 8 && n.cards[1].opponents == 3 && n.pick == 1 && n.out == std::vector<int>({4, 9}),
           "deal: with the PC's titles, and who sits out");
    const size_t told = pc.news.size();
    Expect(pc.Send("table.deal", Cards(R"({"map":"nameless","mode":"","worms":4,"opponents":0})")) == "bad_map", "deal: a map that was not offered");
    Expect(pc.Send("table.deal", Cards(R"({"map":"Green hills","mode":"","worms":4,"opponents":0})")) == "bad_map", "deal: nor by its title");
    Expect(pc.Send("table.deal", Cards(R"({"map":"","mode":"hills.1","worms":4,"opponents":0})")) == "bad_mode", "deal: nor a mode");
    const std::string rest = "\"pick\":-1,\"out\":[]";
    for (const std::string& bad : std::vector<std::string>{
             Cards(kCard, 4), Cards(kCard, 1, 1), Cards(kCard, 1, -2), Cards(kCard, 0, 0), Cards(kCard, 1, 0, "0"), Cards(kCard, 1, 0, "1.5"), Cards(kCard, 1, 0, "\"4\""),
             Cards(kCard, 1, 0, "1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1"), rest, "\"cards\":{}," + rest, "\"cards\":[7]," + rest, "\"cards\":[" + kCard + "],\"out\":[]",
             "\"cards\":[" + kCard + "],\"pick\":0", "\"cards\":[" + kCard + "],\"pick\":\"0\",\"out\":[]", Cards(R"({"mode":"","worms":4,"opponents":0})"),
             Cards(R"({"map":"","worms":4,"opponents":0})"), Cards(R"({"map":7,"mode":"","worms":4,"opponents":0})"), Cards(R"({"map":"","mode":"","worms":0,"opponents":0})"),
             Cards(R"({"map":"","mode":"","worms":9,"opponents":0})"), Cards(R"({"map":"","mode":"","worms":2.5,"opponents":0})"),
             Cards(R"({"map":"","mode":"","worms":4,"opponents":4})"), Cards(R"({"map":"","mode":"","worms":4,"opponents":-1})"), Cards(R"({"map":"","mode":"","worms":4})")})
        Expect(pc.Send("table.deal", bad) == "bad_request", "deal: refused: " + bad);
    Expect(pc.news.size() == told && pc.calls.empty(), "deal: none of them told, and the game never asked");
    for (int i = 0; i < 20; ++i) pc.Send("table.deal", Cards(kCard));
    Expect(pc.news.size() == told + 20, "deal: as often as one likes");
    pc.open.clear();
    pc.Join(kLobby);
    pc.Run(1500);
    pc.Send("table.deal", Cards(kCard));
    Expect(pc.Note() == kNote, "deal: leaves the lobby's note alone");

    // What a start is for.
    pc.events.clear();
    Expect(pc.Send("local.start", R"("opponents":2,"skill":1,"worms":3,"mode":"crates","map":"")") == "ok" && pc.events == std::vector<std::string>({"match", "players", "ack"}),
           "start: told just before who plays");
    const ph::TableNews m = pc.news.back();
    Expect(m.kind == ph::TableNews::Kind::Match && m.cards.size() == 1 && m.cards[0].map.empty() && m.cards[0].mode == "Crate rush" && m.cards[0].worms == 3 && m.cards[0].opponents == 2,
           "start: with its titles");
    const size_t before = pc.news.size();
    Expect(pc.Send("local.start", kStart) == "busy" && pc.news.size() == before, "start: one that is refused is not told");
}

void TestKept(const std::wstring& dir) {
    const std::wstring at = dir + L"\\kept", file = at + L"\\options.json";
    Pc pc(at);
    Expect(!L::FileExists(file), "kept: nothing yet");
    pc.Run(1500);
    std::string text;
    Expect(L::ReadAll(file, &text) && Has(text, "Green hills") && S(P(text), "type") == "local.options", "kept: the message as last built");
    // A helper that starts in the middle of a match, where the game has none to tell.
    pc.local = "match", pc.match = "9-1";
    pc.options = R"({"v":1,"ready":false,"code":"in_match","modes":[],"left":[],"maps":[],"wormsMax":8,"wormsTotal":16,"peopleMax":4})";
    pc.Start();
    pc.Run(1500);
    pc.news.clear();
    Expect(pc.Send("table.deal", Cards(kCard)) == "ok" && !pc.news.empty() && pc.news.back().cards[0].map == "Green hills", "kept: in the middle of a match");
    pc.up = false;
    pc.Start();
    Expect(pc.Send("table.deal", Cards(kCard)) == "ok", "kept: with the game closed");
    pc.social->OnPhone(R"({"type":"sync"})");
    Expect(pc.Last("local.options").Get("maps") != nullptr, "kept: and the phone is told them");
    // At the menu, but not ready: what is known stays.
    pc.up = true, pc.local = "menu", pc.match.clear();
    pc.Run(1500);
    Expect(pc.Send("table.deal", Cards(kCard)) == "ok", "kept: a game that is not ready takes none away");
    L::ReadAll(file, &text);
    Expect(Has(text, "Green hills"), "kept: nor from the file");
    pc.options = R"({"v":1,"ready":true,"code":"","modes":[],"left":[],"maps":[{"id":"new","title":"New one"}],"wormsMax":8,"wormsTotal":16})";
    pc.Run(21000);
    L::ReadAll(file, &text);
    Expect(Has(text, "New one") && !Has(text, "hills") && pc.Send("table.deal", Cards(kCard)) == "bad_map", "kept: what is installed now counts");

    pc.social->Forget();
    Expect(!L::FileExists(file), "kept: gone with the phone");
    pc.Run(21000);
    Expect(L::FileExists(file), "kept: and there again for the next");
    ph::ForgetFriendsOffline(at);
    Expect(!L::FileExists(file), "kept: forgotten with no helper running too");

    // No file: what the game says in a match does.
    pc.local = "match", pc.match = "9-2", pc.options = kOptions;
    pc.Start();
    pc.Run(1500);
    Expect(pc.Send("table.deal", Cards(kCard)) == "ok", "kept: read in a match when the game tells");
    pc.up = false;
    for (const std::string& bad : std::vector<std::string>{"", "{", "[]", R"({"modes":7,"maps":"x"})", R"({"modes":[],"maps":[{"id":7,"title":"x"},{"id":"a"}]})",
                                                           R"({"modes":[],"maps":[{"id":"hills.1","title":"x"}],"pad":")" + std::string(256u << 10, 'x') + "\"}"}) {
        L::WriteAtomic(file, bad);
        pc.Start();
        Expect(pc.Send("table.deal", Cards(kCard)) == "no_game", "kept: a broken file is none: " + bad.substr(0, 40));
    }
    L::WriteAtomic(file, R"({"modes":[],"maps":[{"id":"hills.1","title":"\u202eBad\u0007 one"}],"wormsMax":4})");
    pc.Start();
    pc.news.clear();
    Expect(pc.Send("table.deal", Cards(R"({"map":"hills.1","mode":"","worms":4,"opponents":0})")) == "ok" && !pc.news.empty() && pc.news.back().cards[0].map == "Bad one",
           "kept: read as carefully as the game");
}

// A guest's phone is heard by its own Brain alone, never by Social (helper.cpp, OnApp).
struct NoGame : ph::GameApi {
    Status State(json::Value*) override { return Status::Unreachable; }
    Status Options(const std::string&, json::Value*) override { return Status::Unreachable; }
    Status Terrain(const std::string&, long long, json::Value*) override { return Status::Unreachable; }
    Status Weapons(const std::string&, json::Value*) override { return Status::Unreachable; }
    Command Order(const std::string&, const std::string&, const std::string&, const std::string&, const std::string&, bool, const std::string&,
                  const std::string&) override {
        return {};
    }
    Command Answer(const std::string&, int) override { return {}; }
};
void TestGuest() {
    NoGame game;
    ph::Puzzles pack;
    std::vector<std::string> out;
    ph::Brain guest(game, pack, [&](const std::string& m) { out.push_back(m); }, [] { return uint64_t{1000}; }, true);
    for (const std::string& m : {R"({"type":"lobby.join","id":"a","lobby":")" + kLobby + "\"}", R"({"type":"table.deal","id":"b",)" + Cards(kCard) + "}"}) {
        out.clear();
        guest.OnPhone(m);
        Expect(out.size() == 1 && S(P(out[0]), "code") == "not_allowed" && !B(P(out[0]), "ok"), "guest: not allowed: " + m.substr(0, 24));
    }
}
}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t base[MAX_PATH];
    GetTempPathW(MAX_PATH, base);
    const std::wstring dir = std::wstring(base) + L"melange-link-test-" + std::to_wstring(GetCurrentProcessId());
    L::MakeDirs(dir);
    TestDecimal();
    TestLink(dir);
    TestJoin(dir);
    TestRate(dir);
    TestFailed(dir);
    TestStranger(dir);
    TestDeal(dir);
    TestKept(dir);
    TestGuest();
    printf("launcher_social_link_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
