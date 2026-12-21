// docs/w32-re.md "Engine layer": how the generated tables are applied and switched.
#include "teams/w32/patcher.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace melange::teams::w32 {
namespace {
std::string Hex(uintptr_t a) {
    char b[16];
    snprintf(b, sizeof b, "%08x", static_cast<unsigned>(a));
    return b;
}

struct Fnv1a {
    uint32_t h = 0x811c9dc5u;
    void Bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x01000193u;
    }
    void U32(uint32_t v) {
        uint8_t b[4] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 24)};
        Bytes(b, 4);
    }
};

void Rel32(uint8_t* at, uintptr_t from_end, uintptr_t target) {
    const int32_t rel = static_cast<int32_t>(target - from_end);
    std::memcpy(at, &rel, 4);
}
}  // namespace

bool Patcher::Validate(std::string* why) const {
    std::vector<std::pair<uint32_t, uint32_t>> spans;
    for (const auto& s : sets_) {
        auto bad = [&](const std::string& t) {
            if (why) *why = std::string(s.name) + ": " + t;
            return false;
        };
        auto checkAt = [&](uint32_t a, uint8_t n) -> const W32Check* {
            for (size_t i = 0; i < s.nChecks; ++i)
                if (s.checks[i].addr == a && s.checks[i].n == n) return &s.checks[i];
            return nullptr;
        };
        for (size_t i = 0; i < s.nChecks; ++i) {
            const auto& c = s.checks[i];
            if (c.n == 0 || c.n > kW32MaxOrig) return bad("check " + Hex(c.addr) + " has a bad length");
            spans.push_back({c.addr, c.addr + c.n});
        }
        for (size_t i = 0; i < s.nPuts; ++i) {
            const auto& p = s.puts[i];
            const W32Check* c = checkAt(p.addr, p.n);
            if (!c) return bad("put " + Hex(p.addr) + " has no checked range of its length");
            if (std::memcmp(c->orig, p.neu, p.n) == 0) return bad("put " + Hex(p.addr) + " changes nothing");
        }
        for (size_t i = 0; i < s.nCaves; ++i) {
            const auto& c = s.caves[i];
            if (c.n < 5 || !checkAt(c.site, c.n)) return bad("cave " + Hex(c.site) + " has no 5+ byte checked site");
            if (c.len == 0 || c.len > kW32MaxBody) return bad("cave " + Hex(c.site) + " body does not fit");
            if (c.nfix > kW32MaxFix) return bad("cave " + Hex(c.site) + " has too many fix-ups");
            if (c.back != c.site + c.n) return bad("cave " + Hex(c.site) + " does not return after its site");
            for (int f = 0; f < c.nfix; ++f)
                if (c.fix[f].off < 1 || c.fix[f].off + 4u > c.len) return bad("cave " + Hex(c.site) + " fix-up outside the body");
        }
        for (size_t i = 0; i < s.nBounds; ++i) {
            const auto& b = s.bounds[i];
            if (b.n != 1 && b.n != 4) return bad("bound " + Hex(b.addr) + " has a bad width");
            if (std::memcmp(b.v16, b.v32, b.n) == 0) return bad("bound " + Hex(b.addr) + " has one value");
            if (b.cave >= 0) {
                if (static_cast<size_t>(b.cave) >= s.nCaves) return bad("bound " + Hex(b.addr) + " names a missing cave");
                const auto& c = s.caves[b.cave];
                if (b.off + b.n > c.len) return bad("bound " + Hex(b.addr) + " is outside its cave body");
                if (std::memcmp(c.body + b.off, b.v16, b.n) != 0) return bad("bound " + Hex(b.addr) + ": the cave body does not hold v16");
            } else {
                bool in = false;
                for (size_t k = 0; k < s.nChecks && !in; ++k) {
                    const auto& c = s.checks[k];
                    if (b.field >= c.addr && b.field + b.n <= c.addr + c.n) {
                        in = std::memcmp(c.orig + (b.field - c.addr), b.v16, b.n) == 0;
                        if (!in) return bad("bound " + Hex(b.addr) + ": v16 is not the vanilla value");
                    }
                }
                if (!in) return bad("bound " + Hex(b.addr) + " is outside every checked range");
                for (size_t k = 0; k < s.nPuts; ++k)
                    if (b.field >= s.puts[k].addr && b.field < s.puts[k].addr + s.puts[k].n) return bad("bound " + Hex(b.addr) + " overlaps an S put");
            }
        }
        for (size_t i = 0; i < s.nRelocs; ++i) {
            const auto& r = s.relocs[i];
            if (r.table >= s.tables.size()) return bad("relocation " + Hex(r.addr) + " names a missing table");
            if (r.cave >= 0 ? (static_cast<size_t>(r.cave) >= s.nCaves || r.off + 4u > s.caves[r.cave].len) : false)
                return bad("relocation " + Hex(r.addr) + " is outside its cave body");
            if (r.cave < 0) {
                bool in = false;
                for (size_t k = 0; k < s.nChecks && !in; ++k)
                    in = r.field >= s.checks[k].addr && r.field + 4 <= s.checks[k].addr + s.checks[k].n;
                if (!in) return bad("relocation " + Hex(r.addr) + " is outside every checked range");
            }
        }
    }
    std::sort(spans.begin(), spans.end());
    for (size_t i = 1; i < spans.size(); ++i)
        if (spans[i].first < spans[i - 1].second) {
            if (why) *why = "sites " + Hex(spans[i - 1].first) + " and " + Hex(spans[i].first) + " overlap";
            return false;
        }
    return true;
}

bool Patcher::Verify(std::string* why) const {
    for (const auto& s : sets_)
        for (size_t i = 0; i < s.nChecks; ++i) {
            const auto& c = s.checks[i];
            uint8_t got[kW32MaxOrig] = {};
            if (!m_->Read(c.addr, got, c.n) || std::memcmp(got, c.orig, c.n) != 0) {
                if (why) *why = std::string(s.name) + ": the bytes at " + Hex(c.addr) + " are not build #1077's";
                return false;
            }
        }
    return true;
}

bool Patcher::WriteUndo(uintptr_t a, const void* d, size_t n) {
    Undo u{a, std::vector<uint8_t>(n)};
    if (!m_->Read(a, u.orig.data(), n)) return false;
    if (!m_->Write(a, d, n)) return false;
    undo_.push_back(std::move(u));
    return true;
}

void Patcher::Rollback() {
    for (auto it = undo_.rbegin(); it != undo_.rend(); ++it) m_->Write(it->a, it->orig.data(), it->orig.size());
    undo_.clear();
    m_->Flush();
    applied_ = false;
    mode_ = 16;
}

uintptr_t Patcher::FieldAddr(size_t set, int8_t cave, uint32_t field, uint8_t off) const {
    if (cave < 0) return field;
    return reinterpret_cast<uintptr_t>(caveMem_[set][static_cast<size_t>(cave)]) + off;
}

uint32_t Patcher::BytesFnv(bool live) const {
    Fnv1a f;
    for (const auto& s : sets_)
        for (size_t i = 0; i < s.nChecks; ++i) {
            const auto& c = s.checks[i];
            uint8_t got[kW32MaxOrig] = {};
            if (!live) std::memcpy(got, c.orig, c.n);
            else if (!m_->Read(c.addr, got, c.n)) return 0;
            f.U32(c.addr);
            f.Bytes(got, c.n);
        }
    return f.h;
}

uint8_t* Patcher::CaveAddr(size_t set, size_t cave) const {
    return set < caveMem_.size() && cave < caveMem_[set].size() ? caveMem_[set][cave] : nullptr;
}

bool Patcher::Apply(std::string* why) {
    if (applied_) return true;
    if (!Validate(why) || !Verify(why)) return false;
    // 1. Cave bodies, out of reach until their sites are written.
    caveMem_.assign(sets_.size(), {});
    for (size_t si = 0; si < sets_.size(); ++si) {
        const auto& s = sets_[si];
        size_t need = 0;
        for (size_t i = 0; i < s.nCaves; ++i) need += (s.caves[i].len + 5u + 15u) & ~size_t{15};
        uint8_t* p = need ? m_->AllocExec(need) : nullptr;
        if (need && !p) {
            if (why) *why = std::string(s.name) + ": no executable memory for the caves";
            return false;
        }
        for (size_t i = 0; i < s.nCaves; ++i) {
            const auto& c = s.caves[i];
            std::memcpy(p, c.body, c.len);
            const uintptr_t at = reinterpret_cast<uintptr_t>(p);
            for (int f = 0; f < c.nfix; ++f) Rel32(p + c.fix[f].off, at + c.fix[f].off + 4, c.fix[f].target);
            p[c.len] = 0xe9;
            Rel32(p + c.len + 1, at + c.len + 5, c.back);
            caveMem_[si].push_back(p);
            p += (c.len + 5u + 15u) & ~size_t{15};
        }
        // relocations inside caves
        for (size_t i = 0; i < s.nRelocs; ++i) {
            const auto& r = s.relocs[i];
            if (r.cave < 0) continue;
            const uint32_t v = static_cast<uint32_t>(s.tables[r.table] + r.add16);
            std::memcpy(caveMem_[si][static_cast<size_t>(r.cave)] + r.off, &v, 4);
        }
    }
    // 2. In-place writes: relocations, puts, then the cave jumps.
    for (size_t si = 0; si < sets_.size(); ++si) {
        const auto& s = sets_[si];
        bool ok = true;
        for (size_t i = 0; i < s.nRelocs && ok; ++i) {
            const auto& r = s.relocs[i];
            if (r.cave >= 0) continue;
            const uint32_t v = static_cast<uint32_t>(s.tables[r.table] + r.add16);
            ok = WriteUndo(r.field, &v, 4);
        }
        for (size_t i = 0; i < s.nPuts && ok; ++i) ok = WriteUndo(s.puts[i].addr, s.puts[i].neu, s.puts[i].n);
        for (size_t i = 0; i < s.nCaves && ok; ++i) {
            const auto& c = s.caves[i];
            uint8_t site[kW32MaxOrig];
            std::memset(site, 0x90, sizeof site);
            site[0] = 0xe9;
            Rel32(site + 1, c.site + 5, reinterpret_cast<uintptr_t>(caveMem_[si][i]));
            ok = WriteUndo(c.site, site, c.n);
        }
        if (!ok) {
            if (why) *why = std::string(s.name) + ": a code write failed (everything written was put back)";
            Rollback();
            return false;
        }
    }
    m_->Flush();
    applied_ = true;
    mode_ = 16;
    return true;
}

bool Patcher::SetMode(int slots, std::string* why) {
    if (slots != 16 && slots != 32) {
        if (why) *why = "slots must be 16 or 32";
        return false;
    }
    if (!applied_) {
        if (why) *why = "the storage layer is not applied";
        return false;
    }
    if (slots == mode_) return true;
    const bool to32 = slots == 32;
    // Check every field first.
    for (size_t si = 0; si < sets_.size(); ++si) {
        const auto& s = sets_[si];
        for (size_t i = 0; i < s.nBounds; ++i) {
            const auto& b = s.bounds[i];
            uint8_t cur[4] = {};
            const uintptr_t a = FieldAddr(si, b.cave, b.field, b.off);
            if (!m_->Read(a, cur, b.n) || std::memcmp(cur, mode_ == 32 ? b.v32 : b.v16, b.n) != 0) {
                if (why) *why = std::string(s.name) + ": the bound at " + Hex(b.addr) + " holds neither mode's value";
                return false;
            }
        }
        for (size_t i = 0; i < s.nRelocs; ++i) {
            const auto& r = s.relocs[i];
            if (r.add16 == r.add32) continue;
            uint32_t cur = 0;
            const uint32_t want = static_cast<uint32_t>(s.tables[r.table] + (mode_ == 32 ? r.add32 : r.add16));
            if (!m_->Read(FieldAddr(si, r.cave, r.field, r.off), &cur, 4) || cur != want) {
                if (why) *why = std::string(s.name) + ": the relocation at " + Hex(r.addr) + " holds neither mode's value";
                return false;
            }
        }
    }
    for (size_t si = 0; si < sets_.size(); ++si) {
        const auto& s = sets_[si];
        for (size_t i = 0; i < s.nBounds; ++i) {
            const auto& b = s.bounds[i];
            if (!m_->Write(FieldAddr(si, b.cave, b.field, b.off), to32 ? b.v32 : b.v16, b.n)) {
                if (why) *why = std::string(s.name) + ": the write at " + Hex(b.addr) + " failed";
                return false;   // not reached in practice (VirtualProtect); the next SetMode check reports it
            }
        }
        for (size_t i = 0; i < s.nRelocs; ++i) {
            const auto& r = s.relocs[i];
            if (r.add16 == r.add32) continue;
            const uint32_t v = static_cast<uint32_t>(s.tables[r.table] + (to32 ? r.add32 : r.add16));
            m_->Write(FieldAddr(si, r.cave, r.field, r.off), &v, 4);
        }
    }
    m_->Flush();
    mode_ = slots;
    return true;
}

Counts Patcher::Count() const {
    Counts c;
    for (const auto& s : sets_) {
        c.s += s.nPuts + s.nCaves;
        c.b += s.nBounds;
        c.r += s.nRelocs;
        c.caves += s.nCaves;
        c.checks += s.nChecks;
    }
    return c;
}

uint32_t Patcher::Fnv() const {
    Fnv1a f;
    for (const auto& s : sets_) {
        f.Bytes(s.name, std::strlen(s.name) + 1);
        for (size_t i = 0; i < s.nChecks; ++i) {
            f.U32(s.checks[i].addr);
            f.Bytes(s.checks[i].orig, s.checks[i].n);
        }
        for (size_t i = 0; i < s.nPuts; ++i) {
            f.U32(s.puts[i].addr);
            f.Bytes(s.puts[i].neu, s.puts[i].n);
        }
        for (size_t i = 0; i < s.nCaves; ++i) {
            const auto& c = s.caves[i];
            f.U32(c.site);
            f.Bytes(c.body, c.len);
            for (int k = 0; k < c.nfix; ++k) {
                f.U32(c.fix[k].off);
                f.U32(c.fix[k].target);
            }
            f.U32(c.back);
        }
        for (size_t i = 0; i < s.nBounds; ++i) {
            const auto& b = s.bounds[i];
            f.U32(b.addr);
            f.U32(b.field);
            f.U32(static_cast<uint32_t>(b.cave));
            f.U32(b.off);
            f.Bytes(b.v16, b.n);
            f.Bytes(b.v32, b.n);
        }
        for (size_t i = 0; i < s.nRelocs; ++i) {
            const auto& r = s.relocs[i];
            f.U32(r.addr);
            f.U32(r.field);
            f.U32(static_cast<uint32_t>(r.cave));
            f.U32(r.off);
            f.U32(r.table);
            f.U32(static_cast<uint32_t>(r.add16));
            f.U32(static_cast<uint32_t>(r.add32));
        }
    }
    return f.h;
}

}  // namespace melange::teams::w32
