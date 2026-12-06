#include "launcher/mcp/main_mcp.h"

#include <windows.h>

#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

#include "launcher/mcp/bridge.h"
#include "launcher/mcp/jsonrpc.h"
#include "launcher/util.h"
#include "tools/json_mini.h"
#include "version.h"

namespace melange::launcher::mcp {
namespace {
std::mutex g_outMx;

HANDLE OutHandle() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) out = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    return out;
}

void WriteOut(const std::string& s) {
    static HANDLE out = OutHandle();
    if (!out || out == INVALID_HANDLE_VALUE) return;
    std::lock_guard lk(g_outMx);
    size_t off = 0;
    while (off < s.size()) {
        DWORD wr = 0;
        if (!WriteFile(out, s.data() + off, static_cast<DWORD>(s.size() - off), &wr, nullptr) || !wr) return;
        off += wr;
    }
}

void SendLine(const std::string& line) { WriteOut(line + "\n"); }

std::wstring DocumentsDir() {
    PWSTR docs = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)) && docs) dir = docs;
    if (docs) CoTaskMemFree(docs);
    return dir;
}
}  // namespace

bool IsMcpCommand(const std::vector<std::wstring>& args) {
    for (const auto& a : args)
        if (a == L"--mcp") return true;
    return false;
}

int Main(const std::vector<std::wstring>& args) {
    LinkOpts lo;
    bool listTools = false, version = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        const bool more = i + 1 < args.size();
        if (a == L"--url" && more) lo.discover.url = Narrow(args[++i]);
        else if (a == L"--url-file" && more) lo.discover.urlFile = args[++i];
        else if (a == L"--game" && more) lo.discover.gameDir = FullPath(args[++i]);
        else if (a == L"--job" && more) lo.job = Narrow(args[++i]).substr(0, 16);
        else if (a == L"--list-tools") listTools = true;
        else if (a == L"--version") version = true;
    }
    if (version) {
        WriteOut(std::string("melange ") + MELANGE_VERSION + "\n");
        return 0;
    }
    if (const DWORD n = GetEnvironmentVariableW(L"MELANGE_OASIS_URL", nullptr, 0)) {
        std::wstring w(n, L'\0');
        w.resize(GetEnvironmentVariableW(L"MELANGE_OASIS_URL", w.data(), n));
        lo.discover.envUrl = Narrow(w);
    }
    lo.discover.exeDir = ExeDir();
    lo.discover.docsDir = DocumentsDir();
    Log(std::string("melange --mcp ") + MELANGE_VERSION + " starting" + (listTools ? " (--list-tools)" : ""));

    GameLink link(lo);
    if (listTools) {
        const ListReply l = link.List(false);
        namespace jm = melange::jsonmini;
        jm::Arr arr;
        if (l.connected && l.available)
            if (const json::Value* ts = l.tools.Get("tools"); ts && ts->IsArray())
                for (const json::Value& t : ts->items)
                    if (const std::string s = ListedTool(t); !s.empty()) arr.Raw(s);
        jm::Obj o;
        o.Bool("connected", l.connected).Bool("available", l.connected && l.available);
        if (!l.connected) o.Str("error", l.error);
        else if (!l.available) o.Str("why", l.why);
        o.Raw("tools", arr.End());
        WriteOut(o.End() + "\n");
        return l.connected && l.available ? 0 : 1;
    }

    Server server(
        link, SendLine,
        [](std::function<void()> job) { std::thread(std::move(job)).detach(); },
        MELANGE_VERSION);
    link.OnChanged([&server] { server.NotifyListChanged(); });

    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE) {
        Log("no standard input: --mcp is meant to be started by an MCP client");
        return 2;
    }
    std::string buf;
    char chunk[16384];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(in, chunk, sizeof chunk, &got, nullptr) || got == 0) break;
        buf.append(chunk, got);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            server.Handle(line);
        }
        if (buf.size() > (16u << 20)) {
            Log("a message over 16 MB: giving up");
            break;
        }
    }
    // The client is gone: give calls in flight a moment, then leave (their threads are detached).
    for (int i = 0; i < 20 && server.InFlight(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    Log("stdin closed: exit");
    ExitProcess(0);
}
}  // namespace melange::launcher::mcp
