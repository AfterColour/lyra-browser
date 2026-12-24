// Lyra - synchronization: the encryption of what is put on the drive (Windows CNG).
//
// Everything on the drive is sealed with AES-256-GCM under keys that come from one secret of 16
// random bytes, which only the devices have; the recovery code is this secret in letters. The
// drive's provider sees names of files that say nothing, their sizes and times.
// The bytes are std::string. Lyra for Android has the same in SyncCrypto.kt, and
// tests/sync/vectors.txt keeps the two alike.
#pragma once

#include <string>

std::string SyncRandom(size_t bytes);
std::string SyncSha256(const std::string& data);
std::string SyncDerive(const std::string& secret, const std::string& purpose, size_t bytes);      // HKDF-SHA256, no salt
std::string SyncHex(const std::string& data);
std::string SyncBase64(const std::string& data);
std::string SyncUnbase64(const std::string& text);          // empty if it is not base64

// A file as it is on the drive: "LYRA", 1, the id of the key (8 bytes), 12 random bytes, the
// contents, 16 bytes that prove them. `name` is proven too: no file can stand in for another.
constexpr size_t kSyncSecretBytes = 16;
std::string SyncKeyId(const std::string& secret);                                  // 8 bytes
std::string SyncSeal(const std::string& secret, const std::string& name, const std::string& plain, const std::string& nonce = {});
bool SyncOpen(const std::string& secret, const std::string& name, const std::string& sealed, std::string& plain);
std::string SyncSealedBy(const std::string& sealed);                               // the id of its key, empty if it is no such file

// "K7QM-3TXD-9WHF-P2RB-6YNC-V4JE-8MSA": the letters O, I, L are read as 0, 1, 1, and two of the
// letters find a mistyped one.
std::string SyncCodeOf(const std::string& secret);
bool SyncSecretOf(const std::string& code, std::string& secret);

// P-256. `pub` is 65 bytes (4, x, y), `priv` adds the 32 of the number to them.
bool SyncNewKeyPair(std::string& priv, std::string& pub);
std::string SyncShared(const std::string& priv, const std::string& theirPub);      // SHA-256 of the shared x, empty on failure
