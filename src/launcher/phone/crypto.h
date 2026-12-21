#pragma once
// The primitives of docs/phone-protocol.md section 3 on Windows CNG: P-256 ECDH, SHA-256, HMAC, HKDF, AES-256-GCM,
// base64url without padding, and DPAPI for what is kept on disk. Bytes travel as std::string.
#include <string>
#include <string_view>

namespace melange::launcher::phone::crypto {
std::string B64(std::string_view bytes);                       // base64url, unpadded
bool UnB64(std::string_view text, std::string* out);           // strict: no padding, no other characters
std::string Random(size_t n);
std::string Sha256(std::string_view data);
std::string Hmac(std::string_view key, std::string_view data);
std::string Hkdf(std::string_view ikm, std::string_view salt, std::string_view info, size_t n);
bool Equal(std::string_view a, std::string_view b);            // constant time for equal lengths

struct KeyPair {
    std::string priv;   // 32 bytes
    std::string pub;    // 65 bytes, 04 || X || Y
};
bool Generate(KeyPair* out);
// The shared point's X coordinate, 32 bytes BIG-endian (as WebCrypto gives it; CNG returns it reversed). False when the
// peer's bytes are not a point on the curve.
bool Ecdh(const KeyPair& mine, std::string_view peerPub, std::string* out);

// AES-256-GCM, 12-byte IV, 16-byte tag appended to the ciphertext.
bool Seal(std::string_view key, std::string_view iv, std::string_view aad, std::string_view plain, std::string* out);
bool Open(std::string_view key, std::string_view iv, std::string_view aad, std::string_view sealed, std::string* out);

// DPAPI, current Windows user.
bool Protect(std::string_view plain, std::string* out);
bool Unprotect(std::string_view blob, std::string* out);
}  // namespace melange::launcher::phone::crypto
