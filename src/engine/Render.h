// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SongGraph.h"
#include "TempoMap.h"

#include <functional>
#include <string>

namespace elsewhere::engine
{
//==============================================================================
/**
    Plays a song's graph offline, as fast as it can, for an export or a bounce.

    The song plays from a little before the start (about half a second, stopped for the first
    half of that and playing for the second), so everything has settled by the time the first
    sample is kept. Whatever the graph's output is late by is played on past the end and cut
    from the start, so the result lines up with the song. With a tail, it carries on past
    the end until it's gone quiet (below -70 dB) or the tail's over.

    One habit is kept from how exports have always come out: in the block where the output's
    lateness is cut, what's kept starts at the block's start, so that block loses its last few
    samples rather than its first. It goes once exports play through the engine.

    Blocks are cut where the tempo changes (where the song's last change in tempo, time
    signature or key falls in one, at least 128 samples in), as playing always has.
*/
namespace Render
{
    struct Options
    {
        double sampleRate = 48000.0;
        int blockSize = 512;
        double startSeconds = 0.0, endSeconds = 0.0;
        double tailSeconds = 0.0;
        int numChannels = 2;
    };

    /** Takes each piece of the result, in order; returns false to stop. */
    using Writer = std::function<bool (const float* const* channels, int numChannels, int numSamples)>;

    /** Renders a song. Prepares everything in it for the render first. Returns false, with
        the reason in `error`, if the song can't be played or the writer stopped it. */
    bool render (const Song&, const TempoMap&, const Options&, const Writer&, std::string& error);
}

} // namespace elsewhere::engine
