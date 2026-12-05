// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine
{
    /**
        Songs playing live, through the audio devices, on the engine.

        The engine keeps every song's time as it plays (the play head, looping, jumps), with
        Tracktion's transport telling it what to do, even when Tracktion plays the song.
        Tracktion still runs the devices, plays the master level meter and fade, and plays the tracks' inputs as it always has (what they
        monitor, an instrument played on them). The engine plays every track, with what its
        inputs bring in, and the song's own output chain and fader in real time, in their place,
        from a graph built when Tracktion builds its own and handed to the audio thread without
        it waiting; and the click, where Tracktion plays its own. Muting and soloing build a new
        graph while the song plays.

        Tracktion plays a song itself whenever the engine can't: anything songFromEdit()
        refuses, a track playing another track, a track sent to an output other than the main
        one, or with the engine switched off.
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

        /** How many threads help the audio thread play a song live, and how many of them the
            system agreed to run as real-time audio work, for tests. */
        std::pair<int, int> getWorkers (te::Edit&);

        /** How many blocks songs have played with the engine keeping time, for tests. */
        int64_t getNumTimedBlocks() noexcept;

        /** How many blocks the engine's click has played so far, for tests. */
        int64_t getNumClickBlocksPlayed() noexcept;
    }
}
