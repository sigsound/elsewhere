// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <unordered_map>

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

    /** Hears of each change as it's mirrored, with the change that undoes it. A child added
        carries the juce::ValueTree added as its source, and the undo of a child removed the
        one removed (see Op::source). */
    std::function<void (const Op& change, const Op& undo)> onChange;

    /** Hears when the whole tree is replaced. */
    std::function<void()> onReset;

    /** The juce::ValueTree a path leads to in the source, or an invalid one. */
    juce::ValueTree sourceAt (const std::vector<size_t>& path) const;

    /** The engine's node for one of the source's, or nullptr if it isn't part of the source. */
    const Node* nodeFor (const juce::ValueTree&) const;

    /** The source's juce::ValueTree for one of the engine's nodes. */
    juce::ValueTree sourceFor (const Node& n) const     { return sourceAt (n.path()); }

private:
    juce::ValueTree source;
    Tree mirror;
    size_t ops = 0;

    /** The trees taken out that are still kept (by a history, say), so that one put back is
        handed on as the same source as when it was taken out. */
    std::vector<std::weak_ptr<const juce::ValueTree>> takenOut;

    /** The same, by each tree's shared data (what makes two trees the same), so one is found
        at once among however many: a drag that makes thousands of notes again, each kept by
        the history, would otherwise look through them all for each. */
    std::unordered_map<const void*, std::weak_ptr<const juce::ValueTree>> takenOutByIdentity;
    size_t sweepAt = 1024;

    std::shared_ptr<const juce::ValueTree> sourceFor (const juce::ValueTree&, bool removed);

    std::vector<size_t> pathTo (const juce::ValueTree&) const;
    bool mirrors (const juce::ValueTree&) const;

    /** Hears only when the source is redirected (changes are heard as an observer). */
    struct Redirects final : juce::ValueTree::Listener
    {
        explicit Redirects (ValueTreeMirror& m) : owner (m)         {}
        void valueTreeRedirected (juce::ValueTree& v) override      { owner.valueTreeRedirected (v); }
        ValueTreeMirror& owner;
    };

    Redirects redirects { *this };
    void apply (const Op&, const juce::ValueTree& added = {}, const juce::ValueTree& removed = {});

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child) override;
    void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int index) override;
    void valueTreeChildOrderChanged (juce::ValueTree& parent, int oldIndex, int newIndex) override;
    void valueTreeRedirected (juce::ValueTree&) override;
};

} // namespace elsewhere::engine
