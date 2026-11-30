// Lyra - QR codes (see QrCode.h). The steps follow the standard: data bits, Reed-Solomon blocks,
// function patterns, the codeword zig-zag, then the mask with the lowest penalty.
#include "core/QrCode.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace {

// Level M, indexed by version (0 unused).
const int kEccPerBlock[41] = { -1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26,
                               28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28 };
const int kBlocks[41] = { -1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17,
                          17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49 };
constexpr int kFormatBitsM = 0;

int RawDataModules(int ver) {
    int r = (16 * ver + 128) * ver + 64;
    if (ver >= 2) {
        const int n = ver / 7 + 2;
        r -= (25 * n - 10) * n - 55;
        if (ver >= 7) r -= 36;
    }
    return r;
}

int DataCodewords(int ver) { return RawDataModules(ver) / 8 - kEccPerBlock[ver] * kBlocks[ver]; }

uint8_t GfMul(uint8_t x, uint8_t y) {
    int z = 0;
    for (int i = 7; i >= 0; --i) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return (uint8_t)z;
}

std::vector<uint8_t> RsDivisor(int degree) {
    std::vector<uint8_t> r(degree, 0);
    r[degree - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            r[j] = GfMul(r[j], root);
            if (j + 1 < degree) r[j] ^= r[j + 1];
        }
        root = GfMul(root, 0x02);
    }
    return r;
}

std::vector<uint8_t> RsRemainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& div) {
    std::vector<uint8_t> r(div.size(), 0);
    for (uint8_t b : data) {
        const uint8_t factor = b ^ r[0];
        r.erase(r.begin());
        r.push_back(0);
        for (size_t i = 0; i < r.size(); ++i) r[i] ^= GfMul(div[i], factor);
    }
    return r;
}

struct Builder {
    int ver, size;
    std::vector<unsigned char> mod, fn;

    explicit Builder(int v) : ver(v), size(v * 4 + 17), mod((size_t)size * size, 0), fn((size_t)size * size, 0) {}

    void Set(int x, int y, bool d) { mod[(size_t)y * size + x] = d; fn[(size_t)y * size + x] = 1; }

    std::vector<int> AlignPositions() const {
        if (ver == 1) return {};
        const int n = ver / 7 + 2;
        const int step = ver == 32 ? 26 : (ver * 4 + n * 2 + 1) / (n * 2 - 2) * 2;
        std::vector<int> r(n);
        r[0] = 6;
        for (int i = n - 1, pos = size - 7; i >= 1; --i, pos -= step) r[i] = pos;
        return r;
    }

    void Finder(int cx, int cy) {
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx) {
                const int d = std::max(std::abs(dx), std::abs(dy)), x = cx + dx, y = cy + dy;
                if (x >= 0 && x < size && y >= 0 && y < size) Set(x, y, d != 2 && d != 4);
            }
    }

    void Format(int mask) {
        const int data = kFormatBitsM << 3 | mask;
        int rem = data;
        for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
        const int bits = (data << 10 | rem) ^ 0x5412;
        auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };
        for (int i = 0; i <= 5; ++i) Set(8, i, bit(i));
        Set(8, 7, bit(6));
        Set(8, 8, bit(7));
        Set(7, 8, bit(8));
        for (int i = 9; i < 15; ++i) Set(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i) Set(size - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i) Set(8, size - 15 + i, bit(i));
        Set(8, size - 8, true);
    }

    void Version() {
        if (ver < 7) return;
        int rem = ver;
        for (int i = 0; i < 12; ++i) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        const long bits = (long)ver << 12 | rem;
        for (int i = 0; i < 18; ++i) {
            const bool d = ((bits >> i) & 1) != 0;
            const int a = size - 11 + i % 3, b = i / 3;
            Set(a, b, d);
            Set(b, a, d);
        }
    }

    void FunctionPatterns() {
        for (int i = 0; i < size; ++i) { Set(6, i, i % 2 == 0); Set(i, 6, i % 2 == 0); }
        Finder(3, 3);
        Finder(size - 4, 3);
        Finder(3, size - 4);
        const std::vector<int> al = AlignPositions();
        const int n = (int)al.size();
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) {
                if ((i == 0 && j == 0) || (i == 0 && j == n - 1) || (i == n - 1 && j == 0)) continue;
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx) Set(al[i] + dx, al[j] + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
            }
        Format(0);
        Version();
    }

    void Codewords(const std::vector<uint8_t>& data) {
        size_t i = 0;
        for (int right = size - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5;
            for (int vert = 0; vert < size; ++vert)
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const bool upward = ((right + 1) & 2) == 0;
                    const int y = upward ? size - 1 - vert : vert;
                    const size_t k = (size_t)y * size + x;
                    if (!fn[k] && i < data.size() * 8) {
                        mod[k] = (data[i >> 3] >> (7 - (i & 7))) & 1;
                        ++i;
                    }
                }
        }
    }

    void Mask(int m) {
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                bool inv = false;
                switch (m) {
                case 0: inv = (x + y) % 2 == 0; break;
                case 1: inv = y % 2 == 0; break;
                case 2: inv = x % 3 == 0; break;
                case 3: inv = (x + y) % 3 == 0; break;
                case 4: inv = (x / 3 + y / 2) % 2 == 0; break;
                case 5: inv = x * y % 2 + x * y % 3 == 0; break;
                case 6: inv = (x * y % 2 + x * y % 3) % 2 == 0; break;
                default: inv = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                const size_t k = (size_t)y * size + x;
                if (inv && !fn[k]) mod[k] ^= 1;
            }
    }

    bool D(int x, int y) const { return mod[(size_t)y * size + x] != 0; }

    long Penalty() const {
        long p = 0;
        // Runs of five or more modules of one color, in rows and in columns.
        for (int pass = 0; pass < 2; ++pass)
            for (int a = 0; a < size; ++a) {
                int run = 0;
                bool last = false;
                for (int b = 0; b < size; ++b) {
                    const bool c = pass ? D(a, b) : D(b, a);
                    if (b && c == last) ++run; else { if (run >= 5) p += 3 + run - 5; run = 1; last = c; }
                }
                if (run >= 5) p += 3 + run - 5;
            }
        // 2x2 blocks of one color.
        for (int y = 0; y + 1 < size; ++y)
            for (int x = 0; x + 1 < size; ++x) {
                const bool c = D(x, y);
                if (c == D(x + 1, y) && c == D(x, y + 1) && c == D(x + 1, y + 1)) p += 3;
            }
        // Finder-like 1:1:3:1:1 with four light modules on one side.
        static const bool pat[11] = { 1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0 };
        for (int pass = 0; pass < 2; ++pass)
            for (int a = 0; a < size; ++a)
                for (int b = 0; b + 11 <= size; ++b) {
                    bool fwd = true, back = true;
                    for (int k = 0; k < 11; ++k) {
                        const bool c = pass ? D(a, b + k) : D(b + k, a);
                        if (c != pat[k]) fwd = false;
                        if (c != pat[10 - k]) back = false;
                    }
                    if (fwd) p += 40;
                    if (back) p += 40;
                }
        // Balance of dark and light.
        long darkCount = 0;
        for (unsigned char v : mod) darkCount += v;
        const long total = (long)size * size;
        const long k = (std::abs(darkCount * 20 - total * 10) + total - 1) / total - 1;
        if (k > 0) p += k * 10;
        return p;
    }
};

} // namespace

QrCode QrEncode(const std::string& text) {
    QrCode out;
    const size_t n = text.size();
    int ver = 1;
    for (; ver <= 40; ++ver) {
        const size_t bits = 4 + (ver <= 9 ? 8 : 16) + n * 8;
        if (bits <= (size_t)DataCodewords(ver) * 8) break;
    }
    if (ver > 40) return out;

    // Data bits: byte mode, the length, the bytes, a terminator, then padding.
    const size_t capBits = (size_t)DataCodewords(ver) * 8;
    std::vector<bool> bits;
    auto put = [&bits](unsigned v, int count) { for (int i = count - 1; i >= 0; --i) bits.push_back(((v >> i) & 1) != 0); };
    put(0x4, 4);
    put((unsigned)n, ver <= 9 ? 8 : 16);
    for (unsigned char c : text) put(c, 8);
    put(0, (int)std::min<size_t>(4, capBits - bits.size()));
    while (bits.size() % 8) bits.push_back(false);
    for (unsigned pad = 0xEC; bits.size() < capBits; pad ^= 0xEC ^ 0x11) put(pad, 8);
    std::vector<uint8_t> data(bits.size() / 8, 0);
    for (size_t i = 0; i < bits.size(); ++i) if (bits[i]) data[i >> 3] |= (uint8_t)(1 << (7 - (i & 7)));

    // Error correction blocks, interleaved.
    const int numBlocks = kBlocks[ver], eccLen = kEccPerBlock[ver];
    const int raw = RawDataModules(ver) / 8;
    const int numShort = numBlocks - raw % numBlocks, shortLen = raw / numBlocks;
    const std::vector<uint8_t> div = RsDivisor(eccLen);
    std::vector<std::vector<uint8_t>> blocks;
    for (int i = 0, k = 0; i < numBlocks; ++i) {
        const int datLen = shortLen - eccLen + (i < numShort ? 0 : 1);
        std::vector<uint8_t> dat(data.begin() + k, data.begin() + k + datLen);
        k += datLen;
        const std::vector<uint8_t> ecc = RsRemainder(dat, div);
        if (i < numShort) dat.push_back(0);
        dat.insert(dat.end(), ecc.begin(), ecc.end());
        blocks.push_back(std::move(dat));
    }
    std::vector<uint8_t> all;
    for (size_t i = 0; i < blocks[0].size(); ++i)
        for (int j = 0; j < numBlocks; ++j)
            if (i != (size_t)(shortLen - eccLen) || j >= numShort) all.push_back(blocks[j][i]);

    Builder b(ver);
    b.FunctionPatterns();
    b.Codewords(all);
    int best = 0;
    long bestPenalty = -1;
    for (int m = 0; m < 8; ++m) {
        b.Mask(m);
        b.Format(m);
        const long p = b.Penalty();
        if (bestPenalty < 0 || p < bestPenalty) { best = m; bestPenalty = p; }
        b.Mask(m);
    }
    b.Mask(best);
    b.Format(best);
    out.size = b.size;
    out.dark = std::move(b.mod);
    return out;
}
