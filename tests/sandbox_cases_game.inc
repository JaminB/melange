// sandbox_selftest cases for wum.game.turn/ui and the melange.turn/ui events (owner: C1). Included in the test file's
// anonymous namespace after the helpers; defines TestGameTurn(), run before the docs check. The derivation of the
// fields (phase, "mine", the latch, the change detection) is covered by gamestate_selftest against turn_logic.h; the
// sandbox only publishes what sandbox_module.cpp stored in Game().
void TestGameTurn() {
    ExpectEq(Eval(nullptr, "return type(wum.game.ui)"), "function", "wum.game.ui exists");
    sandbox::GameState& g = sandbox::Game();
    const sandbox::GameState saved = g;

    g = sandbox::GameState();
    g.turn = 3;
    ExpectEq(Eval(nullptr, "local t = wum.game.turn(); return t.index .. ',' .. tostring(t.team) .. ',' .. tostring(t.worm) .. ',' .. "
                           "tostring(t.ai) .. ',' .. tostring(t.mine) .. ',' .. t.phase"),
             "3,nil,nil,false,false,none", "between turns: team and worm absent, phase none");
    g.team = 2;
    g.worm = 5;
    g.ai = false;
    g.mine = true;
    g.phase = "play";
    ExpectEq(Eval(nullptr, "local t = wum.game.turn(); return t.index .. ',' .. t.team .. ',' .. t.worm .. ',' .. tostring(t.ai) .. ',' .. "
                           "tostring(t.mine) .. ',' .. t.phase"),
             "3,2,5,false,true,play", "a turn of mine");
    g.team = 0;
    g.worm = 0;
    g.ai = true;
    g.mine = false;
    g.phase = "retreat";
    ExpectEq(Eval(nullptr, "local t = wum.game.turn(); return t.team .. ',' .. t.worm .. ',' .. tostring(t.ai) .. ',' .. tostring(t.mine) .. ',' .. t.phase"),
             "0,0,true,false,retreat", "team and worm 0 are present (0 is a value)");
    ExpectEq(Eval(nullptr, "local t = wum.game.turn(); return tostring(t.pilot) .. ',' .. tostring(t.fallback)"), "nil,nil", "no pilot or fallback without a roster");
    g.computer = g.pilot = g.fallback = true;
    ExpectEq(Eval(nullptr, "local t = wum.game.turn(); return tostring(t.pilot) .. ',' .. tostring(t.fallback)"), "true,true", "an AI team's turn");
    g.computer = g.pilot = g.fallback = false;
    Expect(Eval(nullptr, "wum.game.turn().phase = 'x'; return 1") == "1", "the returned table is a copy");
    ExpectEq(Eval(nullptr, "return wum.game.turn().phase"), "retreat", "and changing it changes nothing");

    ExpectEq(Eval(nullptr, "return tostring(wum.game.ui())"), "nil", "ui is nil on an unrecognised build");
    g.ui.valid = true;
    g.ui.pause = true;
    g.ui.attract = true;
    ExpectEq(Eval(nullptr, "local u = wum.game.ui(); return tostring(u.weaponPanel) .. ',' .. tostring(u.pause) .. ',' .. tostring(u.readyIntro) .. ',' .. "
                           "tostring(u.feCursor) .. ',' .. tostring(u.attract)"),
             "false,true,false,false,true", "ui carries the five flags");
    g.ui.weaponPanel = true;
    g.ui.readyIntro = true;
    g.ui.feCursor = true;
    ExpectEq(Eval(nullptr, "local u = wum.game.ui(); return tostring(u.weaponPanel) .. ',' .. tostring(u.readyIntro) .. ',' .. tostring(u.feCursor)"),
             "true,true,true", "and follows the stored state");

    g.online = true;
    ExpectEq(Eval(nullptr, "return tostring(wum.game.online())"), "true", "online follows Game().online");
    g = saved;
}

// wum.game.notes (Melange 0.21): the sim's notes through the provider (sim_notes.cpp in the game).
std::vector<sandbox::NoteView> FakeNotes(const char* mod) {
    std::vector<sandbox::NoteView> all = {{"kindjal", "execUsed", R"({"t0":true})"},
                                          {"sandtide", "clock", R"({"cursed":[false,true],"ms":[1200,0]})"},
                                          {"sandtide", "line", R"({"y":-12.5})"}};
    std::vector<sandbox::NoteView> out;
    for (auto& n : all)
        if (!mod || n.mod == mod) out.push_back(n);
    return out;
}

void TestGameNotes() {
    ExpectEq(Eval(nullptr, "local n = wum.game.notes(); return type(n) .. ',' .. tostring(next(n))"), "table,nil",
             "no provider: wum.game.notes() is an empty table");
    sandbox::SetNotesProvider(&FakeNotes);
    ExpectEq(Eval(nullptr, "local n = wum.game.notes('sandtide'); return n.line.y .. ',' .. n.clock.ms[1] .. ',' .. "
                           "tostring(n.clock.cursed[2]) .. ',' .. tostring(n.execUsed)"),
             "-12.5,1200,true,nil", "one mod's notes by key");
    ExpectEq(Eval(nullptr, "local n = wum.game.notes(); return tostring(n.kindjal.execUsed.t0) .. ',' .. n.sandtide.line.y"),
             "true,-12.5", "every mod's notes by mod, then key");
    ExpectEq(Eval(nullptr, "local n = wum.game.notes('nobody'); return tostring(next(n))"), "nil", "a mod with no notes");
    ExpectEq(Eval(nullptr, "wum.game.notes('sandtide').line.y = 1; return wum.game.notes('sandtide').line.y"), "-12.5",
             "each call returns a fresh copy");
    sandbox::SetNotesProvider(nullptr);
}

// wum.game.nav (Melange 0.21): the reasons, the copy filled over several calls, the same table after, a new one per match.
void TestGameNav() {
    ExpectEq(Eval(nullptr, "local g, w, p = wum.game.nav(); return tostring(g) .. ',' .. w .. ',' .. tostring(p)"), "nil,not-in-match,nil", "nav outside a match");
    nav::g_why = "building";
    ExpectEq(Eval(nullptr, "local g, w, p = wum.game.nav(); return tostring(g) .. ',' .. w .. ',' .. tostring(p < 0.9)"), "nil,building,true", "nav builds");
    nav::g_why = nullptr;
    nav::g_graph.cell = 20.f;
    for (int i = 0; i < 1500; ++i) nav::g_graph.nodes.push_back({{static_cast<float>(i), 2.f, 3.f}, 1});
    for (uint32_t i = 0; i < 1500; ++i) nav::g_graph.links.push_back({i, 0, i ? nav::Kind::Walk : nav::Kind::Backflip, 5.f});
    ExpectEq(Eval(nullptr, "local g, w, p = wum.game.nav(); return tostring(g) .. ',' .. w .. ',' .. tostring(p > 0.9 and p < 1)"), "nil,building,true", "the copy takes more than one call");
    ExpectEq(Eval(nullptr, "local g = wum.game.nav(); local n, l, k = g.nodes[2], g.links[1], g.links[1500]; return #g.nodes .. ',' .. #g.links .. ',' .. "
                           "string.format('%d %d %d %d,%d %d %s %d,%d %d %s', n[1], n[2], n[3], n[4], l[1], l[2], l[3], l[4], k[1], k[2], k[3])"),
             "1500,1500,1 2 3 1,1 1 backflip 5,1500 1 walk", "the whole graph, 1-based");
    ExpectEq(Eval(nullptr, "return tostring(wum.game.nav() == wum.game.nav())"), "true", "later calls give the same table");
    nav::g_id = 2;
    nav::g_graph.links.clear();
    ExpectEq(Eval(nullptr, "local g = wum.game.nav(); return #g.nodes .. ',' .. #g.links"), "1500,0", "a new match, a new graph");
    nav::g_graph = {};
    nav::g_why = "not-in-match";
}
