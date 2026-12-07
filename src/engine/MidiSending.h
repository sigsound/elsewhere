// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "MidiRecorder.h"

#include <atomic>
#include <bitset>
#include <cstdint>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    What a MIDI output leaves sounding as it sends: the notes left on, the channels they were
    on and where the sustain pedal was, so that when playback stops it can let go of them.

    Notes are kept by number alone, so a note left on is let go of on every channel used.
    Not thread safe: whoever holds it has sent() and letGo() take turns.
*/
class MidiSentNotes
{
public:
    /** Keeps track of a message just sent. */
    void sent (const uint8_t* data, size_t size);

    /** What lets go of everything left on, to send in order: for each channel used, highest
        first, a note-off for each note left on (highest first), the sustain pedal let go of
        and put back where it was if it was down, all notes off, and all controllers off if
        asked. The notes and channels are forgotten; where the pedal was isn't. */
    std::vector<std::vector<uint8_t>> letGo (bool allControllersOff);

    bool anyOn() const      { return notesOn.any(); }

private:
    std::bitset<128> notesOn;
    std::bitset<17> channelsUsed;   // channel 1 is bit 1
    int sustain = 0;
};

//==============================================================================
/**
    What waits to go out of a MIDI output, handed over a block at a time, each message
    stamped with when in the song it's to go out.

    Messages go out in the order they were handed over: the first waiting goes out once it's
    due, and one more than a quarter of a second ahead of the song (left from before it
    jumped) is dropped. A block handed over to let go of everything (as playback stops or
    jumps) has the output let go of what it left on before what's due next, once.

    Not thread safe: whoever holds it has add() and takeDue() take turns.
*/
class MidiSendQueue
{
public:
    /** Adds a block's messages after what's waiting. */
    void add (const std::vector<MidiMessage>& messages, bool letGoOfEverything);

    /** What's due by now (in the song's seconds), taken from the queue. */
    struct Due
    {
        bool letGo = false;                 ///< let go of everything before sending these
        std::vector<MidiMessage> messages;
    };

    void takeDue (double now, Due&);

    size_t size() const     { return waiting.size() - next; }

private:
    std::vector<MidiMessage> waiting;
    size_t next = 0;
    bool letGo = false;
};

//==============================================================================
/**
    Where the song is between the blocks that play it: the song's time as of the last block,
    moved on by the time on the computer's high-resolution clock since.

    Threads: update() on the audio thread, at() on any (it waits only on update()).
*/
class SongClock
{
public:
    void update (double songSeconds, double nowMs);
    double at (double nowMs) const;

private:
    mutable std::atomic_flag busy = ATOMIC_FLAG_INIT;
    double songTime = 0.0, clockMs = 0.0;
};

} // namespace elsewhere::engine
