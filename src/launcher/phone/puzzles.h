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

// 0 -> 6, up to 3 -> 5, up to 7 -> 4, up to 12 -> 3, up to 20 -> 2, more -> 1.
int LevelFor(double loss);

class Puzzles {
public:
    // One position per line; bad lines are dropped when picked.
    void Load(std::string text);
    bool Empty() const { return lines_.empty(); }
    size_t Size() const { return lines_.size(); }
    // A random puzzle not used since the pack was last exhausted. A warm-up (protocol section 7) draws from the same pack
    // but keeps its own list of used ones, so practice never uses up the puzzles a match would have had.
    bool Pick(Puzzle* out, bool warmup = false);
    static bool Parse(std::string_view line, Puzzle* out);

private:
    std::vector<std::string> lines_;
    std::unordered_set<size_t> used_, warmUsed_;
};
}  // namespace melange::launcher::phone
