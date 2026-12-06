// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <cstdint>
#include <functional>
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

        /** The folder it's directly in, or null. */
        const Node* folder() const noexcept;

        /** Its clips in the Arrangement, in the order the song keeps them. */
        std::vector<const Node*> clips() const;

        /** Whether a node is a track, and which kind (false for anything else). */
        static bool isTrack (const Node&) noexcept;
        static bool kindOf (const Node&, Kind&) noexcept;
    };

    /** Every track in the song, in its order, each folder before what's in it. */
    std::vector<Track> tracksOf (const Node& edit);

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

            False, with the reason, for a clip it can't say this for yet: a comp, or one played
            with a groove (the grooves are the machine's, not the song's).
        */
        bool playback (const TempoMap&, const std::function<int (int bank)>& bankFor,
                       std::vector<MidiEvent>& events, std::string& whyNot) const;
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
