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
// The paired phone's own join token (docs/phone-protocol.md section 1): HKDF-SHA256(ss, "melange-join-salt",
// "melange-join-v1", 16 bytes), ss = ECDH(this PC's static key, the phone's). Only the two of them can make it, so the J of
// the pairing link (a QR code on a screen, a link pasted into a chat) stops letting anyone into the room once it is used.
// "" when there is no phone.
std::string PairedJoin(const crypto::KeyPair& helper, const std::string& device);
bool LoadKeys(const std::wstring& dir, Keys* out);
bool SaveKeys(const std::wstring& dir, const Keys& k);
void DeleteKeys(const std::wstring& dir);
}  // namespace melange::launcher::phone
