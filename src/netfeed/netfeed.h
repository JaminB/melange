#pragma once
// netfeed for Melange's own callers (Melange 0.18.0): the same queue, rate rules, user agent, log and cache as wum.net,
// for core features that fetch from the registry's internal sources (Holo's search: radio-browser, archive-search,
// jamendo-api). Main thread only.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "netfeed/engine.h"
#include "netfeed/logic.h"
#include "netfeed/registry_types.h"

namespace melange::netfeed {
struct InternalRequest {
    std::string path;
    std::vector<QueryArg> query;
    std::string decode;    // "" = the source's first decoder
    int ttl = -1;          // seconds; < 0 = the source's minimum
    uint32_t maxBytes = 0; // 0 = the source's cap
    Prio prio = Prio::High;
    // A host that matches the source's hostPattern ("*.api.radio-browser.info"); "" = the source's host, or for a
    // source with discovery the server picked from its DNS name (cached for an hour).
    std::string host;
    std::string key;       // the value for the source's key slot (jamendo-api's client_id); "" = none
};
// Queues a request for an INTERNAL source (internal: true in sources.json); `cb` runs once on the main thread from the
// frame pump. The id (never 0), or 0 and *reason: "unknown" (no such internal source) | "path" | "query" | "decode" |
// "host" | "needs-key" | "busy" | "disabled" | "unavailable". No consent is asked: the core feature asks its own.
uint32_t FetchInternal(const std::string& sourceId, const InternalRequest& req, std::function<void(const Outcome&)> cb,
                       std::string* reason);
bool CancelInternal(uint32_t id);  // the callback gets error "cancelled"

// The https URL behind a link id this session handed out in a decoded answer (RSS items, GDELT articles), or "".
std::string LinkUrl(uint32_t id);

// Keys and the SEC contact (ch-core-keys installs these; until then a key-required source reports "needs-key" and a
// "sec" source "needs-contact"). Main thread; called per request.
using KeyFn = std::function<bool(const Source& s, std::string* key)>;
using ContactFn = std::function<bool(const char* kind, std::string* contact)>;
void SetKeyProvider(KeyFn fn);
void SetContactProvider(ContactFn fn);
namespace keys {
void Install();  // keys.cpp: the [NetKeys] / SecContact ini keys and the two providers (netfeed.cpp Install)
}
}  // namespace melange::netfeed
