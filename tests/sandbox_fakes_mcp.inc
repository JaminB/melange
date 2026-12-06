// sandbox_selftest fakes for wum.web (Melange 0.18, MCP tools): link-time stand-ins for the Oasis registry and the web panel
// host, so wum_web.cpp runs without a server. Included inside namespace melange, after the other fakes.
}  // namespace melange
#include "melange/oasis.h"
#include "oasis/webpanels.h"
namespace melange {
namespace oasis {
inline std::vector<std::string> g_fakeChannels, g_fakeMethods;
ChannelId AddChannel(const char* name, const ChannelOptions&) {
    g_fakeChannels.push_back(name);
    return static_cast<ChannelId>(g_fakeChannels.size());
}
void RemoveChannel(ChannelId) {}
bool HasSubscribers(ChannelId) { return false; }
uint32_t SubscriberCount(ChannelId) { return 0; }
bool Publish(ChannelId, std::string_view) { return false; }
int AddMethod(const char* name, RpcFn, void*, uint32_t) {
    g_fakeMethods.push_back(name);
    return static_cast<int>(g_fakeMethods.size());
}
void RemoveMethod(int) {}
namespace providers {
int AddPanel(const char*, const char*, const wchar_t*, const char*) { return 1; }
void RemovePanel(int) {}
}  // namespace providers
}  // namespace oasis
