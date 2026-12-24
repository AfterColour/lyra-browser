// The encryption of the synchronization: by itself, by a standard (RFC 5869) and by
// vectors.txt, which the tests of Lyra for Android read as well. With --write it is written anew.
#include "sync/SyncCrypto.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>

static int s_failed = 0;
#define CHECK(x) do { if (!(x)) { ++s_failed; printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

int main(int argc, char** argv) {
    // RFC 5869, test case 3 (no salt, no info)
    CHECK(SyncHex(SyncDerive(std::string(22, '\x0b'), "", 42)) == "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8");
    CHECK(SyncHex(SyncSha256("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    for (size_t n = 0; n < 40; ++n) { const std::string r = SyncRandom(n); CHECK(SyncUnbase64(SyncBase64(r)) == r); }
    CHECK(SyncBase64("Lyra") == "THlyYQ==" && SyncUnbase64("a*b").empty());

    const std::string secret = SyncRandom(16), other = SyncRandom(16), text = std::string("bookmarks\0 and tabs", 19);
    const std::string file = SyncSeal(secret, "dev-1", text);
    std::string out;
    CHECK(SyncOpen(secret, "dev-1", file, out) && out == text);
    CHECK(SyncSeal(secret, "dev-1", text) != file && file.find("bookmarks") == std::string::npos);
    CHECK(!SyncOpen(other, "dev-1", file, out) && !SyncOpen(secret, "dev-2", file, out));
    for (size_t i = 0; i < file.size(); ++i) { std::string bad = file; bad[i] ^= 1; CHECK(!SyncOpen(secret, "dev-1", bad, out)); }
    for (size_t n = 0; n < file.size(); ++n) CHECK(!SyncOpen(secret, "dev-1", file.substr(0, n), out));
    CHECK(SyncOpen(secret, "x", SyncSeal(secret, "x", ""), out) && out.empty());

    for (int i = 0; i < 300; ++i) {
        const std::string s = SyncRandom(16);
        std::string code = SyncCodeOf(s);
        CHECK(code.size() == 34 && SyncSecretOf(code, out) && out == s);
        std::string low = code;
        for (char& c : low) { if (c == '1') c = 'l'; if (c == '0') c = 'o'; c = (char)tolower(c); if (c == '-') c = ' '; }
        CHECK(SyncSecretOf(low, out) && out == s);
    }
    std::string code = SyncCodeOf(secret);
    int missed = 0;
    for (size_t i = 0; i < code.size(); ++i) for (char c : std::string("0123456789ABCDEFGHJKMNPQRSTVWXYZ")) {
        std::string bad = code;
        if (bad[i] == '-' || bad[i] == c) continue;
        bad[i] = c;
        missed += SyncSecretOf(bad, out);
    }
    CHECK(missed < 6);                                 // one of 1024 gets through
    CHECK(!SyncSecretOf("", out) && !SyncSecretOf(code + "0", out) && !SyncSecretOf(code.substr(1), out) && !SyncSecretOf("U" + code.substr(1), out));

    std::string p1, q1, p2, q2;
    CHECK(SyncNewKeyPair(p1, q1) && SyncNewKeyPair(p2, q2) && q1 != q2 && q1.size() == 65);
    CHECK(SyncShared(p1, q2) == SyncShared(p2, q1) && SyncShared(p1, q2).size() == 32 && SyncShared(p1, q1) != SyncShared(p1, q2));
    std::string off = q2; off[40] ^= 1;
    CHECK(SyncShared(p1, off).empty() && SyncShared(p1, "").empty());

    const char* path = argc > 1 ? argv[argc - 1] : "vectors.txt";
    std::string s;
    for (int i = 0; i < 16; ++i) s += (char)(i * 17 + 3);
    if (argc > 2 && !strcmp(argv[1], "--write")) {
        std::ofstream f(path, std::ios::binary);
        f << "secret " << SyncHex(s) << "\ncode " << SyncCodeOf(s) << "\nid " << SyncHex(SyncKeyId(s))
          << "\nsealed " << SyncBase64(SyncSeal(s, "dev-1", "Закладки", std::string(12, '\7')))
          << "\npriv1 " << SyncBase64(p1) << "\npub1 " << SyncBase64(q1) << "\npriv2 " << SyncBase64(p2) << "\npub2 " << SyncBase64(q2)
          << "\nshared " << SyncBase64(SyncShared(p1, q2)) << "\n";
    }
    std::ifstream f(path);
    std::map<std::string, std::string> v;
    for (std::string k, x; f >> k >> x;) v[k] = x;
    CHECK(v.size() == 9 && v["secret"] == SyncHex(s) && v["code"] == SyncCodeOf(s) && v["id"] == SyncHex(SyncKeyId(s)));
    CHECK(SyncOpen(s, "dev-1", SyncUnbase64(v["sealed"]), out) && out == "Закладки");
    CHECK(v["sealed"] == SyncBase64(SyncSeal(s, "dev-1", "Закладки", std::string(12, '\7'))));
    CHECK(SyncBase64(SyncShared(SyncUnbase64(v["priv2"]), SyncUnbase64(v["pub1"]))) == v["shared"]);
    printf(s_failed ? "%d checks failed\n" : "all checks passed\n", s_failed);
    return s_failed != 0;
}
