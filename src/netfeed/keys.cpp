// netfeed keys (Melange 0.18.0): the player's own API keys, the SEC contact and openLink. Core does all of it:
//  - pasteKey reads the clipboard here, keeps the first run that matches the source's key pattern and stores it as
//    [NetKeys] <source>=dpapi:... (melange::secrets). Lua gets a hint ("...ab12") and nothing else.
//  - The key is appended to the request at send time (the engine's Request::key) and never reaches the cache key, the
//    log or Lua. This file only supplies it (SetKeyProvider).
//  - setContact opens the secure-entry modal; [NetFeeds] SecContact is sent in the User-Agent to *.sec.gov only.
//    Nobody's contact ships with Melange: MELANGE_SEC_CONTACT (a build define, empty unless the builder sets it) is only the
//    fallback for a player who typed none (owner decision OD-4).
//  - openLink opens an https link that core minted this session (the engine's link table, 10000 kept) via ShellExecute.
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/config.h"
#include "core/game.h"
#include "core/log.h"
#include "core/secrets.h"
#include "melange/lua.h"
#include "netfeed/consent.h"
#include "netfeed/host.h"
#include "netfeed/keys_logic.h"
#include "netfeed/netfeed.h"
#include "netfeed/registry.h"

#ifndef MELANGE_SEC_CONTACT
#define MELANGE_SEC_CONTACT ""
#endif

namespace melange::netfeed {
namespace {
// One decrypted value per ini key, kept while the stored text is unchanged: Sources() asks per call.
std::map<std::string, std::pair<std::string, std::string>> g_plain;

std::string Plain(const char* section, const char* key) {
    const std::string stored = config::GetString(section, key, "");
    auto& e = g_plain[std::string(section) + "/" + key];
    if (e.first != stored) {
        e.first = stored;
        e.second.clear();
        if (!stored.empty() && !secrets::Unprotect(stored, &e.second)) e.second.clear();
    }
    return e.second;
}

const Source* DeclaredKeySource(const std::string& mod, const std::string& id) {
    const Source* s = FindSource(id);
    if (!s || s->internal || !s->keyParam) return nullptr;
    for (const std::string& d : consent::Sources(mod))
        if (d == id) return s;
    return nullptr;
}

bool ModUsesContact(const std::string& mod) {
    for (const std::string& d : consent::Sources(mod)) {
        const Source* s = FindSource(d);
        if (s && !s->internal && s->contact && *s->contact) return true;
    }
    return false;
}

void Tell(const std::string& mod, const std::string& payload) { lua::PostEventTo(mod.c_str(), "melange.net", payload.c_str()); }

// The clipboard as UTF-8, or false. The wide copy is wiped; the caller wipes the narrow one.
bool ReadClipboard(std::string* out) {
    bool opened = false;
    for (int i = 0; i < 5 && !(opened = OpenClipboard(nullptr) != 0); ++i) Sleep(10);  // another program may hold it for a moment
    if (!opened) return false;
    std::wstring w;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(data))) {
                const size_t cap = std::min<size_t>(16384, GlobalSize(data) / sizeof(wchar_t));
                size_t n = 0;
                while (n < cap && p[n]) ++n;
                w.assign(p, n);
                GlobalUnlock(data);
            }
        }
    }
    CloseClipboard();
    *out = game::Narrow(w);
    if (!w.empty()) SecureZeroMemory(w.data(), w.size() * sizeof(wchar_t));
    return !out->empty();
}
void Wipe(std::string& s) {
    if (!s.empty()) SecureZeroMemory(s.data(), s.size());
    s.clear();
}

void ContactDone(secrets::EntryResult r, void*) {
    const char* state = r == secrets::EntryResult::Saved ? "set" : r == secrets::EntryResult::Cleared ? "cleared" : nullptr;
    if (!state) return;
    LOG_INFO("[netfeed] SEC contact %s", state);
    const std::string payload = std::string("{\"type\":\"contact\",\"state\":\"") + state + "\"}";
    for (int i = 0; i < SourceCount(); ++i) {
        const Source& s = SourceAt(i);
        if (s.internal || !s.contact || !*s.contact) continue;
        for (const std::string& mod : consent::ModsUsing(s.id)) Tell(mod, payload);
    }
}
}  // namespace

namespace keys {
// Inside DllMain (loader lock): ini keys and registrations only.
void Install() {
    for (int i = 0; i < SourceCount(); ++i) {
        const Source& s = SourceAt(i);
        if (!s.internal && s.keyParam) config::EnsureKey("NetKeys", s.id, "");
    }
    config::EnsureKey("NetFeeds", "SecContact", "");
    secrets::RegisterSecretKey("NetKeys", "*");  // built in already; harmless twice
    secrets::RegisterSecretKey("NetFeeds", "SecContact");
    SetKeyProvider([](const Source& s, std::string* key) {
        if (!s.keyParam || s.internal) return false;  // an internal caller passes its own key
        *key = Plain("NetKeys", s.id);
        return !key->empty();
    });
    SetContactProvider([](const char* kind, std::string* contact) {
        if (!kind || std::string(kind) != "sec") return false;
        *contact = Plain("NetFeeds", "SecContact");
        if (contact->empty()) *contact = MELANGE_SEC_CONTACT;
        return !contact->empty();
    });
}
}  // namespace keys

namespace host {
bool PasteKey(const std::string& mod, const std::string& source, std::string* hint, std::string* reason) {
    if (!Available(mod, reason)) return false;
    const Source* s = DeclaredKeySource(mod, source);
    if (!s) {
        *reason = "undeclared";
        return false;
    }
    std::string text;
    if (!ReadClipboard(&text)) {
        *reason = "clipboard";
        return false;
    }
    std::string key = keys::FindKey(text, s->keyPattern ? s->keyPattern : "");
    Wipe(text);
    if (key.empty()) {
        *reason = "invalid";
        return false;
    }
    const bool saved = secrets::SetConfigSecret("NetKeys", s->id, key);
    *hint = keys::Hint(key);
    Wipe(key);
    if (!saved) {
        *reason = "io";
        hint->clear();
        return false;
    }
    LOG_INFO("[netfeed] key for %s set by %s (stored with DPAPI)", s->id, mod.c_str());
    const std::string payload = std::string("{\"type\":\"key\",\"source\":\"") + s->id + "\",\"state\":\"set\"}";
    for (const std::string& m : consent::ModsUsing(s->id)) Tell(m, payload);
    return true;
}

bool ClearKey(const std::string& mod, const std::string& source, std::string* reason) {
    if (!Available(mod, reason)) return false;
    const Source* s = DeclaredKeySource(mod, source);
    if (!s) {
        *reason = "undeclared";
        return false;
    }
    if (!secrets::SetConfigSecret("NetKeys", s->id, "")) {
        *reason = "io";
        return false;
    }
    LOG_INFO("[netfeed] key for %s cleared by %s", s->id, mod.c_str());
    const std::string payload = std::string("{\"type\":\"key\",\"source\":\"") + s->id + "\",\"state\":\"cleared\"}";
    for (const std::string& m : consent::ModsUsing(s->id)) Tell(m, payload);
    return true;
}

bool SetContact(const std::string& mod, const std::string& kind, std::string* reason) {
    if (!Available(mod, reason)) return false;
    if (kind != "sec" || !ModUsesContact(mod)) {
        *reason = "undeclared";
        return false;
    }
    secrets::EntryRequest r;
    r.title = "SEC contact";
    r.label = "The SEC asks everyone who reads its data to say who is asking. Enter a name or an email address. Melange sends it "
              "in the User-Agent to sec.gov and to no other site, and keeps it encrypted for your Windows user.";
    r.hint = "Clear it here any time. It is never shown to mods.";
    r.section = "NetFeeds";
    r.key = "SecContact";
    r.validationRegex = keys::kContactRegex;
    r.validationMessage = keys::kContactMessage;
    r.allowClear = true;
    r.done = &ContactDone;
    if (!secrets::RequestEntry(r)) {
        *reason = "unavailable";
        return false;
    }
    return true;
}

bool OpenLink(const std::string& mod, uint32_t linkId, std::string* reason) {
    if (mod.empty()) {
        *reason = "undeclared";
        return false;
    }
    const std::string url = LinkUrl(linkId);
    if (url.empty() || url.rfind("https://", 0) != 0) {
        *reason = "unknown";
        return false;
    }
    const std::wstring w = game::Widen(url);
    const auto rc = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (rc <= 32) {
        *reason = "browser";
        return false;
    }
    LOG_INFO("[netfeed] link %u opened in the browser by %s", linkId, mod.c_str());
    return true;
}
}  // namespace host
}  // namespace melange::netfeed
