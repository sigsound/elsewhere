// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioReader.h"
#include "Launcher.h"
#include "TempoMap.h"

#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    An audio clip played in beats: its file's sound stretched as it plays, so the file's beats
    fall on the song's whatever the song's tempo (or, for a clip that doesn't follow the tempo,
    its file played at its own speed from wherever it starts; see Clip::followsTempo).

    The file has a tempo of its own (`Clip::fileTempo`). Each part of a block is a stretch of
    the song's beats; the clip plays the same stretch of the file's beats (from its offset,
    round its loop), which is that file's seconds (warped, if it has warp markers), stretched
    to fit the part's length. The
    file is resampled to the song's rate (a five-point Lagrange curve, see Lagrange.h), at the
    clip's level and pan, then stretched with Signalsmith Stretch (libs/signalsmith), which is
    primed with the sound just before wherever it starts so its first samples are already
    right. Where the song jumps, a read fails or it starts afresh partway through, it fades
    from where it was, so nothing clicks.

    What it's playing (the file, the stretcher and where they've got to) carries on from one
    of a song's graphs to the next while the clip hasn't changed (`Kept`).

    Threads: made and prepared on the main thread; process() on the audio thread.
*/
class BeatAudio
{
public:
    using Beats = Launcher::Beats;

    struct Level { float gain = 1.0f, pan = 0.0f; };

    struct Clip
    {
        /** The file, and which of its channels the clip plays, in order (one or two). */
        std::shared_ptr<AudioReader> reader;
        std::vector<int> channels;

        /** The file's own tempo: its beats to its seconds. */
        TempoMap fileTempo;

        /** Where it sits in the song, in beats: from 0 for ever, for a Session clip. */
        Beats range { 0.0, std::numeric_limits<double>::max() };

        /** The part of it that loops, in its own beats; empty for none. */
        Beats loop;

        /** Where in it its start is, in beats. */
        double offset = 0.0;

        /** The lighter of Signalsmith's two settings. */
        bool cheaper = false;

        /** Where it's warped: markers, each a place in the file's own seconds and where that
            place lands once warped, in order. Between two markers the file is stretched to fit;
            before the first and after the last it plays as it is. Empty (or one marker) for
            none. */
        struct WarpMarker { double source = 0.0, warped = 0.0; };
        std::vector<WarpMarker> warp;

        /** How far it's transposed as it plays, in semitones (its pitch kept wherever its
            tempo goes); 0 for not at all. */
        float semitones = 0.0f;

        /** Whether it follows the song's tempo. One that doesn't plays its file at its own
            speed from wherever it starts (where it sits, or where it's launched), however
            the song's tempo goes: `fileTempo` is then 60 BPM, so its offset and loop are in
            the file's seconds, `songTempo` times what it plays, and `speed` is how fast it
            plays the file (resampled, its pitch going with it, unless `keepsPitch`). */
        bool followsTempo = true;
        TempoMap songTempo;
        double speed = 1.0;
        bool keepsPitch = false;

        /** Its level, read each block: a gain (0 while it's muted) and a pan (-1 to 1, used
            by a stereo clip only). */
        std::function<Level()> level;

        /** What it plays, summed up: while this is the same, what it was playing carries on
            from one graph to the next. */
        uint64_t hash = 0;
    };

    struct State;

    /** What carries on from one of a song's graphs to the next: each channel's last sample
        (always), and while the clip hasn't changed, where it was launched and what it was
        playing. */
    struct Kept
    {
        std::shared_ptr<std::vector<float>> lastSamples;
        std::shared_ptr<double> dynamicOffset;
        std::shared_ptr<State> state;
        uint64_t hash = 0;
    };

    BeatAudio (Clip, std::shared_ptr<Kept>);
    ~BeatAudio();

    int getNumChannels() const noexcept     { return (int) clip.channels.size(); }

    /** Readies it to play at a rate, in blocks of up to so many samples: opens what it plays
        (unless it's carrying on), which primes the stretcher from the file's start. */
    void prepare (double sampleRate, int maxBlockSize);

    /** Moves where it sits later by this many beats (where it was launched). */
    void setDynamicOffset (double beats) noexcept;

    /** Plays part of a block into `channels` (as many as it has), which start silent. */
    struct Section
    {
        float* const* channels = nullptr;
        int numSamples = 0;
        Beats beats;                            ///< the part's song beats
        double startSeconds = 0.0, endSeconds = 0.0;
        bool contiguous = true;                 ///< carrying on from the part before
        bool firstOfLoop = false;               ///< starting to play: it doesn't fade in
        bool rendering = false;                 ///< part of an export: it doesn't fade in at first
    };

    void process (const Section&);

private:
    Clip clip;
    std::shared_ptr<Kept> kept;
    std::shared_ptr<State> state;
    std::shared_ptr<std::vector<float>> lastSamples;
    std::shared_ptr<double> dynamicOffset;
    bool isFirstBlock = false, justPrepared = false;
};

} // namespace elsewhere::engine
