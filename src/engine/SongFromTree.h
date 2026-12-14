// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Song.h"
#include "SongGraph.h"
#include "FoldDown.h"

#include <atomic>
#include <optional>
#include <vector>

namespace elsewhere::engine
{
    /**
        The tracks the engine plays, read from the song's own tree: each one that plays clips and
        each folder, in the song's order (each folder before what's in it), numbered from 1 in
        that order, with where it is and how it's heard:

        - its folder, and where its sound goes (song::Routing: another track, or the song's
          output), and for a folder whether it's a submix;
        - whether it's heard (muted, soloed) and whether it plays at all (switched off, or in
          a folder that is);
        - and whether it keeps playing while it isn't heard: a track a device anywhere in the
          song takes its sidechain from does, so the device still hears it.

        With what the engine doesn't play from it (yet): whether it's frozen on its own or
        with the tracks going into it, and whether it's comped.

        The tracks' clips, live inputs and devices are left for whoever builds the rest.
    */
    struct PlayedTrack
    {
        const Node* node = nullptr;
        Song::Track track;                  ///< id, kind, folder, output, submix, heard, plays, keepsPlaying

        bool frozenAlone = false;           ///< frozen on its own: it plays its frozen sound
        bool frozenWithOthers = false;      ///< frozen with the tracks going into it
        bool comped = false;                ///< in a comp group
    };

    std::vector<PlayedTrack> playedTracksOf (const Node& edit);

    //==============================================================================
    /** Channels of a file a clip plays: each one's index in the file, and the speaker it's for. */
    struct PlayedChannels
    {
        std::vector<int> channels;
        std::vector<Speaker> speakers;
    };

    /**
        Which of its file's channels an audio clip plays: those it's set to (by speaker, or as a
        list of channels and the speakers they're for; all the file's channels if it's set to
        more than the file has), or all of them if it's set to none, each for the speaker the
        file says (or, for a file that doesn't, one in the centre, two left and right, or more
        for none in particular). With its effects, the first alone, in the centre, if a clip
        effect makes it mono. None if what it's set to can't be read.
    */
    PlayedChannels channelsPlayedOf (const Node& clip, int fileChannels, const std::vector<Speaker>& fileSpeakers, bool withEffects);

    /**
        How an audio clip is played, read from its node in the song's tree:

        - whether it's played in beats, stretched to the tempo as it plays (it may not play
          from a file made for it), and whether it's edited in a plug-in (which the engine
          doesn't play);
        - whether the file it plays from is one stretched for it (it follows the tempo or the
          key, is transposed, or plays at another speed with a way to stretch it);
        - and which of its file's channels it plays, with its effects (channelsPlayedOf).
    */
    struct AudioClipPlaying
    {
        bool inBeats = false;
        bool editedInPlugin = false;
        bool stretched = false;
        PlayedChannels channels;
    };

    AudioClipPlaying audioClipPlayingOf (const Node& clip, int fileChannels, const std::vector<Speaker>& fileSpeakers);

    //==============================================================================
    /**
        How long an audio clip's fades are as it plays, in seconds. A clip that fades across
        the clips either side of it (autoCrossfade) fades in over the one before it overlaps
        (one ending inside it, not wholly within it) and out over the one after; on a side with
        no such clip it keeps its own fade. Fades that together would be longer than the clip
        are shortened in proportion.
    */
    struct PlayedFades { double in = 0.0, out = 0.0; };

    PlayedFades fadesOf (const Node& audioClip);

    //==============================================================================
    /**
        A clip's level, pan and whether it's muted, as it plays: read from its node, and set
        afresh as they're changed while the song plays (so a level dragged is heard without a
        new graph). Read on the audio thread, set on any other.

        An audio clip keeps its level as "gain" and has a pan; a MIDI or step clip keeps its
        level as "volDb" and has none.
    */
    class ClipLevel
    {
    public:
        ClipLevel() = default;
        explicit ClipLevel (const Node& clip)               { set (clip); }

        /** Reads it from the clip's node. */
        void set (const Node& clip);
        void set (float gainDb, float pan, bool muted) noexcept;

        /** Whether a clip of this kind keeps its level as "gain" (with a pan). */
        static bool levelIsGain (const Node& clip) noexcept;

        float gain() const noexcept;                         ///< as a factor, ignoring mute
        float gainIncludingMute() const noexcept            { return muted() ? 0.0f : gain(); }
        float pan() const noexcept                          { return panValue.load (std::memory_order_relaxed); }
        bool muted() const noexcept                         { return mute.load (std::memory_order_relaxed); }

    private:
        std::atomic<float> gainDb { 0.0f }, panValue { 0.0f };
        std::atomic<bool> mute { false };
    };
}
