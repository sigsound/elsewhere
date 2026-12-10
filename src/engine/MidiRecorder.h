// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/** A MIDI message as it came in, and when (in seconds). */
struct MidiMessage
{
    double time = 0.0;
    std::vector<uint8_t> bytes;

    MidiMessage() = default;
    MidiMessage (double t, const uint8_t* data, size_t size) : time (t), bytes (data, data + size) {}

    bool operator== (const MidiMessage&) const = default;
};

//==============================================================================
/**
    What a MIDI input plays into a take as it records: every message, stamped with where in
    the song it was played (as if the song hadn't looped), in the order they came.

    Threads: add() on the MIDI input's thread (or any thread: they take turns); take() on the
    main thread once recording stops.
*/
class MidiTake
{
public:
    MidiTake();

    void add (MidiMessage);

    /** Everything played, in the order it came; empties the take. */
    std::vector<MidiMessage> take();

    size_t size() const;

private:
    mutable std::mutex lock;
    std::vector<MidiMessage> messages;
};

//==============================================================================
/**
    The last stretch played on a MIDI input, recording or not, so it can be captured after it
    was played. Messages are stamped with when they were played, by the computer's clock.

    Threads: add() on the MIDI input's thread; it never waits, and drops the message if a
    capture is taking what's there at that moment. take() on the main thread.
*/
class MidiHistory
{
public:
    /** Adds a message, if it's newer than the cutoff, and lets go of anything older. */
    void add (MidiMessage, double cutoff);

    /** Everything kept, oldest first; empties it. */
    std::vector<MidiMessage> take();

    size_t size() const;

private:
    mutable std::mutex lock;
    std::deque<MidiMessage> messages;
};

//==============================================================================
class TempoMap;

/** How a recording's notes are rounded to a grid as they're put in the song. */
struct RecordQuantise
{
    double fraction = 0.0;      ///< the grid, as a fraction of a beat; 0 for none
    float proportion = 1.0f;    ///< how far towards the grid each moves: 1 all the way
    bool noteEnds = true;       ///< ends rounded up to the grid too, or each note keeps the length played
};

/** Rounds a recording's notes to the grid, as it's put in the song. Times are seconds from
    `startSeconds` in the song. Each note starts on the nearest grid line (a tie goes later, as
    clips quantise when they play); its end is rounded up to the grid, or moved with its start
    to keep the length played. An end that would land on or before its start goes to the next
    grid line after it, so no note is lost. Ends of notes that started before the recording
    are rounded up alone; other messages stay where they were. Leaves them in time order. */
void quantiseRecorded (std::vector<MidiMessage>&, const TempoMap&, double startSeconds, const RecordQuantise&);

} // namespace elsewhere::engine
