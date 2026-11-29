// Lyra — калькулятор в подсказках адресной строки: «15*1.2+7» → «= 25».
#pragma once

#include "common/Platform.h"

// Evaluates arithmetic typed in the address field: + - * / ^ (also × ÷ and "x" between
// numbers), parentheses, a percent sign after a number (200*15% = 30), sqrt, sin, cos, tan,
// ln, log, abs, round, pi and e. Decimals with a point or a comma. Returns false for anything
// else, for a lone number and for results that are not finite.
bool CalcEvaluate(const std::wstring& text, std::wstring* result);
