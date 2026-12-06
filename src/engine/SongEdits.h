// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <functional>
#include <vector>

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

        /** Moves a child into another parent, at an index there (or on the end): taken out and
            put back in as the same one, so whoever holds the song keeps what it holds for it.
            As operations it's the child erased and a copy inserted, which is what this does
            unless the writer can do better. */
        virtual void moveTo (const Node& child, const Node& newParent, size_t index, Undo = Undo::yes);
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

    //==============================================================================
    /** Which of the song's mix buses a return track carries, or -1 for a track that isn't one. */
    int returnBus (const Node& track) noexcept;
    inline bool isReturnTrack (const Node& track) noexcept     { return returnBus (track) >= 0; }

    /** The tracks directly in a folder, or (given the song) at the top of the song, in order. */
    std::vector<const Node*> tracksIn (const Node& folderOrSong);

    /** Where dragged tracks land: just before or after another track (alongside it, so in its
        folder if it has one), or into a folder, after the tracks already in it. */
    enum class Drop { before, after, into };

    /** The tracks of a drag that can move: tracks and folders, not returns or the master, and
        not a track whose folder is moving too (it goes with its folder). In the song's order. */
    std::vector<const Node*> movableTracks (const Node& song, std::vector<const Node*> tracks);

    /** Whether tracks can go there: not onto or into themselves, and not among the returns (just
        before the first return is fine: that's the end of the other tracks). */
    bool canMoveTracks (const Node& song, const std::vector<const Node*>& tracks, const Node& target, Drop);

    /** Moves a track into a folder (or, with none, the top of the song), just after `preceding`
        (or, with none, just after whatever's first there), as tracks have always moved. Nothing
        moves into itself. Returns the track where it is now (it may be a new node). */
    const Node* moveTrack (Writer&, const Node& track, const Node* folder, const Node* preceding);

    /** Told of each track moved, where it is now, and whether it was part of a submix before. */
    using Moved = std::function<void (const Node& track, bool wasPartOfSubmix)>;

    /** Moves dragged tracks there, keeping their order (if they can go, see canMoveTracks). */
    void moveTracks (Writer&, const std::vector<const Node*>& tracks, const Node& target, Drop, const Moved& = {});
}

} // namespace elsewhere::engine
