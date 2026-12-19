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
    /** Whether a clip plays audio (a file, another song, or clips it holds). */
    inline bool playsAudio (const engine::Node& clip)
    {
        using Kind = engine::song::Clip::Kind;
        Kind kind;
        return engine::song::Clip::kindOf (clip, kind) && (kind == Kind::audio || kind == Kind::edit || kind == Kind::container);
    }

    /** One of the song's audio clips' transients in the song's seconds, by id, or nothing yet
        if they're still being found. Clips that follow the tempo (auto-tempo) aren't
        supported: their audio doesn't map simply. */
    inline std::optional<std::vector<double>> getTimes (engine::OpenSong& song, uint64_t id)
    {
        auto* node = song.clip (id);

        if (node == nullptr || ! playsAudio (*node))
            return std::vector<double>();

        const engine::song::AudioClip clip { *node };

        if (clip.autoTempo())
            return std::vector<double>();

        const auto found = engine::transientsOf (song, id);
        const bool warps = engine::song::warps (*node);
        const auto markers = warps ? engine::song::warpMarkersOf (*node) : std::vector<engine::song::WarpMarker>();

        if (! found)
            return {};

        const auto start = clip.startSeconds(), end = clip.endSeconds(), offset = clip.offsetSeconds();
        const auto speed = clip.speed() > 0.0 ? clip.speed() : 1.0;
        std::vector<double> times;

        for (auto t : *found)
        {
            const auto local = warps ? engine::song::warpedOf (markers, t) : t;
            const auto songTime = start + local / speed - offset;

            if (songTime >= start && songTime < end)
                times.push_back (songTime);
        }

        return times;
    }

    /** Finds the next transient on one of the song's tracks after `from` (or before it, going
        back). Returns nothing while detection is still running on a clip it needs. */
    inline std::optional<std::optional<double>> find (engine::OpenSong& song, uint64_t track, double from, bool forwards)
    {
        const auto tolerance = 0.002;
        std::optional<double> best;
        auto* t = song.track (track);

        if (t == nullptr)
            return best;

        for (size_t i = 0; i < t->numChildren(); ++i)
        {
            auto& c = t->child (i);

            if (! engine::song::Clip::isClip (c) || ! playsAudio (c))
                continue;

            const engine::song::Clip clip { c };

            // Only clips that could hold the answer
            if (forwards ? clip.endSeconds() <= from : clip.startSeconds() >= from)
                continue;

            auto times = getTimes (song, clip.id());

            if (! times)
                return std::optional<std::optional<double>>();   // still detecting

            for (auto x : *times)
            {
                if (forwards && x > from + tolerance && (! best || x < *best))
                    best = x;
                else if (! forwards && x < from - tolerance && (! best || x > *best))
                    best = x;
            }
        }

        return best;
    }

    /** Moves the playhead. Returns false if detection is still running (try again shortly). */
    inline bool moveToNext (EditViewState& evs, bool forwards)
    {
        const auto track = evs.focusedTrackId();

        if (track == 0)
            return true;

        Playback transport (evs.song());
        auto result = find (evs.song(), track, transport.getPosition(), forwards);

        if (! result)
            return false;

        if (*result)
            transport.setPosition (**result);

        return true;
    }
}

} // namespace elsewhere
