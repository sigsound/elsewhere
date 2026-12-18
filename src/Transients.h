// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "engine/adapters/TransientsOf.h"

namespace elsewhere
{
//==============================================================================
/**
    Tab to transient: moves the playhead to the next (or previous) hit in the focused track's
    audio, using the engine's transient detection (engine::Transients, which runs in the
    background the first time a file is asked about).
*/
namespace Transients
{
    /** A clip's transients in the song's seconds, or nothing yet if they're still being found.
        Clips that follow the tempo (auto-tempo) aren't supported: their audio doesn't map simply. */
    inline std::optional<std::vector<double>> getTimes (te::AudioClipBase& clip)
    {
        if (clip.getAutoTempo())
            return std::vector<double>();

        const auto found = engine::transientsOf (clip);
        auto* node = engine::nodeOf (clip);
        const bool warps = node != nullptr && engine::song::warps (*node);
        const auto markers = warps ? engine::song::warpMarkersOf (*node) : std::vector<engine::song::WarpMarker>();

        if (! found)
            return {};

        const auto& sourceTimes = *found;

        const auto pos = clip.getPosition();
        const auto start = pos.getStart().inSeconds(), end = pos.getEnd().inSeconds(), offset = pos.getOffset().inSeconds();
        const auto speed = clip.getSpeedRatio() > 0.0 ? clip.getSpeedRatio() : 1.0;
        std::vector<double> times;

        for (auto t : sourceTimes)
        {
            const auto local = warps ? engine::song::warpedOf (markers, t) : t;
            const auto songTime = start + local / speed - offset;

            if (songTime >= start && songTime < end)
                times.push_back (songTime);
        }

        return times;
    }

    /** Finds the next transient on the track after `from` (or before it, going back). Returns
        nothing while detection is still running on a clip it needs. */
    inline std::optional<std::optional<double>> find (te::ClipTrack& track, double from, bool forwards)
    {
        const auto tolerance = 0.002;
        std::optional<double> best;

        for (auto c : track.getClips())
        {
            auto ac = dynamic_cast<te::AudioClipBase*> (c);

            if (ac == nullptr)
                continue;

            const auto pos = ac->getPosition();

            // Only clips that could hold the answer
            if (forwards ? pos.getEnd().inSeconds() <= from : pos.getStart().inSeconds() >= from)
                continue;

            auto times = getTimes (*ac);

            if (! times)
                return std::optional<std::optional<double>>();   // still detecting

            for (auto t : *times)
            {
                if (forwards && t > from + tolerance && (! best || t < *best))
                    best = t;
                else if (! forwards && t < from - tolerance && (! best || t > *best))
                    best = t;
            }
        }

        return best;
    }

    /** Moves the playhead. Returns false if detection is still running (try again shortly). */
    inline bool moveToNext (EditViewState& evs, bool forwards)
    {
        auto track = dynamic_cast<te::ClipTrack*> (evs.focusedTracktionTrack());

        if (track == nullptr)
            return true;

        Playback transport (evs.edit);
        auto result = find (*track, transport.getPosition(), forwards);

        if (! result)
            return false;

        if (*result)
            transport.setPosition (**result);

        return true;
    }
}

} // namespace elsewhere
