// Offline self-test of the seat takeover's game-free part (teams/takeover/logic.h): the order texts, the orders of a match,
// the agreement on a dead player's turn, and the cpu state's moves (teams/cpu/state.h).
#include <cstdio>
#include <string>

#include "teams/cpu/state.h"
#include "teams/takeover/logic.h"

namespace {
using namespace melange::teams::takeover;
namespace cpu = melange::teams::cpu;

int g_checks = 0, g_failed = 0;
void Check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s\n", what);
}

Order DropOf(uint32_t epoch, const char* key, const char* to, int level = 3) {
    Order o;
    o.epoch = epoch, o.key = key, o.to = to, o.level = level;
    return o;
}
Order AfkOf(uint32_t epoch, int team, int level = 3) {
    Order o;
    o.kind = Order::Kind::Afk;
    o.epoch = epoch, o.team = team, o.level = level;
    return o;
}

void TestText() {
    Order o;
    Check(Decode(Encode(DropOf(7, "ST:dbba1", "ST:dbba0", 5)), &o) && o == DropOf(7, "ST:dbba1", "ST:dbba0", 5), "text: a drop round-trips");
    Check(Decode(Encode(AfkOf(8, 2)), &o) && o == AfkOf(8, 2), "text: an afk round-trips");
    for (const char* bad : {"", "1", "2;1;drop;a;b;3", "1;0;drop;a;b;3", "1;1;drop;a;a;3", "1;1;drop;a;b;7", "1;1;drop;a;b;3;", "1;1;drop;;b;3", "1;1;drop;a b;c;3",
                            "1;1;afk;8;3", "1;1;afk;-1;3", "1;1;afk;1;0", "1;1;afk;1x;3", "1;1;gone;1;3", "1;x;afk;1;3"})
        Check(!Decode(bad, &o), bad);
    Report r, q;
    r.turn = 9, r.st = Standing::Hold, r.lead = 5000, r.clock = 4980, r.host = "ST:dbba0", r.decided = 4;
    Check(Decode(Encode(r), &q) && q.turn == 9 && q.st == Standing::Hold && q.lead == 5000 && q.clock == 4980 && q.host == "ST:dbba0" && q.decided == 4,
          "text: a report round-trips");
    Check(!Decode("S;1;9;3;1;1;h;0", &q) && !Decode("S;1;9;1;1;1;h", &q), "text: bad reports");
    Decision d, e;
    d.turn = 9, d.at = 12340, d.key = "ST:a", d.to = "ST:b", d.level = 4;
    Check(Decode(Encode(d), &e) && e.turn == 9 && e.at == 12340 && e.key == "ST:a" && e.to == "ST:b" && e.level == 4, "text: a decision round-trips");
    Check(!Decode(Encode(d), &q) && !Decode(Encode(r), &e) && !Decode(Encode(d), &o), "text: one kind is not another");
}

void TestOrders() {
    Orders s;
    Check(s.Note(DropOf(1, "C", "A")) && s.WaitsDrop("C") && !s.WaitsDrop("B") && s.Last() == 1, "orders: waits for the turn's end");
    Check(!s.Note(DropOf(1, "C", "A")), "orders: an epoch counts once");
    Check(!s.Note(DropOf(1, "B", "A")), "orders: whatever it says");
    Check(s.Note(AfkOf(2, 1)) && s.WaitsAfk(1), "orders: a second order in the same turn");
    s.Reclaim(3);
    s.Reclaim(3);
    Check(s.WaitsBack(3) && !s.WaitsBack(1), "orders: a reclaim waits too");
    Orders::Due d = s.TurnEnded();
    Check(d.orders.size() == 2 && d.orders[0].key == "C" && d.orders[1].team == 1 && d.back.size() == 1, "orders: all due at the turn's end, in order");
    d = s.TurnEnded();
    Check(d.orders.empty() && d.back.empty() && !s.WaitsDrop("C") && s.Last() == 2, "orders: once; the epoch stays");
    // After a host migration the new host counts on from what the match has seen.
    Check(!s.Note(DropOf(2, "A", "B")) && s.Note(DropOf(s.Last() + 1, "A", "B")), "orders: the new host's epoch");
}

Report Hold(uint32_t turn, uint32_t lead, uint32_t clock, const char* host = "A") {
    Report r;
    r.turn = turn, r.st = Standing::Hold, r.lead = lead, r.clock = clock, r.host = host;
    return r;
}

void TestDecide() {
    const std::vector<std::string> ab{"B"}, abd{"B", "D"};
    const Report mine = Hold(5, 10000, 8000);
    std::map<std::string, Heard> h;
    Check(Decide("A", mine, h, ab, 100, 0).what == Verdict::Wait, "decide: nobody reported");
    h["B"] = {Hold(5, 9500, 7980), 100};
    Verdict v = Decide("A", mine, h, ab, 200, 0);
    Check(v.what == Verdict::End && v.at == 9500 && !v.late && !v.missing, "decide: the earliest lead");
    Check(Decide("A", mine, h, abd, 200, 0).what == Verdict::Wait, "decide: a third machine has not reported");
    h["D"] = {Hold(5, 9700, 7990), 150};
    Check(Decide("A", mine, h, abd, 200, 0).at == 9500, "decide: three machines");
    Check(Decide("A", mine, h, abd, 100 + kFreshMs + 1, 0).what == Verdict::Wait, "decide: an old report does not count");
    Check(Decide("A", mine, {}, {}, 200, 0).at == 10000, "decide: no other machine is left");

    // only the host, and only when everyone names the same one
    Check(Decide("B", mine, h, {"A"}, 200, 0).what == Verdict::Wait, "decide: not the host");
    h = {{"B", {Hold(5, 9500, 7980, "C"), 100}}};
    Check(Decide("A", mine, h, ab, 200, 0).what == Verdict::Wait, "decide: the other machine still names the host who left");
    Check(Decide("A", Hold(5, 10000, 8000, "C"), h, ab, 200, 0).what == Verdict::Wait, "decide: this one does");

    // detection skew: B has not noticed yet (it stands still all the same: no time sync comes)
    Report live;
    live.turn = 5, live.host = "A";
    h = {{"B", {live, 100}}};
    Check(Decide("A", mine, h, ab, 200, 5000).what == Verdict::Wait, "decide: waits for a machine that has not noticed");
    v = Decide("A", mine, h, ab, 200, kGiveUpMs);
    Check(v.what == Verdict::End && v.missing && v.at == 10000, "decide: not for ever");
    live.turn = 4;
    h = {{"B", {live, 100}}};
    Check(Decide("A", mine, h, ab, 200, 0).what == Verdict::Wait, "decide: waits for a machine that is a turn behind");

    // the drop straddles the turn's end
    Report nat;
    nat.turn = 5, nat.st = Standing::Natural, nat.host = "A";
    h = {{"B", {nat, 100}}};
    Check(Decide("A", mine, h, ab, 200, 0).what == Verdict::Natural, "decide: another machine knows the turn was finished");
    Check(Decide("B", mine, h = {{"A", {nat, 100}}}, {"A"}, 200, 0).what == Verdict::Natural, "decide: not only the host finds that");
    Report next;
    next.turn = 6, next.host = "A";
    h = {{"B", {next, 100}}};
    Check(Decide("A", mine, h, ab, 200, 0).what == Verdict::Natural, "decide: another machine is past the turn");
    next.decided = 5;
    Check(Decide("B", mine, h = {{"A", {next, 100}}}, {"A"}, 200, 0).what == Verdict::Wait, "decide: past it by a decision, which is on its way");
    next.decided = 3;
    Check(Decide("B", mine, h = {{"A", {next, 100}}}, {"A"}, 200, 0).what == Verdict::Natural, "decide: an older decision does not matter");

    // leads further apart than a machine keeps behind its lead
    h = {{"B", {Hold(5, 7000, 5000), 100}}};
    v = Decide("A", mine, h, ab, 200, 0);
    Check(v.what == Verdict::End && v.late && v.at == 8000, "decide: never before a machine's clock");

    // the start of the turn: no time sync yet, so the lead is the clock
    h = {{"B", {Hold(5, 8000, 8000), 100}}};
    v = Decide("A", Hold(5, 8000, 8000), h, ab, 200, 0);
    Check(v.what == Verdict::End && v.at == 8000 && !v.late, "decide: at the turn's start");
}

// A whole match's drop on two machines with the state the sim has.
void TestSeats() {
    cpu::State s;
    for (int i = 0; i < 4; ++i) s.t[i].plays = true;
    s.t[0].owner = s.t[0].player = "A";
    s.t[1].owner = s.t[1].player = "B";
    s.t[2].owner = s.t[2].player = "C";
    s.t[3].owner = s.t[3].player = "C";
    s.t[3].roster = true, s.t[3].level = 5, s.t[3].persona = "p", s.t[3].seed = 77;
    s.Take(2, 3, "", 0, "A");
    Check(s.t[2].taken && s.t[2].level == 3 && s.t[2].player == "A" && s.t[2].owner == "C", "seats: a dropped person's seat");
    s.Move(3, "A");
    Check(s.t[3].roster && !s.t[3].taken && s.t[3].level == 5 && s.t[3].persona == "p" && s.t[3].seed == 77 && s.t[3].player == "A" && s.t[3].owner == "A",
          "seats: a dropped player's AI team stays as it was");
    s.Move(1, "A");
    Check(s.t[1].player == "B", "seats: a person's seat is taken, never just moved");
    s.Move(2, "B");
    Check(s.t[2].taken && s.t[2].level == 3 && s.t[2].player == "B" && s.t[2].owner == "C", "seats: the successor left too");
    s.t[0].idleTurns = 2;
    s.Take(0, 3, "", 0, "A");
    Check(s.t[0].taken && s.t[0].player == s.t[0].owner && s.t[0].idleTurns == 0, "seats: afk stays on its machine");
    s.GiveBack(0);
    Check(!s.t[0].taken && s.t[0].player == "A" && s.t[0].level == 0, "seats: and comes back");
}
}  // namespace

int main() {
    TestText();
    TestOrders();
    TestDecide();
    TestSeats();
    std::printf("takeover_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
