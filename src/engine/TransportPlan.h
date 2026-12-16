// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "BeatClock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace elsewhere::engine::TransportPlan
{
/** The longest a song can be (seconds): where playing that isn't looped stops. */
inline constexpr double longestSong = 48.0 * 60.0 * 60.0;

/** What the plan reads of the song and its transport. Times in seconds. */
struct Song
{
    double position = 0.0;                  ///< the play head
    bool looping = false, punching = false;
    double loopStart = 0.0, loopEnd = 0.0;  ///< the brace: the loop, or where recording punches in and out
    double countInBeats = 0.0;              ///< beats counted in before recording (0: none)

    std::function<double (double)> toBeats; ///< a time's beat, by the song's tempo
    std::function<double (double)> toTime;  ///< a beat's time
};

/** Where playing (or recording) starts, and why it can't if it can't. */
struct Start
{
    std::string whyNot;                     ///< empty if it can start
    double position = 0.0;                  ///< where the play head goes
    double start = 0.0, end = longestSong;  ///< what plays (or where recording punches in, and on to)
    double preroll = 0.0;                   ///< where it starts from, before recording begins
    std::optional<std::pair<double, double>> click;   ///< when the count-in clicks, if it does
};

/** Starting to play: in a loop, from its top if the play head's outside it (or within a
    tenth of a second of its end). */
inline Start play (const Song& s)
{
    Start p;
    p.position = s.position;

    if (s.looping)
    {
        if (s.position < s.loopStart || s.position > s.loopEnd - 0.1)
            p.position = s.loopStart;

        p.start = s.loopStart;
        p.end = s.loopEnd;

        if (p.end < p.start + 0.01)
            p.whyNot = "The loop is too short to play: move its ends further apart.";
    }
    else
    {
        p.start = s.position;
        p.end = longestSong;
    }

    p.preroll = p.position;
    return p;
}

/** Starting to record from stopped: in a loop, from its top; punching in, from where the play
    head is unless it's past the punch-out (then a second before the punch-in); otherwise from
    the play head (or the very start, within 5 ms of it). A count-in runs up from half a beat
    more than its beats before that, its clicks from the first whole beat after it to half a
    beat before the last whole beat at the start. */
inline Start record (const Song& s)
{
    Start p;
    p.start = s.position;
    p.end = longestSong;

    if (s.looping)
    {
        if (s.loopEnd - s.loopStart < 2.0)
        {
            p.whyNot = "To record in a loop, it has to be longer than 2 seconds.";
            return p;
        }

        if (s.punching)
        {
            p.whyNot = "Recording can loop or punch in and out, but not both at once.";
            return p;
        }

        p.start = s.loopStart;
    }
    else if (s.punching)
    {
        if (s.loopEnd + 0.1 <= p.start)
            p.start = s.loopStart - 1.0;
    }
    else if (std::abs (p.start) < 0.005)
    {
        p.start = 0.0;
    }

    p.preroll = p.start;

    if (s.countInBeats > 0.0 && s.toBeats && s.toTime)
    {
        p.preroll = s.toTime (s.toBeats (p.start) - (s.countInBeats + 0.5));

        const auto clickStart = s.toTime (std::ceil (s.toBeats (p.preroll) + 0.5));
        const auto clickEnd = s.toTime (std::ceil (s.toBeats (p.start)) - 0.5);
        p.click = std::make_pair (clickStart, clickEnd);
    }

    p.position = p.preroll;
    return p;
}

/** Moving the play head: while playing in a loop, kept within the loop; otherwise kept from
    half a second before a count-in's beats before the start to the song's longest. */
inline double moveTo (const Song& s, bool playing, double requested)
{
    auto within = [] (double lo, double hi, double v) { return v < lo ? lo : (hi < v ? hi : v); };

    if (playing && s.looping)
        return within (s.loopStart, s.loopEnd, requested);

    const double earliest = (s.toTime ? s.toTime (-s.countInBeats) : 0.0) - 0.5;
    return within (earliest, longestSong, requested);
}

/** Where the play head goes when recording stops: back where it started if what was
    recorded is thrown away; in a loop, where it is in the loop; otherwise where the
    recording ended. */
inline double afterRecording (const Song& s, double startedAt, double stoppedAt, double loopedAt, bool discarded)
{
    if (discarded)
        return startedAt;

    return s.looping ? loopedAt : stoppedAt;
}

//==============================================================================
/** A time's sample on the play head: the nearest, halves away from zero. */
inline int64_t samplesAt (double seconds, double sampleRate)
{
    return static_cast<int64_t> (seconds * sampleRate + (seconds >= 0.0 ? 0.5 : -0.5));
}

/** How the play head's set up to start. */
struct PlayHeadSetUp
{
    struct Stretch
    {
        bool loop = false;
        int64_t start = 0, end = 0;     ///< samples

        bool operator== (const Stretch&) const = default;
    };

    std::vector<Stretch> stretches;     ///< what it plays, set in this order (the last one stands)
    std::optional<int64_t> rollIn;      ///< where it runs up into the loop from, recording in one
    bool playNow = false;               ///< set going over the last stretch at once (playing), or left for the go (recording)
    double position = 0.0;              ///< where it starts (seconds), as the next block does
};

/** Setting the play head up to play what start() planned: over its stretch (round it in a
    loop), at once, from where it planned. */
inline PlayHeadSetUp setUpToPlay (double start, double end, double position, bool looping, double sampleRate)
{
    PlayHeadSetUp u;
    u.stretches.push_back ({ looping, samplesAt (start, sampleRate), samplesAt (end, sampleRate) });
    u.playNow = true;
    u.position = position;
    return u;
}

/** Setting the play head up to record what record() planned, from its pre-roll: with a
    count-in, first looping from the start on (as the count-in's clicks are worked out from
    it); then in a loop, the loop (at least a millisecond long), run up into from the pre-roll;
    otherwise from the pre-roll to the end. */
inline PlayHeadSetUp setUpToRecord (const Song& s, double start, double end, double preroll, double sampleRate)
{
    PlayHeadSetUp u;

    if (s.countInBeats > 0.0)
        u.stretches.push_back ({ true, samplesAt (start, sampleRate), samplesAt (longestSong, sampleRate) });

    if (s.looping)
    {
        u.stretches.push_back ({ true, samplesAt (s.loopStart, sampleRate), samplesAt (std::max (s.loopEnd, s.loopStart + 0.001), sampleRate) });
        u.rollIn = samplesAt (preroll, sampleRate);
    }
    else
    {
        u.stretches.push_back ({ false, samplesAt (preroll, sampleRate), samplesAt (end, sampleRate) });
    }

    u.position = preroll;
    return u;
}

/** Where recording punches in, on the song's clock: `now` (where the clock is as the play
    head's set up, before the go) moved on to `punchInSeconds`, the samples and beats between
    them as the song's tempo has them, so launched clips and takes line up with the clock from
    its first block. Recording that starts while the song plays punches in where it is. */
inline SyncPoint punchIn (const Song& s, const SyncPoint& now, std::optional<double> punchInSeconds, double sampleRate)
{
    if (! punchInSeconds.has_value() || ! s.toBeats)
        return now;

    const double at = *punchInSeconds;
    SyncPoint p;
    p.referenceSample = now.referenceSample + samplesAt (at - now.time, sampleRate);
    p.monotonicBeat = now.monotonicBeat + (s.toBeats (at) - s.toBeats (now.time));
    p.unloopedTime = at;
    p.time = at;
    p.beat = s.toBeats (at);
    return p;
}
}
