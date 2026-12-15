#pragma once
// The game half of Melange.exe --mcp: finds the running game's Oasis server, keeps one WebSocket to it, and speaks only
// three things over it: hello, `sub mcp`, and the methods mcp.tools / mcp.call. Nothing else is ever sent (no lua.eval,
// ini.*, mods.*, input.*, render.*), whatever the MCP client asks for.
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "launcher/mcp/jsonrpc.h"
#include "launcher/oasislink/link.h"

namespace melange::launcher::mcp {

using oasislink::Candidate;
using oasislink::Candidates;
using oasislink::DiscoverIn;
using oasislink::MaskToken;
using oasislink::ParseWsUrl;
using oasislink::WsClient;
using oasislink::WsUrl;

struct LinkOpts {
    DiscoverIn discover;
    int connectTimeoutMs = 4000;
    int callTimeoutMs = 120000;
    std::string job;  // --job <id>: the in-game AI job this server runs for (wum.ai), sent with every mcp.call
};

class GameLink : public Backend {
public:
    explicit GameLink(LinkOpts o);
    ~GameLink() override;
    ListReply List(bool quick) override;
    CallReply Call(const std::string& name, const std::string& argsJson, const std::function<bool()>& cancelled) override;
    // Runs on the receive thread when the game's tool list or what is available changed, and after a reconnect.
    void OnChanged(std::function<void()> fn);

private:
    bool Ensure(bool quick, std::string* err);
    void Disconnect();
    void OnEvent(uint64_t gen, const std::string& channel, const json::Value& d);
    void OnClosed(uint64_t gen, const std::string& why);
    std::shared_ptr<oasislink::Session> Current();

    LinkOpts opt_;
    std::mutex connMx_;                 // one connect at a time
    std::mutex mx_;
    std::shared_ptr<oasislink::Session> session_;
    bool connected_ = false;
    uint64_t gen_ = 0;
    long long rev_ = -1;
    bool everConnected_ = false;
    std::function<void()> onChanged_;
    std::string lastError_;
};

// Appends to %LOCALAPPDATA%\Melange\mcp.log and stderr, the launch token masked. Small and thread-safe.
void Log(const std::string& line);
}  // namespace melange::launcher::mcp
