// Offline self-test for src/mods/spice (Thumper's manifest parser and resolver). No game needed.
// Exit code 0 = all passed.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "mods/spice.h"
#include "mods/spice_ai.h"
#include "tools/json_read.h"

using melange::mods::State;
using melange::spice::Dep;
using melange::spice::Error;
using melange::spice::Manifest;
using melange::spice::Parse;
using melange::spice::Resolve;
using melange::spice::Resolved;
using melange::spice::SemverSatisfies;

namespace {
int g_fail = 0, g_pass = 0;

void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}

// ---------------------------------------------------------------------------------------------
// Temp-directory fixtures for Parse(), which reads a real <dir>\spice.json.
// ---------------------------------------------------------------------------------------------
std::wstring g_root;

std::wstring MakeDir(const std::wstring& name) {
    std::wstring dir = g_root + L"\\" + name;
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void WriteFile(const std::wstring& dir, const std::string& content) {
    std::wstring path = dir + L"\\spice.json";
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return;
    fwrite(content.data(), 1, content.size(), f);
    fclose(f);
}

std::wstring Fixture(const char* folder, const std::string& json) {
    std::wstring w(folder, folder + strlen(folder));
    std::wstring dir = MakeDir(w);
    if (!json.empty()) WriteFile(dir, json);
    return dir;
}

// ---------------------------------------------------------------------------------------------
// Semver
// ---------------------------------------------------------------------------------------------
void TestSemver() {
    Expect(SemverSatisfies("1.2.3", ""), "semver: empty range matches anything");
    Expect(SemverSatisfies("1.2.3", "1.2.3"), "semver: exact match");
    Expect(!SemverSatisfies("1.2.4", "1.2.3"), "semver: exact mismatch");
    Expect(SemverSatisfies("1.2.3", ">=1.0.0 <2.0.0"), "semver: range AND, inside");
    Expect(!SemverSatisfies("2.0.0", ">=1.0.0 <2.0.0"), "semver: range AND, at the upper bound");
    Expect(SemverSatisfies("1.9.9", "^1.2.0"), "semver: caret allows minor/patch bump");
    Expect(!SemverSatisfies("2.0.0", "^1.2.0"), "semver: caret blocks a major bump");
    Expect(SemverSatisfies("0.5.9", "^0.5.0"), "semver: caret on 0.x allows patch bump only across minor 0");
    Expect(!SemverSatisfies("0.6.0", "^0.5.0"), "semver: caret on 0.x blocks a minor bump");
    Expect(SemverSatisfies("1.2.9", "~1.2.0"), "semver: tilde allows patch bump");
    Expect(!SemverSatisfies("1.3.0", "~1.2.0"), "semver: tilde blocks a minor bump");
    Expect(!SemverSatisfies("1.0.0-rc.1", ">=1.0.0"), "semver: a prerelease is invisible to a plain range");
    Expect(SemverSatisfies("1.0.0-rc.1", ">=1.0.0-rc.0 <1.0.0"), "semver: a prerelease matches a range that names one");
    Expect(!SemverSatisfies("bad", "1.0.0"), "semver: an unparsable version never satisfies");
}

// ---------------------------------------------------------------------------------------------
// Parse()
// ---------------------------------------------------------------------------------------------
// "meshes": shape, kind, the 64 limit, and that every bank lies under the mod's assets root (so it is content-hashed).
void TestMeshes() {
    int n = 0;
    auto parse = [&](const std::string& kind, const std::string& assets, const std::string& meshes, Manifest* m, std::vector<Error>* errs) {
        const std::string folder = "mesh-mod" + std::to_string(++n);  // the id must equal the folder name
        const std::string json = std::string(R"({"spiceVersion": 1, "id": ")") + folder + R"(", "version": "1.0.0", "name": "M",
            "melange": {"range": ">=0.1.0"}, "kind": ")" + kind + R"(", "entry": {})" + assets + R"(, "meshes": )" + meshes + "}";
        return Parse(Fixture(folder.c_str(), json), m, errs);
    };
    auto fails = [&](const std::string& kind, const std::string& assets, const std::string& meshes, const char* field) {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = parse(kind, assets, meshes, &m, &errs);
        return !ok && !errs.empty() && errs[0].field == field;
    };
    {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = parse("content", "",
                              R"([{"file": "assets/meshes/mesh-mod.A.xom"}, {"file": "Assets\\Meshes\\mesh-mod.B.XOM"}])", &m, &errs);
        Expect(ok && m.meshes.size() == 2 && m.meshes[0].file == "assets/meshes/mesh-mod.A.xom" && m.meshes[1].line > 0,
               "meshes: two entries under assets/ parse in order");
    }
    {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = parse("content", R"(, "assets": {"root": "res"})", R"([{"file": "res/m/a.xom"}])", &m, &errs);
        Expect(ok && m.meshes.size() == 1, "meshes: a renamed assets root is the base");
    }
    Expect(fails("content", R"(, "assets": {"root": "res"})", R"([{"file": "assets/a.xom"}])", "meshes.file"),
           "meshes: outside the renamed assets root is refused");
    Expect(fails("content", "", R"([{"file": "other/a.xom"}])", "meshes.file"), "meshes: outside assets/ is refused");
    Expect(fails("content", "", R"([{"file": "assets.xom"}])", "meshes.file"), "meshes: 'assets.xom' is not under assets/");
    Expect(fails("content", "", R"([{"file": "assets/a.bin"}])", "meshes"), "meshes: not .xom is refused");
    Expect(fails("content", "", R"([{"file": "assets/../a.xom"}])", "meshes"), "meshes: '..' is refused");
    Expect(fails("content", "", R"([{"file": "/assets/a.xom"}])", "meshes"), "meshes: absolute is refused");
    Expect(fails("content", "", R"([{"file": "assets/a.xom", "x": 1}])", "meshes"), "meshes: unknown key is refused");
    Expect(fails("content", "", R"([{"path": "assets/a.xom"}])", "meshes"), "meshes: entry without file is refused");
    Expect(fails("content", "", R"({"file": "assets/a.xom"})", "meshes"), "meshes: not an array is refused");
    Expect(fails("content", "", R"([{"file": "assets/a.xom"}, {"file": "ASSETS/A.xom"}])", "meshes.file"), "meshes: duplicate is refused");
    Expect(fails("client-only", "", R"([{"file": "assets/a.xom"}])", "meshes"), "meshes: requires kind content");
    {
        std::string many = "[";
        for (int i = 0; i < 64; ++i) many += std::string(i ? "," : "") + R"({"file": "assets/m)" + std::to_string(i) + R"(.xom"})";
        Manifest m;
        std::vector<Error> errs;
        Expect(parse("content", "", many + "]", &m, &errs) && m.meshes.size() == 64 && melange::spice::kMaxMeshes == 64,
               "meshes: 64 entries are accepted");
        many += R"(,{"file": "assets/m64.xom"}])";
        Expect(fails("content", "", many, "meshes"), "meshes: 65 entries are refused");
        errs.clear();
        Manifest m2;
        parse("content", "", many, &m2, &errs);
        Expect(!errs.empty() && errs[0].text.find("at most 64") != std::string::npos, "meshes: the limit is named in the error");
    }
}

// "vehicleMeshes": the engine-picked Airstrike helicopter and Super Airstrike mesh names. A pure parse cannot open the
// banks, so the rules are the known keys, the "<modId>." prefix, a mod that lists a bank and kind: content.
void TestVehicleMeshes() {
    int n = 0;
    auto parse = [&](const std::string& kind, const std::string& meshes, const std::string& vehicles, Manifest* m,
                     std::vector<Error>* errs) {
        const std::string folder = "veh-mod" + std::to_string(++n);  // the id must equal the folder name
        const std::string json = std::string(R"({"spiceVersion": 1, "id": ")") + folder + R"(", "version": "1.0.0", "name": "M",
            "melange": {"range": ">=0.1.0"}, "kind": ")" + kind + R"(", "entry": {})" +
            (meshes.empty() ? "" : R"(, "meshes": )" + meshes) + R"(, "vehicleMeshes": )" + vehicles + "}";
        return Parse(Fixture(folder.c_str(), json), m, errs);
    };
    const std::string bank = R"([{"file": "assets/meshes/b.xom"}])";
    // The error text names the problem: look for a fragment of it.
    auto fails = [&](const std::string& kind, const std::string& meshes, const std::string& vehicles, const char* text) {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = parse(kind, meshes, vehicles, &m, &errs);
        // Any error: a client-only mod is refused for its meshes bank first, and vehicleMeshes then adds its own.
        const bool good = !ok && std::any_of(errs.begin(), errs.end(), [&](const Error& e) {
            return e.field == "vehicleMeshes" && e.text.find(text) != std::string::npos;
        });
        if (!good && !errs.empty()) printf("  (vehicleMeshes: got '%s' / '%s')\n", errs[0].field.c_str(), errs[0].text.c_str());
        return good;
    };
    {
        Manifest m;
        std::vector<Error> errs;
        // The mesh names carry this fixture's mod id, veh-mod1.
        const bool ok = parse("content", bank, R"({"BomberHelicopter": "veh-mod1.Chopper", "SuperAirstrike": "veh-mod1.Super_2"})", &m, &errs);
        Expect(ok && m.vehicleMeshes.size() == 2 && m.vehicleMeshes[0].vehicle == "BomberHelicopter" &&
                   m.vehicleMeshes[0].mesh == "veh-mod1.Chopper" && m.vehicleMeshes[1].vehicle == "SuperAirstrike" &&
                   m.vehicleMeshes[1].mesh == "veh-mod1.Super_2" && m.vehicleMeshes[0].line > 0,
               "vehicleMeshes: both vehicles parse in order");
    }
    {
        Manifest m;
        std::vector<Error> errs;
        Expect(parse("content", bank, R"({"SuperAirstrike": "veh-mod2.A.B-c"})", &m, &errs) && m.vehicleMeshes.size() == 1,
               "vehicleMeshes: one vehicle, dots, dashes and underscores in the name");
        Manifest e;
        Expect(parse("content", bank, "{}", &e, &errs) && e.vehicleMeshes.empty(), "vehicleMeshes: an empty object is accepted");
    }
    // Keys: only the vehicles the build draws. "Bomber" gets its own explanation.
    Expect(fails("content", bank, R"({"Plane": "veh-mod4.X"})", "unknown vehicleMeshes key 'Plane'"), "vehicleMeshes: unknown key");
    Expect(fails("content", bank, R"({"bomberhelicopter": "veh-mod5.X"})", "unknown vehicleMeshes key"), "vehicleMeshes: keys are case-sensitive");
    Expect(fails("content", bank, R"({"Bomber": "veh-mod6.X"})", "never draws"), "vehicleMeshes: Bomber is refused with the reason");
    // Names: the "<modId>." prefix, a non-empty rest, the character set, a string.
    Expect(fails("content", bank, R"({"BomberHelicopter": "other.Chopper"})", "veh-mod7.<Name>"), "vehicleMeshes: another mod's prefix is refused");
    {
        Manifest m;
        std::vector<Error> errs;
        Expect(parse("content", bank, R"({"BomberHelicopter": "veh-mod8.X"})", &m, &errs), "vehicleMeshes: ...but the own prefix is fine");
    }
    Expect(fails("content", bank, R"({"BomberHelicopter": "veh-mod9"})", "veh-mod9.<Name>"), "vehicleMeshes: no prefix at all");
    Expect(fails("content", bank, R"({"BomberHelicopter": "veh-mod10."})", "veh-mod10.<Name>"), "vehicleMeshes: nothing after the prefix");
    Expect(fails("content", bank, R"({"BomberHelicopter": "Chopper"})", "veh-mod11.<Name>"), "vehicleMeshes: a vanilla-looking name");
    Expect(fails("content", bank, R"({"BomberHelicopter": "veh-mod12.a b"})", "veh-mod12.<Name>"), "vehicleMeshes: a space in the name");
    Expect(fails("content", bank, R"({"BomberHelicopter": "veh-mod13.a%s"})", "veh-mod13.<Name>"), "vehicleMeshes: a '%' in the name");
    Expect(fails("content", bank, R"({"BomberHelicopter": 3})", "veh-mod14.<Name>"), "vehicleMeshes: a name that is not a string");
    Expect(fails("content", bank, R"({"BomberHelicopter": "veh-mod15.)" + std::string(90, 'x') + R"("})", "veh-mod15.<Name>"),
           "vehicleMeshes: a name over 96 characters");
    // A mesh the mod does not declare: it needs a meshes bank (the banks' names are checked when they load).
    Expect(fails("content", "", R"({"BomberHelicopter": "veh-mod16.Chopper"})", "lists no meshes bank"), "vehicleMeshes: no meshes array");
    Expect(fails("content", "[]", R"({"BomberHelicopter": "veh-mod17.Chopper"})", "lists no meshes bank"), "vehicleMeshes: an empty meshes array");
    Expect(fails("client-only", bank, R"({"BomberHelicopter": "veh-mod18.Chopper"})", "requires kind"), "vehicleMeshes: requires kind content");
    Expect(fails("content", bank, R"(["veh-mod19.Chopper"])", "must be an object"), "vehicleMeshes: not an object");
}

void TestParse() {
    {
        std::wstring dir = Fixture("m1-legacy", "");
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(ok && m.implicit && m.id == "m1-legacy" && m.version == "0.0.0" && !m.content, "parse: implicit manifest for an M1 folder");
    }
    {
        // A folder name is never validated the way a manifest's own "id" is (ValidId rejects '.'). A dot in an
        // implicit id would make "mod.<id>." ambiguous with another mod's own "mod.<id>." prefix over Oasis
        // (web/src/shell/ext/host.tsx's extAllowed), so it must come out sanitized.
        std::wstring dir = Fixture("foo.bar", "");
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(ok && m.implicit && m.id == "foo-bar", "parse: a dot in an implicit id is sanitized (got '" + m.id + "')");
    }
    {
        const char* json = R"({
            "spiceVersion": 1, "id": "hello-spice", "version": "1.0.0", "name": "Hello Spice",
            "authors": ["a", "b"], "melange": {"range": ">=0.1.0 <1.0.0"}, "kind": "client-only",
            "entry": {"client": "client/init.lua"},
            "settings": [{"key": "greeting", "type": "string", "default": "hi", "label": "Greeting"}],
            "defaultEnabled": false
        })";
        std::wstring dir = Fixture("hello-spice", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(ok, "parse: a full valid manifest");
        Expect(ok && m.id == "hello-spice" && m.version == "1.0.0" && m.authors.size() == 2, "parse: scalar and array fields");
        Expect(ok && !m.content && m.entryClient == "client/init.lua" && m.entrySim.empty(), "parse: kind and entry");
        Expect(ok && m.settings.size() == 1 && m.settings[0].key == "greeting" && m.settings[0].type == "string",
               "parse: settings");
        Expect(ok && !m.defaultEnabled, "parse: defaultEnabled honoured");
    }
    {
        // Melange 0.18: the "mcp" block (the AI/MCP tool manifest). Shape only here; mcp/registry.cpp checks the file.
        auto mcpParse = [&](const std::string& id, const std::string& block, Manifest* m, std::vector<Error>* errs) {
            const std::string json = std::string(R"({"spiceVersion": 1, "id": ")") + id + R"(", "version": "1.0.0", "name": "M",
                "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {"client": "client/init.lua"}, "mcp": )" + block + "}";
            return Parse(Fixture(id.c_str(), json), m, errs);
        };
        Manifest m;
        std::vector<Error> errs;
        Expect(mcpParse("mcp-a", R"({"tools": "mcp/tools.json", "instructions": "mcp/instructions.md"})", &m, &errs) &&
                   m.mcpTools == "mcp/tools.json" && m.mcpInstructions == "mcp/instructions.md",
               "parse: an mcp block with tools and instructions");
        Manifest m2;
        std::vector<Error> e2;
        Expect(mcpParse("mcp-b", R"({"tools": "tools.json"})", &m2, &e2) && m2.mcpTools == "tools.json" && m2.mcpInstructions.empty(),
               "parse: an mcp block with tools only");
        for (const char* bad : {R"({})", R"({"instructions": "a.md"})", R"({"tools": "tools.txt"})", R"({"tools": "../tools.json"})",
                                R"({"tools": "C:/tools.json"})", R"({"tools": "t.json", "instructions": "i.txt"})", R"({"tools": "t.json", "x": 1})",
                                R"([])", R"("tools.json")"}) {
            Manifest mb;
            std::vector<Error> eb;
            const bool ok = mcpParse("mcp-bad", bad, &mb, &eb);
            Expect(!ok && !eb.empty() && eb[0].field == "mcp", std::string("parse: a bad mcp block is refused: ") + bad);
        }
    }
    {
        const char* json = R"({
            "spiceVersion": 1, "id": "gfx-mod", "version": "1.0.0", "name": "Gfx Mod",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {"client": "client/init.lua"},
            "graphics": {"anisotropy": 16, "trilinearFilter": true, "lodBias": -0.5, "shadowMapSize": 2048}
        })";
        std::wstring dir = Fixture("gfx-mod", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(ok, "parse: a valid graphics block");
        Expect(ok && m.graphicsPresent && m.graphicsAnisotropy == 16 && m.graphicsTrilinear && m.graphicsLodBiasSet &&
                   m.graphicsLodBias == -0.5 && m.graphicsShadowMapSize == 2048,
               "parse: graphics fields read through");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "no-gfx", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}})";
        std::wstring dir = Fixture("no-gfx", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(ok && !m.graphicsPresent && m.graphicsAnisotropy == 0 && !m.graphicsTrilinear,
               "parse: no graphics block means no request (vanilla)");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "bad-gfx", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}, "graphics": {"anisotropy": 17}})";
        std::wstring dir = Fixture("bad-gfx", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok && !errs.empty() && errs[0].field == "graphics.anisotropy", "parse: anisotropy above 16 is rejected");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "bad-gfx2", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}, "graphics": {"lodBias": -9}})";
        std::wstring dir = Fixture("bad-gfx2", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok && !errs.empty() && errs[0].field == "graphics.lodBias", "parse: lodBias out of range is rejected");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "bad-gfx3", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}, "graphics": {"shadowMapSize": 3000}})";
        std::wstring dir = Fixture("bad-gfx3", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok && !errs.empty() && errs[0].field == "graphics.shadowMapSize", "parse: a shadowMapSize that isn't 512-4096 is rejected");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "tags-ok", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}, "graphics": {"textureTags": "data/tags.json"}})";
        std::wstring dir = Fixture("tags-ok", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(ok && m.graphicsPresent && m.graphicsTextureTags == "data/tags.json", "parse: graphics.textureTags read through");
    }
    for (const char* bad : {R"("../tags.json")", R"("C:/tags.json")", R"("tags.txt")", R"(12)", R"("/tags.json")"}) {
        std::string json = std::string(R"({"spiceVersion": 1, "id": "tags-bad", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}, "graphics": {"textureTags": )") + bad + "}}";
        std::wstring dir = Fixture("tags-bad", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok && !errs.empty() && errs[0].field == "graphics.textureTags", std::string("parse: textureTags ") + bad + " is rejected");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "wrong-id", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}})";
        std::wstring dir = Fixture("right-folder", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok, "parse: id/folder mismatch is rejected");
        Expect(!errs.empty() && errs[0].field == "id", "parse: id/folder mismatch names the field");
    }
    {
        const char* json = "{\"spiceVersion\": 1, \"id\": \"broken\"\n  \"version\": \"1.0.0\"}";  // missing comma
        std::wstring dir = Fixture("broken", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok && !errs.empty() && errs[0].line == 2, "parse: bad JSON reports a line number");
    }
    {
        const char* json = R"({"spiceVersion": 2, "id": "futuristic", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {}})";
        std::wstring dir = Fixture("futuristic", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok, "parse: unknown spiceVersion is rejected");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "client-sim", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "client-only", "entry": {"sim": "sim/x.lua"}})";
        std::wstring dir = Fixture("client-sim", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok, "parse: entry.sim on a client-only mod is rejected");
    }
    {
        std::string msgs = "\"messages\": [";
        for (int i = 0; i < 17; ++i) msgs += (i ? "," : "") + std::string("\"Mod.M") + std::to_string(i) + "\"";
        msgs += "]";
        std::string json = "{\"spiceVersion\": 1, \"id\": \"chatty\", \"version\": \"1.0.0\", \"name\": \"X\","
                            "\"melange\": {\"range\": \">=0.1.0\"}, \"kind\": \"content\", \"entry\": {}, " +
                            msgs + "}";
        std::wstring dir = Fixture("chatty", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok, "parse: more than 16 message names is rejected");
    }
    {
        const char* json = R"({"spiceVersion": 1, "id": "shouty", "version": "1.0.0", "name": "X",
            "melange": {"range": ">=0.1.0"}, "kind": "content", "entry": {}, "messages": ["notCapitalized.ok"]})";
        std::wstring dir = Fixture("shouty", json);
        Manifest m;
        std::vector<Error> errs;
        bool ok = Parse(dir, &m, &errs);
        Expect(!ok, "parse: a lowercase-first message name is rejected");
    }
}

// ---------------------------------------------------------------------------------------------
// Resolve()
// ---------------------------------------------------------------------------------------------
Manifest M(std::string id, std::string version = "1.0.0") {
    Manifest m;
    m.id = std::move(id);
    m.version = std::move(version);
    m.name = m.id;
    m.melangeRange = "";
    return m;
}

const Resolved* Find(const std::vector<Resolved>& r, const std::string& id) {
    for (const Resolved& x : r)
        if (x.id == id) return &x;
    return nullptr;
}

std::set<std::string> All(std::initializer_list<const char*> ids) { return std::set<std::string>(ids.begin(), ids.end()); }

void TestResolveBasics() {
    {  // missing required dependency
        Manifest a = M("a");
        a.dependencies.push_back({"missing-dep", ""});
        auto r = Resolve({a}, All({"a"}), "1.0.0", {});
        const Resolved* ra = Find(r, "a");
        Expect(ra && ra->state == State::Blocked && ra->reason.find("not installed") != std::string::npos,
               "resolve: missing required dependency blocks the mod");
    }
    {  // version mismatch
        Manifest a = M("a"), b = M("b", "1.4.0");
        a.dependencies.push_back({"b", ">=2.0.0 <3.0.0"});
        auto r = Resolve({a, b}, All({"a", "b"}), "1.0.0", {});
        const Resolved* ra = Find(r, "a");
        Expect(ra && ra->state == State::Blocked && ra->reason.find("have 1.4.0") != std::string::npos,
               "resolve: version mismatch names what's installed");
    }
    {  // a generated pack follows its importer plugin
        Manifest imp = M("imp"), pack = M("imp-1");
        pack.generatedBy = "imp";
        auto on = Resolve({imp, pack}, All({"imp", "imp-1"}), "1.0.0", {});
        auto off = Resolve({imp, pack}, All({"imp-1"}), "1.0.0", {});
        const Resolved *a = Find(on, "imp-1"), *b = Find(off, "imp-1");
        Expect(a && a->state == State::Enabled && b && b->state == State::Disabled && b->reason.find("imp") != std::string::npos,
               "resolve: a generated pack is off while its importer plugin is off");
    }
    {  // optional absent: no error, no edge requirement
        Manifest a = M("a");
        a.optional.push_back({"nope", ""});
        auto r = Resolve({a}, All({"a"}), "1.0.0", {});
        const Resolved* ra = Find(r, "a");
        Expect(ra && ra->state == State::Enabled, "resolve: an absent optional dependency is not an error");
    }
    {  // conflict blocks both sides, even declared one-sided
        Manifest a = M("a"), b = M("b");
        a.conflicts.push_back({"b", ""});
        auto r = Resolve({a, b}, All({"a", "b"}), "1.0.0", {});
        const Resolved *ra = Find(r, "a"), *rb = Find(r, "b");
        Expect(ra && ra->state == State::Blocked && rb && rb->state == State::Blocked,
               "resolve: a one-sided conflicts declaration blocks both mods");
    }
    {  // 3-cycle: all three blocked, one shared reason
        Manifest a = M("a"), b = M("b"), c = M("c");
        a.dependencies.push_back({"b", ""});
        b.dependencies.push_back({"c", ""});
        c.dependencies.push_back({"a", ""});
        auto r = Resolve({a, b, c}, All({"a", "b", "c"}), "1.0.0", {});
        const Resolved *ra = Find(r, "a"), *rb = Find(r, "b"), *rc = Find(r, "c");
        bool allBlocked = ra && rb && rc && ra->state == State::Blocked && rb->state == State::Blocked && rc->state == State::Blocked;
        Expect(allBlocked, "resolve: a 3-cycle blocks every member");
        Expect(allBlocked && ra->reason == rb->reason && rb->reason == rc->reason && ra->reason.find("cycle") != std::string::npos,
               "resolve: the cycle gets one shared reason");
    }
    {  // diamond: no false cycle, D loads before B and C, both before A
        Manifest a = M("a"), b = M("b"), c = M("c"), d = M("d");
        a.dependencies.push_back({"b", ""});
        a.dependencies.push_back({"c", ""});
        b.dependencies.push_back({"d", ""});
        c.dependencies.push_back({"d", ""});
        auto r = Resolve({a, b, c, d}, All({"a", "b", "c", "d"}), "1.0.0", {});
        const Resolved *ra = Find(r, "a"), *rb = Find(r, "b"), *rc = Find(r, "c"), *rd = Find(r, "d");
        bool allEnabled = ra && rb && rc && rd && ra->state == State::Enabled && rb->state == State::Enabled &&
                          rc->state == State::Enabled && rd->state == State::Enabled;
        Expect(allEnabled, "resolve: a diamond is not mistaken for a cycle");
        Expect(allEnabled && rd->order < rb->order && rd->order < rc->order && rb->order < ra->order && rc->order < ra->order,
               "resolve: a diamond orders D before B/C before A");
    }
    {  // pins: an explicit pin overrides the natural (id-ascending) tie order
        Manifest a = M("aaa"), b = M("zzz");
        auto r = Resolve({a, b}, All({"aaa", "zzz"}), "1.0.0", {{"zzz", "aaa"}});
        const Resolved *ra = Find(r, "aaa"), *rb = Find(r, "zzz");
        Expect(ra && rb && rb->order < ra->order, "resolve: a pin can load a later id before an earlier one");
    }
    {  // loadAfter of an absent id: ignored, no error
        Manifest a = M("a");
        a.loadAfter.push_back("nonexistent");
        auto r = Resolve({a}, All({"a"}), "1.0.0", {});
        const Resolved* ra = Find(r, "a");
        Expect(ra && ra->state == State::Enabled, "resolve: loadAfter of an absent id is silently ignored");
    }
    {  // unsafe mod: pending consent instead of a hard block
        Manifest a = M("a");
        a.unsafe = true;
        auto r = Resolve({a}, All({"a"}), "1.0.0", {});
        const Resolved* ra = Find(r, "a");
        Expect(ra && ra->state == State::PendingConsent, "resolve: an unsafe mod is pending consent, not blocked");
    }
    {  // engine version range excludes the running build
        Manifest a = M("a");
        a.melangeRange = ">=9.0.0";
        auto r = Resolve({a}, All({"a"}), "1.0.0", {});
        const Resolved* ra = Find(r, "a");
        Expect(ra && ra->state == State::Incompatible, "resolve: a melange.range that excludes the running build is incompatible");
    }
    {  // not user-enabled: disabled, not an error
        Manifest a = M("a");
        auto r = Resolve({a}, {}, "1.0.0", {});
        const Resolved* ra = Find(r, "a");
        Expect(ra && ra->state == State::Disabled, "resolve: a mod the user hasn't enabled is Disabled");
    }
}

void TestResolveStableOrder() {
    std::vector<Manifest> base;
    base.push_back(M("a"));
    base.push_back(M("b"));
    base.push_back(M("c"));
    base.push_back(M("d"));
    base.push_back(M("e"));
    base.push_back(M("f"));
    base[0].dependencies.push_back({"c", ""});  // a needs c
    base[1].dependencies.push_back({"c", ""});  // b needs c
    base[3].loadAfter.push_back("e");           // d after e
    std::set<std::string> enabled = All({"a", "b", "c", "d", "e", "f"});

    std::vector<Resolved> first = Resolve(base, enabled, "1.0.0", {});
    std::sort(first.begin(), first.end(), [](const Resolved& x, const Resolved& y) { return x.id < y.id; });

    std::mt19937 rng(12345);
    bool stable = true;
    for (int i = 0; i < 100; ++i) {
        std::vector<Manifest> shuffled = base;
        std::shuffle(shuffled.begin(), shuffled.end(), rng);
        std::vector<Resolved> r = Resolve(shuffled, enabled, "1.0.0", {});
        std::sort(r.begin(), r.end(), [](const Resolved& x, const Resolved& y) { return x.id < y.id; });
        if (r.size() != first.size()) {
            stable = false;
            break;
        }
        for (size_t k = 0; k < r.size(); ++k)
            if (r[k].id != first[k].id || r[k].state != first[k].state || r[k].order != first[k].order) {
                stable = false;
                break;
            }
        if (!stable) break;
    }
    Expect(stable, "resolve: output order is identical across 100 shuffled input orders");
}
// ---------------------------------------------------------------------------------------------
// The "ai" block (Melange 0.21, mods/spice_ai.h)
// ---------------------------------------------------------------------------------------------
std::string AiManifest(const char* id, const std::string& aiJson) {
    return std::string(R"({"spiceVersion": 1, "id": ")") + id +
           R"(", "version": "1.0.0", "name": "AI", "melange": {"range": ">=0.21.0"}, "kind": "content")" +
           (aiJson.empty() ? "" : ", \"ai\": " + aiJson) + "}";
}

melange::spice::ai::Checked CheckText(const std::string& text) {
    melange::json::Value v;
    melange::json::Error e;
    if (!melange::json::Parse(text, &v, &e)) {
        melange::spice::ai::Checked c;
        c.dropped = "test: bad JSON " + e.text;
        return c;
    }
    return melange::spice::ai::Check(v);
}

// The design's sample block (docs/spice.md "AI hints"), every v1 key in use.
const char* kAiSample = R"({
  "version": 1,
  "weapons": {
    "kWeaponGraveSpade": {
      "roles": ["melee", "dig", "execute"],
      "fire": "tap",
      "strike": {"when": "worm-in-reach", "reach": 20},
      "dig": {"reachMin": 36, "reachMax": 84, "radius": 22, "strokeTicks": 18, "endsTurn": false},
      "once": {"per": "team", "effect": "kill", "note": "kindjal.execUsed"},
      "value": {"kill": 1.0, "dig": 0.1}
    },
    "kWeaponAcidFlask": {"extraBursts": [[40, 0, 0], [-40, 0, 0]], "poison": true, "fuse": "impact"},
    "kWeaponAcidSpitter": {"poison": true},
    "kWeaponSheep": {"fire": "press-again", "note": "Buddy Bomb: fire again detonates"},
    "kWeaponGrenade": {"fuse": 3000}
  },
  "mechanics": [
    {"id": "sandtide.line", "mode": "sandtide/sandworms", "kind": "zone", "avoid": "below",
     "note": "sandtide.line", "weight": "clock-dependent"},
    {"id": "sandtide.clock", "mode": "sandtide/sandworms", "kind": "team-clock", "note": "sandtide.clock",
     "advice": "decide fast; turn time costs the team clock"},
    {"id": "sandtide.breakout", "kind": "escape", "inputs": ["Input.Jump", "aimPitch", "Input.Jump"],
     "bands": [[-0.436, "gnaw"], [0.175, "rend"], [0.698, "heave"], [9, "shard"]], "cost": {"health": 0.5}}
  ],
  "levels": {"caldera": {"hazards": [{"kind": "mine-factory", "note": "foldspace.minefactory"}]}}
})";

void TestAiBlock() {
    namespace ai = melange::spice::ai;
    {
        const ai::Checked c = CheckText(kAiSample);
        Expect(c.present && c.dropped.empty() && c.ignored.empty(), "ai: the sample block is kept: " + c.dropped);
        Expect(c.canonical.rfind(R"({"levels":{"caldera":{"hazards":[{"kind":"mine-factory","note":"foldspace.minefactory"}]}},"mechanics":[)", 0) == 0,
               "ai: canonical form, members sorted: " + c.canonical.substr(0, 120));
        Expect(c.canonical.find(R"("value":{"dig":0.10000000000000001,"kill":1})") != std::string::npos,
               "ai: integers without a fraction, other numbers with 17 digits");
        Expect(c.canonical.find(' ') == std::string::npos || c.canonical.find("Buddy Bomb") != std::string::npos,
               "ai: no whitespace outside strings");
        // Canonical is stable: a reordered, re-spaced copy gives the same text.
        const ai::Checked again = CheckText(R"({"weapons":{"kWeaponGrenade":{"fuse":3000}},"version":1})");
        const ai::Checked again2 = CheckText(R"({ "version" : 1 , "weapons" : { "kWeaponGrenade" : { "fuse" : 3000.0 } } })");
        Expect(!again.canonical.empty() && again.canonical == again2.canonical, "ai: canonical text ignores order and spacing");
    }
    {
        // Unknown keys are ignored with a warning; the rest is kept.
        const ai::Checked c = CheckText(R"({"version":1,"future":{"x":1},"weapons":{"kWeaponBazooka":{"fire":"charge","laser":true}}})");
        Expect(c.dropped.empty() && c.ignored.size() == 2 && c.canonical == R"({"version":1,"weapons":{"kWeaponBazooka":{"fire":"charge"}}})",
               "ai: unknown keys ignored (" + std::to_string(c.ignored.size()) + "): " + c.canonical);
    }
    struct Bad {
        const char* json;
        const char* why;   // a part of the reason
    };
    const Bad bad[] = {
        {R"([1,2])", "must be an object"},
        {R"({"weapons":{}})", "ai.version"},
        {R"({"version":2})", "ai.version"},
        {R"({"version":"1"})", "ai.version"},
        {R"({"version":1,"weapons":[]})", "ai.weapons: must be an object"},
        {R"({"version":1,"weapons":{"1bad":{}}})", "weapon container name"},
        {R"({"version":1,"weapons":{"kWeaponX":{"fire":"spam"}}})", "fire: must be one of"},
        {R"({"version":1,"weapons":{"kWeaponX":{"roles":[]}}})", "roles"},
        {R"({"version":1,"weapons":{"kWeaponX":{"roles":["Melee"]}}})", "a role is"},
        {R"({"version":1,"weapons":{"kWeaponX":{"roles":["dig","dig"]}}})", "listed twice"},
        {R"({"version":1,"weapons":{"kWeaponX":{"strike":{"reach":2}}}})", "strike.when"},
        {R"({"version":1,"weapons":{"kWeaponX":{"strike":{"when":"near","reach":-1}}}})", "reach: must be 0 to"},
        {R"({"version":1,"weapons":{"kWeaponX":{"dig":{"reachMin":9,"reachMax":3}}}})", "must not be above reachMax"},
        {R"({"version":1,"weapons":{"kWeaponX":{"dig":{"strokeTicks":1.5}}}})", "whole number"},
        {R"({"version":1,"weapons":{"kWeaponX":{"once":{"effect":"kill"}}}})", "once.per"},
        {R"({"version":1,"weapons":{"kWeaponX":{"once":{"per":"team","effect":"kill","note":"nodot"}}}})", "\"<mod>.<key>\""},
        {R"({"version":1,"weapons":{"kWeaponX":{"value":{"kill":101}}}})", "must be 0 to 100"},
        {R"({"version":1,"weapons":{"kWeaponX":{"extraBursts":[[1,2]]}}})", "[x, y, z]"},
        {R"({"version":1,"weapons":{"kWeaponX":{"poison":"yes"}}})", "true or false"},
        {R"({"version":1,"weapons":{"kWeaponX":{"fuse":"slow"}}})", "fuse"},
        {R"({"version":1,"weapons":{"kWeaponX":{"fuse":70000}}})", "fuse"},
        {R"({"version":1,"weapons":{"kWeaponX":{"note":""}}})", "1 to 200 bytes"},
        {R"({"version":1,"mechanics":{}})", "ai.mechanics"},
        {R"({"version":1,"mechanics":[{"kind":"zone"}]})", "id"},
        {R"({"version":1,"mechanics":[{"id":"a.b","kind":"zone"},{"id":"a.b","kind":"zone"}]})", "listed twice"},
        {R"({"version":1,"mechanics":[{"id":"a.b"}]})", "kind"},
        {R"({"version":1,"mechanics":[{"id":"a.b","kind":"zone","x":null}]})", "null"},
        {R"({"version":1,"mechanics":[{"id":"a.b","kind":"zone","x":[[[[[1]]]]]}]})", "nested too deep"},
        {R"({"version":1,"levels":{"Bad Slug":{}}})", "level slug"},
        {R"({"version":1,"levels":{"caldera":{"hazards":[{"note":"a.b"}]}}})", "kind"},
        {"{\"version\":1,\"weapons\":{\"kWeaponX\":{\"note\":\"\xff\"}}}", "UTF-8"},
    };
    for (const Bad& b : bad) {
        const ai::Checked c = CheckText(b.json);
        Expect(c.canonical.empty() && c.dropped.find(b.why) != std::string::npos,
               std::string("ai: dropped ") + b.json + " -> '" + c.dropped + "' (wants '" + b.why + "')");
    }
    {
        // Over 32 KB in canonical form: dropped.
        std::string big = R"({"version":1,"weapons":{)";
        for (int i = 0; i < 128; ++i) {
            if (i) big += ",";
            big += "\"kWeapon" + std::to_string(i) + "\":{\"note\":\"" + std::string(199, 'x') + "\",\"roles\":[\"a\",\"b\"],\"fire\":\"press-again\",\"poison\":true,\"fuse\":\"adjustable\"}";
        }
        big += "}}";
        const ai::Checked c = CheckText(big);
        Expect(c.canonical.empty() && c.dropped.find("at most 32768") != std::string::npos, "ai: over 32 KB is dropped: " + c.dropped);
    }
    {
        Expect(ai::ValidNoteKey("execUsed") && ai::ValidNoteKey("line.y") && ai::ValidNoteKey(std::string(48, 'k')) &&
                   !ai::ValidNoteKey("") && !ai::ValidNoteKey(".x") && !ai::ValidNoteKey("a b") && !ai::ValidNoteKey(std::string(49, 'k')),
               "ai: note keys");
        Expect(ai::ValidNoteRef("kindjal.execUsed") && ai::ValidNoteRef("sandtide.clock.ms") && !ai::ValidNoteRef("kindjal") &&
                   !ai::ValidNoteRef("Kindjal.x") && !ai::ValidNoteRef("kindjal."),
               "ai: note references");
    }
    // Through Parse: a good block is on the manifest, a bad one is dropped and the mod still loads.
    {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = Parse(Fixture("ai-good", AiManifest("ai-good", kAiSample)), &m, &errs);
        Expect(ok && errs.empty() && !m.ai.empty() && m.aiDropped.empty() && m.ai == CheckText(kAiSample).canonical,
               "ai: parse keeps a valid block");
    }
    {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = Parse(Fixture("ai-bad", AiManifest("ai-bad", R"({"version":1,"weapons":{"kWeaponX":{"fire":7}}})")), &m, &errs);
        Expect(ok && errs.empty() && m.ai.empty() && m.aiDropped.find("ai.weapons.kWeaponX.fire") != std::string::npos,
               "ai: a malformed block is dropped and the mod still parses: " + m.aiDropped);
    }
    {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = Parse(Fixture("ai-junk", AiManifest("ai-junk", R"("not an object")")), &m, &errs);
        Expect(ok && errs.empty() && m.ai.empty() && !m.aiDropped.empty(), "ai: a block of the wrong type never fails the mod");
    }
    {
        Manifest m;
        std::vector<Error> errs;
        const bool ok = Parse(Fixture("ai-none", AiManifest("ai-none", "")), &m, &errs);
        Expect(ok && m.ai.empty() && m.aiDropped.empty(), "ai: no block, nothing on the manifest");
    }
}

}  // namespace

int main() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t unique[MAX_PATH];
    swprintf(unique, MAX_PATH, L"%sthumper_selftest_%lu", tmp, GetCurrentProcessId());
    g_root = unique;
    CreateDirectoryW(g_root.c_str(), nullptr);

    TestSemver();
    TestParse();
    TestMeshes();
    TestVehicleMeshes();
    TestResolveBasics();
    TestResolveStableOrder();
    TestAiBlock();

    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
