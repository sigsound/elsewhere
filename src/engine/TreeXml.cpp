// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "TreeXml.h"

#include <cctype>
#include <fstream>
#include <sstream>

namespace elsewhere::engine::Xml
{
namespace
{
    //==============================================================================
    void appendUtf8 (std::string& s, uint32_t c)
    {
        if (c < 0x80)
        {
            s += (char) c;
        }
        else if (c < 0x800)
        {
            s += (char) (0xc0 | (c >> 6));
            s += (char) (0x80 | (c & 0x3f));
        }
        else if (c < 0x10000)
        {
            s += (char) (0xe0 | (c >> 12));
            s += (char) (0x80 | ((c >> 6) & 0x3f));
            s += (char) (0x80 | (c & 0x3f));
        }
        else
        {
            s += (char) (0xf0 | (c >> 18));
            s += (char) (0x80 | ((c >> 12) & 0x3f));
            s += (char) (0x80 | ((c >> 6) & 0x3f));
            s += (char) (0x80 | (c & 0x3f));
        }
    }

    /** The next code point of UTF-8 text. A byte that doesn't start a valid sequence counts as
        a character of its own value. */
    uint32_t nextCodePoint (std::string_view s, size_t& i)
    {
        const auto b = (uint8_t) s[i++];

        if (b < 0x80)
            return b;

        int extra = (b & 0xe0) == 0xc0 ? 1 : (b & 0xf0) == 0xe0 ? 2 : (b & 0xf8) == 0xf0 ? 3 : 0;

        if (extra == 0 || i + (size_t) extra > s.size())
            return b;

        uint32_t c = b & (0x3f >> extra);

        for (int k = 0; k < extra; ++k)
        {
            const auto cont = (uint8_t) s[i + (size_t) k];

            if ((cont & 0xc0) != 0x80)
                return b;

            c = (c << 6) | (cont & 0x3f);
        }

        i += (size_t) extra;
        return c;
    }

    //==============================================================================
    /** What's written as itself; everything else is an entity or a character reference. */
    bool writtenAsIs (uint32_t c)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            return true;

        switch (c)
        {
            case ' ': case '.': case ',': case ';': case ':': case '-': case '(': case ')':
            case '_': case '+': case '=': case '?': case '!': case '$': case '#': case '@':
            case '[': case ']': case '/': case '|': case '*': case '%': case '~': case '{':
            case '}': case '\'': case '\\':
                return true;
            default:
                return false;
        }
    }

    void writeEscaped (std::string& out, std::string_view text)
    {
        for (size_t i = 0; i < text.size();)
        {
            const auto c = nextCodePoint (text, i);

            if (writtenAsIs (c))
            {
                out += (char) c;
                continue;
            }

            switch (c)
            {
                case '&':   out += "&amp;";  break;
                case '"':   out += "&quot;"; break;
                case '>':   out += "&gt;";   break;
                case '<':   out += "&lt;";   break;
                default:    out += "&#" + std::to_string (c) + ";"; break;
            }
        }
    }

    constexpr const char* newLine = "\r\n";
    constexpr int lineWrapLength = 60;

    void writeNode (std::string& out, const Node& n, size_t indent)
    {
        out.append (indent, ' ');
        out += '<';
        out += n.type();

        const auto attIndent = indent + n.type().size() + 1;
        int lineLen = 0;

        for (auto& p : n.properties())
        {
            if (lineLen > lineWrapLength)
            {
                out += newLine;
                out.append (attIndent, ' ');
                lineLen = 0;
            }

            const auto start = out.size();
            out += ' ';
            out += p.name;
            out += "=\"";
            writeEscaped (out, p.value);
            out += '"';
            lineLen += (int) (out.size() - start);
        }

        if (n.numChildren() == 0)
        {
            out += "/>";
            return;
        }

        out += '>';

        for (size_t i = 0; i < n.numChildren(); ++i)
        {
            out += newLine;
            writeNode (out, n.child (i), indent + 2);
        }

        out += newLine;
        out.append (indent, ' ');
        out += "</";
        out += n.type();
        out += '>';
    }

    //==============================================================================
    struct Reader
    {
        std::string_view s;
        size_t i = 0;
        std::string error;

        bool atEnd() const          { return i >= s.size(); }
        char peek (size_t ahead = 0) const    { return i + ahead < s.size() ? s[i + ahead] : '\0'; }
        bool startsWith (std::string_view t) const  { return s.substr (i, t.size()) == t; }

        static bool isSpace (char c)    { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

        void skipSpace()
        {
            while (! atEnd() && isSpace (s[i]))
                ++i;
        }

        bool fail (std::string why)
        {
            if (error.empty())
                error = why + " (at byte " + std::to_string (i) + ")";

            return false;
        }

        /** Skips to just past `end`; false if it never comes. */
        bool skipPast (std::string_view end)
        {
            auto at = s.find (end, i);

            if (at == std::string_view::npos)
                return fail ("unterminated " + std::string (end));

            i = at + end.size();
            return true;
        }

        bool skipDoctype()
        {
            i += 9;   // "<!DOCTYPE"
            int depth = 0;

            while (! atEnd())
            {
                const auto c = s[i++];

                if (c == '[')       ++depth;
                else if (c == ']')  --depth;
                else if (c == '>' && depth <= 0)
                    return true;
            }

            return fail ("unterminated DOCTYPE");
        }

        /** Skips anything that isn't an element: space, comments, processing instructions and
            the document type. */
        bool skipMisc()
        {
            for (;;)
            {
                skipSpace();

                if (startsWith ("<!--"))            { if (! skipPast ("-->")) return false; }
                else if (startsWith ("<?"))         { if (! skipPast ("?>")) return false; }
                else if (startsWith ("<!DOCTYPE"))  { if (! skipDoctype()) return false; }
                else                                return true;
            }
        }

        static bool isNameChar (char c)
        {
            return ! (isSpace (c) || c == '/' || c == '>' || c == '=' || c == '<' || c == '"' || c == '\'' || c == '\0');
        }

        std::string readName()
        {
            const auto start = i;

            while (! atEnd() && isNameChar (s[i]))
                ++i;

            return std::string (s.substr (start, i - start));
        }

        static bool equalsIgnoringCase (std::string_view a, std::string_view b)
        {
            if (a.size() != b.size())
                return false;

            for (size_t k = 0; k < a.size(); ++k)
                if (std::tolower ((unsigned char) a[k]) != std::tolower ((unsigned char) b[k]))
                    return false;

            return true;
        }

        /** Reads an entity starting at '&' onto the end of `out`. */
        bool readEntity (std::string& out)
        {
            const auto semi = s.find (';', i);

            if (semi == std::string_view::npos)
                return fail ("unterminated entity");

            const auto name = s.substr (i + 1, semi - i - 1);

            if (equalsIgnoringCase (name, "amp"))        out += '&';
            else if (equalsIgnoringCase (name, "quot"))  out += '"';
            else if (equalsIgnoringCase (name, "apos"))  out += '\'';
            else if (equalsIgnoringCase (name, "lt"))    out += '<';
            else if (equalsIgnoringCase (name, "gt"))    out += '>';
            else if (! name.empty() && name[0] == '#')
            {
                const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
                const auto digits = name.substr (hex ? 2 : 1);

                if (digits.empty() || digits.size() > (hex ? 8u : 12u))
                    return fail ("bad character reference");

                uint64_t code = 0;

                for (auto d : digits)
                {
                    int v = -1;

                    if (d >= '0' && d <= '9')                   v = d - '0';
                    else if (hex && d >= 'a' && d <= 'f')       v = d - 'a' + 10;
                    else if (hex && d >= 'A' && d <= 'F')       v = d - 'A' + 10;

                    if (v < 0)
                        return fail ("bad character reference");

                    code = code * (hex ? 16u : 10u) + (uint64_t) v;
                }

                if (code > 0x10ffff)
                    return fail ("bad character reference");

                appendUtf8 (out, (uint32_t) code);
            }
            else
            {
                // Not one XML defines: kept as it was written
                out.append (s.substr (i, semi + 1 - i));
            }

            i = semi + 1;
            return true;
        }

        bool readAttributeValue (std::string& out)
        {
            const auto quote = peek();

            if (quote != '"' && quote != '\'')
                return fail ("expected a quoted value");

            ++i;

            while (! atEnd())
            {
                const auto c = s[i];

                if (c == quote)
                {
                    ++i;
                    return true;
                }

                if (c == '&')
                {
                    if (! readEntity (out))
                        return false;
                }
                else
                {
                    out += c;
                    ++i;
                }
            }

            return fail ("unmatched quotes");
        }

        std::unique_ptr<Node> readElement (int depth)
        {
            if (depth > 4096)
            {
                fail ("nested too deeply");
                return nullptr;
            }

            if (peek() != '<')
            {
                fail ("expected an element");
                return nullptr;
            }

            ++i;
            auto name = readName();

            if (name.empty())
            {
                fail ("expected a tag name");
                return nullptr;
            }

            auto node = std::make_unique<Node> (name);

            // Attributes
            for (;;)
            {
                skipSpace();

                if (startsWith ("/>"))
                {
                    i += 2;
                    return node;
                }

                if (peek() == '>')
                {
                    ++i;
                    break;
                }

                auto attName = readName();

                if (attName.empty())
                {
                    fail ("expected an attribute in <" + name + ">");
                    return nullptr;
                }

                skipSpace();

                if (peek() != '=')
                {
                    fail ("expected '=' after " + attName);
                    return nullptr;
                }

                ++i;
                skipSpace();

                std::string value;

                if (! readAttributeValue (value))
                    return nullptr;

                // A repeated attribute keeps its first place and its last value, as it always has
                node->set (attName, std::move (value));
            }

            // Content: child elements, with text, comments, CDATA and processing instructions skipped
            for (;;)
            {
                if (atEnd())
                {
                    fail ("unterminated <" + name + ">");
                    return nullptr;
                }

                if (startsWith ("</"))
                {
                    i += 2;
                    auto closing = readName();
                    skipSpace();

                    if (closing != name || peek() != '>')
                    {
                        fail ("<" + name + "> closed by </" + closing + ">");
                        return nullptr;
                    }

                    ++i;
                    return node;
                }

                if (startsWith ("<!--"))
                {
                    if (! skipPast ("-->")) return nullptr;
                }
                else if (startsWith ("<![CDATA["))
                {
                    if (! skipPast ("]]>")) return nullptr;
                }
                else if (startsWith ("<?"))
                {
                    if (! skipPast ("?>")) return nullptr;
                }
                else if (peek() == '<')
                {
                    auto child = readElement (depth + 1);

                    if (child == nullptr)
                        return nullptr;

                    node->insert (std::move (child));
                }
                else
                {
                    const auto next = s.find ('<', i);
                    i = next == std::string_view::npos ? s.size() : next;
                }
            }
        }

        std::unique_ptr<Node> readDocument()
        {
            if (startsWith ("\xef\xbb\xbf"))
                i += 3;

            if (! skipMisc())
                return nullptr;

            auto root = readElement (0);

            if (root != nullptr && ! skipMisc())
                return nullptr;

            return root;
        }
    };
}

//==============================================================================
std::unique_ptr<Node> read (std::string_view text, std::string* error)
{
    Reader r { text, 0, {} };
    auto root = r.readDocument();

    if (root == nullptr && error != nullptr)
        *error = r.error.empty() ? "no element found" : r.error;

    return root;
}

std::string write (const Node& n)
{
    std::string out;
    out.reserve (n.count() * 96);
    out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>";
    out += newLine;
    out += newLine;
    writeNode (out, n, 0);
    out += newLine;
    return out;
}

std::unique_ptr<Node> readFile (const std::filesystem::path& file, std::string* error)
{
    std::ifstream in (file, std::ios::binary);

    if (! in)
    {
        if (error != nullptr)
            *error = "can't open " + file.string();

        return nullptr;
    }

    std::ostringstream text;
    text << in.rdbuf();
    return read (text.str(), error);
}

bool writeFile (const Node& n, const std::filesystem::path& file, std::string* error)
{
    auto temp = file;
    temp += ".writing";
    const auto text = write (n);

    {
        std::ofstream out (temp, std::ios::binary | std::ios::trunc);
        out.write (text.data(), (std::streamsize) text.size());
        out.close();

        if (! out)
        {
            if (error != nullptr)
                *error = "can't write " + temp.string();

            std::error_code ignored;
            std::filesystem::remove (temp, ignored);
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename (temp, file, ec);

    if (ec)
    {
        if (error != nullptr)
            *error = "can't replace " + file.string() + ": " + ec.message();

        std::filesystem::remove (temp, ec);
        return false;
    }

    return true;
}

} // namespace elsewhere::engine::Xml
