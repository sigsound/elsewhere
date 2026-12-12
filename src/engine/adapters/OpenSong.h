// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Song.h"
#include "../SongEdits.h"
#include "../SongTransport.h"
#include "../TempoMap.h"
#include "../Tree.h"
#include "EditSelection.h"

namespace elsewhere::engine
{
/**
    The song the app has open, as the views hold it: its tree, its tracks found by id, changes
    made through the engine (song::Writer) as one undoable step, what's selected, and word of
    each change. The views hold this, and the song's ids, in place of Tracktion's edit, tracks
    and clips.

    Tracktion's edit stays behind it as the song's mirror (tracktionEdit()) for what hasn't
    moved yet, until it goes.

    On the message thread. A node it hands out is good until the song next changes: keep ids.
*/
class OpenSong  : private Tree::Listener
{
public:
    OpenSong (te::Edit&, EditSelection&);
    ~OpenSong() override;

    const Node& root() const;

    /** A track by its id (one that plays clips, a folder, or the master), or null. */
    const Node* track (uint64_t id) const;

    /** The tracks that play clips and the folders, in the song's order (each folder before
        what's in it); not the song's own tracks (markers, tempo, master...). */
    std::vector<const Node*> tracks() const;

    /** A clip by its id (in the Arrangement, a take or a Session slot), or null. */
    const Node* clip (uint64_t id) const;

    /** The track a clip is on (for one in the Arrangement), or null. */
    static const Node* trackOf (const Node& clip);

    /** The master track (its own devices), or null. */
    const Node* master() const;

    static uint64_t idOf (const Node& track)            { return song::Track { track }.id(); }
    static bool isFolder (const Node& track)            { return track.hasType ("FOLDERTRACK"); }
    static bool isMaster (const Node& track)            { return track.hasType ("MASTERTRACK"); }
    static bool isReturn (const Node& track)            { return song::returnBus (track) >= 0; }

    /** How deep in folders a track is (0 for one in none). */
    static int depthOf (const Node& track);

    /** The song's tempo map, as it is now. */
    std::shared_ptr<const TempoMap> tempo() const;

    /** Playing, stopping and the playhead: the engine's transport for the song. */
    SongTransport& transport() const;

    /** The song's TRANSPORT (its loop, and whether it loops or punches in and out). */
    const Node* transportNode() const                   { return root().firstChild ("TRANSPORT"); }

    /** How long the song is: where the last clip on its tracks ends, in seconds. */
    double lengthSeconds() const;

    /** Starts a step that can be undone, named for the Undo menu, that the changes after it
        (made with no name) join: a drag, say. */
    void newStep (const juce::String& undoName);

    /** Makes a change as one step that can be undone, named for the Undo menu (or as part of
        the last step, with no name). */
    void change (const juce::String& undoName, const std::function<void (song::Writer&)>&);

    EditSelection& selection() noexcept                         { return selected; }

    /** Tracktion's edit, the song's mirror, for what's still its own (until it goes). */
    te::Edit& tracktionEdit() noexcept                          { return edit; }
    te::Track* tracktionTrack (uint64_t id) const;
    te::Clip* tracktionClip (uint64_t id) const;

    //==============================================================================
    /** Told after each change to the song (on the message thread). */
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void songChanged (const Op&) {}
        virtual void songReset() {}
    };

    void addListener (Listener*);
    void removeListener (Listener*);

private:
    te::Edit& edit;
    EditSelection& selected;
    Tree* listenedTo = nullptr;
    std::vector<Listener*> listeners;

    mutable std::unordered_map<uint64_t, const Node*> trackIndex, clipIndex;
    mutable bool indexValid = false;

    void changed (const Tree&, const Op&) override;
    void reset (const Tree&) override;

    JUCE_DECLARE_NON_COPYABLE (OpenSong)
};

} // namespace elsewhere::engine

namespace elsewhere
{
    inline Playback::Playback (engine::OpenSong& s) : edit (s.tracktionEdit()) {}
}
