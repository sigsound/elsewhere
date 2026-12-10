// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioReader.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    A clip's sound stretched to follow the song's tempo (and its warp markers), or played
    faster, slower or transposed with its pitch kept: rendered once into a file the clip then
    plays from, as clips always have been.

    The clip is described as segments: each a stretch of the file played over a stretch of the
    clip, at its own ratio and transposition, with short crossfades where one hands over to the
    next. Each is stretched with Signalsmith Stretch (libs/signalsmith). The segments are
    worked out by the engine (StretchPlan.h), but for a warped clip's, which are still
    Tracktion's while it holds songs.
*/
namespace Stretch
{
    struct Segment
    {
        double startSeconds = 0.0, lengthSeconds = 0.0;     ///< where it plays, from the clip's start
        int64_t startSample = 0, lengthSamples = 0;         ///< what of the file it plays
        float ratio = 1.0f;                                 ///< how much longer it plays than it is
        float semitones = 0.0f;                             ///< how far it's transposed
        bool fadeIn = false, fadeOut = false;               ///< crossfades with its neighbours

        /** Plays on past its end into the rest of the file, rather than round to its start
            again. */
        bool followedBySilence = false;
    };

    struct Job
    {
        std::vector<Segment> segments;
        double crossfadeSeconds = 0.0;
        double lengthSeconds = 0.0;     ///< the clip's
        bool cheaper = false;           ///< the lighter of Signalsmith's two settings
    };

    /** Names what a job makes: the same for jobs that make the same sound, and different
        whenever anything that goes into it changes (however slightly), so a clip's file is
        made again exactly when it needs to be. */
    uint64_t keyOf (const Job&);

    /** Takes each block of the result (1024 samples, as many channels as the file has);
        returns false to stop. */
    using Writer = std::function<bool (const float* const* channels, int numChannels, int numSamples)>;

    /** Renders a job from a file, at the file's rate. Returns false if there was nothing to
        render, the writer stopped, or shouldStop() said to. `progress` (optional) goes from 0
        towards 1. */
    bool render (AudioReader& source, const Job&, const Writer&,
                 const std::function<bool()>& shouldStop = {}, std::atomic<float>* progress = nullptr);
}

} // namespace elsewhere::engine
