// sandbox_selftest cases for wum.rules and wum.config.getFor/setFor (Melange 0.18, ld-07). Included in the test file's
// anonymous namespace after the helpers; defines TestRules(). The rules code is real (rules_world.inc registry, the draft
// rules, the presets folder, diff and explain); the lobby and the frozen document are the fakes in sandbox_fakes_rules.inc.
void TestRules() {
    namespace fs = std::filesystem;
    namespace rl = melange::rules;
    fake_rules::g_dir = fake::g_root + L"\\rules";
    auto reg = std::make_shared<rl::Registry>();
    Expect(rules_world::Make(reg.get()), "the test registry builds");
    {   // 0.21: a brain mod's aiCatalog (as BuildRegistry adds an enabled mod's)
        rl::AiCatalog c;
        c.mod = "mentat", c.version = "1.0.0";
        c.decl.levels = {{1, "CPU 1"}, {2, "CPU 2"}, {3, "CPU 3"}, {4, "CPU 4"}, {5, "CPU 5"}, {6, "God"}};
        rl::AiPersonaDecl fr, nt;
        fr.id = "fremen", fr.label = "Fremen", fr.speech = "SpeechA", fr.teamNames = {"House Varkesh"}, fr.wormNames = {"Oskel", "Tavrin"};
        fr.cosmetics = {{"hat", "HatA"}};
        nt.id = "neutral", nt.label = "Neutral", nt.hidden = true;
        c.decl.personas = {fr, nt};
        reg->ai.push_back(c);
    }
    fake_rules::g_reg = reg;
    fake_rules::g_draft = {};
    fake_rules::g_frozen = nullptr;
    fake_rules::g_active = false;
    fake_rules::g_lobby = {};
    fake_rules::g_statusCalls.clear();

    SetMod("rl-read", "");
    SetMod("rl-edit", "", R"(,"permissions":{"rules":"edit","modSettings":true})");
    SetMod("sandtide", "", R"(,"settings":[{"key":"hudScale","type":"int","default":1,"min":1,"max":3,"label":"HUD size"},
        {"key":"captions","type":"bool","default":true}])");
    SetMod("rl-target", "", R"(,"settings":[{"key":"size","type":"int","default":3,"min":1,"max":10,"label":"Size"},
        {"key":"mode","type":"enum","options":["a","b"],"default":"a","label":"Mode"},{"key":"on","type":"bool","default":true,"label":"On"}])");
    Expect(sandbox::LoadMod("rl-read") && sandbox::LoadMod("rl-edit") && sandbox::LoadMod("sandtide") && sandbox::LoadMod("rl-target"), "rules mods load");
    auto E = [](const char* mod, const std::string& code) { return Eval(mod, code); };
    const std::string kDoc =
        "local d = {format='melange-rules-1', mode='sandtide/sandworms', name='Friday', scheme={TurnTime=30000}, "
        "weapons={Bazooka={ammo=2}}, mods={sandtide={teamClockMs=120000}}} ";

    // ---- reading is free; the registry
    ExpectEq(E("rl-read", "local r = wum.rules.registry() local sand for _, m in ipairs(r.modes) do if m.id == 'sandtide/sandworms' then sand = m end end "
                          "return #r.modes, sand.title, sand.scheme, sand.settings[1].key, sand.settings[1].default, sand.settings[1].unit, sand.lock.SuddenDeath, "
                          "sand.featured[1].field, sand.presets[1].id, sand.available"),
             "21\tSandworms\tFETXT.Scheme.Sandworms\tteamClockMs\t180000\tms\t1\tRoundTime\tquick\ttrue", "registry: a declared mode");
    ExpectEq(E("rl-read", "local r = wum.rules.registry() local n = 0 for _, f in ipairs(r.fields) do if f.name == 'TurnTime' then n = f.max end end "
                          "local st for _, m in ipairs(r.mods) do if m.id == 'sandtide' then st = m end end return #r.fields > 20, n > 0, #st.match, st.version"),
             "true\ttrue\t9\t1.1.0", "registry: fields and mods");
    ExpectEq(E("rl-read", "local k, s for _, m in ipairs(wum.rules.registry().mods) do if m.id == 'kindjal' then k = m elseif m.id == 'sandtide' then s = m end end "
                          "local g = k.ai.weapons.kWeaponGraveSpade return k.ai.version, g.roles[3], g.once.note, tostring(s.ai)"),
             "1	execute	kindjal.execUsed	nil", "registry: a mod's ai block (Melange 0.21), absent when it has none");
    ExpectEq(E("rl-read", "local t for _, m in ipairs(wum.rules.registry().mods) do if m.id == 'sandtide' then t = m end end "
                          "local p = t.player return #p, p[1].key, p[1].label, p[2].key, tostring(p[2].label)"),
             "2\thudScale\tHUD size\tcaptions\tnil", "registry: a player setting carries its spice label (absent when none)");
    ExpectEq(E("rl-read", "return wum.rules.frontendScheme(), #wum.rules.schema() > 2000, wum.rules.schema():find('melange-rules-1', 1, true) ~= nil"),
             "FE.Scheme.Standard\ttrue\ttrue", "frontendScheme and schema");
    ExpectEq(E("rl-read", "local t = wum.rules.registry().teams return t.maxPerTeam, t.maxTotal, t.maxTeams, table.concat(t.spawns, ',')"), "8\t16\t4\tsafe,engine",
             "registry: the teams limits");
    ExpectEq(E("rl-read", "local p = wum.rules.teamPlan({worms = 8}, 3) return table.concat(p.counts, '/'), table.concat(p.requested, '/'), tostring(p.clamped), p.total"),
             "6/5/5\t8/8/8\ttrue\t16", "teamPlan: 8/8/8 -> 6/5/5");
    melange::levels::engine::g_fakeLevelType = 11;
    ExpectEq(E("rl-read", "return wum.rules.teamPlan({worms = 2, max = 8}, 5).refused, tostring(wum.rules.teamPlan({worms = 2}, 4).refused)"),
             std::string(melange::teams::LevelRefusal(11, 5)) + "	nil", "teamPlan: a Fort level takes 4 teams");
    melange::levels::engine::g_fakeLevelType = -1;
    ExpectEq(E("rl-read", "local p = wum.rules.teamPlan({teams = {worms = {8, 3, 3, 2}}, format = 'melange-rules-1', mode = 'x'}, 4) return table.concat(p.counts, '/'), tostring(p.clamped)"),
             "8/3/3/2\tfalse", "teamPlan: a document's teams member");
    ExpectEq(E("rl-read", "local p = wum.rules.teamPlan('{\"worms\":[0,0]}', 2, {4, 4}) return table.concat(p.counts, '/'), p.total"), "4/4\t8",
             "teamPlan: JSON text, 0 keeps the lobby's count");
    ExpectEq(E("rl-read", "local p = wum.rules.teamPlan({format = 'melange-rules-1', mode = 'x'}, 2, {3, 5}) return table.concat(p.counts, '/')"), "3/5",
             "teamPlan: a document without teams plans the lobby's counts");
    ExpectEq(E("rl-read", "local p, why, probs = wum.rules.teamPlan({worms = 9}, 2) return tostring(p), why, probs[1].path, probs[1].code, probs[1].max"),
             "nil\tinvalid\tteams.worms\trange\t8", "teamPlan: a bad worms value is a problem");
    ExpectEq(E("rl-read", "local ok = pcall(wum.rules.teamPlan, {worms = 4}, 9) return tostring(ok)"), "false", "teamPlan: nTeams outside 1..8 raises");
    ExpectEq(E("rl-read", "local ok = pcall(wum.rules.teamPlan, {worms = 4}, 0) return tostring(ok)"), "false", "teamPlan: nTeams 0 raises");
    // 0.21: the roster's AI teams start after the humans; humans plus AI at most teams.max (4 unless max 8).
    const std::string kAi = "local function ai(w, s) return {name = 'House Varkesh', level = 3, persona = 'fremen', seed = 7, worms = w, side = s} end ";
    ExpectEq(E("rl-read", kAi + "local p = wum.rules.teamPlan({max = 8, slots = 32, worms = {8, 8}, ai = {ai(6, 1), ai(6, 2), ai(6, 1)}}, 2) "
                                "return table.concat(p.counts, '/'), table.concat(p.requested, '/'), tostring(p.clamped), p.total, p.humans, p.ai, p.cap"),
             "7/7/6/6/6\t8/8/6/6/6\ttrue\t32\t2\t3\t32", "teamPlan: 2 humans x 8 + 3 AI x 6 at 32 -> 7/7/6/6/6 (DESIGN 3.13)");
    ExpectEq(E("rl-read", kAi + "local p = wum.rules.teamPlan({max = 8, slots = 32, worms = 8, ai = {ai(8, 1), ai(8, 2), ai(8, 1), ai(8, 2)}}, 4, {8, 8, 8, 8}) "
                                "return table.concat(p.counts, '/'), p.total"),
             "4/4/4/4/4/4/4/4\t32", "teamPlan: 4 humans x 8 + 4 AI x 8 at 32 -> 4 each");
    ExpectEq(E("rl-read", kAi + "local p = wum.rules.teamPlan({ai = {ai(3)}}, 2, {5, 5}) return table.concat(p.counts, '/'), p.humans, p.ai"),
             "5/5/3\t2\t1", "teamPlan: an AI team after the lobby's humans");
    ExpectEq(E("rl-read", kAi + "local p, why, probs = wum.rules.teamPlan({ai = {ai(3)}}, 4) return tostring(p), why, probs[1].path, probs[1].code"),
             "nil\tinvalid\tteams.ai\ttoo_many_teams", "teamPlan: 4 humans and an AI team without max 8");
    ExpectEq(E("rl-read", "local p, why, probs = wum.rules.teamPlan({worms = 4}, 5) return tostring(p), why, probs[1].code"),
             "nil\tinvalid\ttoo_many_teams", "teamPlan: 5 teams need max 8");
    ExpectEq(E("rl-read", "local p = wum.rules.teamPlan({max = 8}, 8, {8, 8, 8, 8, 8, 8, 8, 8}) return table.concat(p.counts, '/'), p.total"),
             "2/2/2/2/2/2/2/2\t16", "teamPlan: 8 teams at 16 (lobby counts 5..8 read)");
    ExpectEq(E("rl-read", kAi + "local p, why, probs = wum.rules.teamPlan({ai = {{name = 'A', level = 9, persona = 'x', seed = 1, worms = 2}}}, 1) "
                                "return tostring(p), why, probs[1].path, probs[1].code"),
             "nil\tinvalid\tteams.ai[0].level\trange", "teamPlan: a bad AI entry is a problem");
    // 0.21: the registry's roster limits and AI catalogues.
    ExpectEq(E("rl-read", "local t = wum.rules.registry().teams return t.maxTeams, tostring(t.aiReady)"), "4\tfalse",
             "registry: maxTeams 4 and no AI layer until the layers say otherwise");
    rl::roster::SetTeams8Ready(true);
    rl::roster::SetAiLayerReady(true);
    ExpectEq(E("rl-read", "local t = wum.rules.registry().teams return t.maxTeams, tostring(t.aiReady)"), "8\ttrue", "registry: maxTeams 8 with the 8-team layer");
    rl::roster::SetTeams8Ready(false);
    rl::roster::SetAiLayerReady(false);
    ExpectEq(E("rl-read", "local a = wum.rules.registry().ai return #a, a[1].mod, a[1].version, #a[1].levels, a[1].levels[6].label, tostring(a[1].levels[6].god), "
                          "a[1].personas[1].id, a[1].personas[1].speech, a[1].personas[1].teamNames[1], #a[1].personas[1].wormNames, a[1].personas[1].cosmetics.hat, "
                          "tostring(a[1].personas[2].hidden)"),
             "1\tmentat\t1.0.0\t6\tGod\ttrue\tfremen\tSpeechA\tHouse Varkesh\t2\tHatA\ttrue", "registry: the ai catalogue");

    // ---- writing needs permissions.rules
    for (const char* code : {"wum.rules.setDraft({})", "wum.rules.active(true)", "wum.rules.setStatus('drafting')",
                             "wum.rules.presets.save('x', {})", "wum.rules.presets.delete('x')", "wum.rules.presets.rename('x', 'y')"}) {
        const std::string r = E("rl-read", std::string("return ") + code);
        Expect(r.rfind("ERR:", 0) == 0 && r.find("permissions.rules") != std::string::npos, std::string(code) + " without the permission raises: " + r);
    }
    ExpectEq(fake_rules::g_active ? "on" : "off", "off", "and changed nothing");
    ExpectEq(E("rl-read", "return wum.rules.isActive(), wum.rules.active()"), "false\tfalse", "reading the switch is free");

    // ---- the draft: rev, conflicts, validation
    ExpectEq(E("rl-edit", "return tostring(wum.rules.draft()), select(2, wum.rules.draft())"), "nil\t0", "no draft yet: nil and rev 0");
    const std::string set1 = E("rl-edit", kDoc + "local ok, rev, hash = wum.rules.setDraft(d) return tostring(ok), rev, #hash");
    ExpectEq(set1, "true\t1\t16", "setDraft: true, the new rev, hash16");
    ExpectEq(E("rl-edit", kDoc + "local ok, why, info = wum.rules.setDraft(d, {baseRev = 0}) return tostring(ok), why, info.rev"), "false\tconflict\t1",
             "a stale baseRev gives 'conflict' with the current rev");
    ExpectEq(E("rl-edit", kDoc + "d.mods.sandtide.teamClockMs = 150000 local ok, rev = wum.rules.setDraft(d, {baseRev = 1}) return tostring(ok), rev"), "true\t2",
             "the right baseRev goes through");
    ExpectEq(E("rl-edit", kDoc + "local ok, rev = wum.rules.setDraft(d) return tostring(ok), rev"), "true\t3", "no baseRev: last writer wins");
    ExpectEq(E("rl-edit", "local d, rev = wum.rules.draft() return d.mode, d.mods.sandtide.teamClockMs, d.scheme.TurnTime, d.name, rev"),
             "sandtide/sandworms\t120000\t30000\tFriday\t3", "draft(): the document and its rev");
    ExpectEq(E("rl-edit", "local ok, why, p = wum.rules.setDraft({format='melange-rules-1', mode='nope/x'}) return tostring(ok), why, p[1].code, p[1].path"),
             "false\tinvalid\tunknown_mode\tmode", "an invalid document: its problems");
    ExpectEq(E("rl-edit", "local ok, why, p = wum.rules.setDraft({format='melange-rules-1', mode='sandtide/sandworms', scheme={TurnTime=1.5}}) "
                          "return tostring(ok), why, p[1].code"),
             "false\tinvalid\ttype", "a fraction is refused");
    ExpectEq(E("rl-edit", "return select(2, wum.rules.draft())"), "3", "refused writes leave the rev alone");
    ExpectEq(E("rl-edit", "local ok, why = wum.rules.setDraft(wum.json.encode({format='melange-rules-1', mode='vanilla/FE.Scheme.Standard'})) return tostring(ok), why, "
                          "select(2, wum.rules.draft())"),
             "true\t4\t4", "a JSON text is accepted too");

    // ---- a joiner is not the host
    fake_rules::g_lobby.inLobby = true;
    fake_rules::g_lobby.owner = false;
    ExpectEq(E("rl-edit", kDoc + "local ok, why = wum.rules.setDraft(d) return tostring(ok), why"), "false\tnot-host", "setDraft on a joiner: 'not-host'");
    ExpectEq(E("rl-edit", "local ok, why = wum.rules.setStatus('drafting') return tostring(ok), why"), "false\tnot-host", "setStatus on a joiner: 'not-host'");
    ExpectEq(E("rl-edit", "return select(2, wum.rules.draft())"), "4", "the joiner's draft file did not move");
    fake_rules::g_lobby.owner = true;
    ExpectEq(E("rl-edit", kDoc + "local ok, rev = wum.rules.setDraft(d) return tostring(ok), rev"), "true\t5", "the owner writes");
    ExpectEq(E("rl-edit", "return tostring(wum.rules.setStatus('drafting')), tostring(wum.rules.setStatus(nil)), tostring(wum.rules.setStatus('proposed'))"),
             "true\ttrue\ttrue", "the owner sets the status");
    Expect(fake_rules::g_statusCalls == std::vector<std::string>({"drafting", "", "proposed"}), "and it reached the lobby");
    {
        const std::string bad = E("rl-edit", "local ok, why, detail = wum.rules.setStatus('thinking') return tostring(ok), why, type(detail)");
        ExpectEq(bad, "false\tinvalid\tstring", "a status that is not one of the three: " + bad);
    }
    fake_rules::g_lobby = {};
    ExpectEq(E("rl-edit", "local ok, why = wum.rules.setStatus('drafting') return tostring(ok), why"), "false\tnot-in-lobby", "setStatus outside a lobby");

    // ---- validate, resolve, diff, explain
    ExpectEq(E("rl-read", kDoc + "local ok, errs, res, h = wum.rules.validate(d) return tostring(ok), #errs, res.mode, res.schemeName, res.mods.sandtide.hungry, #h, res.weapons.Bazooka[1]"),
             "true\t0\tsandtide/sandworms\tFETXT.Scheme.Sandworms\ttrue\t16\t2", "validate: ok, resolved document, hash16");
    ExpectEq(E("rl-read", "local ok, errs = wum.rules.validate({format='melange-rules-1'}) return tostring(ok), errs[1].code"), "false\tunknown_mode", "validate: problems");
    ExpectEq(E("rl-read", kDoc + "local res, h, text = wum.rules.resolve(d) local _, _, r2, h2 = wum.rules.validate(d) return h == h2, text:sub(1, 1), #text > 500"),
             "true\t{\ttrue", "resolve: the same hash, the canonical text");
    ExpectEq(E("rl-read", "local r, why, p = wum.rules.resolve({format='melange-rules-1', mode='x/y'}) return tostring(r), why, p[1].code"), "nil\tinvalid\tunknown_mode",
             "resolve: nil, 'invalid', problems");
    ExpectEq(E("rl-read", kDoc + "local c, n = wum.rules.diff(d) return n, c[1].kind .. ':' .. c[1].path .. ':' .. c[1].from .. '>' .. c[1].to, "
                                 "c[2].kind .. ':' .. c[2].path, c[3].path .. ':' .. c[3].from .. '>' .. c[3].to"),
             "3\tscheme:scheme.TurnTime:45000>30000\tweapon:weapons.Bazooka.ammo\tmods.sandtide.teamClockMs:180000>120000", "diff against the mode's defaults");
    ExpectEq(E("rl-read", kDoc + "local e = {format='melange-rules-1', mode='sandtide/sandworms', mods={sandtide={teamClockMs=150000, technique='rend'}}} "
                                 "local c, n = wum.rules.diff(d, e) local s = '' for _, x in ipairs(c) do s = s .. x.path .. ' ' .. tostring(x.from) .. '>' .. tostring(x.to) .. ';' end return n, s"),
             "4\tscheme.TurnTime 30000>45000;weapons.Bazooka.ammo 2>5;mods.sandtide.teamClockMs 120000>150000;mods.sandtide.technique player>rend;",
             "diff of two documents");
    {
        const std::string e1 = E("rl-read", kDoc + "return wum.rules.explain(d)");
        const std::string e2 = E("rl-read", kDoc + "return wum.rules.explain(d)");
        ExpectEq(e1, e2, "explain is stable");
        ExpectEq(e1,
                 "Rules: Friday\nMode: Sandworms (sandtide/sandworms)\n3 changes from the mode's defaults.\nGame style:\n- Turn time: 30 s (was 45 s)\n"
                 "Weapons:\n- Bazooka: ammo 2 (was 5)\nMod settings:\n- Sandtide, Sand clock per team: 120 s (was 180 s)\n",
                 "explain: the exact text");
    }
    ExpectEq(E("rl-read", "local t, why, p = wum.rules.explain({format='melange-rules-1', mode='x/y'}) return tostring(t), why, p[1].code"), "nil\tinvalid\tunknown_mode",
             "explain: an invalid document");
    ExpectEq(E("rl-read", "local t, why, p = wum.rules.explain(42) return tostring(t), why, p[1].code"), "nil\tinvalid\tformat", "explain: neither a table nor a text");

    // ---- the switch
    ExpectEq(E("rl-edit", "return wum.rules.active(true), wum.rules.isActive()"), "true\ttrue", "active(true)");
    Expect(fake_rules::g_active, "and the game's switch followed");
    ExpectEq(E("rl-edit", "return wum.rules.active(false)"), "false", "active(false)");
    Expect(E("rl-edit", "return wum.rules.active('yes')").rfind("ERR:", 0) == 0, "active wants a boolean");

    // ---- the lobby
    fake_rules::g_lobby = {};
    fake_rules::g_lobby.inLobby = true;
    fake_rules::g_lobby.owner = true;
    fake_rules::g_lobby.hash16 = "0123456789abcdef";
    fake_rules::g_lobby.mode = "sandtide/sandworms";
    fake_rules::g_lobby.modeTitle = "Sandworms";
    fake_rules::g_lobby.changes = 3;
    fake_rules::g_lobby.canonical = R"({"format":"melange-rules-1","mode":"sandtide/sandworms"})";
    fake_rules::g_lobby.ourAck = "ok";
    fake_rules::g_lobby.holding = true;
    fake_rules::g_lobby.why = "Bea has not agreed";
    fake_rules::g_lobby.status = "drafting";
    fake_rules::g_lobby.members = {{1, "Ann", true, true, "ok", ""}, {2, "Bea", false, false, "none", "ab;cd"}};
    ExpectEq(E("rl-read", "local l = wum.rules.lobby() return l.inLobby, l.owner, l.hash16, l.mode, l.modeTitle, l.changes, l.doc.mode, l.ourAck, l.holding, l.why, l.status, "
                          "#l.members, l.members[1].name, l.members[1].self, l.members[2].ack, l.members[2].applied, l.members[2].id"),
             "true\ttrue\t0123456789abcdef\tsandtide/sandworms\tSandworms\t3\tsandtide/sandworms\tok\ttrue\tBea has not agreed\tdrafting\t2\tAnn\ttrue\tnone\tab;cd\t2",
             "lobby(): the owner's rules, the hold and the members");
    fake_rules::g_lobby = {};
    ExpectEq(E("rl-read", "local l = wum.rules.lobby() return l.inLobby, l.hash16, #l.members, tostring(l.doc)"), "false\t\t0\tnil", "lobby(): outside a lobby");

    // ---- the frozen document: match() and setting()
    ExpectEq(E("rl-read", "return tostring(wum.rules.match())"), "nil", "match(): nil without rules");
    ExpectEq(E("sandtide", "return wum.rules.setting('teamClockMs'), wum.rules.setting('technique'), wum.rules.setting('hungry')"), "180000\tplayer\ttrue",
             "setting(): the declared defaults without rules");
    {
        rl::Resolved r;
        const auto problems = rl::ValidateText(
            R"({"format":"melange-rules-1","mode":"sandtide/sandworms","mods":{"sandtide":{"teamClockMs":120000,"technique":"gnaw","hungry":false}}})", *reg, &r);
        Expect(problems.empty(), "the frozen fixture resolves");
        auto m = std::make_shared<rl::MatchRules>();
        m->canonical = r.canonical, m->sha256 = r.sha256, m->hash16 = r.hash16, m->mode = r.mode, m->schemeName = r.schemeName, m->source = "lobby";
        fake_rules::g_frozen = m;
        ExpectEq(E("sandtide", "return wum.rules.setting('teamClockMs'), wum.rules.setting('technique'), wum.rules.setting('hungry'), math.type(wum.rules.setting('teamClockMs'))"),
                 "120000\tgnaw\tfalse\tinteger", "setting(): the frozen values");
        ExpectEq(E("sandtide", "local a, b = wum.rules.setting('nope') return tostring(a), b"), "nil\tundeclared", "setting(): undeclared");
        ExpectEq(E("rl-read", "local a, b = wum.rules.setting('teamClockMs') return tostring(a), b"), "nil\tundeclared", "setting(): another mod's key is not its own");
        const std::string match = E("rl-read", "local d, h, src = wum.rules.match() return d.mode, d.mods.sandtide.teamClockMs, #h, src");
        ExpectEq(match, "sandtide/sandworms\t120000\t16\tlobby", "match(): the frozen document, its hash and source");
        Expect(E("rl-read", "local d = wum.rules.match() d.mode = 'x' return 1").rfind("ERR:", 0) == 0, "match() is read only");
        ExpectEq(E("rl-read", "wum.rules.match() return 1"), "1", "and reading it is free");
    }
    fake_rules::g_frozen = nullptr;

    // ---- presets: a round trip leaves the exact file set
    const fs::path pdir = fs::path(fake_rules::g_dir) / "presets";
    std::error_code ec;
    fs::remove_all(pdir, ec);
    auto files = [&] {
        std::set<std::string> out;
        for (fs::directory_iterator it(pdir, ec), end; !ec && it != end; it.increment(ec)) out.insert(it->path().filename().string());
        return out;
    };
    ExpectEq(E("rl-read", "return #wum.rules.presets.list()"), "0", "no presets yet");
    ExpectEq(E("rl-edit", kDoc + "local ok, slug = wum.rules.presets.save('Friday Night', d) return tostring(ok), slug"), "true\tfriday-night", "presets.save: the slug");
    Expect(files() == std::set<std::string>({"friday-night.json"}), "the folder holds exactly friday-night.json");
    ExpectEq(E("rl-edit", kDoc + "local ok, why = wum.rules.presets.save('Friday Night', d) return tostring(ok), why"), "false\texists", "save over an existing one: 'exists'");
    ExpectEq(E("rl-edit", kDoc + "d.scheme.TurnTime = 20000 local ok, slug = wum.rules.presets.save('friday night', d, true) return tostring(ok), slug"),
             "true\tfriday-night", "save with overwrite");
    ExpectEq(E("rl-read", "local l = wum.rules.presets.list() local p = l[1] return #l, p.slug, p.name, p.mode, p.changes, p.valid, p.modified > 1700000000, p.bytes > 50"),
             "1\tfriday-night\tfriday night\tsandtide/sandworms\t3\ttrue\ttrue\ttrue", "presets.list");
    ExpectEq(E("rl-read", "local d, name = wum.rules.presets.load('friday-night') return d.scheme.TurnTime, d.mods.sandtide.teamClockMs, name"),
             "20000\t120000\tfriday night", "presets.load");
    ExpectEq(E("rl-read", "local d, why = wum.rules.presets.load('nope') return tostring(d), why"), "nil\tnot-found", "load: not found");
    ExpectEq(E("rl-read", "local d, why = wum.rules.presets.load('../draft') return tostring(d), why"), "nil\tnot-found", "load: a slug is not a path");
    ExpectEq(E("rl-edit", "local ok, why, p = wum.rules.presets.save('Bad', {format='melange-rules-1', mode='x/y'}) return tostring(ok), why, p[1].code"),
             "false\tinvalid\tunknown_mode", "save: an invalid document");
    ExpectEq(E("rl-edit", kDoc + "local ok, why = wum.rules.presets.save('!!!', d) return tostring(ok), why"), "false\tbad-name", "save: a name with no slug");
    Expect(files() == std::set<std::string>({"friday-night.json"}), "refused saves leave nothing behind");
    ExpectEq(E("rl-edit", "local ok, slug = wum.rules.presets.rename('friday-night', 'Saturday') return tostring(ok), slug"), "true\tsaturday", "presets.rename");
    Expect(files() == std::set<std::string>({"saturday.json"}), "the renamed preset is the only file");
    ExpectEq(E("rl-edit", "return tostring(wum.rules.presets.delete('saturday')), tostring(wum.rules.presets.delete('saturday'))"), "true\tfalse", "presets.delete");
    Expect(files().empty(), "the preset round trip leaves the folder empty");
    fs::remove_all(pdir, ec);
    // A hand-written invalid preset is listed with its errors and does not load.
    fs::create_directories(pdir, ec);
    {
        std::ofstream f(pdir / "odd.json", std::ios::binary);
        f << R"({"format":"melange-rules-1","mode":"gone/none"})";
    }
    ExpectEq(E("rl-read", "local l = wum.rules.presets.list() return #l, l[1].valid, l[1].errors[1].code"), "1\tfalse\tunknown_mode", "an invalid preset is listed with its errors");
    ExpectEq(E("rl-read", "local d, why, p = wum.rules.presets.load('odd') return tostring(d), why, p[1].code"), "nil\tinvalid\tunknown_mode", "and refuses to load");
    fs::remove_all(pdir, ec);

    // ---- wum.config.getFor / setFor
    fake::g_config.clear();
    Expect(E("rl-read", "return wum.config.getFor('rl-target', 'size')").rfind("ERR:", 0) == 0, "getFor needs permissions.modSettings");
    Expect(E("rl-read", "return wum.config.setFor('rl-target', 'size', 4)").rfind("ERR:", 0) == 0, "setFor needs permissions.modSettings");
    ExpectEq(E("rl-edit", "return wum.config.getFor('rl-target', 'size'), wum.config.getFor('rl-target', 'mode'), wum.config.getFor('rl-target', 'on')"), "3\ta\ttrue",
             "getFor: the target's defaults, typed");
    ExpectEq(E("rl-edit", "return tostring(wum.config.setFor('rl-target', 'size', 7)), wum.config.getFor('rl-target', 'size')"), "true\t7", "setFor");
    ExpectEq(fake::g_config["Mod.rl-target/size"], "7", "stored in the target's [Mod.rl-target]");
    ExpectEq(E("rl-edit", "local a, b = wum.config.setFor('rl-target', 'size', 11) return tostring(a), b"), "false\twum.config: size is out of range", "setFor: out of range");
    ExpectEq(E("rl-edit", "local a, b = wum.config.setFor('rl-target', 'mode', 'c') return tostring(a), b"), "false\twum.config: 'c' is not an option of mode", "setFor: not an option");
    ExpectEq(E("rl-edit", "local a, b = wum.config.setFor('rl-target', 'on', 1) return tostring(a), b"), "false\twum.config: on expects a boolean", "setFor: wrong type");
    ExpectEq(E("rl-edit", "local a, b = wum.config.setFor('rl-target', 'nope', 1) return tostring(a), b"), "false\tundeclared", "setFor: undeclared setting");
    ExpectEq(E("rl-edit", "local a, b = wum.config.setFor('nobody', 'size', 1) return tostring(a), b"), "false\tunknown-mod", "setFor: unknown mod");
    ExpectEq(E("rl-edit", "local a, b = wum.config.getFor('nobody', 'size') return tostring(a), b"), "nil\tunknown-mod", "getFor: unknown mod");
    ExpectEq(fake::g_config["Mod.rl-target/size"], "7", "refused sets changed nothing");
    // Match settings are not player settings: setFor cannot reach them.
    ExpectEq(E("rl-edit", "local a, b = wum.config.setFor('sandtide', 'teamClockMs', 60000) return tostring(a), b"), "false\tundeclared", "setFor cannot write a match setting");

    // ---- a local match with the draft
    Expect(E("rl-read", "return wum.rules.start({humans = 1})").rfind("ERR:", 0) == 0 && fake_local::g_humans == 0, "start needs permissions.rules");
    Expect(E("rl-edit", "return wum.rules.start({humans = 5})").rfind("ERR:", 0) == 0 && E("rl-edit", "return wum.rules.start({})").rfind("ERR:", 0) == 0 &&
               E("rl-edit", "return wum.rules.start({humans = 1, map = 3})").rfind("ERR:", 0) == 0 && fake_local::g_humans == 0,
           "start: humans 1 to 4, map a text");
    ExpectEq(E("rl-edit", "return tostring(wum.rules.start({humans = 2, map = 'Multi.One'}))"), "true", "start: accepted");
    Expect(fake_local::g_humans == 2 && fake_local::g_map == "Multi.One", "start: the people and the map arrive");
    Expect(E("rl-edit", "return tostring(wum.rules.start({humans = 1}))") == "true" && fake_local::g_map.empty(), "start: no map is any map");
    fake_local::g_refuse = fake_local::g_can = "in_lobby";
    fake_local::g_status.op = {"start", 3, true, "", ""};
    ExpectEq(E("rl-edit", "local a, b, c = wum.rules.start({humans = 1}) return tostring(a), b, c"), "false\tin_lobby\tbecause", "start: refused with why");
    ExpectEq(E("rl-read", "local s = wum.rules.startStatus() return s.can, tostring(s.pending), s.error, s.seq"), "in_lobby\ttrue\t\t3", "startStatus");
    ExpectEq(E("rl-read", "local m = wum.rules.maps() return #m, m[1].id, m[2].title, tostring(m[2].mod)"), "2\tMulti.One\tTwo\ttrue", "maps");

    // ---- the event melange.rules
    ExpectEq(E("rl-edit", "evlog = {} wum.events.on('melange.rules', function(p) evlog[#evlog + 1] = p.type .. (p.rev and (':' .. p.rev) or '') end) return #evlog"), "0", "a listener");
    Frames(1);   // primes the state, emits nothing
    fake_rules::g_draft.rev += 1;
    Frames(8);
    ExpectEq(E("rl-edit", "return table.concat(evlog, ',')"), "draft:" + std::to_string(fake_rules::g_draft.rev), "a draft change is announced");
    fake_rules::g_lobby.inLobby = true;
    fake_rules::g_lobby.owner = true;
    fake_rules::g_lobby.hash16 = "aaaaaaaaaaaaaaaa";
    fake_rules::g_lobby.holding = true;
    fake_rules::g_lobby.why = "Bea has not agreed";
    fake_rules::g_apply.serial = 4;
    fake_rules::g_apply.ok = true;
    fake_rules::g_lobby.mismatches = 1;
    Frames(8);
    const std::string ev = E("rl-edit", "return table.concat(evlog, ',')");
    Expect(ev.find(",lobby") != std::string::npos && ev.find(",hold") != std::string::npos && ev.find(",applied") != std::string::npos &&
               ev.find(",mismatch") != std::string::npos,
           "lobby, hold, applied and mismatch events: " + ev);
    Frames(20);
    ExpectEq(E("rl-edit", "return table.concat(evlog, ',')"), ev, "nothing is repeated while nothing changes");
    fake_rules::g_lobby = {};
    fake_rules::g_apply = {};

    sandbox::UnloadMod("rl-read");
    sandbox::UnloadMod("rl-edit");
    sandbox::UnloadMod("sandtide");
    sandbox::UnloadMod("rl-target");
    fake_rules::g_reg = nullptr;
}
