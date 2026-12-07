#include "oasis/rpc/level_test_teams.h"

#include "rules/teams_plan.h"

namespace melange::oasis::testteams {

bool Ask::wantsTeamsFeature() const {
    for (uint8_t w : worms)
        if (w) return true;
    return spawns == "safe" || slots == 32 || n > 4;
}

namespace {
bool Bad(std::string* err, const char* why) {
    *err = why;
    return false;
}
}  // namespace

bool Parse(const json::Value& p, bool online, Ask* out, std::string* err, bool w32Ready, bool t8Ready) {
    Ask a;
    if (const json::Value* sl = p.Get("slots"); sl && !sl->IsNull()) {
        if (!sl->IsNumber() || (sl->number != 16 && sl->number != 32)) return Bad(err, "slots: 16 (the default) or 32 (up to four teams of 8)");
        if (sl->number == 32 && !w32Ready) return Bad(err, "slots 32: this machine can't hold 32 worms (the 32-worm storage layer is not ready here)");
        a.slots = static_cast<int>(sl->number);
    }
    const int cap = a.slots == 32 ? teams::kMaxSlots : teams::kMaxTotal;
    if (const json::Value* s = p.Get("spawns"); s && !s->IsNull()) {
        if (!s->IsString() || (s->string != "safe" && s->string != "engine")) return Bad(err, "spawns: \"safe\" (the solver makes every spawn valid) or \"engine\" (the game's own, the default)");
        a.spawns = s->string;
    }
    if (const json::Value* d = p.Get("spawnsDebug"); d && !d->IsNull()) {
        if (online) return Bad(err, "spawnsDebug is for offline Tests only");
        if (!d->IsObject()) return Bad(err, "spawnsDebug: {skipPass1: [slot, ...]}");
        for (const auto& [k, v] : d->members) {
            if (k != "skipPass1") return Bad(err, "spawnsDebug: only skipPass1 is known");
            if (!v.IsArray() || v.items.size() > static_cast<size_t>(cap))
                return Bad(err, cap == 32 ? "spawnsDebug.skipPass1: an array of up to 32 worm slots (0-31)" : "spawnsDebug.skipPass1: an array of up to 16 worm slots (0-15)");
            for (const json::Value& e : v.items) {
                if (!e.IsNumber() || e.number < 0 || e.number >= cap || e.number != static_cast<int>(e.number))
                    return Bad(err, cap == 32 ? "spawnsDebug.skipPass1: worm slots are whole numbers from 0 to 31" : "spawnsDebug.skipPass1: worm slots are whole numbers from 0 to 15");
                a.skipPass1 |= 1u << static_cast<int>(e.number);
            }
        }
        if (a.skipPass1 && a.spawns != "safe") return Bad(err, "spawnsDebug.skipPass1 needs spawns: \"safe\" (pass 1 only runs then)");
    }
    const json::Value* t = p.Get("teams");
    if (t && !t->IsNull()) {
        if (!t->IsArray() || t->items.size() < 2 || t->items.size() > teams::kMaxTeams)
            return Bad(err, "teams: an array of 2 to 8 teams, each {human: true|false, worms?: 1-8}");
        if (t->items.size() > 4 && !t8Ready) return Bad(err, "teams: this machine can't hold more than 4 teams (the 8-team layer is not ready here)");
        a.hasTeams = true;
        a.n = static_cast<int>(t->items.size());
        for (size_t i = 0; i < t->items.size(); ++i) {
            const json::Value& e = t->items[i];
            if (!e.IsObject()) return Bad(err, "teams: each team is an object {human, worms}");
            bool human = true;
            if (const json::Value* h = e.Get("human"); h && !h->IsNull()) {
                if (!h->IsBool()) return Bad(err, "teams: human is true or false");
                human = h->boolean;
            }
            a.humans += human;
            if (i == 1 && !human) a.secondIsComputer = true;
            if (const json::Value* w = e.Get("worms"); w && !w->IsNull()) {
                if (!w->IsNumber() || w->number < 1 || w->number > teams::kMaxPerTeam || w->number != static_cast<int>(w->number))
                    return Bad(err, a.slots == 32 ? "teams: worms is a whole number from 1 to 8 (at most 32 worms in all)" : "teams: worms is a whole number from 1 to 8 (at most 16 worms in all)");
                a.worms[i] = static_cast<uint8_t>(w->number);
            }
        }
        const bool allHuman = a.humans == a.n;
        if (!allHuman && !(a.n == 2 && a.humans == 1 && a.secondIsComputer))
            return Bad(err, "teams: the Quick Game starts 2-8 human teams, or a human team then a computer team");
    }
    *out = a;
    return true;
}

}  // namespace melange::oasis::testteams
