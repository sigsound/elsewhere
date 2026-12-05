// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace elsewhere::engine
{
//==============================================================================
/** A stretch of samples, the end excluded. */
struct SampleRange
{
    int64_t start = 0, end = 0;

    int64_t length() const noexcept                         { return end - start; }
    bool contains (int64_t s) const noexcept                { return s >= start && s < end; }
    int64_t clip (int64_t s) const noexcept                 { return std::clamp (s, start, std::max (start, end)); }

    bool operator== (const SampleRange&) const noexcept = default;
};

//==============================================================================
/**
    A small value that one thread writes now and then and others read at any time, without
    locking the readers out: a reader that catches a write half done reads again.
*/
template <typename T>
class SeqLocked
{
public:
    static_assert (std::is_trivially_copyable_v<T>);

    SeqLocked() noexcept                    { store (T {}); }
    explicit SeqLocked (T t) noexcept       { store (t); }

    T load() const noexcept
    {
        for (;;)
        {
            const auto before = sequence.load (std::memory_order_acquire);

            if ((before & 1) == 0)
            {
                std::array<uint64_t, numWords> copy;

                for (size_t i = 0; i < numWords; ++i)
                    copy[i] = words[i].load (std::memory_order_relaxed);

                std::atomic_thread_fence (std::memory_order_acquire);

                if (sequence.load (std::memory_order_relaxed) == before)
                {
                    T t;
                    std::memcpy (&t, copy.data(), sizeof (T));
                    return t;
                }
            }
        }
    }

    /** Writers take turns; a reader is never held up. */
    void store (T t) noexcept
    {
        while (writing.test_and_set (std::memory_order_acquire)) {}

        std::array<uint64_t, numWords> copy {};
        std::memcpy (copy.data(), &t, sizeof (T));

        const auto s = sequence.load (std::memory_order_relaxed);
        sequence.store (s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);

        for (size_t i = 0; i < numWords; ++i)
            words[i].store (copy[i], std::memory_order_relaxed);

        sequence.store (s + 2, std::memory_order_release);
        writing.clear (std::memory_order_release);
    }

private:
    static constexpr size_t numWords = (sizeof (T) + sizeof (uint64_t) - 1) / sizeof (uint64_t);

    std::array<std::atomic<uint64_t>, numWords> words {};
    std::atomic<uint64_t> sequence { 0 };
    std::atomic_flag writing = ATOMIC_FLAG_INIT;
};

//==============================================================================
/**
    Keeps the song's time: where in the song (in samples) each block the audio device asks
    for plays, from the count of samples the device has played so far (the reference). It
    plays and stops, loops a range (rolling into the loop from before it, for a count-in),
    jumps when it's moved, and while the play head is dragged plays the same short stretch
    over and over from where it is. It works to the sample the way songs have always played.

    Threads: any thread may move it; the audio thread sets the reference range each block
    and turns it into the song's time.
*/
class Transport
{
public:
    Transport() noexcept = default;

    //==============================================================================
    /** Moves the play head (a jump, as far as what's playing is concerned). */
    void setPosition (int64_t);

    /** Plays a range, looping it if asked (and if it's longer than 50 samples). */
    void play (SampleRange, bool looped);

    /** Plays on from where it is. */
    void play();

    /** Plays a range once, from where another song's play head is. */
    void playSyncedToRange (SampleRange);

    void stop();

    /** Where it is now, round the loop. */
    int64_t getPosition() const;

    /** Where it is now, as if it hadn't looped. */
    int64_t getUnloopedPosition() const;

    /** Moves the play head without counting as someone moving it. */
    void overridePosition (int64_t);

    bool isPlaying() const noexcept         { return speed.load (std::memory_order_relaxed) != 0; }
    bool isStopped() const noexcept         { return speed.load (std::memory_order_relaxed) == 0; }
    bool isLooping() const noexcept         { return looping.load (std::memory_order_relaxed); }

    /** Whether it's playing up to the loop from before it, not round it yet. */
    bool isRollingIntoLoop() const noexcept { return rollInToLoop.load (std::memory_order_relaxed); }

    /** The loop, or the range it was last told to play. */
    SampleRange getLoopRange() const noexcept { return playRange.load(); }

    /** Turns looping on or off, or moves the loop, keeping where it is if asked. */
    void setLoopRange (bool loop, SampleRange, bool updatePosition = true);

    /** Plays up to the loop from this position before going round it. */
    void setRollInToLoop (int64_t position);

    //==============================================================================
    void setUserIsDragging (bool);
    bool isUserDragging() const noexcept    { return userDragging.load (std::memory_order_relaxed); }

    /** When someone last moved or dragged the play head. */
    std::chrono::system_clock::time_point getLastUserInteractionTime() const { return userInteractionTime.load(); }

    /** How long a stretch plays over and over while the play head's dragged. */
    void setScrubbingBlockLength (int64_t numSamples)   { scrubbingBlockLength = numSamples; }
    int64_t getScrubbingBlockLength() const noexcept    { return scrubbingBlockLength.load (std::memory_order_relaxed); }

    //==============================================================================
    /** Where in the song a sample the device plays falls. */
    int64_t referenceSamplePositionToTimelinePosition (int64_t) const;

    /** The same, as if it hadn't looped. */
    int64_t referenceSamplePositionToTimelinePositionUnlooped (int64_t) const;

    /** A range of the device's samples as a range of the song, as if it hadn't looped. */
    SampleRange referenceSampleRangeToSourceRangeUnlooped (SampleRange) const;

    /** A position wrapped round a loop. */
    static int64_t linearPositionToLoopPosition (int64_t position, SampleRange loop);

    /** The device's samples for the block about to play (audio thread). */
    void setReferenceSampleRange (SampleRange);
    SampleRange getReferenceSampleRange() const     { return referenceRange.load(); }

    /** Where in the song it was last moved to. */
    int64_t getPlayoutSyncPosition() const          { return syncPositions.load().playout; }

    //==============================================================================
    /** A block of the song, in two parts where it goes round the end of the loop. */
    struct Split
    {
        SampleRange first, second;
        bool isSplit = false;
    };

    /** Where in the song a block of the device's samples plays. */
    Split referenceSampleRangeToSplitTimelineRange (SampleRange) const;

private:
    struct SyncPositions
    {
        int64_t reference = 0, playout = 0;
    };

    SeqLocked<SyncPositions> syncPositions;
    SeqLocked<SampleRange> referenceRange, playRange;
    std::atomic<int64_t> scrubbingBlockLength { static_cast<int64_t> (0.08 * 44100.0) };

    std::atomic<int> speed { 0 };
    std::atomic<bool> looping { false }, userDragging { false }, rollInToLoop { false };
    std::atomic<std::chrono::system_clock::time_point> userInteractionTime { std::chrono::system_clock::now() };

    void userInteraction()      { userInteractionTime = std::chrono::system_clock::now(); }
};

} // namespace elsewhere::engine
