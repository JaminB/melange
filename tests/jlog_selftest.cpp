// Offline self-test for the structured logging core (src/core/jlog.cpp): writer thread, session folders,
// rotation, level filter, tail ring and crash flush, against a scratch directory under %TEMP%.
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "core/jlog_bus_filter.h"
#include "core/jlog_internal.h"
#include "core/jlog_ring.h"
#include "melange/jlog.h"

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool cond, const char* what) {
    ++g_checks;
    if (cond) return;
    ++g_failures;
    std::cerr << "FAIL: " << what << "\n";
}

// Minimal JSON reader, just enough to validate our own output and extract top-level fields as raw substrings.
size_t SkipString(const std::string& s, size_t i) {  // s[i] == '"'; returns index just past the closing quote
    ++i;
    while (i < s.size() && s[i] != '"') {
        if (s[i] == '\\') ++i;
        ++i;
    }
    return i + 1;
}

// Returns the index just past the value starting at s[i] (a string, number, object, array, true/false/null).
size_t SkipValue(const std::string& s, size_t i) {
    if (s[i] == '"') return SkipString(s, i);
    if (s[i] == '{' || s[i] == '[') {
        char open = s[i], close = open == '{' ? '}' : ']';
        int depth = 1;
        ++i;
        while (i < s.size() && depth > 0) {
            if (s[i] == '"')
                i = SkipString(s, i);
            else {
                if (s[i] == open) ++depth;
                else if (s[i] == close) --depth;
                ++i;
            }
        }
        return i;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
    return i;
}

// Parses a top-level JSON object into raw (still-JSON-encoded) field strings. Returns false on anything that
// doesn't look like a well-formed object, which is exactly what we want a validity check to catch.
bool ParseTopObject(const std::string& line, std::map<std::string, std::string>& out) {
    if (line.empty() || line.front() != '{' || line.back() != '}') return false;
    size_t i = 1;
    while (i < line.size() - 1) {
        while (i < line.size() && (line[i] == ' ' || line[i] == ',')) ++i;
        if (i >= line.size() - 1) break;
        if (line[i] != '"') return false;
        size_t keyEnd = SkipString(line, i);
        std::string key = line.substr(i + 1, keyEnd - i - 2);
        if (keyEnd >= line.size() || line[keyEnd] != ':') return false;
        size_t valStart = keyEnd + 1;
        size_t valEnd = SkipValue(line, valStart);
        if (valEnd > line.size() - 1) return false;
        out[key] = line.substr(valStart, valEnd - valStart);
        i = valEnd;
    }
    return true;
}

std::wstring TempDir(const wchar_t* tag) {
    wchar_t base[MAX_PATH];
    GetTempPathW(MAX_PATH, base);
    wchar_t dir[MAX_PATH];
    swprintf(dir, MAX_PATH, L"%smelange_selftest_%s_%lu", base, tag, GetTickCount());
    return dir;
}

void RemoveTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            std::wstring path = dir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveTree(path);
            else
                DeleteFileW(path.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

std::vector<std::string> ReadLines(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

void TestSchemaAndTail() {
    std::wstring dir = TempDir(L"schema");
    melange::jlog::internal::Options opt;
    opt.rootOverride = dir;  // never the real Documents\Melange\logs
    opt.levelsSpec = "*:trace";
    Check(melange::jlog::internal::Init(opt), "schema: Init succeeds");

    for (int i = 0; i < 5; ++i) {
        melange::jlog::Rec("test", melange::jlog::Level::Info, "hello")
            .Int("i", i)
            .Str("s", "a\"b\\c\nd")
            .Float("f", 1.5)
            .Bool("b", true)
            .Emit();
    }
    Check(melange::jlog::Flush(2000), "schema: Flush completes");

    std::vector<melange::jlog::Line> tail;
    size_t n = melange::jlog::Tail(0, tail, 100);
    Check(n == 5, "schema: Tail(0) returns all 5 records");
    if (n == 5) {
        std::vector<melange::jlog::Line> more;
        Check(melange::jlog::Tail(tail.back().seq, more, 100) == 0, "schema: Tail(lastSeq) returns nothing further");
    }

    auto lines = ReadLines(melange::jlog::CurrentSession().dir + L"\\events.jsonl");
    Check(lines.size() == 5, "schema: events.jsonl has 5 lines");
    uint64_t lastSeq = 0;
    bool first = true;
    static const char* kRequired[] = {"v", "seq", "t", "wall", "frame", "tid", "lvl", "cat", "msg"};
    for (const auto& line : lines) {
        std::map<std::string, std::string> fields;
        bool ok = ParseTopObject(line, fields);
        Check(ok, "schema: line parses as a well-formed JSON object");
        if (!ok) continue;
        for (const char* k : kRequired) Check(fields.count(k) != 0, "schema: required key present");
        uint64_t seq = fields.count("seq") ? strtoull(fields["seq"].c_str(), nullptr, 10) : 0;
        Check(first || seq > lastSeq, "schema: seq strictly increasing");
        lastSeq = seq;
        first = false;
    }

    auto stats = melange::jlog::GetStats();
    Check(stats.records == 5, "schema: GetStats().records == 5");
    Check(stats.dropped == 0, "schema: GetStats().dropped == 0");

    melange::jlog::internal::ShutdownForTests();
    RemoveTree(dir);
}

// A key in a message and a DPAPI value in a field never reach events.jsonl or the tail ring (core/secret_redact.h).
void TestSecretRedaction() {
    std::wstring dir = TempDir(L"secret");
    melange::jlog::internal::Options opt;
    opt.rootOverride = dir;
    opt.levelsSpec = "*:trace";
    Check(melange::jlog::internal::Init(opt), "secrets: Init succeeds");
    melange::jlog::Rec("test", melange::jlog::Level::Info, "sent key sk-ant-api03-LEAKCHECK_7q-Zz to the API")
        .Str("stored", "dpapi:AQAAANCMnd8BFdERjHoAwE/Cl+sBAAAAx9yEAbc0Tg==")
        .Int("n", 7)
        .Emit();
    melange::jlog::Rec("test", melange::jlog::Level::Info, "plain line").Emit();
    Check(melange::jlog::Flush(2000), "secrets: Flush completes");
    auto lines = ReadLines(melange::jlog::CurrentSession().dir + L"\\events.jsonl");
    Check(lines.size() == 2, "secrets: two lines written");
    for (const auto& line : lines) {
        Check(line.find("LEAKCHECK") == std::string::npos && line.find("sk-ant-") == std::string::npos &&
                  line.find("dpapi:") == std::string::npos && line.find("AQAAANCMnd8") == std::string::npos,
              "secrets: no key and no dpapi value in events.jsonl");
        std::map<std::string, std::string> fields;
        Check(ParseTopObject(line, fields), "secrets: a redacted line is still well-formed JSON");
    }
    Check(!lines.empty() && lines[0].find("sent key ******** to the API") != std::string::npos &&
              lines[0].find("\"n\":7") != std::string::npos,
          "secrets: only the secret is masked, the rest of the record is intact");
    std::vector<melange::jlog::Line> tail;
    melange::jlog::Tail(0, tail, 100);
    bool leak = false;
    for (const auto& l : tail) leak = leak || l.json.find("LEAKCHECK") != std::string::npos || l.json.find("dpapi:") != std::string::npos;
    Check(!tail.empty() && !leak, "secrets: the tail ring holds the redacted line too");
    melange::jlog::internal::ShutdownForTests();
    RemoveTree(dir);
}

void TestLevelFilter() {
    std::wstring dir = TempDir(L"levels");
    melange::jlog::internal::Options opt;
    opt.rootOverride = dir;  // never the real Documents\Melange\logs
    opt.levelsSpec = "*:info,verbose:trace,quiet:error";
    Check(melange::jlog::internal::Init(opt), "levels: Init succeeds");

    Check(melange::jlog::Enabled("other", melange::jlog::Level::Info), "levels: default category allows info");
    Check(!melange::jlog::Enabled("other", melange::jlog::Level::Debug), "levels: default category blocks debug");
    Check(melange::jlog::Enabled("verbose", melange::jlog::Level::Trace), "levels: per-category override allows trace");
    Check(!melange::jlog::Enabled("quiet", melange::jlog::Level::Warn), "levels: per-category override blocks warn");
    Check(melange::jlog::Enabled("quiet", melange::jlog::Level::Error), "levels: per-category override allows error");

    melange::jlog::internal::ShutdownForTests();
    RemoveTree(dir);
}

void TestRotation() {
    std::wstring dir = TempDir(L"rotate");
    melange::jlog::internal::Options opt;
    opt.rootOverride = dir;  // never the real Documents\Melange\logs
    opt.levelsSpec = "*:trace";
    opt.maxFileMB = 1;
    Check(melange::jlog::internal::Init(opt), "rotate: Init succeeds");

    std::string filler(120, 'x');
    for (int i = 0; i < 12000; ++i) melange::jlog::Rec("test", melange::jlog::Level::Info, "filler").Str("pad", filler).Emit();
    Check(melange::jlog::Flush(5000), "rotate: Flush completes");

    Check(GetFileAttributesW((melange::jlog::CurrentSession().dir + L"\\events.1.jsonl").c_str()) != INVALID_FILE_ATTRIBUTES,
          "rotate: events.1.jsonl exists after exceeding MaxFileMB");
    Check(melange::jlog::GetStats().filesRotated >= 1, "rotate: GetStats().filesRotated >= 1");

    melange::jlog::internal::ShutdownForTests();
    RemoveTree(dir);
}

void TestSessionPruning() {
    std::wstring dir = TempDir(L"prune");
    CreateDirectoryW(dir.c_str(), nullptr);
    // Five fake old session folders, oldest first.
    const wchar_t* fake[] = {L"2020-01-01_00-00-00_pid1", L"2020-01-02_00-00-00_pid1", L"2020-01-03_00-00-00_pid1",
                             L"2020-01-04_00-00-00_pid1", L"2020-01-05_00-00-00_pid1"};
    for (auto* name : fake) CreateDirectoryW((dir + L"\\" + name).c_str(), nullptr);

    melange::jlog::internal::Options opt;
    opt.rootOverride = dir;  // never the real Documents\Melange\logs
    opt.levelsSpec = "*:info";
    opt.maxSessions = 3;
    opt.maxTotalMB = 512;
    Check(melange::jlog::internal::Init(opt), "prune: Init succeeds");

    int survivors = 0;
    for (auto* name : fake)
        if (GetFileAttributesW((dir + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES) ++survivors;
    // MaxSessions counts the current session.
    Check(survivors == 2, "prune: MaxSessions-1 old folders survive next to the current one");
    Check(GetFileAttributesW(melange::jlog::CurrentSession().dir.c_str()) != INVALID_FILE_ATTRIBUTES,
          "prune: the new current session folder exists on top of the kept old ones");

    melange::jlog::internal::ShutdownForTests();
    RemoveTree(dir);
}

void TestCrashFlush() {
    std::wstring dir = TempDir(L"crash");
    melange::jlog::internal::Options opt;
    opt.rootOverride = dir;  // never the real Documents\Melange\logs
    opt.levelsSpec = "*:info";
    Check(melange::jlog::internal::Init(opt), "crash: Init succeeds");

    melange::jlog::Rec("test", melange::jlog::Level::Info, "before-crash").Emit();
    // FlushFromCrash() only try-locks the queue, so it can race the writer thread's 100ms tick; retry briefly.
    bool found = false;
    for (int attempt = 0; attempt < 20 && !found; ++attempt) {
        melange::jlog::FlushFromCrash();
        for (auto& l : ReadLines(melange::jlog::CurrentSession().dir + L"\\events.jsonl"))
            if (l.find("before-crash") != std::string::npos) found = true;
        if (!found) Sleep(10);
    }
    Check(found, "crash: FlushFromCrash() writes the pending record without a normal Flush()");

    melange::jlog::internal::ShutdownForTests();
    RemoveTree(dir);
}

void TestBadPathFallback() {
    // '?' is never valid in a Windows path, so this always fails and must fall back with a Warn record.
    std::wstring badRoot = L"C:\\melange_selftest_??_invalid";
    std::wstring fallback = TempDir(L"fallback");
    melange::jlog::internal::Options opt;
    opt.rootOverride = badRoot;
    opt.fallbackRoot = fallback;
    opt.levelsSpec = "*:info";
    Check(melange::jlog::internal::Init(opt), "badpath: Init succeeds via the fallback root");
    Check(melange::jlog::CurrentSession().root == fallback, "badpath: CurrentSession().root is the fallback, not the bad one");
    Check(melange::jlog::Flush(2000), "badpath: Flush completes");

    auto lines = ReadLines(melange::jlog::CurrentSession().dir + L"\\events.jsonl");
    Check(!lines.empty() && lines.front().find("\"lvl\":\"warn\"") != std::string::npos &&
              lines.front().find("fallback") != std::string::npos,
          "badpath: the first record is a warn about the fallback");

    melange::jlog::internal::ShutdownForTests();
    RemoveTree(fallback);
}

void TestTailRing() {
    using melange::jlog::Level;
    using melange::jlog::Line;
    namespace ring = melange::jlog::ring;

    ring::SetCapacity(8);  // already a power of two
    Check(ring::Head() == 0, "ring: Head() is 0 before anything is pushed");
    std::vector<Line> out;
    Check(ring::Since(0, out, 100) == 0, "ring: Since(0) is empty before anything is pushed");

    for (uint64_t s = 1; s <= 5; ++s) ring::Push(Line{s, Level::Info, "test", "line" + std::to_string(s), 0.0});
    Check(ring::Head() == 5, "ring: Head() tracks the last pushed seq");
    out.clear();
    Check(ring::Since(0, out, 100) == 5, "ring: Since(0) returns everything pushed so far");
    for (size_t i = 0; i < out.size(); ++i) Check(out[i].seq == i + 1, "ring: Since(0) is in seq order from 1");
    out.clear();
    Check(ring::Since(3, out, 100) == 2 && out.size() == 2 && out[0].seq == 4 && out[1].seq == 5,
          "ring: Since(afterSeq) returns only the newer lines, in order");
    out.clear();
    Check(ring::Since(5, out, 100) == 0, "ring: Since(head) returns nothing further");
    out.clear();
    Check(ring::Since(2, out, 1) == 1 && out[0].seq == 3, "ring: Since(...) respects max");

    // Push past capacity: older entries wrap and are overwritten; Since() must skip them, not misreport them.
    for (uint64_t s = 6; s <= 20; ++s) ring::Push(Line{s, Level::Info, "test", "line" + std::to_string(s), 0.0});
    Check(ring::Head() == 20, "ring: Head() after wrapping past capacity");
    out.clear();
    size_t n = ring::Since(0, out, 100);
    Check(n == 8, "ring: Since(0) after wraparound returns only what the ring still retains (its capacity)");
    if (n == 8) {
        Check(out.front().seq == 13, "ring: the oldest retained line is head - capacity + 1");
        for (size_t i = 0; i < out.size(); ++i) Check(out[i].seq == 13 + i, "ring: retained lines are contiguous and in order");
    }
    out.clear();
    Check(ring::Since(10, out, 100) == 8 && out.front().seq == 13,
          "ring: Since() below the retention floor is clamped up to the oldest retained line, not a gap");

    ring::Clear();
    Check(ring::Head() == 0, "ring: Clear() resets Head()");
    out.clear();
    Check(ring::Since(0, out, 100) == 0, "ring: Clear() empties the ring");

    ring::SetCapacity(5000);  // restore jlog's own default before the remaining tests run through jlog::Tail
}

void TestBusFilter() {
    melange::jlog::busfilter::Init("Camera.HasUpdated,Land.CheckVoxel", "");
    Check(!melange::jlog::busfilter::ShouldLog("Camera.HasUpdated"), "busfilter: default deny list blocks a listed name");
    Check(melange::jlog::busfilter::ShouldLog("GameLogic.Turn.Started"), "busfilter: an unlisted name is logged");

    melange::jlog::busfilter::SetAllow("Camera.HasUpdated", true);
    Check(melange::jlog::busfilter::ShouldLog("Camera.HasUpdated"), "busfilter: allow overrides deny");

    melange::jlog::busfilter::SetAllow("Camera.HasUpdated", false);
    Check(!melange::jlog::busfilter::ShouldLog("Camera.HasUpdated"), "busfilter: removing the allow restores the deny");

    melange::jlog::busfilter::Init("EventDeny,from,ini", "EventAllow,from,ini");
    Check(melange::jlog::busfilter::IsDenied("from"), "busfilter: Init() parses comma-separated deny list");
    Check(melange::jlog::busfilter::IsAllowed("from"), "busfilter: Init() parses comma-separated allow list");
}

}  // namespace

int main() {
    TestSchemaAndTail();
    TestTailRing();
    TestSecretRedaction();
    TestLevelFilter();
    TestRotation();
    TestSessionPruning();
    TestCrashFlush();
    TestBadPathFallback();
    TestBusFilter();

    std::cout << (g_checks - g_failures) << "/" << g_checks << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
