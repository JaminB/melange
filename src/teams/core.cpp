#include "teams/core.h"

#include <cstdio>

namespace melange::teams {

bool Backup::Held() const {
    for (int i = 0; i < kMaxTeams; ++i)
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
    if (!m_->Read32(init + kTeamsAt, &n) || n < 1 || n > kMaxTeams) {
        r.error = "GM.GameInitData's NumberOfTeams is unreadable or out of range (" + std::to_string(n) + ")";
        return r;
    }
    int32_t cur[kMaxTeams] = {}, curFirst[kMaxTeams] = {};
    for (int i = 0; i < kMaxTeams; ++i)
        if (!m_->Read32(init + kWormsAt[i], &cur[i]) || !m_->Read32(init + kFirstAt[i], &curFirst[i])) {
            r.error = "GM.GameInitData's team entries are unreadable";
            return r;
        }
    if (b_.init != init) b_ = Backup{};   // another GameInitData object: nothing of the old one can be put back
    b_.init = init;
    // Review a: an entry that still holds our last write is ours (a restore was missed); any other value is the
    // frontend's, and becomes the original.
    for (int i = 0; i < kMaxTeams; ++i) {
        if (!(b_.touched[i] && cur[i] == b_.wrote[i])) {
            b_.orig[i] = cur[i];
            b_.touched[i] = false;
        }
        if (!(b_.touchedFirst[i] && curFirst[i] == b_.wroteFirst[i])) {
            b_.origFirst[i] = curFirst[i];
            b_.touchedFirst[i] = false;
        }
    }
    r.n = n;
    for (int i = 0; i < kMaxTeams; ++i) {
        r.was[i] = cur[i];
        r.lobby[i] = i < n ? b_.orig[i] : 0;
    }
    r.plan = Plan(s.worms, r.lobby, n, s.slots);
    bool over6 = false;
    for (int i = 0; i < n; ++i) {
        r.counts[i] = r.plan.counts[i];
        over6 = over6 || r.counts[i] > kVanillaPerTeam;
    }
    // 0.20 (w32): a 32-slot match always takes the melangeInitialise entry (it installs the 32-mode Lua fixes there);
    // the team wrap (worms 7..8) is still asked only for a count over 6.
    r.needWrap = over6 || s.safeSpawns || s.slots == kMaxSlots;
    const bool wrapped = r.needWrap && swap && swap(over6, user);
    r.wrapTeams = over6 && wrapped;
    if (over6 && !wrapped) {
        r.capped6 = true;
        for (int i = 0; i < n; ++i)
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
    for (int i = 0; i < kMaxTeams; ++i) {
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
    for (int i = 0; i < kMaxTeams; ++i) m_->Read32(b_.init + kWormsAt[i], &r.now[i]);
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

uint64_t TeamsFnv(int n, const int counts[kMaxTeams], uint64_t solverDigest, int slots, uint32_t patchSetFnv) {
    uint64_t h = 0xcbf29ce484222325ull;
    auto byte = [&h](uint8_t b) { h = (h ^ b) * 0x100000001b3ull; };
    byte(static_cast<uint8_t>(n));
    for (int i = 0; i < kMaxTeams; ++i) byte(static_cast<uint8_t>(counts ? counts[i] : 0));
    for (int i = 0; i < 8; ++i) byte(static_cast<uint8_t>(solverDigest >> (8 * i)));
    if (slots == 32) {
        byte(32);
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(patchSetFnv >> (8 * i)));
    }
    return h;
}

std::string Hex16(uint64_t v) {
    char b[17];
    snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

std::string WrapChunk(bool wrapTeams) {
    // Lua 5.0: lib_SetupMultiplayerTeam takes 20 fixed parameters (lib_help proto42), creates worms for NumWorms >= 1..6
    // and then counts TeamIndex up. The string library is not open in the match VM, so the names come from C.
    std::string c = wrapTeams ? "local wrapTeams = true\n" : "local wrapTeams = false\n";
    c += R"LUA(local hook = melangeTeams
local busy = false
local clampDone = false
function melangeInitialise()
  local init = Initialise
  if init == nil then hook("noinit") return end
  if busy or init == melangeInitialise then return end
  busy = true
)LUA";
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
  busy = false
  hook("leave", ok, pcall ~= nil)
  if not ok then error(err, 0) end
end
)LUA";
    return c;
}

}  // namespace melange::teams
