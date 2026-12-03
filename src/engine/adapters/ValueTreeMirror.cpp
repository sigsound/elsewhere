// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ValueTreeMirror.h"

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
    source.addListener (this);
}

ValueTreeMirror::~ValueTreeMirror()
{
    source.removeListener (this);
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

void ValueTreeMirror::apply (const Op& op)
{
    ++ops;
    mirror.apply (op);
}

void ValueTreeMirror::valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier&)
{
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
    apply (Op::insert (pathTo (parent), (size_t) parent.indexOf (child), std::shared_ptr<const Node> (toNode (child))));
}

void ValueTreeMirror::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int index)
{
    apply (Op::erase (pathTo (parent), (size_t) index));
}

void ValueTreeMirror::valueTreeChildOrderChanged (juce::ValueTree& parent, int oldIndex, int newIndex)
{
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
}

} // namespace elsewhere::engine
