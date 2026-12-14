#pragma once
// What the helper keeps between runs, DPAPI-protected in <dir>\keys.bin: the relay room and its two tokens, this PC's
// static key and the paired phone's public key. The one-time pairing secret is never stored.
#include <string>

#include "launcher/phone/crypto.h"

namespace melange::launcher::phone {
struct Keys {
    std::string room;    // 16 bytes
    std::string host;    // H, 32 bytes
    std::string join;    // J, 16 bytes
    crypto::KeyPair helper;
    std::string device;  // the paired phone, or ""
};
bool NewKeys(Keys* out);
bool LoadKeys(const std::wstring& dir, Keys* out);
bool SaveKeys(const std::wstring& dir, const Keys& k);
void DeleteKeys(const std::wstring& dir);
}  // namespace melange::launcher::phone
