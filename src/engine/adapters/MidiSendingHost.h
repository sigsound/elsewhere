// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine::MidiSendingHost
{
    /** Has the engine send what goes out of MIDI outputs (`engine/MidiSending.h`), in place of
        Tracktion's, when the engine is switched on: what the song plays to an output waits
        until it's due and goes out then, and each output keeps track of what it leaves
        sounding to let go of it as playback stops. */
    void install (te::Engine&);

    /** Leaves an output (by name) to Tracktion's own sending, for tests that play the two
        side by side. Only for outputs that haven't sent anything yet. */
    void leaveToTracktion (const juce::String& outputName, bool);

    /** Leaves the timing of what goes out to Tracktion's own for the songs' playback (and
        tests' dispatchers) made while it's set. */
    void leaveTimingToTracktion (bool);
}
