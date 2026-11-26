// sandbox_selftest fakes for wum.net (Melange 0.18.0): a link-time stand-in for netfeed::host:: (netfeed/host.h), so
// wum_net.cpp runs without the registry module, Thumper or the consent modal. Included inside namespace melange, after
// the other fakes. The cases set fake_net::g_reasons; the real consent logic is tested by netfeed_selftest.
}  // namespace melange
#include "netfeed/host.h"
namespace melange {
namespace fake_net {
inline std::map<std::string, std::string> g_reasons;  // mod -> "" (available) or the reason
inline std::string g_global;                           // non-empty: every mod gets this reason ("disabled", ...)
inline std::vector<std::string> g_asked;               // every mod id Available() was called for
}  // namespace fake_net
namespace netfeed::host {
bool Available(const std::string& mod, std::string* reason) {
    fake_net::g_asked.push_back(mod);
    if (!fake_net::g_global.empty()) {
        *reason = fake_net::g_global;
        return false;
    }
    auto it = fake_net::g_reasons.find(mod);
    if (mod.empty() || it == fake_net::g_reasons.end()) {
        *reason = "undeclared";
        return false;
    }
    if (it->second.empty()) return true;
    *reason = it->second;
    return false;
}
}  // namespace netfeed::host
