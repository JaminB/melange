// Module "T8Hud" (task t8-hud, docs/teams8-re.md "HUD and results"): the HUD of teams 5..8.
//
// The game's own HUD is bounded to teams 1..4 (EnergyBarManager, HealthPreview and WormHealthName keep their 4-entry
// arrays; the guards in init_patches.inc leave a worm of team 5..8 out of their sums). In a match with more than four teams
// Melange draws what the game does not:
//   - a team bar for each of teams 5..8, under the vanilla bars: the team's colour (its alliance's), name, the worms
//     alive, and a bar that follows the team's health;
//   - when the match ends, a results overlay listing EVERY team (the game's results screen lists teams 1..4 only), until
//     Return, Escape or Space is pressed or the next match loads.
// Everything is read from gamestate::Read (the same worms and teams wum.game reads), never written. A 4-team match draws nothing.
#include <windows.h>

#include <cstdio>
#include <string_view>
#include <cstring>

#include "core/log.h"
#include "core/module.h"
#include "melange/draw.h"
#include "melange/gamestate.h"
#include "melange/render.h"
#include "melange/testcmd.h"
#include "teams/t8/t8.h"
#include "teams/t8/t8_hud_logic.h"

namespace {
using namespace melange;
namespace hud = melange::teams::t8::hud;

struct Cache {
    uint32_t serial = 0;
    int total = 0;
    int slots[hud::kMaxTeams];
    hud::Energy e[hud::kMaxTeams];
    char name[hud::kMaxTeams][32];
    int maxHealth[hud::kMaxTeams];
    bool valid = false;
};
Cache g_cur;                // the match being played
Cache g_final;              // the last 8-team match's final numbers, for the overlay
bool g_wasMatch = false;
bool g_overlay = false;
uint64_t g_overlaySince = 0;
bool g_keyHeld = false;
uint64_t g_barFrames = 0, g_overlayFrames = 0;
bool g_loggedBars = false;
bool g_force = false;       // teams.t8hud overlay: draw the overlay over a running match (a test of the drawing)

void Gather(const gamestate::Snapshot& s, Cache* c) {
    const int n = std::min(s.TeamTotal(), hud::kMaxTeams);
    if (s.matchSerial != c->serial || n != c->total) {
        *c = Cache{};
        c->serial = s.matchSerial;
    }
    c->total = n;
    for (int i = 0; i < n; ++i) {
        const gamestate::Team& t = s.TeamAt(i);
        hud::Energy& e = c->e[i];
        e = hud::Energy{};
        e.slot = i;
        e.alliance = t.alliance;
        e.colour = t.colour;
        e.active = t.active;
        std::snprintf(c->name[i], sizeof c->name[i], "%s", t.name);
    }
    for (int w = 0; w < s.wormCount && w < 32; ++w) {
        const gamestate::Worm& wm = s.worms[w];
        if (wm.team >= n) continue;
        hud::Energy& e = c->e[wm.team];
        if (!wm.active) continue;
        ++e.worms;
        if (wm.alive) {
            ++e.alive;
            e.health += wm.health;
        }
    }
    for (int i = 0; i < n; ++i) c->maxHealth[i] = std::max(c->maxHealth[i], c->e[i].health);
    c->valid = true;
}

void Text(float x, float y, const char* t, uint32_t col, float px) {
    draw::HudText(x + 1.f, y + 1.f, t, 0xff000000u, px);  // a shadow, as the game's own labels
    draw::HudText(x, y, t, col, px);
}

void DrawBars(const Cache& c) {
    int w = 0, h = 0;
    render::WindowSize(&w, &h);
    if (w <= 0 || h <= 0) return;
    const hud::Layout l = hud::MakeLayout(w, h, 252.f * (static_cast<float>(h) / 720.f));
    const float s = l.scale;
    for (int slot = hud::kFirstTeam; slot < c.total; ++slot) {
        const int i = slot - hud::kFirstTeam;
        const hud::Energy& e = c.e[slot];
        if (!e.active) continue;
        const uint32_t col = hud::AllianceColour(e.alliance);
        const hud::Rect& b = l.bar[i];
        const hud::Rect& t = l.label[i];
        const float fill = e.alive > 0 ? hud::Fill(e.health, c.maxHealth[slot]) : 0.f;
        draw::HudRect(b.x0 - 2.f * s, b.y0 - 2.f * s, b.x1 + 2.f * s, b.y1 + 2.f * s, 0xff16080eu, true);   // the outline
        draw::HudRect(b.x0, b.y0, b.x1, b.y1, 0xff603045u, true);                                           // the track
        if (fill > 0.f) draw::HudRect(b.x0, b.y0, b.x0 + (b.x1 - b.x0) * fill, b.y1, col, true);
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.14s", c.name[slot]);
        Text(t.x0, t.y0, buf, e.alive > 0 ? 0xffdcf6ffu : 0xffc0a8b4u, 13.f * s);
        std::snprintf(buf, sizeof buf, "%d", e.alive);   // the counter: worms alive
        Text(t.x1 - 10.f * s * static_cast<float>(std::strlen(buf)), t.y0, buf, 0xff2ed9ffu, 13.f * s);
    }
    ++g_barFrames;
}

void DrawOverlay(const Cache& c) {
    int w = 0, h = 0;
    render::WindowSize(&w, &h);
    if (w <= 0 || h <= 0) return;
    const float s = static_cast<float>(h) / 720.f;
    hud::Energy e[hud::kMaxTeams];
    int idx[hud::kMaxTeams];
    for (int i = 0; i < c.total; ++i) e[i] = c.e[i];
    hud::Standings(e, c.total, idx);
    const float pw = 420.f * s, rowH = 30.f * s, ph = rowH * static_cast<float>(c.total) + 64.f * s;
    const float x0 = static_cast<float>(w) - pw - 24.f * s, y0 = 90.f * s;
    draw::HudRect(x0, y0, x0 + pw, y0 + ph, 0xe03a1a2au, true);
    draw::HudRect(x0, y0, x0 + pw, y0 + ph, 0xff1a7affu, false, 3.f * s);
    Text(x0 + 14.f * s, y0 + 8.f * s, "All teams", 0xff2ed9ffu, 18.f * s);
    bool winners[4] = {false, false, false, false};   // only a decided match has winners
    if (hud::AlliancesAlive(e, c.total) == 1)
        for (int i = 0; i < c.total; ++i) if (e[i].alive > 0) winners[e[i].alliance & 3] = true;
    for (int r = 0; r < c.total; ++r) {
        const int slot = idx[r];
        const hud::Energy& t = e[slot];
        const float y = y0 + 40.f * s + rowH * static_cast<float>(r);
        draw::HudRect(x0 + 14.f * s, y + 3.f * s, x0 + 28.f * s, y + 19.f * s, hud::AllianceColour(t.alliance), true);
        char buf[96];
        std::snprintf(buf, sizeof buf, "%d. %.16s", r + 1, c.name[slot]);
        Text(x0 + 38.f * s, y, buf, 0xffdcf6ffu, 15.f * s);
        std::snprintf(buf, sizeof buf, "%d/%d worms  %d hp%s", t.alive, t.worms, t.health, winners[t.alliance & 3] ? "  WIN" : "");
        Text(x0 + 200.f * s, y + 1.f * s, buf, winners[t.alliance & 3] ? 0xff2ed9ffu : 0xffe3c1cfu, 13.f * s);
    }
    Text(x0 + 14.f * s, y0 + ph - 20.f * s, "Enter, Esc or Space closes this list", 0xffc0a8b4u, 11.f * s);
    if (++g_overlayFrames == 1) LOG_INFO("[t8hud] overlay drawing (%d teams)", c.total);
}

bool KeyDown() {
    return (GetAsyncKeyState(VK_RETURN) & 0x8000) || (GetAsyncKeyState(VK_ESCAPE) & 0x8000) || (GetAsyncKeyState(VK_SPACE) & 0x8000);
}

void OnDraw(render::Stage stage, void*) {
    gamestate::Snapshot snap;
    const bool read = gamestate::Available() && gamestate::Read(&snap);
    const bool inMatch = read && snap.match.inMatch && snap.TeamTotal() > hud::kFirstTeam && teams::t8::Mode() == teams::t8::kMaxTeams;
    if (stage == render::Stage::Hud) {
        if (inMatch) {
            Gather(snap, &g_cur);
            g_final = g_cur;
            g_wasMatch = true;
            g_overlay = false;
            DrawBars(g_cur);
            if (!g_loggedBars) {
                g_loggedBars = true;
                LOG_INFO("[t8hud] drawing the bars of teams 5..%d (%d teams)", g_cur.total, g_cur.total);
            }
        }
        return;
    }
    if (g_force && g_cur.valid) {
        DrawOverlay(g_cur);
        return;
    }
    // Screen: the results overlay. The match VM is gone (scene "menu") while the game's own results screen is up.
    if (inMatch) return;
    const bool anyMatch = read && snap.match.inMatch;
    if (g_wasMatch && !anyMatch && g_final.valid) {
        g_wasMatch = false;
        hud::Energy e[hud::kMaxTeams];
        for (int i = 0; i < g_final.total; ++i) e[i] = g_final.e[i];
        if (hud::AlliancesAlive(e, g_final.total) > 1) {   // left through the menu: not a results screen
            LOG_INFO("[t8hud] match closed undecided: no results overlay");
            return;
        }
        g_overlay = true;
        g_overlaySince = GetTickCount64();
        g_keyHeld = KeyDown();
        LOG_INFO("[t8hud] match over: results overlay for %d teams", g_final.total);
    }
    if (anyMatch) g_overlay = false;
    if (!g_overlay) return;
    const bool down = KeyDown();
    if (down && !g_keyHeld && GetTickCount64() - g_overlaySince > 1500) {
        g_overlay = false;
        LOG_INFO("[t8hud] results overlay closed (%llu frames)", static_cast<unsigned long long>(g_overlayFrames));
        return;
    }
    g_keyHeld = down;
    DrawOverlay(g_final);
}

// teams.t8hud [overlay|off|status]: overlay draws the all-teams list over the running match (to see it without a results
// screen); status logs the frame counts.
bool VerbHud(std::string_view args, void*) {
    if (args.find("overlay") != std::string_view::npos) g_force = true;
    if (args.find("off") != std::string_view::npos) g_force = false;
    LOG_INFO("[t8hud] status: bars frames %llu, overlay frames %llu, overlay %s, forced %s, last match %d teams",
             static_cast<unsigned long long>(g_barFrames), static_cast<unsigned long long>(g_overlayFrames), g_overlay ? "armed" : "off",
             g_force ? "yes" : "no", g_final.total);
    return true;
}

class T8Hud final : public Module {
  public:
    const char* Name() const override { return "T8Hud"; }
    const char* Description() const override { return "HUD bars for teams 5..8 and an all-teams results overlay"; }
    bool RequiresKnownBuild() const override { return true; }
    int Order() const override { return 46; }
    bool Install() override {
        m_hud = draw::AddDrawCallback(render::Stage::Hud, &OnDraw, nullptr, 50);
        m_screen = draw::AddDrawCallback(render::Stage::Screen, &OnDraw, nullptr, 50);
        testcmd::Register("teams.t8hud", &VerbHud);
        const bool ok = m_hud != 0 && m_screen != 0;
        if (ok) teams::t8::SetPartReady(teams::t8::Part::Hud, true);
        else LOG_ERROR("[t8hud] draw callbacks refused: teams 5..8 get no bars");
        return ok;
    }
    void Uninstall() override {
        if (m_hud) draw::RemoveDrawCallback(m_hud);
        if (m_screen) draw::RemoveDrawCallback(m_screen);
        teams::t8::SetPartReady(teams::t8::Part::Hud, false);
    }

  private:
    int m_hud = 0, m_screen = 0;
};
}  // namespace

MELANGE_MODULE(T8Hud);
