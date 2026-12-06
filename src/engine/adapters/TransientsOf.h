// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Transients.h"

namespace elsewhere::engine
{
    /** The engine's finder of files' transients, for the whole app. */
    Transients::Finder& transientFinder();

    /** A file's transients, in seconds into the file, or nothing yet: found by the engine
        (when it's on) in the background the first time the file's asked about. */
    std::optional<std::vector<double>> transientsOf (te::Engine&, const juce::File&);

    /** A clip's file's transients (its own times, before it's warped or placed), or nothing yet:
        the engine's when it's on, Tracktion's otherwise. */
    std::optional<juce::Array<te::TimePosition>> transientsOf (te::AudioClipBase&);
}
