// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Transport.h"

#include <chrono>

namespace elsewhere::engine
{
/**
    Where a block (or a piece of one) plays in the song, read from the engine's transport:
    the device's samples it covers, the song's samples and seconds it plays, and whether the
    play head jumped before it or it starts or ends a pass round the loop.

    update() with `continuity` moves on from the last piece (whether the play head jumped,
    and the loop's ends); without, it only says where a range plays. Audio thread.
*/
struct BlockState
{
    double sampleRate = 44100.0;
    SampleRange reference, timeline;        ///< the device's samples, and the song's
    double startSeconds = 0.0, endSeconds = 0.0;
    bool jumped = false, firstOfLoop = false, lastOfLoop = false;

    void update (Transport& t, double rate, SampleRange ref, bool continuity)
    {
        t.setReferenceSampleRange (ref);

        if (continuity)
            moveOn (t, ref);

        sampleRate = rate;
        reference = ref;
        timeline = t.referenceSampleRangeToSplitTimelineRange (ref).first;
        startSeconds = (double) timeline.start / rate;
        endSeconds = (double) timeline.end / rate;
    }

private:
    std::chrono::system_clock::time_point lastInteraction {};
    bool running = false;

    void moveOn (const Transport& t, SampleRange ref)
    {
        const bool playingNow = t.isPlaying();
        bool moved = false;

        // Someone moved the play head, or it's just started
        if (lastInteraction != t.getLastUserInteractionTime())
        {
            lastInteraction = t.getLastUserInteractionTime();
            moved = true;
        }

        if (playingNow != running)
        {
            running = playingNow;
            moved = moved || running;
        }

        jumped = moved;

        if (t.isLooping())
        {
            const auto loop = t.getLoopRange();
            const auto from = t.referenceSamplePositionToTimelinePosition (ref.start);
            const auto to = t.referenceSamplePositionToTimelinePosition (ref.end - 1) + 1;   // (its last sample, not wrapped round)

            firstOfLoop = ! t.isRollingIntoLoop() && from == loop.start;
            lastOfLoop = to == loop.end;
        }
        else
        {
            firstOfLoop = lastOfLoop = false;
        }
    }
};
}
