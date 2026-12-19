// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "ImportedFeatures.h"

namespace elsewhere::ImportedFeatures
{
    /** For the checks: whether the engine's upgrade (engine::upgrades::upgradeImportedFeatures)
        does just what the app's did on Tracktion's tree (until the comparisons become
        reference tests, 15h-7). */
    bool sameAsBefore (const juce::ValueTree& edit, juce::String& detail);

    /** For the checks: whether the engine's fix of key-following clips does just what the
        app's did on the created edit (until the comparisons become reference tests, 15h-7). */
    bool keysSameAsBefore (te::Engine&, const juce::ValueTree& edit, juce::String& detail);
}
