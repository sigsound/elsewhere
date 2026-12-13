// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere::PerfTest
{
    /** Plays a project the way an audio interface would, without opening one: its own engine,
        driven one buffer at a time from a real-time thread, paced like a device. Reports how long
        each audio callback took against its deadline, for each number of audio threads, played
        by Tracktion and then by Elsewhere's engine (or only one, with --tracktion-engine or
        --own-engine).

        --perf-test <project.elsewhere> <outDir> [bufferSize] [seconds]
        --perf-test generated:<tracks> <outDir> [bufferSize] [seconds] makes a song to measure
        with (that many tracks of chords into a synth and an echo), the same every time.
        Use it on a copy of a project: it loads it as a normal project does. */
    int run (const juce::StringArray& args);

    /** The engine's benchmark: a set of songs made the same every time (instruments, a mix
        with submixes, sends and a return, and audio tracks from a file), each played live at
        several buffer sizes and numbers of threads and rendered to a file, on Tracktion and on
        Elsewhere's engine. Writes benchmark.tsv (every measurement, kept to compare with) and
        benchmark.md (a summary) to the folder.

        --benchmark <outDir> [--quick] [--against <earlier benchmark.tsv>]

        With --against, the engine's times are set beside that run's, and the run returns 2
        if any is more than 15% slower. */
    int benchmark (const juce::StringArray& args);

    /** Checks a real song on both engines: what's in it and whether Elsewhere's engine plays it,
        the whole song rendered on each and the two compared (lined up, then the difference second
        by second), and how long its audio callbacks take live. Writes song-check.md and both
        renders to the folder. Use it on a copy: it loads the song as a normal project does.

        --song-check <song> <outDir> [--render-seconds <s>] [--renders <n>] [--live-seconds <s> | --no-live] */
    int songCheck (const juce::StringArray& args);
}
