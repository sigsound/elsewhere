// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Collaboration.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace elsewhere::engine::Collaboration
{
namespace
{
    std::string_view trimmed (std::string_view s) noexcept
    {
        while (! s.empty() && (unsigned char) s.front() <= ' ')    s.remove_prefix (1);
        while (! s.empty() && (unsigned char) s.back() <= ' ')     s.remove_suffix (1);
        return s;
    }

    bool sameIgnoringCase (std::string_view a, std::string_view b) noexcept
    {
        return a.size() == b.size()
                && std::equal (a.begin(), a.end(), b.begin(), [] (char x, char y) { return std::tolower ((unsigned char) x) == std::tolower ((unsigned char) y); });
    }

    /** Leading whitespace, a minus sign, then digits, as text has always been read as a number. */
    template <typename Unsigned>
    Unsigned leadingNumber (std::string_view s, bool& negative) noexcept
    {
        while (! s.empty() && std::isspace ((unsigned char) s.front()))
            s.remove_prefix (1);

        negative = ! s.empty() && s.front() == '-';

        if (negative)
            s.remove_prefix (1);

        Unsigned v = 0;

        for (char c : s)
        {
            if (c < '0' || c > '9')
                break;

            v = (Unsigned) (v * 10 + (Unsigned) (c - '0'));
        }

        return v;
    }

    size_t placeAmongType (const Node& parent, const Node& child, size_t upTo)
    {
        size_t n = 0;

        for (size_t i = 0; i < upTo && i < parent.numChildren(); ++i)
        {
            auto& c = parent.child (i);

            if (&c == &child)
                break;

            if (c.hasType (child.type()))
                ++n;
        }

        return n;
    }
}

//==============================================================================
Step stepFor (const Node& node)
{
    Step step;
    step.type = node.type();

    if (auto* id = node.find ("id"))
    {
        step.by = Step::By::id;
        step.key = *id;
    }
    else if (auto* cid = node.find ("cid"))
    {
        step.by = Step::By::cid;
        step.key = *cid;
    }
    else if (auto* parent = node.parent())
    {
        step.place = placeAmongType (*parent, node, parent->numChildren());
    }

    return step;
}

Step stepForRemoved (const Node& parent, const Node& removed, size_t index)
{
    Step step;
    step.type = removed.type();

    if (auto* id = removed.find ("id"))
    {
        step.by = Step::By::id;
        step.key = *id;
    }
    else if (auto* cid = removed.find ("cid"))
    {
        step.by = Step::By::cid;
        step.key = *cid;
    }
    else
    {
        // Its place among those of its type that were before it
        for (size_t i = 0; i < index && i < parent.numChildren(); ++i)
            if (parent.child (i).hasType (removed.type()))
                ++step.place;
    }

    return step;
}

std::optional<Path> pathTo (const Node& node, const Node& root)
{
    Path path;
    auto* n = &node;

    for (; n != nullptr && n != &root; n = n->parent())
        path.push_back (stepFor (*n));

    if (n != &root)
        return {};

    std::reverse (path.begin(), path.end());
    return path;
}

const Node* findChild (const Node& parent, const Step& step)
{
    auto place = step.place;

    for (size_t i = 0; i < parent.numChildren(); ++i)
    {
        auto& c = parent.child (i);

        if (! c.hasType (step.type))
            continue;

        switch (step.by)
        {
            case Step::By::id:      if (auto* id = c.find ("id"); id != nullptr && *id == step.key)       return &c;  break;
            case Step::By::cid:     if (auto* cid = c.find ("cid"); cid != nullptr && *cid == step.key)   return &c;  break;
            case Step::By::place:   if (place-- == 0)                                                       return &c;  break;
        }
    }

    return nullptr;
}

const Node* resolve (const Node& root, const Path& path)
{
    auto* n = &root;

    for (auto& step : path)
        if ((n = findChild (*n, step)) == nullptr)
            return nullptr;

    return n;
}

std::string keyFor (const Path& path, std::string_view property)
{
    std::string key;

    for (auto& step : path)
    {
        key += step.type;

        switch (step.by)
        {
            case Step::By::id:      key += "#" + step.key; break;
            case Step::By::cid:     key += "@" + step.key; break;
            case Step::By::place:   key += "[" + std::to_string (step.place) + "]"; break;
        }

        key += "/";
    }

    return key + std::string (property);
}

std::string itemKey (const Node& node)
{
    if (auto* id = node.find ("id"))      return node.type() + ":" + *id;
    if (auto* cid = node.find ("cid"))    return node.type() + ":" + *cid;
    return {};
}

//==============================================================================
bool isTrue (std::string_view text) noexcept
{
    bool negative = false;
    const auto n = leadingNumber<uint32_t> (text, negative);

    return n != 0 || sameIgnoringCase (trimmed (text), "true") || sameIgnoringCase (trimmed (text), "yes");
}

bool isExcludedTree (const Node& node)
{
    for (auto* n = &node; n != nullptr; n = n->parent())
    {
        if (n->hasType ("INPUTDEVICES") || n->hasType ("TRANSPORT")
             || (n->hasType ("PLUGIN") && n->get ("type") == "elsewhereLiveTap"))
            return true;

        // A drum section's notes are worked out from its settings on every machine
        if (n->hasType ("SEQUENCE") && n->parent() != nullptr && isTrue (n->parent()->get ("tdSection")))
            return true;
    }

    return false;
}

bool isExcludedProperty (std::string_view property)
{
    static constexpr std::array<std::string_view, 10> excluded { "lastSignificantChange", "modifiedBy", "windowX", "windowY", "windowLocked",
                                                                 "elsewhereCollabClock", "creationTime", "appVersion", "elsewhereSavedBy",
                                                                 "playSlotClips" };
    return std::find (excluded.begin(), excluded.end(), property) != excluded.end();
}

bool isSharedTransportProperty (const Node& node, std::string_view property)
{
    return node.hasType ("TRANSPORT") && node.parent() != nullptr && node.parent()->hasType ("EDIT")
            && (property == "loopPoint1" || property == "loopPoint2" || property == "looping");
}

bool isSingletonType (std::string_view type)
{
    static constexpr std::array<std::string_view, 11> singletons { "MODIFIERS", "MODIFIERASSIGNMENTS", "MACROPARAMETERS", "CLIPSLOTS", "OUTPUTDEVICES",
                                                                   "SEQUENCE", "LOOPINFO", "WARPTIME", "EFFECTS", "PATTERNGENERATOR", "ELSEWHERE_COMMENTS" };
    return std::find (singletons.begin(), singletons.end(), type) != singletons.end();
}

//==============================================================================
namespace ItemIds
{
    uint64_t hash (std::string_view utf8) noexcept
    {
        uint64_t result = 0;

        for (size_t i = 0; i < utf8.size();)
        {
            // One character's code point from its UTF-8 bytes
            const auto b = (unsigned char) utf8[i];
            uint32_t c = b;
            size_t extra = 0;

            if (b >= 0xf0)        { c = b & 0x07; extra = 3; }
            else if (b >= 0xe0)   { c = b & 0x0f; extra = 2; }
            else if (b >= 0xc0)   { c = b & 0x1f; extra = 1; }

            ++i;

            for (; extra > 0 && i < utf8.size() && ((unsigned char) utf8[i] & 0xc0) == 0x80; --extra, ++i)
                c = (c << 6) | ((unsigned char) utf8[i] & 0x3f);

            result = 101 * result + c;
        }

        return result;
    }

    Range rangeFor (std::string_view userId) noexcept
    {
        const uint64_t slot = 1 + ((hash (userId) & 0x7fffffff) % 4000);
        const uint64_t first = slot << 40;
        return { first, first + (1ull << 40) };
    }

    uint64_t parse (std::string_view text) noexcept
    {
        bool negative = false;
        const auto n = leadingNumber<uint64_t> (text, negative);
        return negative ? (uint64_t) - (int64_t) n : n;
    }

    void visit (const Node& root, const std::function<void (uint64_t)>& fn)
    {
        root.visit ([&fn] (const Node& n)
        {
            for (auto& p : n.properties())
                if (p.name == "id" || p.name == "groupID")
                    if (auto id = parse (p.value); id != 0)
                        fn (id);
        });
    }

    uint64_t next (const Node& root)
    {
        uint64_t highest = 0;
        visit (root, [&highest] (uint64_t id) { highest = std::max (highest, id); });
        return highest == 0 ? 1001 : highest + 1;
    }

    uint64_t next (const Node& root, Range range)
    {
        uint64_t highest = range.first;
        visit (root, [&] (uint64_t id) { if (range.contains (id)) highest = std::max (highest, id); });
        return highest + 1;
    }
}

} // namespace elsewhere::engine::Collaboration
