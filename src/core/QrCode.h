// Lyra - QR codes (ISO/IEC 18004): byte mode, error correction level M, versions 1 to 40.
#pragma once
#include <string>
#include <vector>

struct QrCode {
    int size = 0;                       // modules per side, 0 when the text did not fit
    std::vector<unsigned char> dark;    // size*size, row by row
    bool At(int x, int y) const { return dark[(size_t)y * size + x] != 0; }
};

QrCode QrEncode(const std::string& utf8);
