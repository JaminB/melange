#include "launcher/phone/store.h"

#include <windows.h>

#include "launcher/util.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {
namespace {
std::wstring File(const std::wstring& dir) { return dir + L"\\keys.bin"; }
}  // namespace

bool NewKeys(Keys* out) {
    Keys k;
    k.room = crypto::Random(16);
    k.host = crypto::Random(32);
    k.join = crypto::Random(16);
    if (k.room.empty() || k.host.empty() || k.join.empty() || !crypto::Generate(&k.helper)) return false;
    *out = std::move(k);
    return true;
}

std::string PairedJoin(const crypto::KeyPair& helper, const std::string& device) {
    std::string ss;
    if (device.empty() || !crypto::Ecdh(helper, device, &ss)) return {};
    return crypto::Hkdf(ss, "melange-join-salt", "melange-join-v1", 16);
}

bool LoadKeys(const std::wstring& dir, Keys* out) {
    std::string blob, text;
    if (!ReadAll(File(dir), &blob, 16384) || !crypto::Unprotect(blob, &text)) return false;
    json::Value v;
    json::Error e;
    if (!json::Parse(text, &v, &e) || !v.IsObject()) return false;
    auto get = [&](const char* name, size_t len, std::string* s) {
        const json::Value* f = v.Get(name);
        return f && f->IsString() && crypto::UnB64(f->string, s) && s->size() == len;
    };
    Keys k;
    if (!get("room", 16, &k.room) || !get("host", 32, &k.host) || !get("join", 16, &k.join) || !get("priv", 32, &k.helper.priv) ||
        !get("pub", 65, &k.helper.pub))
        return false;
    if (!get("device", 65, &k.device)) k.device.clear();
    *out = std::move(k);
    return true;
}

bool SaveKeys(const std::wstring& dir, const Keys& k) {
    MakeDirs(dir);
    const std::string text = jsonmini::Obj()
                                 .Str("room", crypto::B64(k.room))
                                 .Str("host", crypto::B64(k.host))
                                 .Str("join", crypto::B64(k.join))
                                 .Str("priv", crypto::B64(k.helper.priv))
                                 .Str("pub", crypto::B64(k.helper.pub))
                                 .Str("device", crypto::B64(k.device))
                                 .End();
    std::string blob;
    return crypto::Protect(text, &blob) && WriteAtomic(File(dir), blob) == 0;
}

void DeleteKeys(const std::wstring& dir) { DeleteFileW(File(dir).c_str()); }

namespace {
std::wstring GuestsFile(const std::wstring& dir) { return dir + L"\\guests.bin"; }
// Whose guests they are: the owner's phone and this PC's key.
std::string OwnerMark(const Keys& owner) { return crypto::B64(crypto::Sha256(owner.device + owner.helper.pub)); }
std::string Seats(const std::vector<int>& seats) {
    jsonmini::Arr a;
    for (const int s : seats) a.Raw(std::to_string(s));
    return a.End();
}
std::vector<int> SeatsOf(const json::Value* v) {
    std::vector<int> out;
    if (v && v->IsArray())
        for (const json::Value& s : v->items)
            if (out.size() < 3) out.push_back(s.IsInteger() && s.number >= 0 && s.number <= kMaxSeat ? static_cast<int>(s.number) : 0);
    return out;
}
}  // namespace

bool LoadGuests(const std::wstring& dir, const Keys& owner, Guests* out) {
    std::string blob, text;
    json::Value v;
    json::Error e;
    if (!ReadAll(GuestsFile(dir), &blob, 65536) || !crypto::Unprotect(blob, &text) || !json::Parse(text, &v, &e) || !v.IsObject()) return false;
    auto str = [](const json::Value& o, const char* k) {
        const json::Value* f = o.Get(k);
        return f && f->IsString() ? f->string : std::string();
    };
    if (owner.device.empty() || str(v, "owner") != OwnerMark(owner)) return false;
    Guests g;
    if (const json::Value* n = v.Get("next"); n && n->IsInteger() && n->number >= 1 && n->number <= kMaxSeat) g.next = static_cast<int>(n->number);
    const json::Value* list = v.Get("guests");
    for (size_t i = 0; list && list->IsArray() && i < list->items.size() && g.list.size() < 3; ++i) {
        const json::Value& o = list->items[i];
        Guest one;
        const json::Value* seat = o.Get("seat");
        auto get = [&](const char* k, size_t len, std::string* s) { return crypto::UnB64(str(o, k), s) && s->size() == len; };
        if (!seat || !seat->IsInteger() || seat->number < 1 || seat->number > kMaxSeat || !get("room", 16, &one.keys.room) || !get("host", 32, &one.keys.host) ||
            !get("join", 16, &one.keys.join) || !get("device", 65, &one.keys.device))
            continue;
        one.seat = static_cast<int>(seat->number);
        one.name = str(o, "name");
        if (const json::Value* n = o.Get("number"); n && n->IsInteger() && n->number >= 2 && n->number <= 4) one.number = static_cast<int>(n->number);
        one.keys.helper = owner.helper;
        if (g.next <= one.seat) g.next = one.seat % kMaxSeat + 1;
        g.list.push_back(std::move(one));
    }
    const json::Value* out_ = v.Get("revoked");
    for (size_t i = 0; out_ && out_->IsArray() && i < out_->items.size() && g.revoked.size() < kMaxRevoked; ++i) {
        Revoked r;
        const json::Value& o = out_->items[i];
        if (crypto::UnB64(str(o, "room"), &r.room) && r.room.size() == 16 && crypto::UnB64(str(o, "host"), &r.host) && r.host.size() == 32) g.revoked.push_back(std::move(r));
    }
    g.match = str(v, "match");
    g.players = SeatsOf(v.Get("players"));
    const json::Value* starting = v.Get("starting");
    g.starting = starting && starting->IsBool() && starting->boolean;
    g.over = str(v, "over");
    g.waiting = SeatsOf(v.Get("waiting"));
    *out = std::move(g);
    return true;
}

bool SaveGuests(const std::wstring& dir, const Keys& owner, const Guests& g) {
    if (g.list.empty() && g.revoked.empty()) return DeleteFileW(GuestsFile(dir).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
    MakeDirs(dir);
    jsonmini::Arr list;
    for (const Guest& one : g.list)
        list.Raw(jsonmini::Obj().Int("seat", one.seat).Int("number", one.number).Str("name", one.name).Str("room", crypto::B64(one.keys.room)).Str("host", crypto::B64(one.keys.host))
                     .Str("join", crypto::B64(one.keys.join)).Str("device", crypto::B64(one.keys.device)).End());
    jsonmini::Arr revoked;
    for (const Revoked& r : g.revoked) revoked.Raw(jsonmini::Obj().Str("room", crypto::B64(r.room)).Str("host", crypto::B64(r.host)).End());
    const std::string text = jsonmini::Obj().Str("owner", OwnerMark(owner)).Int("next", g.next).Raw("guests", list.End()).Str("match", g.match)
                                 .Raw("players", Seats(g.players)).Bool("starting", g.starting).Str("over", g.over).Raw("waiting", Seats(g.waiting)).Raw("revoked", revoked.End()).End();
    std::string blob;
    return crypto::Protect(text, &blob) && WriteAtomic(GuestsFile(dir), blob) == 0;
}

void DeleteGuests(const std::wstring& dir) { DeleteFileW(GuestsFile(dir).c_str()); }
}  // namespace melange::launcher::phone
