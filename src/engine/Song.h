// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace elsewhere::engine
{
class TempoMap;

//==============================================================================
/*
    Typed views over the engine's tree of a song: its tracks, their clips and a MIDI clip's
    notes, read the way the app's code wants them, straight from the nodes and properties the
    project file keeps. Each view is a reference to a node and reads it as it is now, so it's
    only good while that node is in the tree; nothing is copied or cached.

    Values are read as projects have always been read (see Values.h), with the defaults a
    missing property has always had.
*/
namespace song
{
    //==============================================================================
    /** A track: one that plays clips, a folder of tracks, or one of the song's own (its
        markers, tempo, chords, arranger and master). */
    struct Track
    {
        enum class Kind { audio, folder, automation, marker, tempo, chord, arranger, master };

        const Node& node;

        Kind kind() const noexcept;
        uint64_t id() const noexcept;
        std::string_view name() const noexcept;

        bool muted() const noexcept;
        bool soloed() const noexcept;
        bool soloIsolated() const noexcept;
        bool processing() const noexcept;           ///< false for one switched out of playing
        bool playsSessionClips() const noexcept;    ///< playing its Session clips, not the Arrangement's

        /** The folder it's directly in, or null. */
        const Node* folder() const noexcept;

        /** The name it shows: its own, or, for one with none, "Track N" for one that plays clips
            and "Folder N" or "Submix N" for a folder (N counting tracks of its kind from 1, in
            the song's order). */
        std::string displayName() const;

        /** Its clips in the Arrangement, in the order the song keeps them. */
        std::vector<const Node*> clips() const;

        /** Whether a node is a track, and which kind (false for anything else). */
        static bool isTrack (const Node&) noexcept;
        static bool kindOf (const Node&, Kind&) noexcept;
    };

    /** The number a track's output names ("track N", N counting the tracks that play clips
        from 1), or 0 if it doesn't name one. */
    int outputTrackNumber (const Node& track);

    /** Every track in the song, in its order, each folder before what's in it. */
    std::vector<Track> tracksOf (const Node& edit);

    //==============================================================================
    /**
        How a song's tracks are heard, worked out the way songs have always been played: where
        each one's sound goes, which folders are submixes, and which tracks are heard as they're
        muted, soloed and isolated.

        - A track goes to another (that plays clips) when its output is set to "track N", the
          Nth that plays clips in the song's order, unless that's itself or would send the
          sound round in a circle (a circle is broken everywhere round it). A submix folder's
          sound goes where the first track in it that plays clips sends its own.
        - A folder is a submix if it has a device of its own (other than a VCA or a note).
        - A track is muted by its own mute, its folder's (or, out of any folder, the mute of
          the track it goes to).
        - A track is soloed by its own solo, a folder's around it, the solo of the track it
          goes to (unless it's in a submix), and a folder by anything in it being soloed;
          isolated the same way.
        - With anything soloed, only what's soloed or isolated is heard, and a track that
          something soloed goes into (other than from inside a submix); nothing muted is.
        - A track plays only while it and every folder around it are switched on.

        Made from a song as it is then; make another when it changes.
    */
    class Routing
    {
    public:
        explicit Routing (const Node& edit);

        const std::vector<Track>& tracks() const noexcept      { return all; }

        /** A track's place among those that play clips, from 1, or 0 for another kind. */
        int audioTrackNumber (const Node& track) const;

        /** The track (one that plays clips) a track's sound goes to, or null for the song's
            output (or for a folder that isn't a submix, which has no sound of its own). */
        const Node* destination (const Node& track) const;

        bool isSubmix (const Node& folder) const;
        bool isPartOfSubmix (const Node& track) const;

        bool isMuted (const Node& track, bool includingWhatItGoesTo) const;
        bool isSoloed (const Node& track, bool includingIndirect) const;
        bool isSoloIsolated (const Node& track, bool includingIndirect) const;
        bool anySoloed() const noexcept                        { return anySolo; }

        /** Whether it's heard as the song plays. */
        bool isHeard (const Node& track) const;

        /** Whether it and every folder around it are switched on. */
        bool isProcessing (const Node& track) const;

    private:
        std::vector<Track> all;
        std::map<const Node*, int> numbers;
        std::map<const Node*, const Node*> destinations;
        bool anySolo = false;

        const Node* folderOf (const Node&) const;
        const Node* outputTrackOf (const Node&) const;
        bool feedsInto (const Node& track, const Node& into) const;
    };

    //==============================================================================
    /** A clip: where it is in the song and what it plays from. */
    struct Clip
    {
        enum class Kind { audio, midi, step, marker, chord, arranger, edit, container };

        const Node& node;

        Kind kind() const noexcept;
        uint64_t id() const noexcept;

        double startSeconds() const noexcept;
        double lengthSeconds() const noexcept;
        double endSeconds() const noexcept          { return startSeconds() + lengthSeconds(); }
        double offsetSeconds() const noexcept;      ///< how far into what it plays it starts

        double loopStartBeats() const noexcept;
        double loopLengthBeats() const noexcept;
        bool looping() const noexcept               { return loopLengthBeats() > 0.0; }

        double speed() const noexcept;
        bool disabled() const noexcept;
        bool muted() const noexcept;
        double gainDb() const noexcept;

        static bool isClip (const Node&) noexcept;
        static bool kindOf (const Node&, Kind&) noexcept;
    };

    //==============================================================================
    /** An audio clip: where in its file it plays from, how it loops, its fades and level. */
    struct AudioClip : Clip
    {
        /** How a fade is shaped (as the song keeps it). */
        enum class Curve { linear = 1, convex = 2, concave = 3, sCurve = 4 };

        double gainDb() const noexcept;             ///< its own level, apart from the clip's
        double pan() const noexcept;                ///< -1 to 1

        /** Whether it follows the song's tempo, its key, and how far it's transposed. */
        bool autoTempo() const noexcept;
        bool autoPitch() const noexcept;
        double pitchChange() const noexcept;

        /** Whether it plays its file backwards. */
        bool reversed() const noexcept;

        /** Whether it may play from a file made for it (stretched, say). */
        bool proxyAllowed() const noexcept;

        /** Whether it loops: in beats if it follows the tempo, otherwise in seconds. */
        bool looping() const noexcept;

        /** The part of its file it loops round, in seconds of the file, as it's always been
            worked out: a loop in beats at the tempo where the clip starts, a beat a quarter
            note whatever the time signature. Nothing for a clip that doesn't loop. */
        struct Range { double start = 0.0, end = 0.0; };
        Range loopRange (const TempoMap&) const noexcept;

        /** Its fades as they play: each as long as it's set, unless the two together are
            longer than the clip, when they share its length in proportion. A clip that fades
            across the clips either side of it has its fades worked out from them. */
        double fadeInSeconds() const noexcept;
        double fadeOutSeconds() const noexcept;
        bool autoCrossfade() const noexcept;

        Curve fadeInCurve() const noexcept;
        Curve fadeOutCurve() const noexcept;

        /** Whether a fade slows the clip down (as a tape starting or stopping) rather than
            fading its level. */
        bool fadeInSlows() const noexcept;
        bool fadeOutSlows() const noexcept;
    };

    //==============================================================================
    /** A message a MIDI clip plays, timed in seconds from the clip's start. */
    struct MidiEvent
    {
        double seconds = 0.0;
        std::vector<uint8_t> bytes;

        bool operator== (const MidiEvent&) const = default;
    };

    /** A MIDI clip: its channel and its notes, controllers and system exclusive messages, as
        it plays them. */
    struct MidiClip : Clip
    {
        /** Its current take's sequence (or its only one), or null. */
        const Node* sequence() const noexcept;

        /** The channel it plays on, 1 to 16. */
        int channel() const noexcept;

        /** Whether it plays its notes with expression of their own (MPE): each note on a
            channel of its own (2 to 16), sent its pitch bend, pressure and timbre (CC 74) as
            it starts and as they change. Its controllers and system exclusive stay on its
            channel. */
        bool mpe() const noexcept;

        /** Whether its current take is a comp, put together from parts of the others. */
        bool comped() const noexcept;

        /** The groove it's played with, or empty for none. */
        std::string_view groove() const noexcept;

        /**
            What it plays, in the order it plays it, the way songs have always played a MIDI
            clip: looped round its loop if it has one, quantised where it lies in the song, each
            note's end a tenth of a millisecond early and no later than the clip's end, a note
            cut short by the next of the same pitch, and the controllers it starts with (the
            first of each kind before it starts, as it always has been). Its level and mute
            aren't applied; whoever plays it does that.

            `bankFor` gives the bank to select for a program change's bank number (the number
            itself for an instrument; a MIDI output can map them).

            A clip played with a groove (Grooves.h) has its notes moved by it. A comp plays the
            notes it was made of, as they were kept when it was made (in its own list, the take
            it's on), like any other take.
        */
        bool playback (const TempoMap&, const std::function<int (int bank)>& bankFor,
                       std::vector<MidiEvent>& events, std::string& whyNot) const;

        /** What it plays in beats from the start of what it plays, as a clip played in beats
            (from a slot, say) plays it: everything it has, each at its own beat, a note cut
            short by the next of the same pitch (unless it plays with expression of its own,
            when each note has a channel to itself), not quantised and without its groove
            (whoever plays it does those). `seconds` holds the beat. A comp plays as any other
            take does. */
        bool playbackInBeats (const std::function<int (int bank)>& bankFor,
                              std::vector<MidiEvent>& events, std::string& whyNot) const;

        /** How it's quantised: whether at all, to what fraction of a beat, and how far. */
        struct Quantise
        {
            bool enabled = false;
            double fraction = 0.0;
            float proportion = 1.0f;
        };

        Quantise quantise() const noexcept;

        /** How far into what it plays it starts, in beats at the tempo where it starts (a
            beat a quarter note whatever the time signature, as it always has been). */
        double offsetInBeats (const TempoMap&) const noexcept;
    };

    /** A note in a MIDI clip's sequence. */
    struct Note
    {
        const Node& node;

        int pitch() const noexcept;                 ///< 0 to 127
        double startBeat() const noexcept;          ///< from the start of what the clip plays
        double lengthBeats() const noexcept;        ///< never less than 0
        int velocity() const noexcept;              ///< 0 to 127
        int releaseVelocity() const noexcept;
        bool muted() const noexcept;
    };
}

} // namespace elsewhere::engine
