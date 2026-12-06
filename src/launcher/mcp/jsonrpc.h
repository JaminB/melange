#pragma once
// The protocol half of Melange.exe --mcp: MCP over JSON-RPC 2.0 (one message per line on stdin/stdout), with the game
// behind an abstract Backend so the whole thing runs in a self-test without a game, a socket or a process.
//
// Only tools are served. Every other method gets "method not found"; nothing but mcp.tools / mcp.call ever reaches the
// game (see bridge.h).
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "tools/json_read.h"

namespace melange::launcher::mcp {

// Newest first. The client's version is echoed when known, else the newest is offered (same list as erg-mcp).
extern const char* const kProtocolVersions[3];
std::string NegotiateVersion(const std::string& wanted);

// Oasis RPC error -> the text a model reads in an isError result.
std::string MapOasisError(int code, const std::string& msg);

// Tool names forwarded to the game: letters, digits, underscore. An Oasis method name ("lua.eval") never qualifies.
bool ValidToolName(const std::string& name);

// A tool the bridge lists: the game's mcp.tools entry minus the Melange-internal members, and with the reason prefixed
// when it only fails by phase. Returns "" when the tool is not listed (a mod outside [AI] ToolMods, a disabled core
// tool, a name that is not a plain tool name).
std::string ListedTool(const json::Value& tool);

struct ListReply {
    bool connected = false;      // false: no game answered; `error` says why
    std::string error;
    bool available = true;       // the game's own flag (false from the launcher's Oasis)
    std::string why;             // when !available
    json::Value tools;           // the result object of mcp.tools (members tools[], instructions)
};

struct CallReply {
    bool transport = true;       // false: no connection / lost / timed out; `msg` says why
    bool rpcOk = true;           // false: Oasis error (code, msg)
    int code = 0;
    std::string msg;
    std::string resultRaw;       // mcp.call's result object, verbatim
    bool cancelled = false;      // the call was cancelled by the client: nothing to send
};

class Backend {
public:
    virtual ~Backend() = default;
    // `quick`: a short connect timeout (initialize must not stall when no game runs).
    virtual ListReply List(bool quick) = 0;
    virtual CallReply Call(const std::string& name, const std::string& argsJson, const std::function<bool()>& cancelled) = 0;
};

using Sink = std::function<void(const std::string& line)>;           // one JSON-RPC message, no newline
using Spawn = std::function<void(std::function<void()> job)>;        // run a tools/call off the reader thread

class Server {
public:
    Server(Backend& backend, Sink sink, Spawn spawn, std::string version);
    // One line from the client. Call it from one thread; tools/call replies come from the Spawn threads.
    void Handle(const std::string& line);
    void NotifyListChanged();
    bool Initialized() const { return initialized_; }
    size_t InFlight();

private:
    void Reply(const std::string& idRaw, const std::string& resultJson);
    void Fail(const std::string& idRaw, int code, const std::string& msg);
    void DoList(const std::string& idRaw);
    void DoCall(const std::string& idRaw, const json::Value& params);
    bool Cancelled(const std::string& idRaw);

    Backend& be_;
    Sink sink_;
    Spawn spawn_;
    std::string version_;
    bool initialized_ = false;
    std::mutex mx_;
    std::set<std::string> cancelled_;   // request ids the client cancelled
    std::set<std::string> inflight_;
};

// The text melange_status answers (and tools/call returns for any tool) while no game is reachable.
std::string NoGameText(const std::string& why);
std::string Preamble();
}  // namespace melange::launcher::mcp
