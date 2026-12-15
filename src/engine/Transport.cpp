// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Transport.h"

namespace elsewhere::engine
{
void Transport::setPosition (int64_t newPosition)
{
    if (newPosition != getPosition())
        userInteraction();

    overridePosition (newPosition);
}

void Transport::play (SampleRange range, bool looped)
{
    playRange.store (range);
    looping = looped && range.length() > 50;
    setPosition (range.start);
    speed = 1;
}

void Transport::play()
{
    setPosition (getPosition());
    speed = 1;
}

void Transport::playSyncedToRange (SampleRange range)
{
    play (range, false);
    syncPositions.store ({});
}

void Transport::stop()
{
    const auto t = getPosition();
    speed = 0;
    setPosition (t);
}

int64_t Transport::getPosition() const
{
    return referenceSamplePositionToTimelinePosition (referenceRange.load().start);
}

int64_t Transport::getUnloopedPosition() const
{
    return referenceSamplePositionToTimelinePositionUnlooped (referenceRange.load().start);
}

void Transport::overridePosition (int64_t newPosition)
{
    if (looping && rollInToLoop)
        newPosition = std::min (newPosition, playRange.load().end);
    else if (looping)
        newPosition = playRange.load().clip (newPosition);

    syncPositions.store ({ referenceRange.load().start, newPosition });
}

void Transport::setLoopRange (bool loop, SampleRange range, bool updatePosition)
{
    if (looping != loop || (loop && range != getLoopRange()))
    {
        const auto lastPosition = getPosition();
        looping = loop;
        playRange.store (range);

        if (updatePosition)
            setPosition (lastPosition);
    }
}

void Transport::setRollInToLoop (int64_t position)
{
    rollInToLoop = true;
    syncPositions.store ({ referenceRange.load().start, std::min (position, playRange.load().end) });
}

void Transport::setUserIsDragging (bool dragging)
{
    userInteraction();
    userDragging = dragging;
}

//==============================================================================
int64_t Transport::referenceSamplePositionToTimelinePosition (int64_t reference) const
{
    const auto sync = syncPositions.load();

    if (userDragging)
    {
        const auto length = getScrubbingBlockLength();
        return length > 0 ? sync.playout + ((reference - sync.reference) % length) : sync.playout;
    }

    if (looping && ! rollInToLoop)
        return linearPositionToLoopPosition (referenceSamplePositionToTimelinePositionUnlooped (reference), playRange.load());

    return referenceSamplePositionToTimelinePositionUnlooped (reference);
}

int64_t Transport::referenceSamplePositionToTimelinePositionUnlooped (int64_t reference) const
{
    const auto sync = syncPositions.load();
    return sync.playout + (reference - sync.reference) * speed;
}

SampleRange Transport::referenceSampleRangeToSourceRangeUnlooped (SampleRange reference) const
{
    const auto sync = syncPositions.load();
    return { sync.playout + (reference.start - sync.reference) * speed,
             sync.playout + (reference.end - sync.reference) * speed };
}

int64_t Transport::linearPositionToLoopPosition (int64_t position, SampleRange loop)
{
    if (loop.length() <= 0)     // a loop of no length leaves the position be
        return position;

    auto into = (position - loop.start) % loop.length();

    if (into < 0)
        into += loop.length();

    return loop.start + into;
}

void Transport::setReferenceSampleRange (SampleRange range)
{
    referenceRange.store (range);

    if (rollInToLoop && getPosition() >= playRange.load().start)
        rollInToLoop = false;
}

//==============================================================================
Transport::Split Transport::referenceSampleRangeToSplitTimelineRange (SampleRange reference) const
{
    const auto unlooped = referenceSampleRangeToSourceRangeUnlooped (reference);
    auto s = unlooped.start;
    auto e = unlooped.end;

    auto wrap = [&] (SampleRange loop, Split& split)
    {
        s = linearPositionToLoopPosition (s, loop);
        e = linearPositionToLoopPosition (e, loop);

        if (s <= e)
            return false;

        if (s >= loop.end)          split = { { loop.start, e }, {}, false };
        else if (e <= loop.start)   split = { { s, loop.end }, {}, false };
        else                        split = { { s, loop.end }, { loop.start, e }, true };

        return true;
    };

    Split split;

    if (isUserDragging())
    {
        const auto start = getPlayoutSyncPosition();

        if (wrap ({ start, start + getScrubbingBlockLength() }, split))
            return split;
    }

    if (isLooping() && ! isRollingIntoLoop())
        if (wrap (getLoopRange(), split))
            return split;

    return { { s, e }, {}, false };
}

} // namespace elsewhere::engine
