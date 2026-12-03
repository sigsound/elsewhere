// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::EngineTests
{
    /**
        --engine-test <outDir> [--projects <dir>] [--device-baseline <file>]: the engine's own tests (src/engine/CoreTests),
        then the engine beside JUCE and Tracktion:

        - random trees written by both come out byte for byte the same, and each reads the
          other's the same;
        - every project file (one this test makes, and each .elsewhere, .tandem and
          .elsewherepreset under --projects) reads as the same tree JUCE reads, and writes back
          exactly as JUCE writes it;
        - a mirror of a live edit stays the same as the edit through tracks, clips, notes,
          devices, automation, tempo, markers, groups, returns, raw changes, and undoing and
          redoing all of them;
        - tempo maps (random ones, each project's, and the live edit's) give exactly the beats,
          seconds, bars, tempos and time signatures Tracktion's do;
        - every one of Elsewhere's devices, played through a set program, is fingerprinted into
          outDir/devices.txt; with --device-baseline (the devices.txt of another build) each has
          to match it bit for bit;
        - the engine's volume and pan, beside Tracktion's, through random settings, channel counts,
          folder levels and MIDI, matches it bit for bit.

        Files that don't match are written into outDir to compare. Returns the number of
        failures.
    */
    int run (te::Engine&, const juce::File& outDir, const juce::File& projectsDir, const juce::File& deviceBaseline = {});
}
