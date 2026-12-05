// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine
{
    /**
        Songs playing live, through the audio devices, on the engine.

        Tracktion still keeps time (the play head, looping, jumps), runs the devices and plays
        the click and the master level meter; the engine plays every track and the song's own
        output chain and fader in real time, in their place, from a graph built when Tracktion
        builds its own and handed to the audio thread without it waiting. Muting and soloing
        build a new graph while the song plays.

        Tracktion plays a song itself whenever the engine can't: anything songFromEdit()
        refuses, a track playing an input (monitoring, recording), a track sent to an output
        other than the main one, or with the engine switched off.
    */
    namespace LivePlayback
    {
        /** Lets the engine play songs live from now on. Once, at launch. */
        void install (te::Engine&);

        /** Whether the engine plays this song live as it is now (rather than Tracktion), and
            if it doesn't, why not. Main thread. */
        bool playsOnEngine (te::Edit&, juce::String* whyNot = nullptr);

        /** How many blocks the engine has played live so far, for tests. */
        int64_t getNumBlocksPlayed() noexcept;
    }
}
