// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "BeatClock.h"

namespace elsewhere::engine
{
SyncRange BeatClock::advance (SampleRange reference, SampleRange timeline, int64_t unloopedEnd,
                              double sampleRate, const TempoMap& tempo) noexcept
{
    const auto startTime = (double) timeline.start / sampleRate;
    const auto endTime = (double) timeline.end / sampleRate;
    const auto startBeat = tempo.toBeats (startTime);
    const auto endBeat = tempo.toBeats (endTime);

    auto r = range.load();
    SyncRange next;
    next.start = r.end;
    next.start.time = startTime;
    next.start.beat = startBeat;
    next.end = { reference.end, r.end.monotonicBeat + (endBeat - startBeat), (double) unloopedEnd / sampleRate, endTime, endBeat };
    range.store (next);
    return next;
}

} // namespace elsewhere::engine
