// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "OldEffects.h"

namespace elsewhere::OldEffects
{
    /** For the checks: whether the engine's upgrade does just what the app's did on Tracktion's
        tree, which it replaces (until the comparisons become reference tests, 15h-7). */
    bool sameAsBefore (const juce::ValueTree&, juce::String& detail);
}
