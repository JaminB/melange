// The relay's mailbox over WinHTTP (docs/phone-protocol.md section 11).
#include <windows.h>
#include <winhttp.h>

#include "launcher/phone/social.h"
#include "launcher/util.h"

namespace melange::launcher::phone {
namespace {
struct Handle {
    HINTERNET h = nullptr;
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
};
}  // namespace

int MailRequest(const std::string& relayUrl, const char* method, const std::string& box, const std::string& bearer, const std::string& body,
                std::string* reply) {
    reply->clear();
    std::string u = relayUrl;
    const bool secure = u.rfind("wss://", 0) == 0;
    if (!secure && u.rfind("ws://", 0) != 0) return 0;
    u.erase(0, secure ? 6 : 5);
    while (!u.empty() && u.back() == '/') u.pop_back();
    const size_t slash = u.find('/');
    std::string host = u.substr(0, slash), path = slash == std::string::npos ? std::string() : u.substr(slash);
    int port = secure ? 443 : 80;
    if (const size_t colon = host.rfind(':'); colon != std::string::npos) {
        port = atoi(host.c_str() + colon + 1);
        host.resize(colon);
    }
    if (host.empty() || (!secure && host != "127.0.0.1" && host != "localhost")) return 0;

    Handle session, connect, request;
    session.h = WinHttpOpen(L"melange-phone", secure ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    if (!session.h) return 0;
    WinHttpSetTimeouts(session.h, 5000, 5000, 5000, 5000);
    connect.h = WinHttpConnect(session.h, Widen(host).c_str(), static_cast<INTERNET_PORT>(port), 0);
    if (!connect.h) return 0;
    request.h = WinHttpOpenRequest(connect.h, Widen(method).c_str(), Widen(path + "/m/" + box).c_str(), nullptr, nullptr, nullptr,
                                   secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) return 0;
    const std::wstring headers = L"Authorization: Bearer " + Widen(bearer) + L"\r\nContent-Type: application/json\r\n";
    if (!WinHttpSendRequest(request.h, headers.c_str(), static_cast<DWORD>(-1), body.empty() ? nullptr : const_cast<char*>(body.data()),
                            static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) ||
        !WinHttpReceiveResponse(request.h, nullptr))
        return 0;
    DWORD status = 0, size = sizeof status;
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr)) return 0;
    char buf[8192];
    DWORD got = 0;
    while (reply->size() < (1u << 20) && WinHttpReadData(request.h, buf, sizeof buf, &got) && got) reply->append(buf, got);
    return static_cast<int>(status);
}
}  // namespace melange::launcher::phone
