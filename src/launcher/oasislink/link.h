#pragma once
// An ordinary local Oasis client, shared by Melange.exe --mcp and Melange.exe --phone: finding the running game's launch
// URL, one WebSocket with hello/welcome, calls matched to their answers, and channel events on a receive thread. It sends
// nothing by itself: each user decides which channels and methods it speaks (its allow-list).
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "launcher/oasislink/ws_client.h"
#include "tools/json_read.h"

namespace melange::launcher::oasislink {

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
// A URL file's content as a URL: BOM and white space gone, the first line only.
std::string TrimUrl(std::string s);

struct Reply {
    bool ok = false;       // false: an err answer (code, msg)
    std::string raw;       // the result's JSON, verbatim
    int code = 0;
    std::string msg;
    std::string why;       // the error's data.code, "" when it has none
};
enum class CallStatus { Answered, Cancelled, TimedOut, SendFailed, Lost };

class Session {
public:
    // `channel` and the message's `d` (the last of a batch). On the receive thread.
    using EventFn = std::function<void(const std::string&, const json::Value&)>;
    // The connection ended by itself (not by Close). On the receive thread.
    using ClosedFn = std::function<void(const std::string&)>;

    Session() = default;
    ~Session() { Close(); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Connects and says hello; the welcome message is in *welcome. Call once.
    bool Open(const WsUrl& url, const std::string& build, const std::string& client, int timeoutMs, json::Value* welcome, std::string* err);
    // Starts the receive thread; until then nothing is read and Call cannot be answered.
    void Start(EventFn onEvent, ClosedFn onClosed);
    bool Subscribe(const char* channel, const std::string& filterJson = {});
    CallStatus Call(const char* method, const std::string& paramsJson, int timeoutMs, const std::function<bool()>& cancelled, Reply* out);
    void Close();   // any thread but the receive thread; wakes pending calls and joins the receive thread
    bool Connected() const { return connected_; }

private:
    struct Slot {
        bool done = false, lost = false;
        Reply reply;
    };
    void RecvLoop();

    WsClient ws_;
    std::thread rx_;
    std::atomic<bool> connected_{false}, closing_{false};
    std::mutex mx_;
    std::condition_variable cv_;
    std::map<int, Slot> pending_;
    int nextId_ = 1;
    EventFn onEvent_;
    ClosedFn onClosed_;
};
}  // namespace melange::launcher::oasislink
