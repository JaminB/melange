#include "launcher/phone/puzzles.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "launcher/phone/crypto.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {
namespace {
bool Uci(std::string_view m) {
    if (m.size() != 4 && m.size() != 5) return false;
    auto square = [&](size_t i) { return m[i] >= 'a' && m[i] <= 'h' && m[i + 1] >= '1' && m[i + 1] <= '8'; };
    return square(0) && square(2) && (m.size() == 4 || std::strchr("qrbn", m[4]) != nullptr);
}
}  // namespace

const double* Puzzle::Loss(std::string_view uci) const {
    for (const auto& [move, l] : loss)
        if (move == uci) return &l;
    return nullptr;
}

const std::pair<std::string, double>& Puzzle::Best() const {
    size_t best = 0;
    for (size_t i = 1; i < loss.size(); ++i)
        if (loss[i].second < loss[best].second) best = i;
    return loss[best];
}

int LevelFor(double loss) {
    if (loss <= 0) return 6;
    if (loss <= 3) return 5;
    if (loss <= 7) return 4;
    if (loss <= 12) return 3;
    if (loss <= 20) return 2;
    if (loss < 50) return 1;
    return 0;   // "below zero": half the winning chances or more thrown away
}

bool Puzzles::Parse(std::string_view line, Puzzle* out) {
    json::Value v;
    json::Error e;
    if (!json::Parse(line, &v, &e) || !v.IsObject()) return false;
    const json::Value *id = v.Get("id"), *fen = v.Get("fen"), *loss = v.Get("loss");
    if (!id || !id->IsString() || id->string.empty() || !fen || !fen->IsString() || fen->string.empty() || !loss || !loss->IsObject() ||
        loss->members.empty())
        return false;
    Puzzle p;
    p.id = id->string;
    p.fen = fen->string;
    for (const auto& [move, l] : loss->members) {
        if (!Uci(move) || !l.IsNumber() || !std::isfinite(l.number)) return false;
        p.loss.emplace_back(move, l.number);
    }
    std::sort(p.loss.begin(), p.loss.end());
    *out = std::move(p);
    return true;
}

void Puzzles::Load(std::string text) {
    lines_.clear();
    used_.clear();
    warmUsed_.clear();
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line.front() == '{') lines_.push_back(std::move(line));
    }
}

bool Puzzles::Pick(Puzzle* out, bool warmup) {
    std::unordered_set<size_t>& used = warmup ? warmUsed_ : used_;
    for (size_t tries = 0; tries < 64 && !lines_.empty(); ++tries) {
        if (used.size() >= lines_.size()) used.clear();
        const std::string r = crypto::Random(4);
        if (r.size() != 4) return false;
        uint32_t n = 0;
        std::memcpy(&n, r.data(), 4);
        size_t i = n % lines_.size();
        while (used.count(i)) i = (i + 1) % lines_.size();
        used.insert(i);
        if (Parse(lines_[i], out)) return true;
    }
    return false;
}
}  // namespace melange::launcher::phone
