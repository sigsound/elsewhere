// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginList.h"
#include "HostedPluginState.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <tuple>

namespace elsewhere::engine::plugins
{
namespace
{
    // As the list has always been saved: hex with no leading zeros, lower case, the bits of a
    // negative number as they are; read skipping anything that isn't a hex digit
    std::string hex64 (int64_t v)
    {
        auto u = (uint64_t) v;

        if (u == 0)
            return "0";

        std::string s;

        while (u != 0)
        {
            s.insert (s.begin(), "0123456789abcdef"[u & 15]);
            u >>= 4;
        }

        return s;
    }

    int64_t fromHex64 (std::string_view s)
    {
        uint64_t v = 0;

        for (auto ch : s)
        {
            int d = -1;

            if (ch >= '0' && ch <= '9')         d = ch - '0';
            else if (ch >= 'a' && ch <= 'f')    d = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F')    d = ch - 'A' + 10;

            if (d >= 0)
                v = (v << 4) | (uint64_t) d;
        }

        return (int64_t) v;
    }

    int toInt (std::string_view s)
    {
        size_t i = 0;

        while (i < s.size() && std::isspace ((unsigned char) s[i]))
            ++i;

        bool negative = false;

        if (i < s.size() && (s[i] == '-' || s[i] == '+'))
            negative = s[i++] == '-';

        int64_t v = 0;

        for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i)
            v = std::min<int64_t> (v * 10 + (s[i] - '0'), INT32_MAX);

        return (int) (negative ? -v : v);
    }

    bool toBool (const Node& n, std::string_view name, bool otherwise)
    {
        auto* v = n.find (name);

        if (v == nullptr)
            return otherwise;

        for (auto ch : *v)
            if (! std::isspace ((unsigned char) ch))
                return ch == '1' || ch == 't' || ch == 'T' || ch == 'y' || ch == 'Y';

        return false;
    }

    std::string lower (std::string_view s)
    {
        std::string r (s);

        for (auto& ch : r)
            ch = (char) std::tolower ((unsigned char) ch);

        return r;
    }
}

//==============================================================================
bool Entry::operator== (const Entry& o) const
{
    auto tie = [] (const Entry& e)
    {
        auto& d = e.plugin;
        return std::tie (d.format, d.identifier, d.name, d.descriptiveName, d.vendor, d.version, d.category, d.uniqueId,
                         d.deprecatedUid, d.numInputs, d.numOutputs, d.isInstrument, d.hasSharedContainer,
                         e.fileTime, e.scanTime, e.hasAra);
    };

    return tie (*this) == tie (o);
}

bool samePlugin (const host::Description& a, const host::Description& b)
{
    return a.identifier == b.identifier && a.deprecatedUid == b.deprecatedUid && a.uniqueId == b.uniqueId;
}

//==============================================================================
bool List::add (Entry e)
{
    for (auto& existing : list)
        if (samePlugin (existing.plugin, e.plugin))
        {
            existing = std::move (e);
            return false;
        }

    list.push_back (std::move (e));
    return true;
}

bool List::remove (const host::Description& d)
{
    const auto before = list.size();
    list.erase (std::remove_if (list.begin(), list.end(), [&] (const Entry& e) { return samePlugin (e.plugin, d); }), list.end());
    return list.size() != before;
}

int List::removeAllFrom (const std::string& format, const std::string& identifier)
{
    const auto before = list.size();
    list.erase (std::remove_if (list.begin(), list.end(), [&] (const Entry& e)
                                { return e.plugin.format == format && e.plugin.identifier == identifier; }),
                list.end());
    return (int) (before - list.size());
}

void List::setFailed (const std::string& identifier, bool failed)
{
    auto i = std::find (failedIds.begin(), failedIds.end(), identifier);

    if (failed && i == failedIds.end())
        failedIds.push_back (identifier);
    else if (! failed && i != failedIds.end())
        failedIds.erase (i);
}

bool List::hasFailed (const std::string& identifier) const
{
    return std::find (failedIds.begin(), failedIds.end(), identifier) != failedIds.end();
}

std::vector<host::Description> List::descriptions() const
{
    std::vector<host::Description> d;
    d.reserve (list.size());

    for (auto& e : list)
        d.push_back (e.plugin);

    return d;
}

std::vector<const Entry*> List::inFile (const std::string& format, const std::string& identifier) const
{
    std::vector<const Entry*> found;

    for (auto& e : list)
        if (e.plugin.format == format && e.plugin.identifier == identifier)
            found.push_back (&e);

    return found;
}

//==============================================================================
std::unique_ptr<Node> List::toSaved (const Entry& e)
{
    auto& d = e.plugin;
    auto n = std::make_unique<Node> ("PLUGIN");
    n->set ("name", d.name);

    if (d.descriptiveName != d.name)
        n->set ("descriptiveName", d.descriptiveName);

    n->set ("format", d.format);
    n->set ("category", d.category);
    n->set ("manufacturer", d.vendor);
    n->set ("version", d.version);
    n->set ("file", d.identifier);
    n->set ("uniqueId", hosted::toHex (d.uniqueId));
    n->set ("isInstrument", d.isInstrument ? "1" : "0");
    n->set ("fileTime", hex64 (e.fileTime));
    n->set ("infoUpdateTime", hex64 (e.scanTime));
    n->set ("numInputs", std::to_string (d.numInputs));
    n->set ("numOutputs", std::to_string (d.numOutputs));
    n->set ("isShell", d.hasSharedContainer ? "1" : "0");
    n->set ("hasARAExtension", e.hasAra ? "1" : "0");
    n->set ("uid", hosted::toHex (d.deprecatedUid));
    return n;
}

std::optional<Entry> List::entryFromSaved (const Node& n)
{
    if (! n.hasType ("PLUGIN"))
        return {};

    Entry e;
    auto& d = e.plugin;
    d.name = std::string (n.get ("name"));
    d.descriptiveName = n.has ("descriptiveName") ? std::string (n.get ("descriptiveName")) : d.name;
    d.format = std::string (n.get ("format"));
    d.category = std::string (n.get ("category"));
    d.vendor = std::string (n.get ("manufacturer"));
    d.version = std::string (n.get ("version"));
    d.identifier = std::string (n.get ("file"));
    d.isInstrument = toBool (n, "isInstrument", false);
    e.fileTime = fromHex64 (n.get ("fileTime"));
    e.scanTime = fromHex64 (n.get ("infoUpdateTime"));
    d.numInputs = toInt (n.get ("numInputs"));
    d.numOutputs = toInt (n.get ("numOutputs"));
    d.hasSharedContainer = toBool (n, "isShell", false);
    e.hasAra = toBool (n, "hasARAExtension", false);
    d.deprecatedUid = hosted::fromHex (n.get ("uid"));
    d.uniqueId = hosted::fromHex (n.get ("uniqueId", "0"));
    return e;
}

List List::fromSaved (const Node& root)
{
    List l;

    if (! root.hasType ("KNOWNPLUGINS"))
        return l;

    for (size_t i = 0; i < root.numChildren(); ++i)
    {
        auto& c = root.child (i);

        if (c.hasType ("BLACKLISTED"))
            l.setFailed (std::string (c.get ("id")), true);
        else if (auto e = entryFromSaved (c))
            l.add (std::move (*e));
    }

    return l;
}

std::unique_ptr<Node> List::toSaved() const
{
    auto root = std::make_unique<Node> ("KNOWNPLUGINS");

    for (auto& e : list)
        root->insert (toSaved (e));

    for (auto& id : failedIds)
    {
        auto b = std::make_unique<Node> ("BLACKLISTED");
        b->set ("id", id);
        root->insert (std::move (b));
    }

    return root;
}

//==============================================================================
ScanPlan planScan (const List& list, const std::string& format, const std::vector<std::string>& found,
                   const std::function<int64_t (const std::string&)>& fileTime, ScanOptions options)
{
    ScanPlan plan;
    std::set<std::string> seen;

    for (auto& id : found)
    {
        if (! seen.insert (id).second)
            continue;

        if (list.hasFailed (id) && ! options.retryFailed)
        {
            plan.skipped.push_back (id);
            continue;
        }

        const auto known = list.inFile (format, id);
        bool changed = known.empty() || options.rescanAll || list.hasFailed (id);

        if (! changed && fileTime)
        {
            const auto now = fileTime (id);

            for (auto* e : known)
                changed = changed || e->fileTime != now;
        }

        (changed ? plan.toScan : plan.upToDate).push_back (id);
    }

    std::set<std::string> listedGone;

    for (auto& e : list.entries())
        if (e.plugin.format == format && seen.count (e.plugin.identifier) == 0 && listedGone.insert (e.plugin.identifier).second)
            plan.gone.push_back (e.plugin.identifier);

    return plan;
}

//==============================================================================
int compareNatural (std::string_view a, std::string_view b)
{
    size_t i = 0, j = 0;

    while (i < a.size() && j < b.size())
    {
        const auto ca = (unsigned char) a[i], cb = (unsigned char) b[j];

        if (std::isdigit (ca) && std::isdigit (cb))
        {
            // Runs of digits by their value (leading zeros aside), then the shorter run first
            size_t ei = i, ej = j;

            while (ei < a.size() && std::isdigit ((unsigned char) a[ei])) ++ei;
            while (ej < b.size() && std::isdigit ((unsigned char) b[ej])) ++ej;

            auto si = i, sj = j;
            while (si + 1 < ei && a[si] == '0') ++si;
            while (sj + 1 < ej && b[sj] == '0') ++sj;

            if (ei - si != ej - sj)
                return ei - si < ej - sj ? -1 : 1;

            if (auto c = a.substr (si, ei - si).compare (b.substr (sj, ej - sj)); c != 0)
                return c < 0 ? -1 : 1;

            i = ei;
            j = ej;
            continue;
        }

        const auto la = std::tolower (ca), lb = std::tolower (cb);

        if (la != lb)
            return la < lb ? -1 : 1;

        ++i;
        ++j;
    }

    if (i < a.size() || j < b.size())
        return i < a.size() ? 1 : -1;

    return 0;
}

std::vector<MenuGroup> forMenu (const List& list, bool instruments)
{
    std::vector<MenuGroup> groups;

    for (auto& e : list.entries())
    {
        if (e.plugin.isInstrument != instruments)
            continue;

        const auto vendor = e.plugin.vendor.empty() ? std::string ("Unknown") : e.plugin.vendor;
        auto g = std::find_if (groups.begin(), groups.end(), [&] (const MenuGroup& m) { return lower (m.vendor) == lower (vendor); });

        if (g == groups.end())
        {
            groups.push_back ({ vendor, {} });
            g = groups.end() - 1;
        }

        g->plugins.push_back (&e);
    }

    auto byName = [] (const Entry* a, const Entry* b)
    {
        if (auto c = compareNatural (a->plugin.name, b->plugin.name); c != 0)
            return c < 0;

        return a->plugin.format < b->plugin.format;
    };

    for (auto& g : groups)
        std::stable_sort (g.plugins.begin(), g.plugins.end(), byName);

    std::stable_sort (groups.begin(), groups.end(), [] (const MenuGroup& a, const MenuGroup& b)
                      { return compareNatural (a.vendor, b.vendor) < 0; });
    return groups;
}

} // namespace elsewhere::engine::plugins
