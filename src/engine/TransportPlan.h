// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>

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
}
