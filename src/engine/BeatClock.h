// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "TempoMap.h"
#include "Transport.h"

namespace elsewhere::engine
{
//==============================================================================
/** A moment of a song as it plays: which of the device's samples, how many beats since it
    started playing (counting on through jumps and round loops), and where it is in the song,
    in time (as if it hadn't looped, and round the loop) and in beats. */
struct SyncPoint
{
    int64_t referenceSample = 0;
    double monotonicBeat = 0.0;
    double unloopedTime = 0.0, time = 0.0, beat = 0.0;

    bool operator== (const SyncPoint&) const noexcept = default;
};

/** Where a block of a song started and ended. */
struct SyncRange
{
    SyncPoint start, end;

    bool operator== (const SyncRange&) const noexcept = default;
};

//==============================================================================
/**
    A song's clock as it plays: each piece of a block (never round the end of the loop) moves
    it on, from where the play head puts it in the song and the song's tempo map. Launching,
    the Session and everything that needs to know where the song is in beats go by it.

    The count of beats since it started playing goes on by the beats each piece covers, so a
    jump or going round the loop doesn't move it back, and it stands still while the song's
    stopped.

    Threads: advance() on the audio thread; getSyncRange() and getSyncPoint() from any.
*/
class BeatClock
{
public:
    /** A piece of a block played: the device's samples, where they fall in the song (empty
        while it's stopped), and where its end falls as if the song hadn't looped. */
    SyncRange advance (SampleRange reference, SampleRange timeline, int64_t unloopedEnd,
                       double sampleRate, const TempoMap&) noexcept;

    /** Where the last block started and ended. */
    SyncRange getSyncRange() const noexcept     { return range.load(); }

    /** Where the song is now: the end of the last block. */
    SyncPoint getSyncPoint() const noexcept     { return range.load().end; }

    /** Starts counting beats from nothing again. */
    void reset() noexcept                       { range.store ({}); }

    /** Carries on from where another clock was. */
    void continueFrom (SyncPoint p) noexcept    { range.store ({ p, p }); }

private:
    SeqLocked<SyncRange> range;
};

} // namespace elsewhere::engine
