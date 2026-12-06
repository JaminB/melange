#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "erg/scene.h"

// The generated level chunk (plain Lua 5.0 source). A pack's chunk is run only when its text is exactly what the
// generator writes for its stem.
namespace melange::erg::luagen {
constexpr size_t kMaxChunkBytes = 32768;

// Everything the chunk encodes: knot spawns, PlaceObjects, the level objects (in order) and the water level.
struct ChunkSpec {
    bool knots = false;
    int knotCount = 8;                                     // knots: the WORM knots WORM0..WORM<n-1> the level has, 1..32
    bool teams = false;                                    // knots by team: WORM<4 x team + place> (spawns.mode teams)
    bool teamsFull = false;                                // teams: the level has all 32 WORM knots: WORM<8 x team + place>
    uint32_t teamSpare = 0;                                // teams: bit n set = WORMn (8..15) exists; with a match of at most
                                                           // two teams a team's worms 5..8 stand on the unused team's knots
    std::optional<SpawnAreas> areas;                       // spawns.mode areas (the names are the scene's: "" here)
    bool placeObjects = false;                             // mine, oildrum
    std::vector<ObjectSpec> objects;
    std::optional<double> water;
};
ChunkSpec SpecOf(const Scene& s);

bool Needed(const Scene& s);                               // knot or team spawns, placed objects, level objects or a water level
std::string Chunk(const Scene& s);
std::string Text(std::string_view stem, const ChunkSpec& spec);   // "" when nothing to do or an object is refused
std::string Text(std::string_view stem, bool knots, bool objects, std::optional<double> water);   // "" when nothing to do
std::string Stub(std::string_view stem);                   // the chunk of a Test level that needs none

// The pre-M6.2 form (the setup wrap at load time), kept only to recognise chunks built by earlier packs.
std::string LegacyText(std::string_view stem, const ChunkSpec& spec);

// True when `text` is the generator's output for `stem` (any settings, or the stub): the chunk's own literal lines are
// parsed, the chunk is generated again from them and the two must be byte-equal. Bytecode is refused.
bool IsGenerated(std::string_view stem, std::string_view text, std::string* why);
// Like IsGenerated, but a byte-exact legacy chunk is accepted too; *out is the chunk to run (always the current form).
bool Upgrade(std::string_view stem, std::string_view text, std::string* out, std::string* why);
bool Parse(std::string_view stem, std::string_view text, ChunkSpec* out);   // the literal lines only; no equality check

// spawns.mode areas. The chunk passes its areas to Melange's ergSpawnDeal(spec, teams) (levels/spawn_deal.cpp) as
// "group:knots/...;step/step:opposite/...;a-b/..." (AreasSpec; no names), which answers each team's area by the match's
// seed. DealAreas is that deal: per team rank (the match's teams in TeamIndex order, 0-based) the area index, or -1 for
// a team past the areas. Without a seed it is the chunk's fallback: each step's lowest unused area, the teams in order.
std::string AreasSpec(const SpawnAreas& a);
bool ParseAreasSpec(std::string_view spec, SpawnAreas* out);   // names "", validated (ValidateSpawnAreas with names)
std::vector<int> DealAreas(const SpawnAreas& a, int teams, std::optional<uint32_t> seed);
}  // namespace melange::erg::luagen
