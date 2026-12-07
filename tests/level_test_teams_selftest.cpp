// Offline self-test of level.test's teams / spawns / spawnsDebug parameters (src/oasis/rpc/level_test_teams.*).
#include <cstdio>
#include <string>

#include "oasis/rpc/level_test_teams.h"

namespace tt = melange::oasis::testteams;
namespace json = melange::json;

namespace {
int g_fail = 0, g_pass = 0;
void Expect(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}

bool Run(const char* text, bool online, tt::Ask* a, std::string* err) {
    json::Value v;
    json::Error e;
    if (!json::Parse(text, &v, &e)) {
        printf("BAD TEST JSON %s\n", text);
        ++g_fail;
        return false;
    }
    return tt::Parse(v, online, a, err);
}

void Ok(const char* text, bool online = false) {
    tt::Ask a;
    std::string err;
    Expect(Run(text, online, &a, &err), std::string("accepted: ") + text + " (" + err + ")");
}

void Bad(const char* text, const char* needle, bool online = false) {
    tt::Ask a;
    std::string err;
    const bool ok = Run(text, online, &a, &err);
    Expect(!ok && err.find(needle) != std::string::npos, std::string("refused with '") + needle + "': " + text + " (got '" + err + "')");
}
}  // namespace

int main() {
    {
        tt::Ask a;
        std::string err;
        Expect(Run("{}", false, &a, &err) && !a.hasTeams && !a.wantsTeamsFeature() && a.spawns.empty(), "no params: nothing asked");
        Expect(Run(R"({"teams":[{"human":true,"worms":8},{"human":true,"worms":8}],"spawns":"safe"})", false, &a, &err), "2x8 safe");
        Expect(a.hasTeams && a.n == 2 && a.worms[0] == 8 && a.worms[1] == 8 && a.worms[2] == 0 && a.spawns == "safe" && a.wantsTeamsFeature(), "2x8 values");
        Expect(Run(R"({"teams":[{"human":true,"worms":1},{"human":true,"worms":5},{"human":true,"worms":7},{"human":true}]})", false, &a, &err), "4 teams");
        Expect(a.n == 4 && a.worms[0] == 1 && a.worms[1] == 5 && a.worms[2] == 7 && a.worms[3] == 0 && a.spawns.empty(), "4 teams values");
        // a sum over 16 is not refused: teams::Plan cuts it (8/8/8 -> 6/5/5), logged
        Expect(Run(R"({"teams":[{"worms":8},{"worms":8},{"worms":8}]})", false, &a, &err) && a.n == 3, "8/8/8 accepted (clamped by teams::Plan)");
        Expect(Run(R"({"teams":[{"human":true},{"human":false,"worms":3}]})", false, &a, &err) && a.secondIsComputer && a.worms[1] == 3, "human + computer");
        Expect(Run(R"({"spawns":"safe"})", false, &a, &err) && a.wantsTeamsFeature() && !a.hasTeams, "spawns alone wants teams");
        Expect(Run(R"({"spawns":"engine"})", false, &a, &err) && !a.wantsTeamsFeature(), "engine spawns alone is a no-op");
        Expect(Run(R"({"spawns":"safe","spawnsDebug":{"skipPass1":[0,3,15]}})", false, &a, &err) && a.skipPass1 == ((1u << 0) | (1u << 3) | (1u << 15)), "skip mask");
        Expect(Run(R"({"spawns":"safe","spawnsDebug":{"skipPass1":[]}})", false, &a, &err) && a.skipPass1 == 0, "empty skip");
    }
    Ok(R"({"teams":[{"worms":1},{"worms":8}]})");
    Bad(R"({"teams":[{"worms":9},{"worms":1}]})", "1 to 8");
    Bad(R"({"teams":[{"worms":0},{"worms":1}]})", "1 to 8");
    Bad(R"({"teams":[{"worms":-1},{"worms":1}]})", "1 to 8");
    Bad(R"({"teams":[{"worms":2.5},{"worms":1}]})", "1 to 8");
    Bad(R"({"teams":[{"worms":"8"},{"worms":1}]})", "1 to 8");
    Bad(R"({"teams":[{"worms":4}]})", "2 to 8");
    Bad(R"({"teams":[{},{},{},{},{},{},{},{},{}]})", "2 to 8");
    Bad(R"({"teams":"x"})", "2 to 8");
    for (int n = 2; n <= 8; ++n) {
        std::string t = R"({"teams":[{"worms":3})";
        for (int i = 1; i < n; ++i) t += R"(,{"worms":)" + std::to_string(i) + "}";
        tt::Ask a;
        std::string err;
        Expect(Run((t + "]}").c_str(), false, &a, &err) && a.n == n && a.humans == n && a.worms[0] == 3 && a.worms[static_cast<size_t>(n) - 1] == n - 1 &&
                   a.wantsTeamsFeature(),
               std::to_string(n) + " human teams");
        json::Value v;
        json::Error e;
        json::Parse(t + "]}", &v, &e);
        Expect(tt::Parse(v, false, &a, &err, true, false) == (n <= 4), std::to_string(n) + " teams without the 8-team layer: " + err);
    }
    Bad(R"({"teams":[{},{},{},{},{"human":false}]})", "Quick Game starts");
    Bad(R"({"teams":[1,2]})", "object");
    Bad(R"({"teams":[{"human":"yes"},{}]})", "true or false");
    Bad(R"({"teams":[{"human":false},{"human":true}]})", "Quick Game starts");
    Bad(R"({"teams":[{"human":true},{"human":false},{"human":true}]})", "Quick Game starts");
    Bad(R"({"spawns":"fast"})", "spawns:");
    Bad(R"({"spawns":1})", "spawns:");
    Bad(R"({"spawns":"safe","spawnsDebug":{"skipPass1":[1]}})", "offline", true);
    Bad(R"({"spawns":"safe","spawnsDebug":"x"})", "skipPass1");
    Bad(R"({"spawns":"safe","spawnsDebug":{"skipPass1":[16]}})", "0 to 15");
    Bad(R"({"spawns":"safe","spawnsDebug":{"skipPass1":[-1]}})", "0 to 15");
    Bad(R"({"spawns":"safe","spawnsDebug":{"skipPass1":[1.5]}})", "0 to 15");
    Bad(R"({"spawns":"safe","spawnsDebug":{"skipPass1":"1"}})", "array");
    Bad(R"({"spawns":"safe","spawnsDebug":{"other":[1]}})", "only skipPass1");
    Bad(R"({"spawnsDebug":{"skipPass1":[1]}})", "needs spawns");
    Bad(R"({"spawns":"engine","spawnsDebug":{"skipPass1":[1]}})", "needs spawns");
    Ok(R"({"spawns":"safe","spawnsDebug":{"skipPass1":[1]}})");
    // 0.20: slots 16|32
    {
        tt::Ask a;
        std::string err;
        Expect(Run("{}", false, &a, &err) && a.slots == 16, "slots default 16");
        Expect(Run(R"({"slots":16})", false, &a, &err) && a.slots == 16 && !a.wantsTeamsFeature(), "slots 16 is a no-op");
        Expect(Run(R"({"slots":32})", false, &a, &err) && a.slots == 32 && a.wantsTeamsFeature(), "slots 32 wants the teams apply");
        Expect(Run(R"({"slots":32,"teams":[{"worms":8},{"worms":8},{"worms":8},{"worms":8}],"spawns":"safe"})", false, &a, &err) && a.n == 4 && a.worms[3] == 8,
               "4x8 with slots 32");
        Expect(Run(R"({"slots":32,"spawns":"safe","spawnsDebug":{"skipPass1":[0,16,31]}})", false, &a, &err) &&
                   a.skipPass1 == ((1u << 0) | (1u << 16) | (1u << 31)),
               "skip mask over 0..31");
        Expect(!tt::Parse([] { json::Value v; json::Error e; json::Parse(R"({"slots":32})", &v, &e); return v; }(), false, &a, &err, false) &&
                   err.find("can't hold 32 worms") != std::string::npos,
               "slots 32 is refused when w32 is not ready: " + err);
        Expect(tt::Parse([] { json::Value v; json::Error e; json::Parse(R"({"slots":16})", &v, &e); return v; }(), false, &a, &err, false), "slots 16 is fine without w32");
    }
    Bad(R"({"slots":24})", "16 (the default) or 32");
    Bad(R"({"slots":"32"})", "16 (the default) or 32");
    Bad(R"({"slots":0})", "16 (the default) or 32");
    Bad(R"({"slots":32,"spawns":"safe","spawnsDebug":{"skipPass1":[32]}})", "0 to 31");
    Bad(R"({"slots":16,"spawns":"safe","spawnsDebug":{"skipPass1":[16]}})", "0 to 15");
    Ok(R"({"slots":32,"spawns":"safe","spawnsDebug":{"skipPass1":[31]}})");
    printf("level_test_teams_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
