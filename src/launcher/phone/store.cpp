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
}  // namespace melange::launcher::phone
