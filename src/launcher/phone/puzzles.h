#pragma once
// The puzzle pack (docs/phone-protocol.md section 7) and the level a move earns (section 6). The losses stay on this PC.
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace melange::launcher::phone {
struct Puzzle {
    std::string id, fen;
    std::vector<std::pair<std::string, double>> loss;   // every legal move, sorted by move so the order says nothing
    const double* Loss(std::string_view uci) const;
    // The best move: the first one that gives up the least (the 0-loss move of the pack).
    const std::pair<std::string, double>& Best() const;
};

// 0 -> 6, up to 3 -> 5, up to 7 -> 4, up to 12 -> 3, up to 20 -> 2, under 50 -> 1, 50 or more -> 0 ("below zero").
int LevelFor(double loss);

class Puzzles {
public:
    // One position per line; bad lines are dropped when picked.
    void Load(std::string text);
    bool Empty() const { return lines_.empty(); }
    size_t Size() const { return lines_.size(); }
    // A random puzzle not used since its share of the pack was last exhausted. The pack is split for good by a stable hash
    // of the puzzle id: about 1 in 5 for warm-ups (protocol section 7), the rest for matches, so a warm-up (whose best move
    // is shown) is never a puzzle a match will ask. A pack too small to have both shares lends the one it has to both,
    // with separate used lists.
    bool Pick(Puzzle* out, bool warmup = false);
    static bool Parse(std::string_view line, Puzzle* out);
    static bool WarmupId(std::string_view id);   // the id is in the warm-ups' share

private:
    std::vector<std::string> lines_;
    std::vector<size_t> match_, warm_;   // indices into lines_: the two shares
    std::unordered_set<size_t> used_, warmUsed_;   // indices into the share
};
}  // namespace melange::launcher::phone
