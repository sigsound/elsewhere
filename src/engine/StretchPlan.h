// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Stretch.h"
#include "TempoMap.h"

#include <utility>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Works out what of a clip's file is stretched over what of the clip (Stretch's segments),
    for the file a stretched clip plays from.

    A clip that follows the tempo is cut at each of its file's beats (or the beat points it
    carries), and each beat is stretched over the same beat of the song, so the file keeps
    time through any tempo change; looped, its loop repeats beat by beat to the clip's end. A
    clip that doesn't follow the tempo plays at its speed: one segment, or one a pass of its
    loop. A clip that follows the song's key is transposed from its own key to the song's,
    the nearest way, and cut where the song's key changes. Neighbouring segments overlap by a
    short crossfade.
*/
namespace StretchPlan
{
    struct Clip
    {
        // Its file
        double sampleRate = 0.0;
        int64_t fileLength = 0;                 ///< in samples

        // What the file says of itself
        int64_t inMarker = 0, outMarker = -1;   ///< in samples; -1 is the end
        double numBeats = 0.0;
        std::vector<int64_t> beatPoints;        ///< where its beats are, if it says
        int rootNote = -1;

        // Where it is in the song, in seconds
        double start = 0.0, length = 0.0, offset = 0.0;
        double speedRatio = 1.0;
        bool looping = false;
        double loopStart = 0.0, loopLength = 0.0;

        // Following the tempo, in the song's beats
        bool followsTempo = false;
        double startBeat = 0.0, lengthBeats = 0.0, offsetBeats = 0.0, loopStartBeats = 0.0, loopLengthBeats = 0.0;

        // Its pitch
        bool followsKey = false;
        int transpose = 0;                      ///< semitones, on top of following the key
        float pitchChange = 0.0f;               ///< semitones, when it doesn't follow the key

        double crossfadeSeconds = 0.012;
    };

    /** The song's key from each time on (in seconds, in order; the first from the start), as a
        MIDI note. */
    using Keys = std::vector<std::pair<double, int>>;

    /** The segments, their times from the first one's start. */
    std::vector<Stretch::Segment> segmentsFor (const Clip&, const TempoMap&, const Keys&);
}

} // namespace elsewhere::engine
