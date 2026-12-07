#include "teams/core.h"

#include "teams/w32/w32.h"

#include <algorithm>
#include <cstdio>

namespace melange::teams {

bool Backup::Held() const {
    for (int i = 0; i < kEngineTeams; ++i)
        if (touched[i] || touchedFirst[i]) return true;
    return false;
}

VmResult Machine::Apply(uintptr_t init, const Spec& s, SwapFn swap, void* user) {
    VmResult r;
    r.hasTeams = s.has;
    if (!s.has) return r;
    if (!init || !m_) {
        r.error = "GM.GameInitData was not found";
        return r;
    }
    int32_t n = 0;
    if (!m_->Read32(init + kTeamsAt, &n) || n < 1 || n > kEngineTeams) {
        r.error = "GM.GameInitData's NumberOfTeams is unreadable or out of range (" + std::to_string(n) + ")";
        return r;
    }
    int32_t cur[kEngineTeams] = {}, curFirst[kEngineTeams] = {};
    for (int i = 0; i < kEngineTeams; ++i)
        if (!m_->Read32(init + kWormsAt[i], &cur[i]) || !m_->Read32(init + kFirstAt[i], &curFirst[i])) {
            r.error = "GM.GameInitData's team entries are unreadable";
            return r;
        }
    if (b_.init != init) b_ = Backup{};   // another GameInitData object: nothing of the old one can be put back
    b_.init = init;
    // Review a: an entry that still holds our last write is ours (a restore was missed); any other value is the
    // frontend's, and becomes the original.
    for (int i = 0; i < kEngineTeams; ++i) {
        if (!(b_.touched[i] && cur[i] == b_.wrote[i])) {
            b_.orig[i] = cur[i];
            b_.touched[i] = false;
        }
        if (!(b_.touchedFirst[i] && curFirst[i] == b_.wroteFirst[i])) {
            b_.origFirst[i] = curFirst[i];
            b_.touchedFirst[i] = false;
        }
    }
    const int extra = n == kEngineTeams ? std::clamp(s.extra, 0, kMaxTeams - kEngineTeams) : 0;
    r.n = n + extra;
    for (int i = 0; i < kEngineTeams; ++i) {
        r.was[i] = cur[i];
        r.lobby[i] = i < n ? b_.orig[i] : 0;
    }
    for (int i = kEngineTeams; i < r.n; ++i) r.lobby[i] = s.worms[i];
    r.plan = Plan(s.worms, r.lobby, r.n, s.slots);
    bool over6 = false;
    for (int i = 0; i < r.n; ++i) {
        r.counts[i] = r.plan.counts[i];
        over6 = over6 || r.counts[i] > kVanillaPerTeam;
    }
    // 0.20 (w32): a 32-slot match always takes the melangeInitialise entry (it installs the 32-mode Lua fixes there);
    // the team wrap (worms 7..8) is still asked only for a count over 6.
    r.needWrap = over6 || s.safeSpawns || s.slots == kMaxSlots || s.teams8;
    const bool wrapped = r.needWrap && swap && swap(over6, user);
    r.wrapTeams = over6 && wrapped;
    if (s.teams8 && !wrapped) {
        r.error = "an 8-team match needs the set-up wrap, which is not in place";
        return r;
    }
    if (over6 && !wrapped) {
        r.capped6 = true;
        for (int i = 0; i < r.n; ++i)
            if (r.counts[i] > kVanillaPerTeam) r.counts[i] = kVanillaPerTeam;
    }
    for (int i = 0; i < n; ++i) {
        const int32_t want = r.counts[i];
        if (cur[i] != want && !m_->Write32(init + kWormsAt[i], want)) {
            r.error = "writing GM.GameInitData's worm counts failed";
            return r;
        }
        b_.wrote[i] = want;
        b_.touched[i] = want != b_.orig[i];
        // FirstWorm stays as the frontend set it unless it is past the planned count (teams-re.md Q9: no reader in the
        // match VM; kept in range anyway).
        int32_t f = b_.origFirst[i];
        if (f >= want && want > 0) f %= want;
        if (curFirst[i] != f && !m_->Write32(init + kFirstAt[i], f)) {
            r.error = "writing GM.GameInitData's FirstWorm failed";
            return r;
        }
        b_.wroteFirst[i] = f;
        b_.touchedFirst[i] = f != b_.origFirst[i];
        r.firstFixed += b_.touchedFirst[i] ? 1 : 0;
    }
    r.ok = true;
    return r;
}

RestoreResult Machine::Restore() {
    RestoreResult r;
    if (!b_.Held() || !m_) return r;
    r.any = true;
    for (int i = 0; i < kEngineTeams; ++i) {
        int32_t cur = 0;
        if (b_.touched[i]) {
            if (m_->Read32(b_.init + kWormsAt[i], &cur) && cur == b_.wrote[i]) {
                const int32_t v = b_.orig[i] > kVanillaPerTeam ? kVanillaPerTeam : b_.orig[i];
                r.restored += m_->Write32(b_.init + kWormsAt[i], v) ? 1 : 0;
            } else {
                ++r.kept;
            }
            b_.touched[i] = false;
        }
        if (b_.touchedFirst[i]) {
            if (m_->Read32(b_.init + kFirstAt[i], &cur) && cur == b_.wroteFirst[i])
                r.restored += m_->Write32(b_.init + kFirstAt[i], b_.origFirst[i]) ? 1 : 0;
            else
                ++r.kept;
            b_.touchedFirst[i] = false;
        }
    }
    for (int i = 0; i < kEngineTeams; ++i) m_->Read32(b_.init + kWormsAt[i], &r.now[i]);
    return r;
}

std::string Utf8Cut(std::string_view s, size_t maxBytes) {
    if (s.size() <= maxBytes) return std::string(s);
    size_t i = maxBytes;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;   // s[i] is the first byte left out
    return std::string(s.substr(0, i));
}

std::string WormName(int k, std::string_view w1, std::string_view w2) {
    const std::string_view base = k == 7 ? w1 : k == 8 ? w2 : std::string_view();
    if (base.empty()) return "Worm " + std::to_string(k);
    constexpr std::string_view kSuffix = " II";
    return Utf8Cut(base, kMaxWormNameBytes - kSuffix.size()) + std::string(kSuffix);
}

uint64_t TeamsFnv(int n, const int* counts, uint64_t solverDigest, int slots, uint32_t patchSetFnv, uint32_t teams8Fnv) {
    uint64_t h = 0xcbf29ce484222325ull;
    auto byte = [&h](uint8_t b) { h = (h ^ b) * 0x100000001b3ull; };
    byte(static_cast<uint8_t>(n));
    const int held = std::clamp(n, kEngineTeams, kMaxTeams);
    for (int i = 0; i < held; ++i) byte(static_cast<uint8_t>(counts ? counts[i] : 0));
    for (int i = 0; i < 8; ++i) byte(static_cast<uint8_t>(solverDigest >> (8 * i)));
    if (slots == 32) {
        byte(32);
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(patchSetFnv >> (8 * i)));
    }
    if (teams8Fnv) {
        byte(8);
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(teams8Fnv >> (8 * i)));
    }
    return h;
}

std::string Hex16(uint64_t v) {
    char b[17];
    snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

namespace {
// The 32-slot name tables as Lua table constructors: 'Worm.Data%02d' / 'Inventory.Worm%02d' for 0..31, then '' (the
// string library is not open in the match VM, so they are spelled out). Index i + 1 is slot i, as in the originals.
std::string W32NameTable(const char* prefix) {
    std::string t = "{";
    char b[48];
    for (int i = 0; i < 32; ++i) {
        snprintf(b, sizeof b, "\"%s%.2d\",", prefix, i);
        t += b;
    }
    return t + "\"\"}";
}

// The 32-slot part of melangeInitialise (item 1-4 of MASTER 2.11), run once per VM before the level's Initialise.
// The name helpers and the DoOncePerTurnFunctions wrap stay for the whole match (Worm_Died, SetupTeleportIn and the
// unspawn wrap call them after Initialise); only lib_SetupMultiplayer is put back with the other temporary wraps.
// Worm.Data16..31 are first reset to the blank clone made at boot (w32::kBlankWorm; without it: Active and PlayedInGame
// false, Name ''). The level load gives slots 0..15 fresh containers every match, but 16..31 keep what the last 32-slot
// match wrote, so a slot this match's set-up does not fill (8/7/6/5 leaves 26..31) carried an old worm's name, team and
// flags: wum.game.worms listed it as a dead worm, and the Wormsign worm hash (every slot's bytes) depended on what the
// process had played before (gt-w32-local, 2026-12-03: 8/8/8/8 then 8/7/6/5 listed 32 worms, 6 of them dead).
std::string W32Install() {
    std::string c = R"LUA(  if w32mode and not w32done then
    w32done = true
    local wn = )LUA" + W32NameTable("Worm.Data") + R"LUA(
    local inv = )LUA" + W32NameTable("Inventory.Worm") + R"LUA(
    local blank = ')LUA" + std::string(w32::kBlankWorm) + R"LUA('
    local haveBlank = CopyContainer ~= nil and QueryContainer ~= nil and QueryContainer(blank) ~= nil
    for i = 16, 31 do
      if haveBlank then
        CopyContainer(blank, wn[i + 1])
      elseif EditContainer and CloseContainer then
        local lock, e = EditContainer(wn[i + 1])
        if lock then
          if e then
            e.Active = false
            e.PlayedInGame = false
            e.Name = ''
          end
          CloseContainer(lock)
        end
      end
    end
    lib_GetWormContainerName = function(i) return wn[i + 1] end
    lib_GetWormInventoryName = function(i) return inv[i + 1] end
    lib_GetWormName = function(i)
      if i < 0 then return '' end
      if i > 31 then return '' end
      local c = QueryContainer(lib_GetWormContainerName(i))
      return c.Name
    end
    local survivor = false
    local kind = 0
    if UpdateCounter then
      if Land_NewShape then kind = 1 elseif Crate_Destroyed then kind = 2 else survivor = true end
    end
    if survivor and origSetup then
      setupWrap = function()
        origSetup()
        local first = {}
        for i = 0, 31 do
          local w = QueryContainer(lib_GetWormContainerName(i))
          if w and w.Active then
            local t = w.TeamIndex
            if first[t] == nil then
              first[t] = i
            elseif i >= 16 then
              local lock, e = EditContainer(lib_GetWormContainerName(i))
              e.Active = false
              CloseContainer(lock)
            end
          end
        end
      end
      lib_SetupMultiplayer = setupWrap
    end
    local doOnce = DoOncePerTurnFunctions
    if kind > 0 and doOnce then
      DoOncePerTurnFunctions = function()
        local before = {}
        for t = 0, 3 do
          if kind == 1 then before[t] = GetData('DestructionTeamDied.' .. t)
          elseif g_TeamStatues then before[t] = g_TeamStatues[t + 1] end
        end
        doOnce()
        for t = 0, 3 do
          local died = false
          if kind == 1 then died = before[t] == 0 and GetData('DestructionTeamDied.' .. t) == 1
          elseif g_TeamStatues then died = before[t] ~= nil and before[t] ~= -1 and g_TeamStatues[t + 1] == -1 end
          if died then
            for i = 16, 31 do
              local c = QueryContainer(lib_GetWormContainerName(i))
              if c and c.TeamIndex == t then SendIntMessage('WXWormManager.UnspawnWorm', i) end
            end
          end
        end
      end
    end
    hook("w32", survivor and 1 or 0, kind)
  end
)LUA";
    return c;
}

// The 8-team part of melangeInitialise (docs/teams8-re.md "Init layer"), before the w32 part and the level's Initialise.
// The helpers stay for the match; lib_SetupMultiplayerWormsAndTeams is put back with the other temporary wraps. Teams
// 5..8 go through lib_SetupMultiplayerTeam by its global name, so the wrap for worms 7..8 and any later wrap apply to them.
std::string T8Install() {
    return R"LUA(  local origAll = lib_SetupMultiplayerWormsAndTeams
  local allWrap = nil
  if not t8done then
    t8done = true
    local tn = {"Team.Data00","Team.Data01","Team.Data02","Team.Data03","Team.Data04","Team.Data05","Team.Data06","Team.Data07"}
    local inv = {"Inventory.Team00","Inventory.Team01","Inventory.Team02","Inventory.Team03","Inventory.Team04","Inventory.Team05","Inventory.Team06","Inventory.Team07"}
    local pers = {"TeamPersist.Data00","TeamPersist.Data01","TeamPersist.Data02","TeamPersist.Data03","TeamPersist.Data04","TeamPersist.Data05","TeamPersist.Data06","TeamPersist.Data07"}
    local delays = {"Inventory0.WeaponDelays","Inventory1.WeaponDelays","Inventory2.WeaponDelays","Inventory3.WeaponDelays","Inventory4.WeaponDelays","Inventory5.WeaponDelays","Inventory6.WeaponDelays","Inventory7.WeaponDelays"}
    local extra = hook("extra")
    local blanks = QueryContainer("Team.Data.T8Blank") ~= nil and QueryContainer("TeamPersist.Data.T8Blank") ~= nil and QueryContainer("Inventory.Team.T8Blank") ~= nil
    for i = 5, 8 do
      if blanks then
        CopyContainer("Team.Data.T8Blank", tn[i])
        CopyContainer("Inventory.Team.T8Blank", inv[i])
        if GetData("GameOver.RoundNumber") == 0 then CopyContainer("TeamPersist.Data.T8Blank", pers[i]) end
      end
      local lock, e = EditContainer(tn[i])
      e.Active = false
      e.AlliedGroup = 0
      e.Surrendered = (i - 4 > extra)
      CloseContainer(lock)
    end
    lib_GetTeamContainerName = function(i) return tn[i + 1] end
    lib_GetTeamInventoryName = function(i) return inv[i + 1] end
    lib_GetTeamName = function(i)
      if i < 0 or i > 7 then return '' end
      local c = QueryContainer(tn[i + 1])
      return c.Name
    end
    lib_SetupTeamWeaponDelays = function(t, src)
      CopyContainer(src, delays[t + 1])
      if t < 4 then CopyContainer(src, delays[t + 5]) end
    end
    hook("t8", blanks)
  end
  local extraTeams = hook("extra")
  if extraTeams > 0 and origAll then
    allWrap = function()
      origAll()
      for i = 1, extraTeams do
        lib_SetupMultiplayerTeam(hook("extra", i, 1), hook("extra", i, 2), hook("extra", i, 3), hook("extra", i, 4), hook("extra", i, 5), hook("extra", i, 6), hook("extra", i, 7), hook("extra", i, 8), hook("extra", i, 9), hook("extra", i, 10), hook("extra", i, 11), hook("extra", i, 12), hook("extra", i, 13), hook("extra", i, 14), hook("extra", i, 15), hook("extra", i, 16), hook("extra", i, 17), hook("extra", i, 18), hook("extra", i, 19), hook("extra", i, 20))
        hook("added", TeamIndex, WormIndex)
      end
    end
    lib_SetupMultiplayerWormsAndTeams = allWrap
  elseif extraTeams > 0 then
    hook("nosetup")
  end
)LUA";
}

}  // namespace

std::string WrapChunk(bool wrapTeams, bool w32, bool teams8) {
    // Lua 5.0: lib_SetupMultiplayerTeam takes 20 fixed parameters (lib_help proto42), creates worms for NumWorms >= 1..6
    // and then counts TeamIndex up. The string library is not open in the match VM, so the names come from C.
    std::string c = wrapTeams ? "local wrapTeams = true\n" : "local wrapTeams = false\n";
    c += w32 ? "local w32mode = true\n" : "local w32mode = false\n";
    if (teams8) c += "local t8done = false\n";
    c += R"LUA(local hook = melangeTeams
local busy = false
local w32done = false
local clampDone = false
function melangeInitialise()
  local init = Initialise
  if init == nil then hook("noinit") return end
  if busy or init == melangeInitialise then return end
  busy = true
  local setupWrap = nil
  local origSetup = lib_SetupMultiplayer
)LUA";
    if (teams8) c += T8Install();
    if (w32) c += W32Install();
    // Wormpot's SetSpecialistTeam(NumWorms, Team) reads a 6x6 table: 7 or 8 worms index past it and raise "attempt to
    // compare number with nil", which ended the level's Initialise. With a count over 6 it is wrapped to see at most 6.
    if (wrapTeams)
        c += R"LUA(  if SetSpecialistTeam and not clampDone then
    clampDone = true
    local origSpecialist = SetSpecialistTeam
    SetSpecialistTeam = function(n, team)
      if n ~= nil and n > 6 then n = 6 end
      return origSpecialist(n, team)
    end
    hook("clamp")
  end
)LUA";
    c += R"LUA(  local origTeam = lib_SetupMultiplayerTeam
  local origMines = lib_SetupMinesAndOildrums
  local teamWrap = nil
  local minesWrap = nil
  if wrapTeams and origTeam then
    teamWrap = function(TeamName, PlayerName, NumWorms, W1, W2, W3, W4, W5, W6, Skill, Grave, Flag, Speech, IsLocal, AlliedGroup, Handicap, Hat, Glasses, Tash, Gloves)
      if NumWorms == nil or NumWorms <= 6 then
        return origTeam(TeamName, PlayerName, NumWorms, W1, W2, W3, W4, W5, W6, Skill, Grave, Flag, Speech, IsLocal, AlliedGroup, Handicap, Hat, Glasses, Tash, Gloves)
      end
      origTeam(TeamName, PlayerName, 6, W1, W2, W3, W4, W5, W6, Skill, Grave, Flag, Speech, IsLocal, AlliedGroup, Handicap, Hat, Glasses, Tash, Gloves)
      TeamIndex = TeamIndex - 1
      local last = QueryContainer(lib_GetWormContainerName(WormIndex - 1))
      local e = nil
      if last then e = last.Energy end
      local n = NumWorms
      if n > 8 then n = 8 end
      for k = 7, n do lib_SetupMultiplayerWorm(hook("name", k, W1, W2), Speech, e) end
      TeamIndex = TeamIndex + 1
      hook("team", NumWorms, WormIndex)
    end
    lib_SetupMultiplayerTeam = teamWrap
  elseif wrapTeams then
    hook("noteam")
  end
  if origMines then
    minesWrap = function(a1, a2, a3, a4)
      hook("mines")
      return origMines(a1, a2, a3, a4)
    end
    lib_SetupMinesAndOildrums = minesWrap
  end
  local ok, err = true, nil
  if pcall then ok, err = pcall(init) else init() end
  if teamWrap and lib_SetupMultiplayerTeam == teamWrap then lib_SetupMultiplayerTeam = origTeam end
  if minesWrap and lib_SetupMinesAndOildrums == minesWrap then lib_SetupMinesAndOildrums = origMines end
  if setupWrap and lib_SetupMultiplayer == setupWrap then lib_SetupMultiplayer = origSetup end
)LUA";
    if (teams8) c += "  if allWrap and lib_SetupMultiplayerWormsAndTeams == allWrap then lib_SetupMultiplayerWormsAndTeams = origAll end\n";
    c += R"LUA(  busy = false
  hook("leave", ok, pcall ~= nil)
  if not ok then error(err, 0) end
end
)LUA";
    return c;
}

}  // namespace melange::teams
