// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SongEdits.h"

namespace elsewhere::engine
{
class TempoMap;

namespace song
{
    /** A message a MIDI recording made, at a time in seconds; for a note's start, when the
        note was let go of (0 if it never was). */
    struct RecordedEvent
    {
        double time = 0.0;
        std::vector<uint8_t> bytes;
        double releaseTime = 0.0;
        int releaseVelocity = 0;    ///< for a note's start, how fast it was let go of (0 if not told)
    };

    /** Whether a recording was played with expression of each note's own (MPE): its notes on
        two or more of the member channels (2 to 16) and none on channel 1, with some member
        channel's pitch bend, pressure or timbre (controller 74) moving while a note's held.
        A keyboard played on one channel never is. */
    bool playedWithExpression (const std::vector<RecordedEvent>&);

    /** Adds a recording played with expression to a SEQUENCE, timed from the song time where
        its beat 0 is: each note on a member channel with its expression, what it started with
        (its channel's since the note before on it let go, or none) and how it changed while
        held (timed in beats from its start), and how fast it was let go of; what came on
        channel 1 (the controllers that apply to every note, such as the sustain pedal) and
        system exclusive messages as usual, on channel 1. A bend's taken over 48 semitones,
        as such notes are played. */
    void importRecordedWithExpression (Writer&, const TempoMap&, const Node& sequence, const std::vector<RecordedEvent>&,
                                       double startOfSource, int noteColour);

    /**
        What a MIDI recording leaves in the song, put there the way recordings always have been.

        Recorded messages go into a clip's notes, controllers and system exclusive messages on
        the clip's channel (each message moved to it first), at beats worked out from the
        song's tempo: a note as long as it was held, aftertouch, pitch bend, controllers,
        programs and channel pressure as the clip's controllers. A recording played with
        expression of each note's own (MPE) keeps it: its notes keep their expression, and the
        clip plays each note with its own (it's MPE, on channel 1).
    */

    /** Adds recorded messages to a SEQUENCE: those on its channel and system exclusive ones,
        timed from the song time where the sequence's beat 0 is. */
    void importRecorded (Writer&, const TempoMap&, const Node& sequence, const std::vector<RecordedEvent>&,
                         double startOfSource, int noteColour);

    /** The first clip on a track overlapping from..to, if it's MIDI (an audio clip in the way
        is passed over, and the search goes on). */
    const Node* midiClipOverlapping (const Node& track, double from, double to);

    /** Merges a recording into a MIDI clip (its messages timed from `start` in the song): the
        clip's start brought back to a tenth of a second before the first message (what's in
        it staying where it was), and its end on to a tenth after the last, if they don't
        reach; then the messages put in its current take, on the take's channel. */
    void mergeRecorded (Writer&, const TempoMap&, const Node& clip, std::vector<RecordedEvent>, double start, int noteColour);

    /** Adds a recording to a MIDI clip as a new take (its messages timed in the song), which
        becomes the clip's current one, on the channel the current one had. */
    void addRecordedTake (Writer&, const TempoMap&, const Node& clip, std::vector<RecordedEvent>, int noteColour);

    /** Sets a MIDI clip's current take to a channel (0 for none). */
    void setClipChannel (Writer&, const Node& clip, int channel);

    /** Adds a program change (1 to 128) at the start of a MIDI clip's current take. */
    void addClipProgram (Writer&, const Node& clip, int program);
}
}
