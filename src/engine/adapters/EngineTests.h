// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::EngineTests
{
    /**
        --engine-test <outDir> [--projects <dir>]: the engine's own tests (src/engine/CoreTests),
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
          seconds, bars, tempos and time signatures Tracktion's do.

        Files that don't match are written into outDir to compare. Returns the number of
        failures.
    */
    int run (te::Engine&, const juce::File& outDir, const juce::File& projectsDir);
}
