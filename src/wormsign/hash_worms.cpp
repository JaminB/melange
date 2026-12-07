// The engine hash's worms and teams components (c[kWorms], c[kTeams]), split out of hash_engine.cpp so the offline
// self-test runs them against containers it builds itself (Melange 0.20: 32 slots; 0.21: 8 teams).
#include <cstring>

#include "core/mem.h"
#include "game/state/gamestate_internal.h"
#include "wormsign/detail.h"
#include "wormsign/hash_engine.h"

namespace melange::wormsign {
namespace {
// Worm container bytes: collision normal, aftertouch, position, velocity, rotation, state and energy fields.
size_t WormBytes(uintptr_t w, uint8_t* out) {
    uint8_t buf[0x128];
    if (!mem::SafeRead(w, buf, sizeof buf)) return 0;
    size_t n = 0;
    auto put = [&](size_t off, size_t len) { memcpy(out + n, buf + off, len), n += len; };
    put(0x20, 0x24);
    put(0x50, 0x0c);
    put(0x8c, 0x0c);
    put(0xcc, 2), put(0xd0, 4), put(0xd4, 1), put(0xd8, 4), put(0xe0, 4), put(0xe4, 2);
    put(0xf0, 4), put(0xf4, 4), put(0xf8, 2), put(0x10c, 1), put(0x110, 1), put(0x11e, 2);
    put(0x124, 1), put(0x127, 1);
    return n;
}
}  // namespace

uint64_t HashWorms(uintptr_t handles, uintptr_t vt, int slots, detail::DetailRec* rec) {
    if (slots > detail::kMaxWorms) slots = detail::kMaxWorms;
    uint64_t hw = kFnvBasis;
    for (int i = 0; i < slots; ++i) {
        const uintptr_t c = gamestate::detail::Container(handles, i, vt);
        if (!c) continue;
        uint8_t b[128];
        const size_t n = WormBytes(c, b);
        hw = Fnv(b, n, FnvV(i, hw));
        if (rec && rec->wormCount < detail::kMaxWorms) {
            detail::WormDetail& d = rec->worms[rec->wormCount++];
            const bool whole = n == detail::kWormBytes;
            d.slot = static_cast<uint8_t>(whole ? i : i | detail::kSlotUnreadable);
            if (whole)
                memcpy(d.bytes, b, n);
            else
                memset(d.bytes, 0, sizeof d.bytes);
        }
    }
    return hw;
}

uint64_t HashTeams(uintptr_t handles, uintptr_t vt, int teams, detail::DetailRec* rec) {
    if (teams > detail::kMaxTeams) teams = detail::kMaxTeams;
    uint64_t h = kFnvBasis;
    for (int i = 0; i < teams; ++i) {
        const uintptr_t c = gamestate::detail::Container(handles, i, vt);
        if (!c) continue;
        uint8_t active = 0;
        uint32_t score = 0;
        mem::SafeRead(c + 0x68, &active, sizeof active);
        mem::SafeRead(c + 0x48, &score, sizeof score);
        h = FnvV(score, FnvV(active, FnvV(i, h)));
        if (rec) rec->teams[i] = {static_cast<uint8_t>(i), active, score};
    }
    return h;
}
}  // namespace melange::wormsign
