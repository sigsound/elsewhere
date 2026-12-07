// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace elsewhere::engine
{
//==============================================================================
/**
    What a MIDI input plays live into a track, block by block.

    Messages come in on the input's own thread and wait for the next block, where they're
    played from its start, as far apart as they came in (it can't know how late in the block
    they belong, so the first goes at its start). If no block has come for longer than two
    blocks' worth (and a tenth of a second), what's waiting is dropped: playback was stopped or
    glitched, and they'd come out all at once.

    It can play everything on one channel, and send a program on it each time the song jumps.

    Recording round a loop, what's played the first time round plays back on every later
    pass ("overdubbing"), at the place in the loop it was played, unless the recording keeps
    what's played as takes or replaces what's there.

    One input feeds a track through one of these at a time: each graph built for the song makes
    a new node for it, which carries on with the same one. Only the node playing it most
    recently takes messages (so a graph that's been left behind doesn't).

    Threads: receive() on the input's thread; process() on the audio thread; the rest on the
    main thread. receive() and process() take turns with a lock, held briefly.
*/
class LiveMidiInput
{
public:
    /** nowMs is the computer's clock in milliseconds (a counter that wraps). */
    explicit LiveMidiInput (uint32_t nowMs);

    /** The channel (1 to 16) every message is moved to, or 0 to leave them where they are. */
    void setChannel (int channel) noexcept      { channelToUse.store (channel); }
    int getChannel() const noexcept             { return channelToUse.load(); }

    /** The program (1 to 128) sent on that channel each time the song jumps, or 0 for none. */
    void setProgram (int program) noexcept      { programToUse.store (program); }

    /** The source the program changes it sends are marked with. */
    void setSource (uint32_t s) noexcept        { source.store (s); }

    /** Whether one of the tracks the input feeds is recording, so what's played round a loop
        can be played back on the passes after. */
    void setCanLoop (bool b) noexcept           { canLoop.store (b); }
    bool getCanLoop() const noexcept            { return canLoop.load(); }

    //==============================================================================
    /** Before a graph plays it: forgets what was played round the loop. */
    void prepare (double sampleRate, int blockSize);

    /** Where a message played while recording round a loop goes in the song (in seconds),
        and the loop, if it's looping. */
    struct Overdub
    {
        double time = 0.0;
        bool looping = false;
        double loopStart = 0.0, loopEnd = 0.0;
    };

    /** A message from the input, stamped with the time (in seconds) it came in, from whichever
        node it was handed to. Ignored unless that node played it last. Overdubbed if given
        where it goes. */
    void receive (const void* node, const uint8_t* data, size_t size, double time, uint32_t sourceID,
                  const Overdub* overdub = nullptr);

    /** One block of the song, as a node plays it. */
    struct Block
    {
        double start = 0.0, end = 0.0;  ///< where in the song, in seconds
        bool contiguous = true;         ///< carries straight on from the last
        bool playing = false;
        bool playRecorded = true;       ///< play back what was overdubbed (it isn't if the recording keeps takes or replaces)
        uint32_t nowMs = 0;
    };

    /** Adds what's come in, and what was overdubbed that falls in the block, to the block's
        MIDI (times in seconds from its start). The node playing it becomes the one that takes
        messages. */
    void process (const void* node, MidiBuffer& out, const Block&);

    /** Forgets what was overdubbed (when a recording's thrown away). */
    void discardRecordings();

    /** The node that played it most recently. */
    const void* activeNode() const noexcept     { return active.load (std::memory_order_acquire); }

    /** How many messages wait for a block, at most. */
    static constexpr size_t maxWaiting = 256;

private:
    std::atomic<int> channelToUse { 0 }, programToUse { 0 };
    std::atomic<uint32_t> source { 0 };
    std::atomic<bool> canLoop { true };
    std::atomic<const void*> active { nullptr };

    uint32_t maxExpectedMsPerBlock = 0;

    std::mutex incomingLock;
    MidiBuffer incoming;
    uint32_t lastReadTime = 0;

    std::mutex recordedLock;
    MidiBuffer recorded;
    size_t numRecordedToPlay = 0;   ///< those recorded before the loop last went round
    double lastPlayheadTime = 0.0;

    void addProgramChange (MidiBuffer&) const;
};

} // namespace elsewhere::engine
