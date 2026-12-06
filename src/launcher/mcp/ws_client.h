#pragma once
// A minimal WinHTTP WebSocket client: open, send a text message, receive one reassembled text message (up to 1 MB),
// close. WinHTTP answers the server's pings itself and sends its own keep-alive pings. One thread may Receive while
// another Sends.
#include <windows.h>
#include <winhttp.h>

#include <mutex>
#include <string>

namespace melange::launcher::mcp {

struct WsUrl {
    std::wstring host;
    int port = 0;
    std::wstring target;   // path and query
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
    // Blocks. False on close or error (err says which); a message over 1 MB is an error.
    bool Receive(std::string* text, std::string* err);
    void Close();
    // 0 = wait for ever (the default after Open).
    void SetReceiveTimeout(int ms);
    bool IsOpen() const { return ws_ != nullptr; }

private:
    HINTERNET session_ = nullptr, conn_ = nullptr, ws_ = nullptr;
    std::mutex sendMx_;
};
}  // namespace melange::launcher::mcp
