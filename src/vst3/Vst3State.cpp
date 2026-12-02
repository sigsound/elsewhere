// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Vst3Format.h"

#include <cstring>

namespace elsewhere::vst3
{
namespace
{
    // Six bits per character, least significant bits first within each byte
    constexpr char alphabet[] = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+";
    constexpr uint32_t xmlMagic = 0x21324356;

    int valueOf (char c)
    {
        if (c == '.')               return 0;
        if (c >= 'A' && c <= 'Z')   return 1 + (c - 'A');
        if (c >= 'a' && c <= 'z')   return 27 + (c - 'a');
        if (c >= '0' && c <= '9')   return 53 + (c - '0');
        if (c == '+')               return 63;
        return -1;
    }

    void putLE32 (std::vector<uint8_t>& out, uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
            out.push_back ((uint8_t) (v >> (8 * i)));
    }

    uint32_t getLE32 (const uint8_t* p)
    {
        return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
    }

    /** The text inside <name>...</name>: nullopt if there's no such element. */
    std::optional<std::string_view> elementText (std::string_view xml, std::string_view name)
    {
        auto open = "<" + std::string (name);
        size_t pos = 0;

        while ((pos = xml.find (open, pos)) != std::string_view::npos)
        {
            auto after = pos + open.size();

            if (after < xml.size() && (xml[after] == '>' || xml[after] == ' ' || xml[after] == '/'))
            {
                auto close = xml.find ('>', after);

                if (close == std::string_view::npos)
                    return std::nullopt;

                if (xml[close - 1] == '/')
                    return std::string_view();      // <name/>

                auto end = xml.find ("</" + std::string (name), close + 1);

                if (end == std::string_view::npos)
                    return std::nullopt;

                return xml.substr (close + 1, end - close - 1);
            }

            pos = after;
        }

        return std::nullopt;
    }
}

std::string toBase64 (const std::vector<uint8_t>& data)
{
    auto numChars = ((data.size() * 8) + 5) / 6;
    std::string s = std::to_string (data.size()) + ".";
    s.reserve (s.size() + numChars);

    for (size_t i = 0; i < numChars; ++i)
    {
        uint32_t v = 0;

        for (uint32_t b = 0; b < 6; ++b)
        {
            auto bit = i * 6 + b;
            auto byte = bit >> 3;

            if (byte < data.size() && ((data[byte] >> (bit & 7)) & 1) != 0)
                v |= 1u << b;
        }

        s += alphabet[v];
    }

    return s;
}

std::optional<std::vector<uint8_t>> fromBase64 (std::string_view s)
{
    auto dot = s.find ('.');

    if (dot == std::string_view::npos || dot == 0)
        return std::nullopt;

    size_t numBytes = 0;

    for (auto c : s.substr (0, dot))
    {
        if (c < '0' || c > '9')
            return std::nullopt;

        numBytes = numBytes * 10 + (size_t) (c - '0');

        if (numBytes > (size_t) 1 << 31)
            return std::nullopt;
    }

    std::vector<uint8_t> data (numBytes, 0);
    size_t pos = 0;

    for (auto c : s.substr (dot + 1))
    {
        auto v = valueOf (c);

        if (v < 0)
            continue;   // whitespace and the like

        for (uint32_t b = 0; b < 6; ++b)
        {
            auto bit = pos * 6 + b;
            auto byte = bit >> 3;

            if (byte < data.size() && ((v >> b) & 1) != 0)
                data[byte] = (uint8_t) (data[byte] | (1u << (bit & 7)));
        }

        ++pos;
    }

    return data;
}

std::vector<uint8_t> encodeState (const State& state)
{
    std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?> <VST3PluginState>";

    if (state.component)
        xml += "<IComponent>" + toBase64 (*state.component) + "</IComponent>";

    if (state.controller)
        xml += "<IEditController>" + toBase64 (*state.controller) + "</IEditController>";

    xml += "</VST3PluginState>";

    std::vector<uint8_t> out;
    out.reserve (xml.size() + 9);
    putLE32 (out, xmlMagic);
    putLE32 (out, (uint32_t) xml.size());     // the text, not counting its terminating zero
    out.insert (out.end(), xml.begin(), xml.end());
    out.push_back (0);
    return out;
}

std::optional<State> decodeState (const void* data, size_t size)
{
    auto* bytes = static_cast<const uint8_t*> (data);

    if (data == nullptr || size <= 8 || getLE32 (bytes) != xmlMagic)
        return std::nullopt;

    auto length = std::min<size_t> (getLE32 (bytes + 4), size - 8);
    std::string_view xml (reinterpret_cast<const char*> (bytes + 8), length);

    if (auto nul = xml.find ('\0'); nul != std::string_view::npos)
        xml = xml.substr (0, nul);

    if (xml.find ("<VST3PluginState") == std::string_view::npos)
        return std::nullopt;

    State state;

    if (auto text = elementText (xml, "IComponent"))
        state.component = fromBase64 (*text);

    if (auto text = elementText (xml, "IEditController"))
        state.controller = fromBase64 (*text);

    return state;
}

} // namespace elsewhere::vst3
