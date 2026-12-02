// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceLayer.h"

namespace elsewhere::DeviceLayerTests
{
    /** --io-test <outDir>: the device layer's own tests (src/io/IoTests), then the engine on top
        of it: the device it runs on, device names and MIDI port IDs as JUCE's layer had them
        (so saved setups carry over), audio callbacks through the device manager, and MIDI in
        and out through the engine's devices over virtual ports. Returns the number of failures. */
    int run (te::Engine&, const juce::File& outDir);
}
