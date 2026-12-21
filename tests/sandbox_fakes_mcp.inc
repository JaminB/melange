// sandbox_selftest fakes for wum.web (Melange 0.18, MCP tools): link-time stand-ins for the Oasis registry and the web panel
// host, so wum_web.cpp runs without a server. Included inside namespace melange, after the other fakes.
}  // namespace melange
#include "melange/oasis.h"
#include "oasis/phone_client.h"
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
struct FakeMethod {
    RpcFn fn = nullptr;
    void* user = nullptr;
    uint32_t flags = 0;
};
inline std::vector<FakeMethod> g_fakeMethodFns;   // beside g_fakeMethods
constexpr int kFakePhone = 7;                     // the one client that is the phone helper
bool IsPhoneHelper(int client) { return client == kFakePhone; }
int AddMethod(const char* name, RpcFn fn, void* user, uint32_t flags) {
    g_fakeMethods.push_back(name);
    g_fakeMethodFns.push_back({fn, user, flags});
    return static_cast<int>(g_fakeMethods.size());
}
void RemoveMethod(int h) {
    if (h > 0 && h <= static_cast<int>(g_fakeMethods.size())) g_fakeMethods[static_cast<size_t>(h) - 1].clear();
}
// What Oasis' router does with a call to a live method.
inline Result FakeCall(const std::string& name, int client, const std::string& params = "{}") {
    Result r;
    for (size_t i = 0; i < g_fakeMethods.size(); ++i)
        if (g_fakeMethods[i] == name) {
            g_fakeMethodFns[i].fn(Call{g_fakeMethods[i], params, client}, r, g_fakeMethodFns[i].user);
            return r;
        }
    r.ok = false;
    r.code = -32601;
    return r;
}
inline uint32_t FakeFlags(const std::string& name) {
    for (size_t i = 0; i < g_fakeMethods.size(); ++i)
        if (g_fakeMethods[i] == name) return g_fakeMethodFns[i].flags;
    return ~0u;
}
namespace providers {
int AddPanel(const char*, const char*, const wchar_t*, const char*) { return 1; }
void RemovePanel(int) {}
}  // namespace providers
}  // namespace oasis
