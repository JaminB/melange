#pragma once
// netfeed as wum.net sees it (wum_net.cpp), Melange 0.18.0. Main thread only. Implemented by netfeed.cpp and
// consent.cpp in the game; sandbox_selftest fakes it (tests/sandbox_fakes_net.inc) so the Lua binding is tested offline.
// Answers reach Lua through the Sink that wum_net.cpp installs, from netfeed's frame pump. No key, no contact and no
// host the mod did not declare ever crosses this interface towards Lua.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "netfeed/engine.h"
#include "netfeed/logic.h"

namespace melange::netfeed::host {
// true, or false and "disabled" | "unavailable" | "undeclared" | "consent" | "offline" for `mod` (an empty id, the
// console, is "undeclared").
bool Available(const std::string& mod, std::string* reason);

// One declared source as wum.net.sources() lists it.
struct SourceInfo {
    std::string id, name, host, attribution, tos, risk;
    // "ok" | "needs-key" | "needs-contact" | "not-allowed" | "cooldown" | "unknown"
    std::string state;
    bool needsKey = false, hasKey = false, needsContact = false, hasContact = false, allowed = false;
};
// The calling mod's declared sources, in declared order (empty for a mod without network).
std::vector<SourceInfo> Sources(const std::string& mod);

// wum.net.fetch's request after the binding's type checks.
struct FetchArgs {
    std::string source, path;
    std::vector<QueryArg> query;
    std::string decode;    // "" = the source's first decoder
    double ttl = -1;       // seconds; < 0 = the source's minimum
    double maxBytes = -1;  // < 0 = the source's cap
    Prio prio = Prio::Normal;
};
// Queues a request for generation `gen` of `mod`; the answer comes through Sink::Deliver once (token 0: nobody is told).
// The request id (never 0), or 0 and "undeclared" | "not-allowed" | "path" | "query" | "decode" | "busy" | "needs-key" |
// "needs-contact" | "consent" | "offline" | "disabled" | "unavailable". *detail may say more (which check failed), for
// the mod's log only.
uint32_t Fetch(const std::string& mod, uint32_t gen, const FetchArgs& a, uint32_t token, std::string* reason, std::string* detail);
// `mod`'s own waiting request: true, and its callback gets {ok = false, error = "cancelled"}.
bool Cancel(const std::string& mod, uint32_t id);
// Drops every request of generation `gen` of `mod` without a callback (a reload).
void CancelGen(const std::string& mod, uint32_t gen);

struct StatsInfo {
    uint64_t requests = 0, hits = 0, bytes = 0;
    int inFlight = 0, queued = 0;
    std::map<std::string, SourceStats> perSource;  // the calling mod's declared sources only
};
StatsInfo GetStats(const std::string& mod);

// ---- keys, the SEC contact and links (netfeed/keys.cpp). The binding has already checked the click (the gesture rule).
// None of these hands a secret to Lua: pasteKey returns a hint ("...ab12"), the contact is only ever typed into core's modal.
// Reasons: "undeclared" (the mod did not declare the source, or it has no key slot / no contact), "clipboard" (nothing
// readable on it), "invalid" (no key of the source's shape on it), "io" (DPAPI or the ini refused), "unavailable" (the modal
// cannot open now), "unknown" (a link id this session did not mint), "browser", or Available()'s reasons.
// Reads the clipboard, takes the first run that matches the source's key pattern and stores it as [NetKeys] <source>.
bool PasteKey(const std::string& mod, const std::string& source, std::string* hint, std::string* reason);
bool ClearKey(const std::string& mod, const std::string& source, std::string* reason);
// kind "sec": opens the secure-entry modal for [NetFeeds] SecContact. True once it is open; Lua learns the outcome from the
// melange.net {type = "contact"} event.
bool SetContact(const std::string& mod, const std::string& kind, std::string* reason);
// Opens the https link behind `linkId` (minted this session) in the default browser.
bool OpenLink(const std::string& mod, uint32_t linkId, std::string* reason);

// Delivery to Lua, installed once by wum_net.cpp. Runs on the main thread from netfeed's frame pump, which bounds the
// time it spends ([NetFeeds] ConvertMsPerFrame).
class Sink {
public:
    virtual ~Sink() = default;
    virtual void Deliver(const std::string& mod, uint32_t gen, uint32_t token, const Outcome& o) = 0;
};
void SetSink(Sink* s);
}  // namespace melange::netfeed::host
