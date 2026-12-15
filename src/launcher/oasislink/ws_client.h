#pragma once
// A minimal WinHTTP WebSocket client: open, send a text or binary message, receive one reassembled message (up to 1 MB),
// close. WinHTTP answers the server's pings itself and sends its own keep-alive pings. One thread may Receive while
// another Sends. Plain ws:// is for the game's Oasis server; `secure` (TLS, through the system's proxy) is for the phone
// relay.
#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <mutex>
#include <string>

namespace melange::launcher::oasislink {

struct WsUrl {
    std::wstring host;
    int port = 0;
    std::wstring target;   // path and query
    bool secure = false;   // TLS
    bool proxy = false;    // use the system's proxy settings (never for loopback)
};
// ws://host:port/path?query or http://host:port/?k=token (a launch URL becomes /ws?k=token). False + why when malformed.
bool ParseWsUrl(const std::string& url, WsUrl* out, std::string* why);
// The URL with the launch token masked, for logs.
std::string MaskToken(const std::string& s);

class WsClient {
public:
    ~WsClient() { Close(); }
    bool Open(const WsUrl& url, int timeoutMs, std::string* err);
    bool Send(const std::string& text);
    bool SendBinary(const std::string& bytes);
    // Blocks. False on close or error (err says which); a message over 1 MB is an error.
    bool Receive(std::string* text, std::string* err, bool* binary = nullptr);
    void Close();
    // 0 = wait for ever (the default after Open).
    void SetReceiveTimeout(int ms);
    bool IsOpen() const { return ws_ != nullptr; }

private:
    HINTERNET session_ = nullptr, conn_ = nullptr;
    std::atomic<HINTERNET> ws_ = nullptr;   // read by a Receive on another thread
    std::mutex sendMx_;                      // a Send and Close never overlap: Close does not free a handle mid-send
};
}  // namespace melange::launcher::oasislink
