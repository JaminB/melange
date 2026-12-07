// sandbox_selftest cases for the Melange 0.21 world reads (core-reads). Included in the test file's anonymous namespace;
// defines TestWorldReads(). The honesty rules are proved here through the Lua face a mod actually calls: no read
// returns crate contents without the reader's Crate Spy, a mine's fuse or dud state, or an enemy team's inventory.
void TestWorldReads() {
    namespace gs = gamestate;
    gs::Snapshot& s = gs::g_snapshot;
    s = {};
    s.match.inMatch = true;
    s.match.currentTeam = 0;
    s.match.activeWorm = 0;
    s.match.windSpeed = 4.5e-5f;
    s.match.windDir = 3.0f;
    s.teamCount = 3;
    for (int i = 0; i < 3; ++i) {
        s.teams[i] = {};
        s.teams[i].slot = static_cast<uint8_t>(i);
        s.teams[i].active = true;
        snprintf(s.teams[i].name, sizeof s.teams[i].name, "T%d", i);
    }
    s.teams[0].local = true;   // this machine plays team 0
    s.teams[0].alliance = 0;
    s.teams[1].alliance = 1;   // the enemy
    s.teams[2].alliance = 0;   // an ally on another machine
    s.wormCount = 1;
    s.worms[0] = {};
    s.worms[0].slot = 0;
    s.worms[0].alive = s.worms[0].active = true;
    s.worms[0].physicsState = 2;
    s.wormMore[0].poisonRate = 5;
    s.worms[0].weapon = -1;
    strcpy(s.worms[0].name, "Varo");
    gs::g_readable = true;

    // rows: alliance, wind, worm state
    ExpectEq(Eval(nullptr, "local t = wum.game.teams() return t[1].alliance, t[2].alliance, t[3].alliance"), "0\t1\t0",
             "teams()[i].alliance");
    ExpectEq(Eval(nullptr, "local w = wum.game.match().wind return string.format('%.6g %.6g', w.speed, w.dir)"), "4.5e-05 3",
             "match().wind is the exact on-screen wind");
    gs::reads::g_observed = 0;
    ExpectEq(Eval(nullptr, "local w = wum.game.worms()[1] return w.state, w.physicsState, w.anchored, w.moveScale.walk, "
                           "w.moveScale.jump, w.poisoned"),
             "backflipping\t2\ttrue\t0.5\t1\ttrue", "worm state, anchored, moveScale and poisoned");
    Expect(gs::reads::g_observed == 1, "worms() feeds the movement tracker once a call");

    // var: the allow-list
    ExpectEq(Eval(nullptr, "return wum.game.var('Gravity')"), "-0.00025", "var: an allowed value");
    ExpectEq(Eval(nullptr, "return wum.game.var('Gravity.Slow')"), "nil\tunavailable", "var: allowed but unreadable");
    for (const char* hidden : {"Mine.DudProbability", "Mine.MaxFuse", "Inventory1.WeaponDelays", "Crate.Contents", "gravity",
                               "Wind.Speed", "RandomSeed"}) {
        ExpectEq(Eval(nullptr, std::string("return wum.game.var('") + hidden + "')"), "nil\tnot-allowed",
                 std::string("var refuses ") + hidden);
    }

    // sweep: arguments, results, budget
    gs::g_sweepCalls = 0;
    Expect(Eval(nullptr, "return wum.game.sweep({0,0,0}, {1,0,0})").rfind("ERR:", 0) == 0, "sweep needs p, v and a");
    Expect(Eval(nullptr, "return wum.game.sweep({0,0,0}, {1,0,0}, {0,0/0,0})").rfind("ERR:", 0) == 0, "sweep refuses NaN");
    Expect(Eval(nullptr, "return wum.game.sweep({0,0,0}, {1,0,0}, {0,0,0}, 10001)").rfind("ERR:", 0) == 0,
           "sweep refuses maxMs over 10000");
    Expect(gs::g_sweepCalls == 0, "bad sweep arguments never reach the engine");
    gs::g_sweepResult = gs::LandRayResult::Miss;
    ExpectEq(Eval(nullptr, "return select('#', wum.game.sweep({x=1,y=2,z=3}, {0.5,0,0}, {0,-0.00015,0}, 2500))"), "1",
             "sweep miss is one nil");
    Expect(gs::g_sweepP.y == 2.f && gs::g_sweepV.x == 0.5f && gs::g_sweepA.y == -0.00015f && gs::g_sweepMaxMs == 2500,
           "sweep passes p, v, a and maxMs through");
    gs::g_sweepResult = gs::LandRayResult::Hit;
    gs::g_sweepHit = gs::SweepHit{true, 1234.5f, {10.f, 20.f, 30.f}, -1, false};
    ExpectEq(Eval(nullptr, "local h = wum.game.sweep({0,0,0}, {1,0,0}, {0,0,0}) return h.t, h.x, h.y, h.z, h.frame, h.inside"),
             "1234.5\t10\t20\t30\t-1\tfalse", "sweep hit fields");
    Expect(gs::g_sweepMaxMs == 10000, "sweep defaults to 10000 ms for a path that never falls to the sea");
    Eval(nullptr, "return wum.game.sweep({0,1000,0}, {0,-1,0}, {0,0,0})");
    Expect(gs::g_sweepMaxMs > 900 && gs::g_sweepMaxMs < 1100, "sweep defaults to the time to the sea");
    gs::g_sweepBudget = 2;
    ExpectEq(Eval(nullptr, "local r, n, why = wum.game.sweepBatch({{p={0,0,0},v={1,0,0},a={0,0,0}}, "
                           "{p={0,0,0},v={1,0,0},a={0,0,0},maxMs=50}, {p={0,0,0},v={1,0,0},a={0,0,0}}}) "
                           "return #r, n, why, r[1].t"),
             "2\t2\tbudget\t1234.5", "sweepBatch stops at the frame budget and says how many ran");
    gs::g_sweepBudget = 1 << 30;
    gs::g_sweepResult = gs::LandRayResult::Miss;
    ExpectEq(Eval(nullptr, "local r, n, why = wum.game.sweepBatch({{p={0,0,0},v={1,0,0},a={0,0,0}}}) return r[1], n, why"),
             "false\t1\tnil", "sweepBatch: false for a miss");
    gs::g_sweepResult = gs::LandRayResult::Budget;
    ExpectEq(Eval(nullptr, "return wum.game.sweep({0,0,0}, {1,0,0}, {0,0,0})"), "nil\tbudget", "sweep over budget");
    gs::g_sweepResult = gs::LandRayResult::Unavailable;

    // entities: a crate with contents, a live mine with a fuse in memory, a sheep, a super sheep, a sentry, a barrel, a worm
    gs::g_entities.clear();
    auto add = [](gs::EntityKind k, const char* type, const char* label) -> gs::Entity& {
        gs::Entity e{};
        e.kind = k;
        e.handle = static_cast<uint32_t>(gs::g_entities.size() + 1);
        e.object = 0x1000 + e.handle;
        e.hasPos = true;
        e.contents = -1;
        strcpy(e.type, type);
        strcpy(e.label, label);
        gs::g_entities.push_back(e);
        return gs::g_entities.back();
    };
    add(gs::EntityKind::Crate, "CrateLogicEntity", "").contents = 9;
    {
        gs::Entity& m = add(gs::EntityKind::Projectile, "ParabolicPayloadLogicEntity", "Landmine");
        m.motion = gs::Entity::Motion::Parabolic;
        m.livePos = {1.f, 2.f, 3.f};
    }
    {
        gs::Entity& sh = add(gs::EntityKind::Projectile, "JumpingPayloadLogicEntity", "Sheep");
        sh.motion = gs::Entity::Motion::Parabolic;
        sh.p0 = {0.f, 100.f, 0.f};
        sh.v0 = {0.1f, 0.2f, 0.f};
        sh.a = {0.f, -0.00025f, 0.f};
        sh.t0 = 4000;
        sh.livePos = {5.f, 6.f, 7.f};
        sh.liveVel = {0.1f, 0.f, 0.f};
    }
    add(gs::EntityKind::Projectile, "FlyingPayloadLogicEntity", "SuperSheep").motion = gs::Entity::Motion::Raw;
    add(gs::EntityKind::Other, "NewSentryGunLogicEntity", "");
    add(gs::EntityKind::Barrel, "OilDrumLogicEntity", "");
    add(gs::EntityKind::Worm, "WXWormLogicEntity", "Varo");
    add(gs::EntityKind::Projectile, "ParabolicPayloadLogicEntity", "Bazooka").motion = gs::Entity::Motion::Parabolic;
    gs::g_simTime = 5000;
    ExpectEq(Eval(nullptr, "local e = wum.game.entities() local k = {} for i, x in ipairs(e) do k[#k+1] = x.kind end "
                           "return table.concat(k, ','), e.now"),
             "crate,mine,walker,flyer,sentry,barrel,projectile\t5000", "entities: every kind, worms left out");
    ExpectEq(Eval(nullptr, "local e = wum.game.entities({'walker','sentry'}) return #e, e[1].kind, "
                           "string.format('%.6g %.6g %.6g %.6g', e[1].pos.x, e[1].vel.x, e[1].p0.y, e[1].a.y), e[1].motion, "
                           "e[1].t0, e[2].pos.z"),
             "2	walker	5 100 100 -0.00025	parabolic	4000	9",
             "entities: a walker's live position (velocity per second) and its parabolic model; a sentry's position");
    s.teamMore[0].crateSpy = false;
    ExpectEq(Eval(nullptr, "return tostring(wum.game.entities('crate')[1].contents)"), "nil",
             "no crate contents without the reader's Crate Spy");
    s.teamMore[1].crateSpy = true;  // the ENEMY has Crate Spy: still nothing for team 0
    ExpectEq(Eval(nullptr, "return tostring(wum.game.entities('crate')[1].contents)"), "nil",
             "another team's Crate Spy shows this reader nothing");
    ExpectEq(Eval(nullptr, "return tostring(wum.game.entities('crate', 1))"), "nil",
             "a viewer this machine does not play is refused (entities is nil)");
    s.teamMore[0].crateSpy = true;
    ExpectEq(Eval(nullptr, "return wum.game.entities('crate')[1].contents"), "kWeaponHomingMissile",
             "crate contents while the reader's own Crate Spy is active");
    s.teamMore[0].crateSpy = s.teamMore[1].crateSpy = false;
    ExpectEq(Eval(nullptr, "local m = wum.game.entities('mine')[1] local k = {} for n in pairs(m) do k[#k+1] = n end "
                           "table.sort(k) return table.concat(k, ',')"),
             "a,handle,kind,label,motion,p0,pos,t0,type,v0,vel", "a mine row has position and motion only: no fuse, dud or owner field");
    Expect(Eval(nullptr, "return wum.game.entities('nope')").rfind("ERR:", 0) == 0, "entities refuses an unknown kind");

    // ammo: own and allied only
    gs::reads::g_ammoCalls = 0;
    ExpectEq(Eval(nullptr, "local a = wum.game.ammo(0) return a.kWeaponBazooka, a.kWeaponGrenade"), "-1\t3", "own ammo");
    ExpectEq(Eval(nullptr, "local a = wum.game.ammo(2) return a.kWeaponGrenade"), "5", "an allied team's ammo");
    const int before = gs::reads::g_ammoCalls;
    ExpectEq(Eval(nullptr, "return wum.game.ammo(1)"), "nil\tnot-allied", "an enemy team's ammo is refused");
    ExpectEq(Eval(nullptr, "return wum.game.ammo(1, 1)"), "nil\tnot-local",
             "naming the enemy as the viewer is refused (a viewer is a team this machine plays)");
    ExpectEq(Eval(nullptr, "return wum.game.ammo(1, 2)"), "nil\tnot-local", "naming a remote ally as the viewer is refused");
    Expect(gs::reads::g_ammoCalls == before, "a refused ammo read never reaches the engine");
    ExpectEq(Eval(nullptr, "return wum.game.ammo(7)"), "nil\tno-team", "ammo of a team that does not exist");
    s.match.currentTeam = 1;   // the enemy's turn: the default viewer is still this machine's only team
    ExpectEq(Eval(nullptr, "return wum.game.ammo(1)"), "nil\tnot-allied", "enemy ammo refused on the enemy's own turn too");
    s.teams[2].local = true;   // two local teams (hot seat): no default viewer
    ExpectEq(Eval(nullptr, "return wum.game.ammo(0)"), "nil\tno-viewer", "two local teams: the viewer must be named");
    ExpectEq(Eval(nullptr, "return wum.game.ammo(1, 0)"), "nil\tnot-allied", "named viewer: enemy still refused");
    s.teams[2].local = false;
    s.match.currentTeam = 0;

    // weapon: read only
    ExpectEq(Eval(nullptr, "local w = wum.game.weapon('kWeaponBazooka') return w:get('WormDamageMagnitude'), "
                           "w.get('IsLowGravity'), w.set"),
             "50\ttrue\tnil", "weapon(name):get(field), and no set");
    ExpectEq(Eval(nullptr, "return wum.game.weapon('kWeaponBazooka'):get('Nope')"), "nil\tunknown field", "weapon: unknown field");
    ExpectEq(Eval(nullptr, "return wum.game.weapon('Inventory.Team2')"), "nil\tunknown weapon", "weapon: never an inventory container");
    ExpectEq(Eval(nullptr, "return wum.game.weapon('kWeaponNope')"), "nil\tunknown weapon", "weapon: unknown weapon");

    gs::g_entities.clear();
    s = {};
    gs::g_readable = false;
}
