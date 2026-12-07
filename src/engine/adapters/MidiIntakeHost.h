// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine::MidiIntakeHost
{
    /** Has the engine take in what MIDI inputs bring in (`engine::MidiIntake`), in place of
        Tracktion's input devices, when the engine is switched on: an input on the computer's
        notes tidied and held to its shortest length, and every input's messages filtered by
        channel and note, stamped and given full velocity, as each input is set to. What's
        taken in then goes where Tracktion sends it, as before. */
    void install (te::Engine&);

    /** Leaves an input (by name) to Tracktion's own intake, for tests that play the two side
        by side. Only for inputs that haven't brought anything in yet. */
    void leaveToTracktion (const juce::String& inputName, bool);
}
