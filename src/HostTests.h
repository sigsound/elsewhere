// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere::HostTests
{
    /** Checks hosting one plug-in format ("CLAP", "VST3" or "AudioUnit") with the installed Surge XT
        and Surge XT Effects: finding and scanning them (in the helper process), the plug-in menu,
        playing a note, an effect after it, automation, saving and reopening, and the editor; also
        that a broken plug-in fails cleanly. For VST3 and Audio Units it also checks that Elsewhere's
        host and JUCE's describe the plug-in the same way, list its parameters in the same order, and
        open each other's saved state. Returns the number of failures. */
    int run (te::Engine&, const juce::File& outDir, const juce::String& formatName);
}
