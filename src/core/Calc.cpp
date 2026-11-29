// Lyra — калькулятор в подсказках адресной строки: «15*1.2+7» → «= 25».
#include "core/Calc.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Parser {
    const std::wstring& s;
    size_t i = 0;
    bool ok = true;
    int operations = 0;                          // a lone number is not a calculation

    void Space() { while (i < s.size() && iswspace(s[i])) ++i; }
    bool Eat(wchar_t c) { Space(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }

    double Expr() {                              // term (("+" | "-") term)*
        double v = Term();
        for (;;) {
            if (Eat(L'+')) { v += Term(); ++operations; }
            else if (Eat(L'-') || Eat(L'\x2212')) { v -= Term(); ++operations; }
            else return v;
        }
    }
    double Term() {                              // power (("*" | "/" | implicit) power)*
        double v = Power();
        for (;;) {
            Space();
            if (Eat(L'*') || Eat(L'\x00D7') || Eat(L'x') || Eat(L'X') || Eat(L'\x0445')) { v *= Power(); ++operations; }
            else if (Eat(L'/') || Eat(L'\x00F7') || Eat(L':')) { v /= Power(); ++operations; }
            else if (i < s.size() && s[i] == L'(') { v *= Power(); ++operations; }   // 2(3+4)
            else return v;
        }
    }
    double Power() {                             // unary ("^" power)?
        double v = Unary();
        if (Eat(L'^')) { v = std::pow(v, Power()); ++operations; }
        return v;
    }
    double Unary() {
        if (Eat(L'-') || Eat(L'\x2212')) return -Unary();
        if (Eat(L'+')) return Unary();
        return Postfix();
    }
    double Postfix() {
        double v = Primary();
        while (Eat(L'%')) { v /= 100.0; ++operations; }
        return v;
    }
    double Primary() {
        Space();
        if (i >= s.size()) { ok = false; return 0; }
        if (Eat(L'(')) {
            const double v = Expr();
            if (!Eat(L')')) ok = false;
            return v;
        }
        if (iswdigit(s[i]) || s[i] == L'.' || s[i] == L',') {
            std::string num;
            while (i < s.size() && (iswdigit(s[i]) || s[i] == L'.' || s[i] == L',' || s[i] == L' ' ||
                                    s[i] == L'\x00A0' || s[i] == L'\x202F')) {
                if (s[i] == L' ' || s[i] == L'\x00A0' || s[i] == L'\x202F') {   // "1 000 000"
                    size_t j = i;
                    while (j < s.size() && (s[j] == L' ' || s[j] == L'\x00A0' || s[j] == L'\x202F')) ++j;
                    size_t k = j;
                    while (k < s.size() && iswdigit(s[k])) ++k;
                    if (k - j != 3 || (k < s.size() && (iswdigit(s[k]) || s[k] == L'.' || s[k] == L','))) break;
                    i = j;
                    continue;
                }
                num += s[i] == L',' ? '.' : (char)s[i];
                ++i;
            }
            if (std::count(num.begin(), num.end(), '.') > 1) { ok = false; return 0; }
            return atof(num.c_str());
        }
        if (iswalpha(s[i])) {
            size_t j = i;
            while (j < s.size() && iswalpha(s[j])) ++j;
            std::wstring name = s.substr(i, j - i);
            for (auto& c : name) c = (wchar_t)towlower(c);
            i = j;
            if (name == L"pi" || name == L"\x043F\x0438") return kPi;
            if (name == L"e") return std::exp(1.0);
            double (*fn)(double) = nullptr;
            if (name == L"sqrt") fn = [](double x) { return std::sqrt(x); };
            else if (name == L"sin") fn = [](double x) { return std::sin(x); };
            else if (name == L"cos") fn = [](double x) { return std::cos(x); };
            else if (name == L"tan" || name == L"tg") fn = [](double x) { return std::tan(x); };
            else if (name == L"ln") fn = [](double x) { return std::log(x); };
            else if (name == L"log" || name == L"lg") fn = [](double x) { return std::log10(x); };
            else if (name == L"abs") fn = [](double x) { return std::fabs(x); };
            else if (name == L"round") fn = [](double x) { return std::round(x); };
            if (!fn) { ok = false; return 0; }
            ++operations;
            return fn(Postfix());
        }
        if (s[i] == L'\x221A') { ++i; ++operations; return std::sqrt(Postfix()); }   // √2
        ok = false;
        return 0;
    }
};

std::wstring Format(double v) {
    if (std::fabs(v) < 1e-12) v = 0;
    wchar_t buf[64];
    if (std::fabs(v) >= 1e15 || (v != 0 && std::fabs(v) < 1e-6)) swprintf(buf, 64, L"%.10g", v);
    else {
        swprintf(buf, 64, L"%.10f", v);
        std::wstring s = buf;
        if (s.find(L'.') != std::wstring::npos) {
            while (!s.empty() && s.back() == L'0') s.pop_back();
            if (!s.empty() && s.back() == L'.') s.pop_back();
        }
        // at most 12 significant digits, so 0.1+0.2 shows 0.3
        swprintf(buf, 64, L"%.12g", std::stod(s));
        s = buf;
        if (s.find(L'e') == std::wstring::npos) {      // thin groups of thousands: 1 234 567
            const size_t dot = s.find(L'.');
            const size_t intEnd = dot == std::wstring::npos ? s.size() : dot;
            const size_t start = (s[0] == L'-') ? 1 : 0;
            std::wstring out = s.substr(0, start);
            for (size_t k = start; k < intEnd; ++k) {
                out += s[k];
                const size_t left = intEnd - k - 1;
                if (left && left % 3 == 0 && intEnd - start > 4) out += L'\x202F';
            }
            out += s.substr(intEnd);
            return out;
        }
        return s;
    }
    return buf;
}

} // namespace

bool CalcEvaluate(const std::wstring& text, std::wstring* result) {
    if (text.size() > 200) return false;
    bool digit = false;
    for (wchar_t c : text) if (iswdigit(c)) { digit = true; break; }
    if (!digit && text.find(L"pi") == std::wstring::npos) return false;
    Parser p { text };
    const double v = p.Expr();
    p.Space();
    if (!p.ok || p.i != text.size() || p.operations == 0 || !std::isfinite(v)) return false;
    if (result) *result = Format(v);
    return true;
}
