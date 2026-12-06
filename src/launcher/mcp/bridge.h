#pragma once
// The game half of Melange.exe --mcp: finds the running game's Oasis server, keeps one WebSocket to it, and speaks only
// three things over it: hello, `sub mcp`, and the methods mcp.tools / mcp.call. Nothing else is ever sent (no lua.eval,
// ini.*, mods.*, input.*, render.*), whatever the MCP client asks for.
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "launcher/mcp/jsonrpc.h"
#include "launcher/mcp/ws_client.h"

namespace melange::launcher::mcp {

struct DiscoverIn {
    std::string url;          // --url
    std::string envUrl;       // MELANGE_OASIS_URL
    std::wstring urlFile;     // --url-file
    std::wstring gameDir;     // --game; empty = not given
    std::wstring exeDir;      // the folder Melange.exe sits in
    std::wstring docsDir;     // Documents (the folder that holds Melange\oasis_url.txt)
};

struct Candidate {
    std::string via;          // "--url", "MELANGE_OASIS_URL", "--url-file", "game folder", "Documents"
    std::string url;          // already read (empty when the file is missing)
    std::wstring file;        // where it came from, when it is a file
};

// The places to look, first that works wins. Explicit sources (--url, the environment variable, --url-file) are
// exclusive: when one is given nothing else is tried. Otherwise <game>\Melange\oasis_url.txt (--game, else the folder
// Melange.exe is in) and then Documents\Melange\oasis_url.txt, which is skipped when --game was given, because the
// shared file may belong to another game.
std::vector<Candidate> Candidates(const DiscoverIn& in, const std::function<std::string(const std::wstring&)>& readFile);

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
    struct Slot {
        bool done = false, ok = false;
        std::string raw, msg;
        int code = 0;
    };
    bool Ensure(bool quick, std::string* err);
    void Disconnect();
    void RecvLoop(WsClient* ws, uint64_t gen);
    bool Rpc(const char* method, const std::string& paramsJson, const std::function<bool()>& cancelled, int timeoutMs, Slot* out, std::string* err);

    LinkOpts opt_;
    std::mutex connMx_;                 // one connect at a time
    std::mutex mx_;
    std::condition_variable cv_;
    std::unique_ptr<WsClient> ws_;
    std::thread rx_;
    bool connected_ = false;
    bool gameServer_ = false;           // welcome.server == "game"
    bool welcomed_ = false;
    uint64_t gen_ = 0;
    long long rev_ = -1;
    bool everConnected_ = false;
    int nextId_ = 1;
    std::map<int, Slot> pending_;
    std::function<void()> onChanged_;
    std::string lastError_;
};

// Appends to %LOCALAPPDATA%\Melange\mcp.log and stderr, the launch token masked. Small and thread-safe.
void Log(const std::string& line);
}  // namespace melange::launcher::mcp
