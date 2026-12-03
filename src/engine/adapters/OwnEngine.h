// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine
{
    /** Whether the finished pieces of Elsewhere's own engine play, rather than Tracktion's. False
        when built with ELSEWHERE_OWN_ENGINE off, launched with --tracktion-engine, or with
        ELSEWHERE_TRACKTION_ENGINE set. Decided at launch. */
    bool isOwn();

    /** For tests that compare the two: which one plays what's made or opened from now on. */
    void setOwn (bool);

    /** "Elsewhere" or "Tracktion", for logs and tests. */
    juce::String describe();
}
