// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Recorder.h"

#include <algorithm>
#include <cstdint>

namespace elsewhere::engine
{
//==============================================================================
/**
    The plan for a recording's takes, worked out from where the song is when it starts and
    how the input's set: what part of the song a take keeps (its punch), what it keeps of
    what comes in, what's muted under it, and how far what comes in is moved to line up.
    Plain arithmetic, any thread.
*/
namespace takePlan
{
    using Range = Recorder::Range;

    /** Where the song is as recording starts. */
    struct Song
    {
        double playStart = 0.0;     ///< where playing starts (before any run-up)
        double recordStart = 0.0;   ///< where recording's asked to start
        bool punching = false;      ///< recording between the loop markers only
        Range loop;                 ///< the loop markers
        bool looping = false;       ///< playing round the loop
        double playLoopStart = 0.0; ///< where the playing loop starts (moved back for a count-in)
        bool countIn = false;
        double songEnd = 0.0;       ///< the furthest a song can go
    };

    /** How long, at most, before the loop's start a punch can start recording. */
    inline constexpr double punchRunUp = 0.5;

    /** How long a punch goes on past its out, so a stop that's late keeps all of it. */
    inline constexpr double punchOverrun = 0.8;

    /** What part of the song a recording keeps. */
    inline Range punchOf (const Song& s) noexcept
    {
        Range r { s.recordStart, s.songEnd };

        auto withStart = [] (Range x, double v) { return Range { v, std::max (x.end, v) }; };
        auto withEnd   = [] (Range x, double v) { return Range { std::min (x.start, v), v }; };

        if (s.punching)
        {
            r = withStart (r, std::max (r.start, s.loop.start - punchRunUp));

            if (s.countIn && s.playLoopStart > s.loop.start)
                r = withStart (r, s.playLoopStart);

            // Starting very close to the punch out: recording carries on past it
            if (s.playStart < s.loop.end - punchRunUp)
                r = withEnd (r, s.loop.end);
        }
        else if (s.looping)
        {
            r = withStart (r, s.playLoopStart);
        }

        return r;
    }

    /** How the input's set, and what it's played through. */
    struct Input
    {
        double sampleRate = 44100.0;
        double adjustSeconds = 0.0;     ///< the input's own, and the device's, clamped to ±3 s
        int latencySamples = 0;         ///< the song's output latency (not for a track's own input)
        bool tracksOwn = false;         ///< another track played into this one
        float triggerDb = -50.0f;
    };

    /** The plan for one take. */
    struct Take
    {
        Range punch, mute, blocks;
        int adjustSamples = 0;
        double adjustSecondsAtStart = 0.0;
        bool punched = false;
        bool startsAtOnce = true;       ///< false: waits for the input to reach the trigger

        bool operator== (const Take&) const = default;
    };

    /** The input's adjustment and the device's, in seconds, as an input uses it. */
    inline double adjustSecondsOf (double inputMs, double deviceMs, bool tracksOwn) noexcept
    {
        return std::clamp (0.001 * (inputMs + (tracksOwn ? 0.0 : deviceMs)), -3.0, 3.0);
    }

    inline int toSamples (double seconds, double sampleRate) noexcept
    {
        return (int) static_cast<int64_t> (seconds * sampleRate + (seconds >= 0.0 ? 0.5 : -0.5));
    }

    inline Take takeOf (const Song& song, Range punch, const Input& in) noexcept
    {
        Take t;
        t.adjustSamples = toSamples (in.adjustSeconds, in.sampleRate);

        if (! in.tracksOwn)
            t.adjustSamples += in.latencySamples;

        t.adjustSecondsAtStart = t.adjustSamples / in.sampleRate;

        if (song.punching)
        {
            t.punched = true;
            auto muteStart = std::max (punch.start, song.loop.start);
            auto muteEnd = punch.end;

            if (punch.start < song.loop.end - punchRunUp)
            {
                punch.end = punch.end + punchOverrun;
                muteEnd = song.loop.end;
            }

            t.mute = { muteStart, muteEnd };
        }

        t.punch = punch;
        const auto blocksEnd = punch.end + in.adjustSeconds;
        t.blocks = { std::min (punch.start, blocksEnd), blocksEnd };
        t.startsAtOnce = in.triggerDb <= -50.0f;
        return t;
    }
}
}
