// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere::ClapTests
{
    /** Checks CLAP hosting with the installed Surge XT and Surge XT Effects: finding and scanning
        them (in the helper process), the plug-in menu, playing a note, an effect after it,
        automation, saving and reopening, and the editor; also that a broken .clap fails cleanly.
        Returns the number of failures. */
    int run (te::Engine&, const juce::File& outDir);
}
