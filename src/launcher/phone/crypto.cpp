#include "launcher/phone/crypto.h"

#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>

#include <algorithm>
#include <cstring>

namespace melange::launcher::phone::crypto {
namespace {
PUCHAR P(std::string_view s) { return reinterpret_cast<PUCHAR>(const_cast<char*>(s.data())); }
PUCHAR P(std::string& s) { return reinterpret_cast<PUCHAR>(s.data()); }
ULONG N(std::string_view s) { return static_cast<ULONG>(s.size()); }

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

struct Key {
    BCRYPT_KEY_HANDLE h = nullptr;
    ~Key() {
        if (h) BCryptDestroyKey(h);
    }
};

std::string HashWith(BCRYPT_ALG_HANDLE alg, std::string_view key, std::string_view data) {
    std::string out(32, '\0');
    if (BCryptHash(alg, key.empty() ? nullptr : P(key), N(key), P(data), N(data), P(out), 32) != 0) out.clear();
    return out;
}

// An ECCPRIVATEBLOB / ECCPUBLICBLOB: {magic, 32} X Y [d].
bool ImportPrivate(const KeyPair& k, Key* out) {
    if (k.priv.size() != 32 || k.pub.size() != 65) return false;
    const BCRYPT_ECCKEY_BLOB head{BCRYPT_ECDH_PRIVATE_P256_MAGIC, 32};
    std::string blob(reinterpret_cast<const char*>(&head), sizeof head);
    blob.append(k.pub, 1, 64).append(k.priv);
    return BCryptImportKeyPair(BCRYPT_ECDH_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPRIVATE_BLOB, &out->h, P(blob), N(blob), 0) == 0;
}

bool ImportPublic(std::string_view pub, Key* out) {
    if (pub.size() != 65 || pub[0] != 4) return false;
    const BCRYPT_ECCKEY_BLOB head{BCRYPT_ECDH_PUBLIC_P256_MAGIC, 32};
    std::string blob(reinterpret_cast<const char*>(&head), sizeof head);
    blob.append(pub.substr(1));
    return BCryptImportKeyPair(BCRYPT_ECDH_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB, &out->h, P(blob), N(blob), 0) == 0;
}

bool Gcm(bool seal, std::string_view key, std::string_view iv, std::string_view aad, std::string_view in, std::string* out) {
    if (key.size() != 32 || iv.size() != 12 || (!seal && in.size() < 16)) return false;
    Key k;
    if (BCryptGenerateSymmetricKey(BCRYPT_AES_GCM_ALG_HANDLE, &k.h, nullptr, 0, P(key), N(key), 0) != 0) return false;
    std::string tag(16, '\0');
    const std::string_view body = seal ? in : in.substr(0, in.size() - 16);
    if (!seal) tag.assign(in.substr(in.size() - 16));
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = P(iv);
    info.cbNonce = N(iv);
    info.pbAuthData = aad.empty() ? nullptr : P(aad);
    info.cbAuthData = N(aad);
    info.pbTag = P(tag);
    info.cbTag = 16;
    std::string result(body.size(), '\0');
    ULONG done = 0;
    UCHAR none = 0;
    const NTSTATUS st = (seal ? BCryptEncrypt : BCryptDecrypt)(k.h, body.empty() ? &none : P(body), N(body), &info, nullptr, 0,
                                                               result.empty() ? &none : P(result), N(result), &done, 0);
    if (st != 0 || done != body.size()) return false;
    if (seal) result += tag;
    *out = std::move(result);
    return true;
}
}  // namespace

std::string B64(std::string_view in) {
    std::string out;
    uint32_t acc = 0;
    int bits = 0;
    for (unsigned char c : in) {
        acc = (acc << 8) | c;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out += kAlphabet[(acc >> bits) & 63];
        }
    }
    if (bits) out += kAlphabet[(acc << (6 - bits)) & 63];
    return out;
}

bool UnB64(std::string_view in, std::string* out) {
    out->clear();
    if (in.size() % 4 == 1) return false;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        const char* at = c ? std::strchr(kAlphabet, c) : nullptr;
        if (!at) return false;
        acc = (acc << 6) | static_cast<uint32_t>(at - kAlphabet);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out->push_back(static_cast<char>((acc >> bits) & 0xff));
        }
    }
    return true;
}

std::string Random(size_t n) {
    std::string s(n, '\0');
    if (BCryptGenRandom(nullptr, P(s), static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) s.clear();
    return s;
}

std::string Sha256(std::string_view data) { return HashWith(BCRYPT_SHA256_ALG_HANDLE, {}, data); }
std::string Hmac(std::string_view key, std::string_view data) { return HashWith(BCRYPT_HMAC_SHA256_ALG_HANDLE, key, data); }

std::string Hkdf(std::string_view ikm, std::string_view salt, std::string_view info, size_t n) {
    const std::string prk = Hmac(salt, ikm);
    std::string out, t;
    for (unsigned char i = 1; out.size() < n; ++i) {
        std::string block = t;
        block.append(info).push_back(static_cast<char>(i));
        t = Hmac(prk, block);
        if (t.empty()) return {};
        out += t;
    }
    out.resize(n);
    return out;
}

bool Equal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char d = 0;
    for (size_t i = 0; i < a.size(); ++i) d |= static_cast<unsigned char>(a[i] ^ b[i]);
    return d == 0;
}

bool Generate(KeyPair* out) {
    Key k;
    if (BCryptGenerateKeyPair(BCRYPT_ECDH_P256_ALG_HANDLE, &k.h, 256, 0) != 0 || BCryptFinalizeKeyPair(k.h, 0) != 0) return false;
    UCHAR blob[sizeof(BCRYPT_ECCKEY_BLOB) + 96];
    ULONG n = 0;
    if (BCryptExportKey(k.h, nullptr, BCRYPT_ECCPRIVATE_BLOB, blob, sizeof blob, &n, 0) != 0 || n != sizeof blob) return false;
    const char* body = reinterpret_cast<const char*>(blob + sizeof(BCRYPT_ECCKEY_BLOB));
    out->pub = std::string(1, '\x04') + std::string(body, 64);
    out->priv.assign(body + 64, 32);
    return true;
}

bool Ecdh(const KeyPair& mine, std::string_view peerPub, std::string* out) {
    Key priv, pub;
    if (!ImportPrivate(mine, &priv) || !ImportPublic(peerPub, &pub)) return false;
    BCRYPT_SECRET_HANDLE secret = nullptr;
    if (BCryptSecretAgreement(priv.h, pub.h, &secret, 0) != 0) return false;
    std::string raw(32, '\0');
    ULONG n = 0;
    const NTSTATUS st = BCryptDeriveKey(secret, BCRYPT_KDF_RAW_SECRET, nullptr, P(raw), 32, &n, 0);
    BCryptDestroySecret(secret);
    if (st != 0 || n != 32) return false;
    std::reverse(raw.begin(), raw.end());   // little-endian from CNG
    *out = std::move(raw);
    return true;
}

bool Seal(std::string_view key, std::string_view iv, std::string_view aad, std::string_view plain, std::string* out) {
    return Gcm(true, key, iv, aad, plain, out);
}
bool Open(std::string_view key, std::string_view iv, std::string_view aad, std::string_view sealed, std::string* out) {
    return Gcm(false, key, iv, aad, sealed, out);
}

bool Protect(std::string_view plain, std::string* out) {
    DATA_BLOB in{N(plain), P(plain)}, res{};
    if (!CryptProtectData(&in, L"Melange phone", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &res)) return false;
    out->assign(reinterpret_cast<char*>(res.pbData), res.cbData);
    LocalFree(res.pbData);
    return true;
}

bool Unprotect(std::string_view blob, std::string* out) {
    DATA_BLOB in{N(blob), P(blob)}, res{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &res)) return false;
    out->assign(reinterpret_cast<char*>(res.pbData), res.cbData);
    SecureZeroMemory(res.pbData, res.cbData);
    LocalFree(res.pbData);
    return true;
}
}  // namespace melange::launcher::phone::crypto
