#include "launcher/phone/log.h"

#include <windows.h>

#include <cstdio>
#include <mutex>

#include "launcher/oasislink/ws_client.h"
#include "launcher/util.h"

namespace melange::launcher::phone {
namespace {
std::mutex g_mx;
std::wstring g_dir;
}  // namespace

void SetLogDir(const std::wstring& dir) {
    std::lock_guard lk(g_mx);
    g_dir = dir;
}

void Log(const std::string& line) {
    std::lock_guard lk(g_mx);
    if (g_dir.empty()) return;
    const std::wstring path = g_dir + L"\\phone.log";
    if (FileSize(path) > (1u << 20)) MoveFileExW(path.c_str(), (g_dir + L"\\phone.1.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    if (FILE* f = _wfopen(path.c_str(), L"ab")) {
        const std::string stamp = NowIsoUtc();
        std::string masked = oasislink::MaskToken(line);
        // Some of it is another machine's text (the relay's error code): one call is one line.
        for (char& c : masked)
            if (static_cast<unsigned char>(c) < 0x20) c = ' ';
        fprintf(f, "%s %s\n", stamp.c_str(), masked.c_str());
        fclose(f);
    }
}
}  // namespace melange::launcher::phone
