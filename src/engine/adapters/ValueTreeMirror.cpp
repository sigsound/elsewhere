// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ValueTreeMirror.h"

#include <cstring>

namespace elsewhere::engine
{
namespace
{
    /** A property as the file holds it. Binary values are written in base64, under the
        property's name with "base64:" in front, as JUCE has always saved them. */
    Property toProperty (const juce::Identifier& name, const juce::var& value)
    {
        if (auto* mb = value.getBinaryData())
            return { "base64:" + name.toString().toStdString(), mb->toBase64Encoding().toStdString() };

        return { name.toString().toStdString(), toText (value) };
    }
}

std::string toText (const juce::var& v)
{
    if (auto* mb = v.getBinaryData())
        return mb->toBase64Encoding().toStdString();

    return v.toString().toStdString();
}

std::unique_ptr<Node> toNode (const juce::ValueTree& v)
{
    auto n = std::make_unique<Node> (v.getType().toString().toStdString());

    for (int i = 0; i < v.getNumProperties(); ++i)
    {
        const auto name = v.getPropertyName (i);
        auto p = toProperty (name, v[name]);
        n->set (p.name, std::move (p.value));
    }

    for (const auto& c : v)
        n->insert (toNode (c));

    return n;
}

//==============================================================================
ValueTreeMirror::ValueTreeMirror (juce::ValueTree s)
    : source (std::move (s)), mirror (toNode (source))
{
    // Before the tree's own listeners, so changes they make as they hear of one come after it
    juce::ValueTree::addObserver (this);
    source.addListener (&redirects);
}

ValueTreeMirror::~ValueTreeMirror()
{
    source.removeListener (&redirects);
    juce::ValueTree::removeObserver (this);
}

bool ValueTreeMirror::mirrors (const juce::ValueTree& v) const
{
    return v == source || v.isAChildOf (source);
}

std::vector<size_t> ValueTreeMirror::pathTo (const juce::ValueTree& v) const
{
    std::vector<size_t> path;

    for (auto n = v; n != source; n = n.getParent())
    {
        auto parent = n.getParent();
        jassert (parent.isValid());

        if (! parent.isValid())
            break;

        path.push_back ((size_t) parent.indexOf (n));
    }

    std::reverse (path.begin(), path.end());
    return path;
}

const Node* ValueTreeMirror::nodeFor (const juce::ValueTree& v) const
{
    if (! mirrors (v))
        return nullptr;

    return mirror.root().at (pathTo (v));
}

juce::ValueTree ValueTreeMirror::sourceAt (const std::vector<size_t>& path) const
{
    auto v = source;

    for (auto i : path)
        if (v.isValid())
            v = v.getChild ((int) i);

    return v;
}

namespace
{
    /** What a ValueTree shares with every copy of it (and that operator== compares): its shared
        object, held as the tree's first member. JUCE doesn't hand it out, so it's read, once
        checked to behave as an identity should; nullptr if it doesn't (and then nothing uses it). */
    const void* identityOf (const juce::ValueTree& v) noexcept
    {
        static const bool works = []
        {
            juce::ValueTree a ("A"), b ("A"), none;
            const auto copy = a;
            auto read = [] (const juce::ValueTree& t) { const void* p = nullptr; std::memcpy (&p, &t, sizeof (p)); return p; };
            return sizeof (juce::ValueTree) >= sizeof (void*) && read (a) != nullptr && read (a) == read (copy)
                && read (a) != read (b) && read (none) == nullptr && a == copy && ! (a == b);
        }();

        if (! works)
            return nullptr;

        const void* p = nullptr;
        std::memcpy (&p, &v, sizeof (p));
        return p;
    }
}

std::shared_ptr<const juce::ValueTree> ValueTreeMirror::sourceFor (const juce::ValueTree& v, bool removed)
{
    if (const auto* id = identityOf (v))
    {
        // Clear out those no longer kept now and then, as the map grows
        if (takenOutByIdentity.size() >= sweepAt)
        {
            std::erase_if (takenOutByIdentity, [] (auto& e) { return e.second.expired(); });
            sweepAt = std::max<size_t> (1024, takenOutByIdentity.size() * 2);
        }

        if (auto f = takenOutByIdentity.find (id); f != takenOutByIdentity.end())
            if (auto kept = f->second.lock(); kept != nullptr && *kept == v)
                return kept;

        auto made = std::make_shared<const juce::ValueTree> (v);

        if (removed)
            takenOutByIdentity[id] = made;

        return made;
    }

    takenOut.erase (std::remove_if (takenOut.begin(), takenOut.end(), [] (auto& w) { return w.expired(); }), takenOut.end());

    for (auto& w : takenOut)
        if (auto kept = w.lock(); kept != nullptr && *kept == v)
            return kept;

    auto made = std::make_shared<const juce::ValueTree> (v);

    if (removed)
        takenOut.push_back (made);

    return made;
}

void ValueTreeMirror::apply (const Op& op, const juce::ValueTree& added, const juce::ValueTree& removed)
{
    ++ops;
    auto change = op;

    if (added.isValid())
        change.source = sourceFor (added, false);

    auto undo = mirror.apply (change);

    if (undo && onChange != nullptr)
    {
        if (removed.isValid())
            undo->source = sourceFor (removed, true);

        onChange (change, *undo);
    }
}

void ValueTreeMirror::valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier&)
{
    if (! mirrors (v))
        return;

    // Usually one property has changed, but some changes replace a node's whole set at once
    // (copying properties from another tree, say), in a new order. So the node's properties
    // are brought into line with the ValueTree's as a whole: each one that's missing, out of
    // place or changed is set where it belongs, and any left over are removed.
    const auto path = pathTo (v);
    auto* node = mirror.root().at (path);

    if (node == nullptr)
        return;

    std::vector<Property> wanted;

    for (int i = 0; i < v.getNumProperties(); ++i)
    {
        const auto name = v.getPropertyName (i);
        wanted.push_back (toProperty (name, v[name]));
    }

    for (auto& p : std::vector<Property> (node->properties()))
        if (std::none_of (wanted.begin(), wanted.end(), [&p] (auto& w) { return w.name == p.name; }))
            apply (Op::remove (path, p.name));

    for (size_t i = 0; i < wanted.size(); ++i)
    {
        auto& have = node->properties();

        if (i < have.size() && have[i] == wanted[i])
            continue;

        if (node->positionOf (wanted[i].name) != (int) i)
            apply (Op::remove (path, wanted[i].name));

        apply (Op::set (path, wanted[i].name, wanted[i].value, i));
    }
}

void ValueTreeMirror::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    if (! mirrors (parent))
        return;

    apply (Op::insert (pathTo (parent), (size_t) parent.indexOf (child), std::shared_ptr<const Node> (toNode (child))), child);
}

void ValueTreeMirror::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int index)
{
    if (! mirrors (parent))
        return;

    apply (Op::erase (pathTo (parent), (size_t) index), {}, child);
}

void ValueTreeMirror::valueTreeChildOrderChanged (juce::ValueTree& parent, int oldIndex, int newIndex)
{
    if (! mirrors (parent))
        return;

    // A move to an index past the end (or a negative one) puts the child last, but it's
    // reported with the index it was asked for
    const auto last = parent.getNumChildren() - 1;

    if (newIndex < 0 || newIndex > last)
        newIndex = last;

    apply (Op::move (pathTo (parent), (size_t) oldIndex, (size_t) newIndex));
}

void ValueTreeMirror::valueTreeRedirected (juce::ValueTree&)
{
    ++ops;
    mirror.reset (toNode (source));

    if (onReset != nullptr)
        onReset();
}

} // namespace elsewhere::engine
