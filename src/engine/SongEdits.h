// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

namespace elsewhere::engine
{
//==============================================================================
/*
    Changes to a song, made the way the app makes them: what the song should be is worked out
    from the engine's tree of it, and each change goes through a Writer as an operation on that
    tree.

    The Writer is whoever holds the song. While Tracktion's edit still holds it, that's an
    adapter (EditSongWriter.h) that makes each change to the edit through its UndoManager, so
    the engine's history keeps it and the engine's tree hears of it as any other change; once
    the engine holds the song it's the engine's own tree.

    Each edit leaves the song just as Elsewhere has always left it: the same properties, set
    to the same text, in the same order.
*/
namespace song
{
    /** Whoever holds the song: its tree as it is now, and a way to change it. */
    class Writer
    {
    public:
        virtual ~Writer() = default;

        /** The song as it is now, changes made so far included. */
        virtual const Node& root() const = 0;

        /** Whether a change is a step that undoes, or one (a mute, say) that never has been. */
        enum class Undo { yes, no };

        /** Makes a change (Op's path leads from root()). */
        virtual void apply (const Op&, Undo = Undo::yes) = 0;
    };

    /** A Writer that changes a Tree directly. */
    class TreeWriter final : public Writer
    {
    public:
        explicit TreeWriter (Tree& t) : tree (t)    {}

        const Node& root() const override           { return tree.root(); }
        void apply (const Op& op, Undo) override    { tree.apply (op); }

    private:
        Tree& tree;
    };

    //==============================================================================
    /** Whether a track can be muted, soloed or isolated: one that plays clips, or a folder. */
    bool canMute (const Node& track) noexcept;

    /** Mutes or unmutes a track (anything that can't be muted is left as it is). Mute, solo and
        isolate aren't steps that undo, as they never have been. */
    void setMuted (Writer&, const Node& track, bool muted);

    /** Solos or unsolos a track. */
    void setSoloed (Writer&, const Node& track, bool soloed);

    /** Isolates a track from others' solos, or stops isolating it. */
    void setSoloIsolated (Writer&, const Node& track, bool isolated);

    /** A click on a track's solo button. Solos add up, so a click turns this one's solo on or
        off and leaves the others'. With `justThisOne`, it solos only this track, taking the
        others' solos off, or, when it's already the only one soloed, takes its solo off. (On a
        track that can't be soloed, that takes the others' solos off and does nothing more.) */
    void clickSolo (Writer&, const Node& track, bool justThisOne);
}

} // namespace elsewhere::engine
