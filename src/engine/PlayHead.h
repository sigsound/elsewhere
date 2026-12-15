// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>

namespace elsewhere::engine
{
/**
    Where a song is as it plays, in samples: the audio device's samples, counted on from when
    it started (the reference), turned into the song's (the timeline), playing or stopped,
    round a loop, rolling into a loop from before it (a count-in to a loop recording), or
    scrubbing a short stretch over and over while someone drags the play head.

    Each block the device plays, setReferenceSampleRange() says which of its samples the
    block is; where in the song they fall is worked out from the last place the play head
    was put (a sync point: this reference sample is this song sample) and whether it's
    playing. splitTimelineRange() turns a block into one stretch of the song, or two where it
    runs round the end of the loop.

    It keeps Tracktion's play head's rules exactly, so songs play where they always have; one
    thing is better: a loop (or scrub) of no length leaves the position where it is rather than
    dividing by nothing.

    Threads: any. The audio thread moves the reference on; the message thread plays, stops,
    jumps and loops; each reads the other's changes whole.
*/
class PlayHead
{
public:
    /** A stretch of samples, [start, end); never backwards (an end before the start is the
        start). */
    struct Range
    {
        int64_t start = 0, end = 0;

        constexpr Range() = default;
        constexpr Range (int64_t s, int64_t e) noexcept : start (s), end (std::max (s, e)) {}

        constexpr int64_t length() const noexcept               { return end - start; }
        constexpr int64_t clip (int64_t v) const noexcept       { return std::clamp (v, start, end); }
        constexpr bool operator== (const Range&) const = default;
    };

    /** A block's stretch of the song: one, or two where it runs round the end of the loop. */
    struct Split
    {
        Range first, second;
        bool isSplit = false;
    };

    //==============================================================================
    /** Puts the play head at a song sample (from where the device is now). */
    void setPosition (int64_t position)
    {
        if (position != getPosition())
            interacted();

        overridePosition (position);
    }

    /** Plays a stretch of the song, looping it if asked (and it's longer than 50 samples). */
    void play (Range toPlay, bool looped)
    {
        playRange.store (toPlay);
        looping = looped && toPlay.length() > 50;
        setPosition (toPlay.start);
        speed = 1;
    }

    /** Plays on from where it is. */
    void play()
    {
        setPosition (getPosition());
        speed = 1;
    }

    /** For rendering, with no device to follow: plays a stretch from its start, its first
        reference sample the device's zero, never looping. */
    void playSyncedToRange (Range toPlay)
    {
        play (toPlay, false);
        sync.store ({});
    }

    void stop()
    {
        const auto at = getPosition();
        speed = 0;
        setPosition (at);
    }

    /** Where it is: at the start of the device's last block. */
    int64_t getPosition() const                 { return toTimeline (reference.load().start); }
    int64_t getUnloopedPosition() const         { return toTimelineUnlooped (reference.load().start); }

    /** Puts it somewhere without it counting as someone moving it (a tempo change keeping
        its place). Kept inside the loop while looping. */
    void overridePosition (int64_t position)
    {
        if (looping && rollingIn)
            position = std::min (position, playRange.load().end);
        else if (looping)
            position = playRange.load().clip (position);

        sync.store ({ reference.load().start, position });
    }

    bool isPlaying() const noexcept             { return speed.load (std::memory_order_relaxed) != 0; }
    bool isStopped() const noexcept             { return ! isPlaying(); }
    bool isLooping() const noexcept             { return looping.load (std::memory_order_relaxed); }
    bool isRollingIntoLoop() const noexcept     { return rollingIn.load (std::memory_order_relaxed); }
    Range getLoopRange() const noexcept         { return playRange.load(); }

    /** Loops a stretch (or stops looping), staying where it is unless told not to. */
    void setLoopRange (bool loop, Range range, bool keepPosition = true)
    {
        if (looping != loop || (loop && range != getLoopRange()))
        {
            const auto was = getPosition();
            looping = loop;
            playRange.store (range);

            if (keepPosition)
                setPosition (was);
        }
    }

    /** Starts from before the loop and plays into it (a count-in to a loop recording), not
        wrapping until it's there. */
    void setRollInToLoop (int64_t position)
    {
        rollingIn = true;
        sync.store ({ reference.load().start, std::min (position, playRange.load().end) });
    }

    void setUserIsDragging (bool dragging)
    {
        interacted();
        userDragging = dragging;
    }

    bool isUserDragging() const noexcept        { return userDragging.load (std::memory_order_relaxed); }

    /** When someone last moved it. */
    std::chrono::steady_clock::time_point getLastUserInteractionTime() const     { return interactionTime.load(); }

    /** How long a stretch scrubbing plays over and over. */
    void setScrubbingBlockLength (int64_t numSamples) noexcept  { scrubLength = numSamples; }
    int64_t getScrubbingBlockLength() const noexcept            { return scrubLength.load (std::memory_order_relaxed); }

    //==============================================================================
    /** Where a device sample falls in the song. */
    int64_t toTimeline (int64_t referenceSample) const
    {
        const auto s = sync.load();

        if (userDragging)
        {
            const auto length = getScrubbingBlockLength();
            return length > 0 ? s.timeline + (referenceSample - s.reference) % length : s.timeline;
        }

        if (looping && ! rollingIn)
            return wrap (toTimelineUnlooped (referenceSample), playRange.load());

        return toTimelineUnlooped (referenceSample);
    }

    /** The same, as if there were no loop. */
    int64_t toTimelineUnlooped (int64_t referenceSample) const
    {
        const auto s = sync.load();
        return s.timeline + (referenceSample - s.reference) * speed.load (std::memory_order_relaxed);
    }

    /** A stretch of device samples as a stretch of the song, as if there were no loop. */
    Range toTimelineUnlooped (Range referenceRange) const
    {
        const auto s = sync.load();
        const auto rate = speed.load (std::memory_order_relaxed);
        return { s.timeline + (referenceRange.start - s.reference) * rate,
                 s.timeline + (referenceRange.end - s.reference) * rate };
    }

    /** A position wrapped into a loop (unchanged by a loop of no length). */
    static int64_t wrap (int64_t position, Range loop) noexcept
    {
        const auto length = loop.length();

        if (length <= 0)
            return position;

        auto offset = (position - loop.start) % length;
        return loop.start + (offset < 0 ? offset + length : offset);
    }

    /** The device samples of the block being played (audio thread), which moves it on. */
    void setReferenceSampleRange (Range range)
    {
        reference.store (range);

        if (rollingIn && getPosition() >= playRange.load().start)
            rollingIn = false;
    }

    Range getReferenceSampleRange() const       { return reference.load(); }

    /** Where it was last put, in the song. */
    int64_t getPlayoutSyncPosition() const      { return sync.load().timeline; }

    /** A block of device samples as the stretch (or two) of the song it plays. */
    Split splitTimelineRange (Range referenceRange) const
    {
        const auto unlooped = toTimelineUnlooped (referenceRange);
        auto s = unlooped.start, e = unlooped.end;

        auto round = [&] (Range loop) -> std::optional<Split>
        {
            s = wrap (s, loop);
            e = wrap (e, loop);

            if (s <= e)
                return {};

            if (s >= loop.end)      return Split { { loop.start, e }, {}, false };
            if (e <= loop.start)    return Split { { s, loop.end }, {}, false };
            return Split { { s, loop.end }, { loop.start, e }, true };
        };

        if (isUserDragging())
        {
            const auto from = getPlayoutSyncPosition();

            if (auto split = round ({ from, from + getScrubbingBlockLength() }))
                return *split;
        }

        if (isLooping() && ! isRollingIntoLoop())
            if (auto split = round (getLoopRange()))
                return *split;

        return { { s, e }, {}, false };
    }

private:
    /** A pair of samples written and read whole, by any number of threads. */
    class Pair
    {
    public:
        struct Value
        {
            int64_t reference = 0, timeline = 0;
        };

        Value load() const noexcept
        {
            for (;;)
            {
                const auto before = sequence.load (std::memory_order_acquire);

                if ((before & 1u) != 0)
                    continue;

                const Value v { a.load (std::memory_order_relaxed), b.load (std::memory_order_relaxed) };
                std::atomic_thread_fence (std::memory_order_acquire);

                if (sequence.load (std::memory_order_relaxed) == before)
                    return v;
            }
        }

        void store (Value v) noexcept
        {
            auto s = sequence.load (std::memory_order_relaxed);

            while ((s & 1u) != 0 || ! sequence.compare_exchange_weak (s, s + 1, std::memory_order_acquire))
                s = sequence.load (std::memory_order_relaxed);

            a.store (v.reference, std::memory_order_relaxed);
            b.store (v.timeline, std::memory_order_relaxed);
            sequence.store (s + 2, std::memory_order_release);
        }

    private:
        std::atomic<uint32_t> sequence { 0 };
        std::atomic<int64_t> a { 0 }, b { 0 };
    };

    /** A Range kept the same way. */
    class SharedRange
    {
    public:
        Range load() const noexcept                 { const auto v = pair.load(); return { v.reference, v.timeline }; }
        void store (Range r) noexcept               { pair.store ({ r.start, r.end }); }

    private:
        Pair pair;
    };

    // Where it was last put: this device sample was this song sample
    struct Sync
    {
        int64_t reference = 0, timeline = 0;
    };

    class SharedSync
    {
    public:
        Sync load() const noexcept                  { const auto v = pair.load(); return { v.reference, v.timeline }; }
        void store (Sync s) noexcept                { pair.store ({ s.reference, s.timeline }); }

    private:
        Pair pair;
    };

    SharedSync sync;
    SharedRange reference, playRange;
    std::atomic<int64_t> scrubLength { (int64_t) (0.08 * 44100.0) };
    std::atomic<int> speed { 0 };
    std::atomic<bool> looping { false }, userDragging { false }, rollingIn { false };
    std::atomic<std::chrono::steady_clock::time_point> interactionTime { std::chrono::steady_clock::now() };

    void interacted()      { interactionTime = std::chrono::steady_clock::now(); }
};

} // namespace elsewhere::engine
