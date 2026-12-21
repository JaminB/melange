#include "launcher/oasislink/ws_client.h"

#include <cstdlib>
#include <vector>

#include "launcher/util.h"

namespace melange::launcher::oasislink {
namespace {
constexpr size_t kMaxMessage = 1u << 20;

std::string Hex(DWORD e) {
    char b[24];
    snprintf(b, sizeof b, "%lu", e);
    return b;
}
}  // namespace

std::string MaskToken(const std::string& s) {
    std::string out = s;
    for (size_t p = out.find("k="); p != std::string::npos; p = out.find("k=", p + 1)) {
        if (p != 0 && out[p - 1] != '?' && out[p - 1] != '&') continue;
        size_t e = p + 2;
        while (e < out.size() && out[e] != '&' && out[e] != ' ' && out[e] != '"' && out[e] != '\n' && out[e] != '\r') ++e;
        out.replace(p + 2, e - (p + 2), "...");
    }
    return out;
}

bool ParseWsUrl(const std::string& urlIn, WsUrl* out, std::string* why) {
    std::string u = urlIn;
    while (!u.empty() && (u.back() == '\n' || u.back() == '\r' || u.back() == ' ' || u.back() == '\t')) u.pop_back();
    while (!u.empty() && (u.front() == ' ' || u.front() == '\t' || static_cast<unsigned char>(u.front()) == 0xEF)) {
        if (static_cast<unsigned char>(u.front()) == 0xEF && u.size() >= 3) u.erase(0, 3);   // BOM
        else u.erase(0, 1);
    }
    if (const size_t h = u.find('#'); h != std::string::npos) u.resize(h);
    bool launch = false;
    if (u.rfind("http://", 0) == 0) {
        u.erase(0, 7);
        launch = true;
    } else if (u.rfind("ws://", 0) == 0) {
        u.erase(0, 5);
    } else {
        *why = "expected an http:// launch URL or a ws:// URL";
        return false;
    }
    const size_t slash = u.find_first_of("/?");
    std::string hostport = u.substr(0, slash);
    std::string rest = slash == std::string::npos ? "/" : u.substr(slash);
    if (rest[0] == '?') rest = "/" + rest;
    const size_t colon = hostport.rfind(':');
    std::string host = colon == std::string::npos ? hostport : hostport.substr(0, colon);
    const int port = colon == std::string::npos ? 80 : atoi(hostport.c_str() + colon + 1);
    if (host.empty() || port <= 0 || port > 65535) {
        *why = "no host or port";
        return false;
    }
    if (rest.find("k=") == std::string::npos) {
        *why = "the URL carries no ?k= launch token";
        return false;
    }
    if (launch) {
        const size_t q = rest.find('?');
        rest = "/ws" + (q == std::string::npos ? std::string() : rest.substr(q));
    }
    out->host = Widen(host);
    out->port = port;
    out->target = Widen(rest);
    return true;
}

bool WsClient::Open(const WsUrl& url, int timeoutMs, std::string* err) {
    Close();
    session_ = WinHttpOpen(L"melange", url.proxy ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_) return *err = "WinHttpOpen failed (" + Hex(GetLastError()) + ")", false;
    WinHttpSetTimeouts(session_, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    conn_ = WinHttpConnect(session_, url.host.c_str(), static_cast<INTERNET_PORT>(url.port), 0);
    HINTERNET req = conn_ ? WinHttpOpenRequest(conn_, L"GET", url.target.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                url.secure ? WINHTTP_FLAG_SECURE : 0)
                           : nullptr;
    if (!req) {
        *err = "could not open the request (" + Hex(GetLastError()) + ")";
        Close();
        return false;
    }
    bool ok = WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
              WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr);
    if (!ok) {
        const DWORD e = GetLastError();
        const char* what = e == ERROR_WINHTTP_CANNOT_CONNECT ? "nothing listens there"
                           : e == ERROR_WINHTTP_TIMEOUT      ? "no answer in time"
                                                             : "the upgrade failed";
        *err = std::string(what) + " (" + Hex(e) + ")";
        WinHttpCloseHandle(req);
        Close();
        return false;
    }
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    HINTERNET ws = status == 101 ? WinHttpWebSocketCompleteUpgrade(req, 0) : nullptr;
    WinHttpCloseHandle(req);
    if (!ws) {
        *err = status == 101 ? "the upgrade could not complete" : "the server refused the connection (HTTP " + std::to_string(status) + ": the launch token is wrong or stale)";
        Close();
        return false;
    }
    // After the connect the reads wait as long as the game stays silent; the keep-alive ping notices a dead peer.
    DWORD infinite = 0;
    WinHttpSetOption(ws, WINHTTP_OPTION_RECEIVE_TIMEOUT, &infinite, sizeof infinite);
    DWORD ka = 20000;
    WinHttpSetOption(ws, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &ka, sizeof ka);
    ws_ = ws;
    return true;
}

bool WsClient::Send(const std::string& text) {
    std::lock_guard lk(sendMx_);
    HINTERNET w = ws_;
    if (!w) return false;
    return WinHttpWebSocketSend(w, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, const_cast<char*>(text.data()), static_cast<DWORD>(text.size())) == ERROR_SUCCESS;
}

bool WsClient::SendBinary(const std::string& bytes) {
    std::lock_guard lk(sendMx_);
    HINTERNET w = ws_;
    if (!w) return false;
    return WinHttpWebSocketSend(w, WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, const_cast<char*>(bytes.data()), static_cast<DWORD>(bytes.size())) == ERROR_SUCCESS;
}

bool WsClient::Receive(std::string* text, std::string* err, bool* binary) {
    text->clear();
    std::vector<char> buf(16384);
    for (;;) {
        HINTERNET w = ws_;
        if (!w) return *err = "closed", false;
        DWORD got = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
        const DWORD rc = WinHttpWebSocketReceive(w, buf.data(), static_cast<DWORD>(buf.size()), &got, &type);
        if (rc != ERROR_SUCCESS) return *err = "receive failed (" + Hex(rc) + ")", false;
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            USHORT code = 0;
            DWORD n = 0;
            char reason[128];
            WinHttpWebSocketQueryCloseStatus(w, &code, reason, sizeof reason, &n);
            *err = "closed by the other side (" + std::to_string(code) + ")";
            return false;
        }
        text->append(buf.data(), got);
        if (text->size() > kMaxMessage) return *err = "a message over 1 MB", false;
        if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
            if (binary) *binary = type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE;
            return true;
        }
    }
}

void WsClient::SetReceiveTimeout(int ms) {
    DWORD t = static_cast<DWORD>(ms);
    if (HINTERNET w = ws_) WinHttpSetOption(w, WINHTTP_OPTION_RECEIVE_TIMEOUT, &t, sizeof t);
}

void WsClient::Close() {
    std::lock_guard lk(sendMx_);
    HINTERNET w = ws_.exchange(nullptr), c = conn_, s = session_;
    conn_ = session_ = nullptr;
    // Closing the handles also wakes a Receive blocked on another thread (it fails with an abort).
    if (w) WinHttpCloseHandle(w);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
}
}  // namespace melange::launcher::oasislink
