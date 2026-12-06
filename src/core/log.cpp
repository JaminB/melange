#include "core/log.h"

#include "core/secret_redact.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace melange::log {
namespace {
HANDLE g_file = INVALID_HANDLE_VALUE;
SRWLOCK g_lock = SRWLOCK_INIT;
ULONGLONG g_start = 0;
std::atomic<Tap> g_tap{nullptr};

// WriteFile hands the line to the system cache before it returns (there is no buffer in this process), so the line
// survives a crash, a hang or a kill of the game. No FlushFileBuffers per line: it waits for the disk while holding
// the lock, and on a busy disk a burst of lines stalled the main thread for 9 s (two HANG dumps, Holo LocalNet).
// Only a power cut or an OS crash can lose the cache's tail.
void Append(const char* s, size_t n) {
    if (g_file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(g_file, s, static_cast<DWORD>(n), &written, nullptr);
}
}  // namespace

void Init(const std::wstring& path) {
    // Keep the previous session's log so a restart after a crash doesn't lose it.
    std::wstring prev = path;
    prev.insert(prev.rfind(L'.'), L".prev");
    MoveFileExW(path.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
    g_file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
    g_start = GetTickCount64();
}

void Write(const char* level, const char* fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    // A key or a protected value must never reach the file, the JSONL mirror or a log export.
    if (melange::secrets::NeedsRedact(msg)) {
        try {
            const std::string clean = melange::secrets::Redact(msg);
            strncpy_s(msg, sizeof(msg), clean.c_str(), _TRUNCATE);
        } catch (...) {  // out of memory: drop the text rather than risk the secret
            strcpy_s(msg, sizeof(msg), "(line withheld: it held a secret)");
        }
    }

    // The tap (the JSONL log) allocates; out of memory it must not stop the line reaching the file, nor throw out
    // of the crash and out-of-memory reports that log through here.
    if (Tap tap = g_tap.load(std::memory_order_acquire)) {
        try {
            tap(level, msg);
        } catch (...) {
        }
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[2300];
    int n = snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u [+%8.3f] [%5lu] %s %s\r\n", st.wHour, st.wMinute,
                     st.wSecond, st.wMilliseconds, (GetTickCount64() - g_start) / 1000.0, GetCurrentThreadId(), level,
                     msg);
    if (n < 0) return;
    if (n >= static_cast<int>(sizeof(line))) n = sizeof(line) - 1;
    AcquireSRWLockExclusive(&g_lock);
    Append(line, n);
    ReleaseSRWLockExclusive(&g_lock);
}

void WriteRaw(const char* text) {
    std::string clean;
    if (melange::secrets::NeedsRedact(text)) {
        try {
            clean = melange::secrets::Redact(text);
        } catch (...) {
            clean = "(line withheld: it held a secret)\r\n";
        }
        text = clean.c_str();
    }
    AcquireSRWLockExclusive(&g_lock);
    Append(text, strlen(text));
    ReleaseSRWLockExclusive(&g_lock);
}

void HexDump(const char* title, const void* data, size_t len, size_t max) {
    const auto* p = static_cast<const unsigned char*>(data);
    size_t n = len < max ? len : max;
    char buf[64 * 3 + 16];
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < sizeof(buf); ++i) o += snprintf(buf + o, sizeof(buf) - o, "%02x ", p[i]);
    buf[o] = 0;
    Write("TRACE", "%s (%zu bytes): %s%s", title, len, buf, len > max ? "..." : "");
}

void SetTap(Tap fn) { g_tap.store(fn, std::memory_order_release); }
}  // namespace melange::log
