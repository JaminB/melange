#pragma once
// The netfeed source registry (Melange 0.18.0): the reviewed endpoints a mod may name in spice.json network.sources,
// plus Melange's own internal ones. Header-only constant data and lookups, so spice.cpp and every self-test that
// links it need no extra source file. The data is generated (src/netfeed/sources.json -> sources_table.h).
#include <string_view>

#include "netfeed/registry_types.h"
#include "netfeed/sources_table.h"

namespace melange::netfeed {
inline const Source* FindSource(std::string_view id) {
    for (const Source& s : table::kSources)
        if (id == s.id) return &s;
    return nullptr;
}
inline int SourceCount() { return table::kSourceCount; }
inline const Source& SourceAt(int i) { return table::kSources[i]; }
inline bool HighRisk(const Source& s) { return s.risk == Risk::High; }
inline const char* RiskName(Risk r) { return r == Risk::High ? "high" : r == Risk::Medium ? "medium" : "low"; }

// What spice.json network.sources may hold: ^[a-z0-9][a-z0-9-]{1,31}$.
inline bool ValidSourceId(std::string_view id) {
    if (id.size() < 2 || id.size() > 32) return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum && (i == 0 || c != '-')) return false;
    }
    return true;
}
}  // namespace melange::netfeed
