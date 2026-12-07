// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "LiveMidiInput.h"

#include <algorithm>
#include <array>

namespace elsewhere::engine
{
namespace
{
    /** Hands a message on with its channel moved, if it has one and there's one to move it to. */
    template <typename Fn>
    void withChannel (const uint8_t* data, size_t size, int channel, Fn&& fn)
    {
        if (channel < 1 || channel > 16 || size == 0 || (data[0] & 0xf0) == 0xf0)
            return fn (data);

        // Channel messages are three bytes at most; anything longer is passed on as it is
        std::array<uint8_t, 3> moved {};

        if (size > moved.size())
            return fn (data);

        std::copy (data, data + size, moved.begin());
        moved[0] = (uint8_t) ((moved[0] & 0xf0) | (channel - 1));
        fn (moved.data());
    }
}

LiveMidiInput::LiveMidiInput (uint32_t nowMs) : lastReadTime (nowMs)
{
    incoming.reserve (maxWaiting, maxWaiting * 3);
}

void LiveMidiInput::prepare (double rate, int blockSize)
{
    {
        // (the last graph's node may still be playing it)
        const std::lock_guard<std::mutex> sl (incomingLock);
        maxExpectedMsPerBlock = (uint32_t) (((blockSize * 1000) / rate) * 2 + 100);
    }

    const std::lock_guard<std::mutex> sl (recordedLock);
    recorded.clear();
    numRecordedToPlay = 0;
}

void LiveMidiInput::receive (const void* node, const uint8_t* data, size_t size, double time, uint32_t sourceID,
                             const Overdub* overdub)
{
    if (active.load (std::memory_order_acquire) != node || data == nullptr || size == 0)
        return;

    const auto channel = channelToUse.load();

    {
        const std::lock_guard<std::mutex> sl (incomingLock);

        if (incoming.size() < maxWaiting)
            withChannel (data, size, channel, [&] (const uint8_t* d) { incoming.add (d, size, time, sourceID); });
    }

    if (overdub == nullptr)
        return;

    auto at = overdub->time;

    if (overdub->looping && at >= overdub->loopEnd)
        at = overdub->loopStart;

    const std::lock_guard<std::mutex> sl (recordedLock);
    withChannel (data, size, channel, [&] (const uint8_t* d) { recorded.add (d, size, at, sourceID); });
}

void LiveMidiInput::addProgramChange (MidiBuffer& out) const
{
    const auto channel = channelToUse.load();
    const auto program = programToUse.load();

    if (program > 0 && channel >= 1 && channel <= 16)
    {
        const uint8_t change[] = { (uint8_t) (0xc0 | (channel - 1)), (uint8_t) ((program - 1) & 0x7f) };
        out.add (change, 2, 0.0, source.load());
    }
}

void LiveMidiInput::process (const void* node, MidiBuffer& out, const Block& block)
{
    active.store (node, std::memory_order_release);

    if (! block.contiguous)
        addProgramChange (out);

    {
        const std::lock_guard<std::mutex> sl (incomingLock);

        // A long time since the last block means it was stopped or glitching: what's waiting
        // would all come out at once
        if (block.nowMs > lastReadTime + maxExpectedMsPerBlock)
            incoming.clear();

        lastReadTime = block.nowMs;

        if (! incoming.empty())
        {
            // From the block's start, as far apart as they came in
            const auto first = incoming[0].time;
            const auto length = std::max (0.0, block.end - block.start);

            for (auto m : incoming)
                out.add (m.data, m.size, std::clamp (m.time - first, 0.0, length), m.source);
        }

        incoming.clear();
    }

    const std::lock_guard<std::mutex> sl (recordedLock);

    // Back round the loop: everything recorded so far was played on an earlier pass
    if (lastPlayheadTime > block.start)
        numRecordedToPlay = recorded.size();

    lastPlayheadTime = block.start;

    if (block.playRecorded && numRecordedToPlay > 0 && block.playing)
    {
        // (no more than there are, should they have been thrown away since)
        for (size_t i = 0; i < std::min (numRecordedToPlay, recorded.size()); ++i)
        {
            auto m = recorded[i];

            if (m.time >= block.start && m.time < block.end)
                out.add (m.data, m.size, m.time - block.start, m.source);
        }
    }
}

void LiveMidiInput::discardRecordings()
{
    const std::lock_guard<std::mutex> sl (recordedLock);
    recorded.clear();
}

} // namespace elsewhere::engine
