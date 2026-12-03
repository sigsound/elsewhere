// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Tree.h"

namespace elsewhere::engine
{
//==============================================================================
/** The engine's form of a juce::ValueTree: the same types, properties (in order) and children.
    Values become the text the project file would hold for them. */
std::unique_ptr<Node> toNode (const juce::ValueTree&);

/** The text a property value is saved as. */
std::string toText (const juce::var&);

//==============================================================================
/**
    Keeps an engine::Tree in step with a live juce::ValueTree (an edit's state, say), change by
    change: every property set or removed and every child added, removed or moved in the
    ValueTree becomes the same operation on the engine's tree, with properties kept in the
    ValueTree's order.

    While Tracktion holds the song this is how the engine sees it. Later in the engine work the
    direction turns round and the engine's tree becomes the song.
*/
class ValueTreeMirror : private juce::ValueTree::Listener
{
public:
    explicit ValueTreeMirror (juce::ValueTree source);
    ~ValueTreeMirror() override;

    const Tree& tree() const noexcept       { return mirror; }
    Tree& tree() noexcept                   { return mirror; }

    /** How many operations have come through since it started. */
    size_t numOps() const noexcept          { return ops; }

private:
    juce::ValueTree source;
    Tree mirror;
    size_t ops = 0;

    std::vector<size_t> pathTo (const juce::ValueTree&) const;
    void apply (const Op&);

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child) override;
    void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int index) override;
    void valueTreeChildOrderChanged (juce::ValueTree& parent, int oldIndex, int newIndex) override;
    void valueTreeRedirected (juce::ValueTree&) override;
};

} // namespace elsewhere::engine
