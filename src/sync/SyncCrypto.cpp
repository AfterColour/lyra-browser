// Lyra - synchronization: the encryption of what is put on the drive (see SyncCrypto.h).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include "sync/SyncCrypto.h"

#include <algorithm>
#include <cstring>
#include <vector>
#pragma comment(lib, "bcrypt.lib")

#ifndef BCRYPT_HMAC_SHA256_ALG_HANDLE
#error A Windows 10 SDK is needed
#endif

static UCHAR* U(const std::string& s) { return (UCHAR*)s.data(); }

std::string SyncRandom(size_t bytes) {
    std::string s(bytes, '\0');
    // Without random numbers nothing may be sealed.
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, U(s), (ULONG)bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG))) RaiseFailFastException(nullptr, nullptr, 0);
    return s;
}

std::string SyncSha256(const std::string& data) {
    std::string out(32, '\0');
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, U(data), (ULONG)data.size(), U(out), 32);
    return out;
}

static std::string Hmac(const std::string& key, const std::string& data) {
    std::string out(32, '\0');
    BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, U(key), (ULONG)key.size(), U(data), (ULONG)data.size(), U(out), 32);
    return out;
}

std::string SyncDerive(const std::string& secret, const std::string& purpose, size_t bytes) {
    const std::string prk = Hmac(std::string(32, '\0'), secret);
    std::string out, t;
    for (char i = 1; out.size() < bytes; ++i) out += t = Hmac(prk, t + purpose + i);
    out.resize(bytes);
    return out;
}

std::string SyncHex(const std::string& data) {
    std::string s;
    for (unsigned char c : data) { s += "0123456789abcdef"[c >> 4]; s += "0123456789abcdef"[c & 15]; }
    return s;
}

static const char k64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string SyncBase64(const std::string& data) {
    std::string out;
    for (size_t i = 0; i < data.size(); i += 3) {
        unsigned v = 0;
        for (size_t k = 0; k < 3; ++k) v = v << 8 | (i + k < data.size() ? (unsigned char)data[i + k] : 0);
        for (size_t k = 0; k < 4; ++k) out += i + k > data.size() ? '=' : k64[v >> (18 - 6 * k) & 63];
    }
    return out;
}

std::string SyncUnbase64(const std::string& text) {
    std::string out;
    unsigned v = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '=') break;
        const char* p = c ? strchr(k64, c) : nullptr;
        if (!p) return std::string();
        v = v << 6 | (unsigned)(p - k64);
        if ((bits += 6) >= 8) { bits -= 8; out += (char)(v >> bits & 255); }
    }
    return out;
}

// ---- sealed files ----------------------------------------------------------
static const char kMagic[] = { 'L', 'Y', 'R', 'A', 1 };
constexpr size_t kHead = sizeof kMagic + 8, kNonce = 12, kTag = 16;

static bool Gcm(bool seal, const std::string& key, const std::string& nonce, const std::string& about, std::string& data, std::string& tag) {
    BCRYPT_KEY_HANDLE h = nullptr;
    if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(BCRYPT_AES_GCM_ALG_HANDLE, &h, nullptr, 0, U(key), (ULONG)key.size(), 0))) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = U(nonce); info.cbNonce = (ULONG)nonce.size();
    info.pbAuthData = U(about); info.cbAuthData = (ULONG)about.size();
    info.pbTag = U(tag); info.cbTag = (ULONG)tag.size();
    std::string out(data.size(), '\0');
    ULONG n = 0;
    const NTSTATUS st = seal ? BCryptEncrypt(h, U(data), (ULONG)data.size(), &info, nullptr, 0, U(out), (ULONG)out.size(), &n, 0)
                             : BCryptDecrypt(h, U(data), (ULONG)data.size(), &info, nullptr, 0, U(out), (ULONG)out.size(), &n, 0);
    BCryptDestroyKey(h);
    if (!BCRYPT_SUCCESS(st) || n != data.size()) return false;
    data.swap(out);
    return true;
}

std::string SyncKeyId(const std::string& secret) { return SyncDerive(secret, "lyra sync key id", 8); }

std::string SyncSeal(const std::string& secret, const std::string& name, const std::string& plain, const std::string& givenNonce) {
    const std::string head = std::string(kMagic, sizeof kMagic) + SyncKeyId(secret), nonce = givenNonce.empty() ? SyncRandom(kNonce) : givenNonce;
    std::string data = plain, tag(kTag, '\0');
    if (!Gcm(true, SyncDerive(secret, "lyra sync files", 32), nonce, head + name, data, tag)) return std::string();
    return head + nonce + data + tag;
}

std::string SyncSealedBy(const std::string& sealed) {
    if (sealed.size() < kHead + kNonce + kTag || memcmp(sealed.data(), kMagic, sizeof kMagic)) return std::string();
    return sealed.substr(sizeof kMagic, 8);
}

bool SyncOpen(const std::string& secret, const std::string& name, const std::string& sealed, std::string& plain) {
    if (SyncSealedBy(sealed) != SyncKeyId(secret)) return false;
    std::string data = sealed.substr(kHead + kNonce, sealed.size() - kHead - kNonce - kTag), tag = sealed.substr(sealed.size() - kTag);
    if (!Gcm(false, SyncDerive(secret, "lyra sync files", 32), sealed.substr(kHead, kNonce), sealed.substr(0, kHead) + name, data, tag)) return false;
    plain.swap(data);
    return true;
}

// ---- the recovery code -----------------------------------------------------
static const char k32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

std::string SyncCodeOf(const std::string& secret) {
    // 128 bits and two of nothing are 26 letters; two more are the check.
    const std::string sum = SyncSha256("lyra code" + secret), all = secret + '\0';
    std::string out;
    auto put = [&](unsigned v) { if (out.size() % 5 == 4) out += '-'; out += k32[v & 31]; };
    for (int i = 0; i < 26; ++i) {
        const int bit = i * 5;
        const unsigned two = (unsigned)(unsigned char)all[bit / 8] << 8 | (bit / 8 + 1 < (int)all.size() ? (unsigned char)all[bit / 8 + 1] : 0);
        put(two >> (11 - bit % 8));
    }
    put((unsigned char)sum[0]);
    put((unsigned char)sum[1]);
    return out;
}

bool SyncSecretOf(const std::string& code, std::string& secret) {
    std::string out;
    unsigned v = 0;
    int bits = 0, n = 0;
    for (char c : code) {
        if (c == '-' || c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        const char* p = c ? strchr(k32, c) : nullptr;
        if (!p || ++n > 28) return false;
        if (n > 26) continue;
        v = v << 5 | (unsigned)(p - k32);
        if ((bits += 5) >= 8 && out.size() < kSyncSecretBytes) { bits -= 8; out += (char)(v >> bits & 255); }
    }
    if (n != 28) return false;
    // The check is in the letters: write it again and compare.
    std::string want = SyncCodeOf(out), have;
    for (char c : code) {
        if (c >= 'a' && c <= 'z') c -= 32;
        if (strchr(k32, c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c) && c) have += c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c;
    }
    want.erase(std::remove(want.begin(), want.end(), '-'), want.end());
    if (have != want) return false;
    secret = out;
    return true;
}

// ---- pairs of keys ---------------------------------------------------------
bool SyncNewKeyPair(std::string& priv, std::string& pub) {
    BCRYPT_KEY_HANDLE h = nullptr;
    if (!BCRYPT_SUCCESS(BCryptGenerateKeyPair(BCRYPT_ECDH_P256_ALG_HANDLE, &h, 256, 0))) return false;
    std::vector<UCHAR> blob(sizeof(BCRYPT_ECCKEY_BLOB) + 96);
    ULONG n = 0;
    const bool ok = BCRYPT_SUCCESS(BCryptFinalizeKeyPair(h, 0)) &&
        BCRYPT_SUCCESS(BCryptExportKey(h, nullptr, BCRYPT_ECCPRIVATE_BLOB, blob.data(), (ULONG)blob.size(), &n, 0)) && n == blob.size();
    BCryptDestroyKey(h);
    if (!ok) return false;
    priv = '\4' + std::string((char*)blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), 96);
    pub = priv.substr(0, 65);
    SecureZeroMemory(blob.data(), blob.size());
    return true;
}

static BCRYPT_KEY_HANDLE Import(const std::string& key, bool isPrivate) {
    if (key.size() != (isPrivate ? 97u : 65u) || key[0] != 4) return nullptr;
    BCRYPT_ECCKEY_BLOB head = { isPrivate ? (ULONG)BCRYPT_ECDH_PRIVATE_P256_MAGIC : (ULONG)BCRYPT_ECDH_PUBLIC_P256_MAGIC, 32 };
    const std::string blob = std::string((char*)&head, sizeof head) + key.substr(1);
    BCRYPT_KEY_HANDLE h = nullptr;
    // Windows checks that the point is on the curve.
    BCryptImportKeyPair(BCRYPT_ECDH_P256_ALG_HANDLE, nullptr, isPrivate ? BCRYPT_ECCPRIVATE_BLOB : BCRYPT_ECCPUBLIC_BLOB, &h, U(blob), (ULONG)blob.size(), 0);
    return h;
}

std::string SyncShared(const std::string& priv, const std::string& theirPub) {
    BCRYPT_KEY_HANDLE a = Import(priv, true), b = Import(theirPub, false);
    BCRYPT_SECRET_HANDLE s = nullptr;
    std::string out(32, '\0');
    ULONG n = 0;
    BCryptBuffer hash = { sizeof BCRYPT_SHA256_ALGORITHM, KDF_HASH_ALGORITHM, (void*)BCRYPT_SHA256_ALGORITHM };
    BCryptBufferDesc how = { BCRYPTBUFFER_VERSION, 1, &hash };
    const bool ok = a && b && BCRYPT_SUCCESS(BCryptSecretAgreement(a, b, &s, 0)) &&
        BCRYPT_SUCCESS(BCryptDeriveKey(s, BCRYPT_KDF_HASH, &how, U(out), 32, &n, 0)) && n == 32;
    if (s) BCryptDestroySecret(s);
    if (a) BCryptDestroyKey(a);
    if (b) BCryptDestroyKey(b);
    return ok ? out : std::string();
}
