// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "TempoMap.h"

#include <cstdint>
#include <string>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Standard MIDI Files, written from parts played in a song.

    A file is a type 1 file, 960 ticks to a quarter note: a first track with the song's title,
    its time signatures and tempos, then a track for each part, named after it. Time is
    counted from where it starts in the song (tick 0 is its start), so a file of the middle
    of a song lines up with itself. The tempo's written for each stretch of steady tempo the
    song has (a curved change comes as the steps it's played in), and the time signature
    wherever it changes, with the ones in force at its start written there.
*/
namespace MidiFile
{
    inline constexpr int ticksPerQuarterNote = 960;

    struct Part
    {
        std::string name;

        struct Event
        {
            double seconds = 0.0;           ///< in the song
            std::vector<uint8_t> bytes;
        };

        std::vector<Event> events;          ///< in the order they were played
    };

    /** The file's bytes, from `startSeconds` to `endSeconds` of the song. Messages outside the
        time are left out, and a note still held at its end is let go there. Parts with
        nothing in the time are left out. Real-time and meta messages in the parts are
        skipped. */
    std::vector<uint8_t> write (const std::vector<Part>&, const TempoMap&, double startSeconds, double endSeconds,
                                const std::string& title);

    /** How many notes a file of these parts would hold, over that time. */
    int countNotes (const std::vector<Part>&, double startSeconds, double endSeconds);
}
}
