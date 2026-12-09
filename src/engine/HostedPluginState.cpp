// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostedPluginState.h"

#include <cstring>
#include <unordered_map>

namespace elsewhere::engine::hosted
{
namespace
{
    constexpr char encodingTable[] = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+";

    // Indexed by a character's code less 43 ('+')
    constexpr int8_t decodingTable[] =
    {
        63, 0, 0, 0, 0, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 0, 0, 0, 0, 0, 0, 0,
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
        0, 0, 0, 0, 0, 0, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52
    };

    int bitsAt (const uint8_t* data, size_t size, size_t start, size_t numBits)
    {
        int result = 0;
        auto byte = start >> 3;
        auto offset = start & 7;
        size_t done = 0;

        while (numBits > 0 && byte < size)
        {
            const auto now = std::min (numBits, 8 - offset);
            const int mask = (0xff >> (8 - now)) << offset;
            result |= ((data[byte] & mask) >> offset) << done;
            done += now;
            numBits -= now;
            ++byte;
            offset = 0;
        }

        return result;
    }

    void setBitsAt (std::vector<uint8_t>& data, size_t start, size_t numBits, uint32_t value)
    {
        auto byte = start >> 3;
        auto offset = start & 7;
        uint32_t mask = ~((((uint32_t) 0xffffffff) << (32 - numBits)) >> (32 - numBits));

        while (numBits > 0 && byte < data.size())
        {
            const auto now = std::min (numBits, 8 - offset);
            const uint32_t tempMask = (mask << offset) | ~((((uint32_t) 0xffffffff) >> offset) << offset);
            const uint32_t tempBits = value << offset;

            data[byte] = (uint8_t) ((data[byte] & tempMask) | tempBits);

            ++byte;
            numBits -= now;
            value >>= now;
            mask >>= now;
            offset = 0;
        }
    }

    /** The next code point of UTF-8 text, as JUCE's strings read it. */
    uint32_t nextCodePoint (std::string_view s, size_t& i)
    {
        auto n = (uint8_t) s[i++];

        if ((n & 0x80) == 0)
            return n;

        uint32_t bit = 0x40, mask = 0x7f;
        int extra = 0;

        while ((n & bit) != 0 && bit > 0x8)
        {
            mask >>= 1;
            ++extra;
            bit >>= 1;
        }

        uint32_t c = n & mask;

        for (; extra > 0 && i < s.size(); --extra)
        {
            const auto next = (uint8_t) s[i];

            if ((next & 0xc0) != 0x80)
                break;

            ++i;
            c = (c << 6) | (next & 0x3f);
        }

        return c;
    }

    /** The first `maxChars` characters of UTF-8 text. */
    std::string firstChars (const std::string& s, size_t maxChars)
    {
        size_t i = 0;

        for (size_t n = 0; n < maxChars && i < s.size(); ++n)
            nextCodePoint (s, i);

        return s.substr (0, i);
    }

    /** What a file's name is without its folder and extension, as a project's plug-in is
        sometimes found by. */
    std::string fileNameWithoutExtension (const std::string& path)
    {
        auto p = path;

        while (p.size() > 1 && p.back() == '/')
            p.pop_back();

        const auto slash = p.rfind ('/');
        const auto start = slash == std::string::npos ? 0 : slash + 1;
        const auto dot = p.rfind ('.');

        return dot != std::string::npos && dot > start ? p.substr (start, dot - start) : p.substr (start);
    }

    std::string lowerCase (std::string s)
    {
        for (auto& c : s)
            if (c >= 'A' && c <= 'Z')
                c = (char) (c - 'A' + 'a');

        return s;
    }

    bool endsWith (const std::string& s, std::string_view end)
    {
        return s.size() >= end.size() && s.compare (s.size() - end.size(), end.size(), end) == 0;
    }

    /** The format a plug-in's file says it's in: "VST3", "VST", "AudioUnit", or none. */
    std::string formatOfFile (const std::string& identifier)
    {
        const auto f = lowerCase (identifier);

        if (endsWith (f, ".vst3"))                              return "VST3";
        if (endsWith (f, ".vst") || endsWith (f, ".dll"))       return "VST";
        if (f.rfind ("audiounit:", 0) == 0)                     return "AudioUnit";
        return {};
    }
}

//==============================================================================
std::string toBase64 (const void* data, size_t size)
{
    const auto* bytes = static_cast<const uint8_t*> (data);
    const auto numChars = ((size << 3) + 5) / 6;

    auto s = std::to_string (size) + ".";
    s.reserve (s.size() + numChars);

    for (size_t i = 0; i < numChars; ++i)
        s += encodingTable[bitsAt (bytes, size, i * 6, 6)];

    return s;
}

bool fromBase64 (std::string_view text, std::vector<uint8_t>& bytes)
{
    const auto dot = text.find ('.');

    if (dot == std::string_view::npos)
        return false;

    // The byte count, read as a number is (spaces, then a sign, then digits)
    int32_t count = 0;
    {
        size_t i = 0;

        while (i < dot && (text[i] == ' ' || (text[i] >= '\t' && text[i] <= '\r')))
            ++i;

        const bool negative = i < dot && text[i] == '-';
        i += negative ? 1 : 0;
        uint32_t v = 0;

        while (i < dot && text[i] >= '0' && text[i] <= '9')
            v = v * 10 + (uint32_t) (text[i++] - '0');

        count = negative ? - (int32_t) v : (int32_t) v;
    }

    bytes.assign ((size_t) std::max<int32_t> (0, count), 0);

    size_t pos = 0;

    for (size_t i = dot + 1; i < text.size() && text[i] != 0;)
    {
        auto c = (int) nextCodePoint (text, i) - 43;

        if (c >= 0 && c < (int) sizeof (decodingTable))
            setBitsAt (bytes, pos++ * 6, 6, (uint32_t) decodingTable[c]);
    }

    return true;
}

int32_t stringHash (std::string_view utf8)
{
    uint32_t h = 0;

    for (size_t i = 0; i < utf8.size() && utf8[i] != 0;)
        h = 31u * h + nextCodePoint (utf8, i);

    return (int32_t) h;
}

std::string toHex (int32_t v)
{
    constexpr char digits[] = "0123456789abcdef";
    auto u = (uint32_t) v;
    std::string s;

    do
    {
        s.insert (s.begin(), digits[u & 15]);
        u >>= 4;
    }
    while (u != 0);

    return s;
}

int32_t fromHex (std::string_view s)
{
    uint64_t v = 0;

    for (size_t i = 0; i < s.size() && s[i] != 0;)
    {
        const auto c = nextCodePoint (s, i);
        int d = -1;

        if (c >= '0' && c <= '9')        d = (int) (c - '0');
        else if (c >= 'a' && c <= 'f')   d = (int) (c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')   d = (int) (c - 'A' + 10);

        if (d >= 0)
            v = (v << 4) | (uint64_t) d;
    }

    return (int32_t) (uint32_t) v;
}

//==============================================================================
SavedPlugin SavedPlugin::of (const host::Description& d)
{
    return { d.name, d.vendor, d.identifier, d.uniqueId, d.deprecatedUid };
}

std::optional<size_t> findMatching (const SavedPlugin& saved, const std::vector<host::Description>& known)
{
    auto first = [&] (auto&& matches) -> std::optional<size_t>
    {
        for (size_t i = 0; i < known.size(); ++i)
            if (matches (known[i]))
                return i;

        return {};
    };

    // Its identifier string: its file's hash and its older id, against each listed plug-in's file
    // and either of its ids. (Also what trying it again with a format in front comes to.)
    const auto fileHash = stringHash (saved.identifier);

    if (auto i = first ([&] (const host::Description& d)
                        {
                            return stringHash (d.identifier) == fileHash
                                    && (d.uniqueId == saved.deprecatedUid || d.deprecatedUid == saved.deprecatedUid);
                        }))
        return i;

    if (saved.uniqueId != 0)
        if (auto i = first ([&] (const host::Description& d)
                            { return d.uniqueId == saved.uniqueId && (saved.identifier.empty() || saved.identifier == d.identifier); }))
            return i;

    if (saved.deprecatedUid != 0)
        if (auto i = first ([&] (const host::Description& d) { return d.deprecatedUid == saved.deprecatedUid; }))
            return i;

    if (! saved.identifier.empty())
        if (auto i = first ([&] (const host::Description& d) { return d.identifier == saved.identifier; }))
            return i;

    if (! saved.name.empty())
    {
        const auto format = formatOfFile (saved.identifier);

        for (auto suffix : { "", " (64 bit)", " (64-bit)" })
            if (auto i = first ([&] (const host::Description& d) { return d.name == saved.name + suffix && d.format == format; }))
                return i;
    }

    if (auto i = first ([&] (const host::Description& d) { return d.name == saved.name; }))
        return i;

    return first ([&] (const host::Description& d) { return fileNameWithoutExtension (d.identifier) == saved.name; });
}

//==============================================================================
std::vector<Control> controlsOf (const std::vector<host::Param>& params)
{
    std::vector<Control> controls;
    std::unordered_map<std::string, int> used;

    for (size_t i = 0; i < params.size(); ++i)
    {
        if (! params[i].isAutomatable())
            continue;

        const auto name = firstChars (params[i].name, 1024);
        const auto key = name.empty() ? std::string ("Unnamed") : name;
        auto& count = used[key];
        ++count;

        Control c;
        c.index = i;
        c.id = std::to_string (i);

        if (name.empty())
            c.name = "Unnamed " + std::to_string (i + 1);
        else if (count >= 2)
            c.name = name + " (" + std::to_string (count) + ")";
        else
            c.name = name;

        controls.push_back (std::move (c));
    }

    return controls;
}

std::vector<uint8_t> encodeChanged (const std::vector<std::pair<std::string, float>>& values)
{
    std::vector<uint8_t> b;

    for (auto& [id, value] : values)
    {
        b.insert (b.end(), id.begin(), id.end());
        b.push_back (0);

        uint32_t bits;
        std::memcpy (&bits, &value, 4);

        for (int k = 0; k < 4; ++k)
            b.push_back ((uint8_t) (bits >> (8 * k)));
    }

    return b;
}

std::vector<std::pair<std::string, float>> decodeChanged (const uint8_t* data, size_t size)
{
    std::vector<std::pair<std::string, float>> values;
    size_t i = 0;

    while (i < size)
    {
        std::string id;

        while (i < size && data[i] != 0)
            id += (char) data[i++];

        if (i < size)
            ++i;     // the zero byte

        float value = 0.0f;

        if (i + 4 <= size)
        {
            uint32_t bits = 0;

            for (int k = 0; k < 4; ++k)
                bits |= (uint32_t) data[i + (size_t) k] << (8 * k);

            std::memcpy (&value, &bits, 4);
            i += 4;
        }
        else
        {
            i = size;
        }

        values.emplace_back (std::move (id), value);
    }

    return values;
}

} // namespace elsewhere::engine::hosted
