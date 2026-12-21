// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Values.h"
#include "Tree.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

#if defined (_WIN32)
 #include <locale.h>
#elif defined (__APPLE__)
 #include <xlocale.h>
#else
 #include <locale.h>
#endif

namespace elsewhere::engine::Values
{
namespace
{
    bool isSpace (char c)   { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }
    bool isDigit (char c)   { return c >= '0' && c <= '9'; }

    size_t skipSpace (std::string_view s, size_t i = 0)
    {
        while (i < s.size() && isSpace (s[i]))
            ++i;

        return i;
    }

    char lower (char c)     { return c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c; }

    bool startsWithIgnoringCase (std::string_view s, size_t i, std::string_view word)
    {
        if (s.size() - i < word.size())
            return false;

        for (size_t k = 0; k < word.size(); ++k)
            if (lower (s[i + k]) != word[k])
                return false;

        return true;
    }

    /** strtod in the C locale, whatever the app's locale is. */
    double parseInCLocale (const std::string& text)
    {
       #if defined (_WIN32)
        static const auto c = _create_locale (LC_NUMERIC, "C");
        return _strtod_l (text.c_str(), nullptr, c);
       #else
        static const auto c = newlocale (LC_NUMERIC_MASK, "C", nullptr);
        return strtod_l (text.c_str(), nullptr, c);
       #endif
    }
}

double toDouble (std::string_view s)
{
    constexpr auto inf = std::numeric_limits<double>::infinity();
    constexpr int maxSignificantDigits = 18;

    auto i = skipSpace (s);
    bool negative = false;

    if (i < s.size() && (s[i] == '-' || s[i] == '+'))
        negative = s[i++] == '-';

    if (startsWithIgnoringCase (s, i, "nan"))   return std::numeric_limits<double>::quiet_NaN();
    if (startsWithIgnoringCase (s, i, "inf"))   return negative ? -inf : inf;

    // The digits that count, a decimal point, and an exponent, gathered into a plain form
    std::string text;
    int sigFigs = 0, extraExponent = 0;
    bool point = false, leadingZeros = false;

    for (; i < s.size(); ++i)
    {
        const auto c = s[i];

        if (isDigit (c))
        {
            if (sigFigs >= maxSignificantDigits)
            {
                if (! point)
                    ++extraExponent;

                continue;
            }

            if (! point && sigFigs == 0 && c == '0')
            {
                leadingZeros = true;
                continue;
            }

            text += c;
            ++sigFigs;
        }
        else if (! point && c == '.')
        {
            text += '.';
            point = true;
        }
        else
        {
            break;
        }
    }

    if (! leadingZeros && sigFigs == 0)
        return 0.0;

    int exponent = extraExponent;

    if (i < s.size() && (s[i] == 'e' || s[i] == 'E'))
    {
        auto j = i + 1;
        bool positive = true;

        if (j < s.size() && (s[j] == '-' || s[j] == '+'))
            positive = s[j++] == '+';

        int e = 0;
        const auto digitsStart = j;

        for (; j < s.size() && isDigit (s[j]); ++j)
            if (e < 100000)
                e = e * 10 + (s[j] - '0');

        if (j > digitsStart)
            exponent += positive ? e : -e;
    }

    if (exponent < std::numeric_limits<double>::min_exponent10 - 1)
        return negative ? -0.0 : 0.0;

    if (exponent > std::numeric_limits<double>::max_exponent10 + 1)
        return negative ? -inf : inf;

    if (text.empty() || text == ".")
        text = "0";
    else if (text.front() == '.')
        text.insert (text.begin(), '0');

    if (text.back() == '.')
        text.pop_back();

    if (exponent != 0)
        text += "e" + std::to_string (exponent);

    const auto v = parseInCLocale (text);
    return negative ? -v : v;
}

int toInt (std::string_view s)
{
    auto i = skipSpace (s);
    const bool negative = i < s.size() && s[i] == '-';

    if (negative)
        ++i;

    unsigned int v = 0;

    for (; i < s.size() && isDigit (s[i]); ++i)
        v = v * 10u + (unsigned int) (s[i] - '0');

    return negative ? -(int) v : (int) v;
}

uint64_t getId (const Node& n, std::string_view name)
{
    auto* text = n.find (name);

    if (text == nullptr)
        return 0;

    const std::string_view s (*text);
    auto i = skipSpace (s);
    const bool negative = i < s.size() && s[i] == '-';

    if (negative)
        ++i;

    uint64_t v = 0;

    for (; i < s.size() && isDigit (s[i]); ++i)
        v = v * 10u + (uint64_t) (s[i] - '0');

    return negative ? (uint64_t) - (int64_t) v : v;
}

bool toBool (std::string_view s)
{
    if (toInt (s) != 0)
        return true;

    auto start = skipSpace (s);
    auto end = s.size();

    while (end > start && isSpace (s[end - 1]))
        --end;

    const auto word = s.substr (start, end - start);
    return (word.size() == 4 && startsWithIgnoringCase (word, 0, "true"))
        || (word.size() == 3 && startsWithIgnoringCase (word, 0, "yes"));
}

double getDouble (const Node& n, std::string_view name, double otherwise)
{
    auto* v = n.find (name);
    return v != nullptr ? toDouble (*v) : otherwise;
}

int getInt (const Node& n, std::string_view name, int otherwise)
{
    auto* v = n.find (name);
    return v != nullptr ? toInt (*v) : otherwise;
}

bool getBool (const Node& n, std::string_view name, bool otherwise)
{
    auto* v = n.find (name);
    return v != nullptr ? toBool (*v) : otherwise;
}

//==============================================================================
namespace
{
    /** Fixed or scientific with a number of decimal places, in the C locale (a full stop,
        whatever the machine's language). */
    std::string printed (double v, int places, bool scientific)
    {
        char text[400];
        std::snprintf (text, sizeof (text), scientific ? "%.*e" : "%.*f", places, v);

       #if ! defined (_WIN32)
        // snprintf follows LC_NUMERIC; put back a full stop wherever a comma went
        for (auto* c = text; *c != 0; ++c)
            if (*c == ',')
                *c = '.';
       #endif

        return text;
    }

    /** Trailing zeros after the point (keeping one), and a zero exponent or the exponent's
        leading zeros, taken off, as they always have been. */
    std::string shortened (const std::string& s)
    {
        const size_t start = 0, end = s.size();
        size_t trimStart = end, trimEnd = end, exponentStart = end, exponentEnd = end;
        char current = '\0';

        for (size_t c = end - 1; c > start; --c)
        {
            current = s[c];

            if (current == '0' && c + 1 == trimStart)
            {
                --trimStart;
            }
            else if (current == '.')
            {
                if (trimStart == c + 1 && trimStart != end && s[trimStart] == '0')
                    ++trimStart;

                break;
            }
            else if (current == 'e' || current == 'E')
            {
                auto next = c + 1;

                if (next != end)
                {
                    if (s[next] == '-')
                        ++next;

                    exponentStart = next;

                    if (next != end && s[next] == '+')
                        ++next;

                    exponentEnd = next;
                }

                while (next != end && s[next++] == '0')
                    exponentEnd = next;

                if (exponentEnd == end)
                    exponentStart = c;

                trimStart = c;
                trimEnd = trimStart;
            }
        }

        auto part = [&s] (size_t from, size_t to) { return s.substr (from, to - from); };

        if ((trimStart != trimEnd && current == '.') || exponentStart != exponentEnd)
        {
            if (trimStart == trimEnd)
                return part (start, exponentStart) + part (exponentEnd, end);

            if (exponentStart == exponentEnd)
                return part (start, trimStart) + part (trimEnd, end);

            if (trimEnd == exponentStart)
                return part (start, trimStart) + part (exponentEnd, end);

            return part (start, trimStart) + part (trimEnd, exponentStart) + part (exponentEnd, end);
        }

        return s;
    }
}

std::string fromDouble (double v)
{
    const auto a = std::abs (v);

    if (! (a < 1.0e6) || a <= 1.0e-5)       // (infinities and nan here too)
        return shortened (printed (v, 15, true));

    if ((double) (int) v == v)
        return printed (v, 1, false);

    const int places = a < 1.0 ? (a >= 1.0e-1 ? 16 : a >= 1.0e-2 ? 17 : a >= 1.0e-3 ? 18 : a >= 1.0e-4 ? 19 : 20)
                     : a < 1.0e1 ? 15 : a < 1.0e2 ? 14 : a < 1.0e3 ? 13 : a < 1.0e4 ? 12 : a < 1.0e5 ? 11 : 10;

    return shortened (printed (v, places, false));
}

} // namespace elsewhere::engine::Values
