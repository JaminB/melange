// netfeed (Melange 0.18.0): the core HTTP-GET service behind wum.net. Mods name sources of the compiled registry
// (netfeed/registry.h, generated from sources.json) in spice.json network.sources and never a host; the player
// consents per mod (consent.cpp). This file is the module: the [NetFeeds] ini keys and the host.h answers.
//
// [NetFeeds]
//   Enabled=1            0 turns wum.net off ("disabled")
//   AllowInMatch=1       fetch during a match (low-priority requests still wait out this machine's own turns)
//   MatchKBps=128        the download budget while a match runs
//   CacheMB=64           the disk cache under %LOCALAPPDATA%\Melange\netcache
//   ConvertMsPerFrame=1.5  the main-thread time decoded results may take per frame
//   Allow.<id>=0|1       a source for every mod: high-risk sources are 0 until the player turns them on (consent
//                        modal, Thumper/Network); 0 turns any source off
#include <cstdio>
#include <string>

#include "core/config.h"
#include "core/log.h"
#include "core/module.h"
#include "netfeed/consent.h"
#include "netfeed/host.h"
#include "netfeed/registry.h"

namespace melange::netfeed {
namespace {
bool g_installed = false;

class NetFeeds final : public Module {
public:
    const char* Name() const override { return "NetFeeds"; }
    const char* Description() const override {
        return "Public data for client mods (wum.net): fetches from the reviewed source registry, with the player's consent per mod";
    }
    int Order() const override { return 62; }  // after the Sandbox (50), Media (60) and Spotify (61)
    // Inside DllMain (loader lock): ini keys and registrations only.
    bool Install() override {
        Bool("AllowInMatch", true);
        Int("MatchKBps", 128);
        Int("CacheMB", 64);
        Float("ConvertMsPerFrame", 1.5f);
        int highRisk = 0;
        for (int i = 0; i < SourceCount(); ++i) {
            const Source& s = SourceAt(i);
            if (!HighRisk(s) || s.internal) continue;
            const std::string key = std::string("Allow.") + s.id;
            config::EnsureKey(Name(), key.c_str(), "0");
            ++highRisk;
        }
        consent::Install();
        g_installed = true;
        LOG_INFO("[netfeed] installed: %d registry sources (%d high-risk, off until allowed)", SourceCount(), highRisk);
        return true;
    }
    void Uninstall() override { g_installed = false; }
};
}  // namespace
MELANGE_MODULE(NetFeeds);

namespace host {
bool Available(const std::string& mod, std::string* reason) {
    if (!g_installed) {
        *reason = config::GetBool("NetFeeds", "Enabled", true) ? "unavailable" : "disabled";
        return false;
    }
    if (mod.empty()) {
        *reason = "undeclared";
        return false;
    }
    switch (consent::For(mod)) {
        case consent::Answer::Allowed: return true;
        case consent::Answer::Offline: *reason = "offline"; return false;
        case consent::Answer::Pending: *reason = "consent"; return false;
        default: *reason = "undeclared"; return false;
    }
}
}  // namespace host
}  // namespace melange::netfeed
