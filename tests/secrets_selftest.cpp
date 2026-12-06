// Offline self-test for melange::secrets (src/core/secrets.cpp, secret_redact.h): the DPAPI round trip, the secret-key
// predicate, the redactor, and the log sink. No game. Exit code 0 = all passed.
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "core/log.h"
#include "core/secrets.h"

namespace sec = melange::secrets;

namespace {
int g_fail = 0, g_pass = 0;
void Expect(bool ok, const char* what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what);
    }
}
bool Has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

void TestDpapi() {
    const std::string key = "sk-ant-api03-AbCdEfGhIjKlMnOpQrStUvWxYz0123456789_-AbCdEfGhIjKlMnOpQrStUvWxYz0123456789_-QQQQQQQQQQQQQQQQ";
    std::string stored, back;
    Expect(sec::Protect(key, &stored), "Protect: a 100-character key");
    Expect(stored.compare(0, 6, "dpapi:") == 0 && !Has(stored, key) && !Has(stored, "sk-ant"), "Protect: dpapi: prefix, no plain text");
    Expect(stored.size() < 1000, "Protect: fits in an ini value (under 1000 characters)");
    Expect(stored.find_first_of(";\r\n ") == std::string::npos, "Protect: no character an ini value cannot hold");
    Expect(sec::IsProtectedValue(stored) && !sec::IsProtectedValue(key), "IsProtectedValue");
    Expect(sec::Unprotect(stored, &back) && back == key, "Unprotect: the round trip");
    std::string stored2;
    Expect(sec::Protect(key, &stored2) && stored2 != stored, "Protect: two blobs of one value differ (DPAPI salts them)");
    Expect(sec::Unprotect(stored2, &back) && back == key, "Unprotect: the second blob too");

    Expect(sec::Unprotect("plain value", &back) && back == "plain value", "Unprotect: a plain value is read as is");
    Expect(sec::Unprotect("", &back) && back.empty(), "Unprotect: empty is empty");
    Expect(sec::Protect("", &stored) && stored.empty(), "Protect: empty gives empty (a clear)");

    std::string tampered = stored2;
    const size_t at = tampered.size() - 8;  // in the signature at the end of the blob
    tampered[at] = tampered[at] == 'A' ? 'B' : 'A';
    Expect(!sec::Unprotect(tampered, &back) && back.empty(), "Unprotect: a damaged blob fails and gives no text");
    Expect(!sec::Unprotect("dpapi:", &back) && !sec::Unprotect("dpapi:%%%%", &back), "Unprotect: an empty or non-base64 blob fails");
    Expect(!sec::Unprotect("dpapi:AAAA", &back), "Unprotect: a valid base64 that is not a DPAPI blob fails");
    std::string longText(401, 'x');
    Expect(!sec::Protect(longText, &stored), "Protect: more than 400 characters is refused");
    std::string uni = "k\xc3\xa9y-\xe2\x82\xac";
    Expect(sec::Protect(uni, &stored) && sec::Unprotect(stored, &back) && back == uni, "Protect: UTF-8 survives");
}

void TestPredicate() {
    Expect(sec::IsSecret("Thumper", "GrantSalt"), "IsSecret: [Thumper] GrantSalt (migrated onto the registry)");
    Expect(sec::IsSecret("thumper", "GRANTSALT"), "IsSecret: case-insensitive");
    Expect(!sec::IsSecret("Thumper", "ModsDir") && !sec::IsSecret("Oasis", "GrantSalt"), "IsSecret: only that section and key");
    Expect(sec::IsSecret("AI", "ApiKey") && !sec::IsSecret("AI", "Model"), "IsSecret: [AI] ApiKey only");
    Expect(sec::IsSecret("NetKeys", "twelvedata") && sec::IsSecret("NetKeys", "x") && !sec::IsSecret("NetFeeds", "Enabled"),
           "IsSecret: every [NetKeys] key");
    Expect(sec::IsSecret("NetFeeds", "SecContact"), "IsSecret: [NetFeeds] SecContact");
    Expect(!sec::IsSecret("Oasis", "Port") && !sec::IsSecret("", "") && !sec::IsSecret("Mod.hello", "color"), "IsSecret: ordinary keys");
    sec::RegisterSecretKey("Probe", "Tok*");
    Expect(sec::IsSecret("Probe", "Token") && sec::IsSecret("probe", "tokx") && !sec::IsSecret("Probe", "Oken"), "RegisterSecretKey: a glob key");
    sec::RegisterSecretKey("Mod.*", "ApiKey");
    Expect(sec::IsSecret("Mod.hello-spice", "apikey") && !sec::IsSecret("Mod.hello-spice", "color"), "RegisterSecretKey: a glob section");
    sec::RegisterSecretKey("Probe", "Tok*");
    sec::RegisterSecretKey("Probe", "Q?");
    Expect(sec::IsSecret("Probe", "Qa") && !sec::IsSecret("Probe", "Qab") && !sec::IsSecret("Probe", "Q"), "RegisterSecretKey: '?' is one character");
}

void TestRedact() {
    const std::string key = "sk-ant-api03-SECRETKEY_abc-123";
    const std::string blob = "dpapi:AQAAANCMnd8BFdERjHoAwE/Cl+sBAAAAx9yEAbc0Tg==";
    Expect(sec::Redact("nothing to see here") == "nothing to see here", "Redact: a clean line is unchanged");
    Expect(sec::Redact("key " + key + " sent") == "key ******** sent", "Redact: an sk-ant key mid-line");
    Expect(sec::Redact("x-api-key: " + key) == "x-api-key: ********", "Redact: a key at the end");
    Expect(sec::Redact("[AI] ApiKey=" + blob) == "[AI] ApiKey=********", "Redact: a dpapi value");
    Expect(sec::Redact("a " + key + " b " + blob + " c " + key) == "a ******** b ******** c ********", "Redact: several in one line");
    Expect(sec::Redact("the sk-ant- prefix and dpapi: itself") == "the sk-ant- prefix and dpapi: itself", "Redact: a bare prefix is prose");
    Expect(sec::Redact("\"v\":\"" + key + "\"}") == "\"v\":\"********\"}", "Redact: a key inside JSON keeps the quote");
    Expect(sec::Redact("\"stored\":\"" + blob + "\",\"n\":7") == "\"stored\":\"********\",\"n\":7", "Redact: a dpapi value inside JSON");
    Expect(sec::NeedsRedact(key) && sec::NeedsRedact(blob) && !sec::NeedsRedact("plain"), "NeedsRedact");
    Expect(sec::Redact("sk-ant-api03-a\nnext line") == "********\nnext line", "Redact: stops at the end of the line");
    Expect(!Has(sec::Redact(std::string(5000, 'x') + key + std::string(5000, 'y')), "sk-ant"), "Redact: a long line");
}

// The log sink: a key in a LOG_* line never reaches the file.
void TestLogSink() {
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    const std::wstring path = std::wstring(dir) + L"secrets_selftest_" + std::to_wstring(GetCurrentProcessId()) + L".log";
    melange::log::Init(path);
    static std::string tapSeen;
    melange::log::SetTap([](const char*, const char* msg) { tapSeen += msg; });
    LOG_INFO("connecting with sk-ant-api03-LEAKCHECK_1-x and value dpapi:AQAAANCMnd8BFdERjHoAwE/Cl+sBAAAAx9yEAbc0Tg== done");
    LOG_WARN("%s", "second sk-ant-api03-LEAKCHECK_2-y");
    melange::log::WriteRaw("raw sk-ant-api03-LEAKCHECK_3-z");
    melange::log::SetTap(nullptr);
    std::string text;
    if (FILE* f = _wfopen(path.c_str(), L"rb")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        fclose(f);
    }
    Expect(!text.empty() && Has(text, "connecting with ******** and value ******** done"), "log: the line is written with the secrets masked");
    Expect(!Has(text, "LEAKCHECK") && !Has(text, "dpapi:") && !Has(text, "sk-ant-"), "log: no key and no dpapi value in the file (LOG, LOG %s, WriteRaw)");
    Expect(!Has(tapSeen, "LEAKCHECK") && !Has(tapSeen, "dpapi:") && Has(tapSeen, "********"), "log: the tap (the jlog mirror) gets the masked text");
    DeleteFileW(path.c_str());
}
}  // namespace

int main() {
    TestDpapi();
    TestPredicate();
    TestRedact();
    TestLogSink();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
