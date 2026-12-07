// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine
{
    /**
        A MIDI input (one on the computer, or a virtual one like the phone's) playing live into
        a track, through the engine's LiveMidiInput, where Tracktion's graph would play it.

        It takes the messages Tracktion's input hands its listeners, and plays them as
        Tracktion's own node for the input does: moved to the input's channel, a program sent
        when the song jumps, and what's played recording round a loop played back on the passes
        after, quantised as the input says. A new graph's node for the same input and track
        carries on from the last one.

        Main thread, apart from playing.
    */
    std::unique_ptr<tracktion::graph::Node> makeLiveMidiInputNode (te::InputDeviceInstance&, te::MidiInputDevice&,
                                                                   tracktion::graph::PlayHeadState&, te::EditItemID target);

    /** Whether a node made for one of a track's live inputs is Tracktion's for a MIDI input
        that makeLiveMidiInputNode() plays in its place. */
    bool isTracktionLiveMidiInputNode (tracktion::graph::Node&);
}
