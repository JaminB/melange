// Every field of Melange 0.20's gamestate::Snapshot as text. Included twice: in gamestate_v020_reader.cpp with release
// 0.20.0's header (namespace GS = the old types), in gamestate_selftest.cpp with today's.
std::string DescribeSnapshot(const GS::Snapshot& s) {
    std::string o;
    auto num = [&](double v) {
        char b[40];
        snprintf(b, sizeof b, "%.9g ", v);
        o += b;
    };
    auto vec = [&](const GS::Vec3& v) { num(v.x), num(v.y), num(v.z); };
    auto str = [&](const char* t) { o += std::string("'") + t + "' "; };
    const GS::Match& m = s.match;
    num(static_cast<double>(s.frame)), num(s.matchSerial), num(m.inMatch), num(m.online), num(m.currentTeam), num(m.activeWorm);
    num(m.turnMs), num(m.turnMsLeft), num(m.roundMs), num(m.roundMsLeft), num(m.windSpeed), num(m.windDir), num(m.waterLevel);
    num(m.turnsStarted), num(m.suddenDeath), str(m.theme), num(m.haveLand), vec(m.landMin), vec(m.landMax);
    o += "teams ", num(s.teamCount);
    for (int i = 0; i < s.teamCount && i < 4; ++i) {
        const GS::Team& t = s.teams[i];
        num(t.slot), num(t.colour), num(t.alliance), num(t.roundsWon), num(t.active), num(t.ai), num(t.local), num(t.score);
        str(t.name), str(t.voice);
    }
    o += "worms ", num(s.wormCount);
    for (int i = 0; i < s.wormCount && i < 32; ++i) {
        const GS::Worm& w = s.worms[i];
        num(w.slot), num(w.team), num(w.posInTeam), num(w.active), num(w.alive), num(w.health), num(w.physicsState), num(w.weapon);
        vec(w.pos), vec(w.vel), num(w.yaw), str(w.name), num(w.aim), str(w.voice);
    }
    return o;
}
