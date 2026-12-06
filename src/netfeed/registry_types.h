#pragma once
// The shape of one netfeed source (Melange 0.18.0). The rows live in the generated sources_table.h; read them through
// netfeed/registry.h. Plain constant data, no game dependency: spice.cpp and the offline self-tests include it.
#include <cstdint>

namespace melange::netfeed {
struct QueryKey {
    const char* key;      // nullptr ends the list
    const char* pattern;  // a full-match pattern on the raw value (netfeed/logic.h rx)
};
enum class Risk : uint8_t { Low, Medium, High };
enum Decode : uint8_t { kDecodeJson = 1, kDecodeCsv = 2, kDecodeRss = 4, kDecodeText = 8 };

struct Source {
    const char* id;
    const char* name;
    const char* host;         // the https host every request goes to
    const char* hostPattern;  // "" or "*.<domain>" (internal sources only: the hosts discovery may pick)
    const char* discover;     // "" or the DNS name whose addresses list the servers (radio-browser)
    const char* const* paths;  // full-match patterns on the request path, nullptr-terminated
    const QueryKey* query;     // the allowed query keys, {nullptr, nullptr}-terminated
    const char* keyParam;      // nullptr: no key slot; else the query parameter core adds the player's key under
    const char* keyPattern;    // the shape of a valid key (pasteKey takes the first run that matches)
    bool keyRequired;
    const char* contact;       // "" or "sec": core appends the player's contact to the User-Agent (only *.sec.gov)
    int perMin, burst;         // the shared token bucket
    int perDay, perDayKeyed;   // daily quota (0 = none); perDayKeyed applies once a key is set
    uint32_t maxBytes;
    int minTtl;                // seconds
    uint8_t decode;            // Decode bits
    const char* attribution;
    const char* tos;
    Risk risk;
    const char* since;         // the Melange version that added the source
    bool internal;             // Melange's own callers only (netfeed::FetchInternal); never declarable by a mod
    int timeoutSec;            // the whole request, headers included (sources.json timeoutSec, default 20; a slow host more)
};
}  // namespace melange::netfeed
