// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../SongGraph.h"
#include "../TempoMap.h"

namespace elsewhere::engine
{
    /**
        The song in a Tracktion edit as the engine plays it, while Tracktion still holds songs:
        its tracks and folders, their MIDI and audio clips, devices, sends and returns, what's
        muted and soloed, and the song's output, sharing the devices themselves. An audio clip
        plays the file Tracktion would play for it (its own, or one Tracktion made for it).

        Returns false, with the reason, for a song with anything the engine doesn't play yet
        (audio that follows the tempo or is stretched while it plays, automation, modulation,
        hosted plug-ins and the like), which Tracktion plays instead.

        Main thread. A song's devices can only be played by one thing at a time, so a song made
        from an edit is played while that edit isn't.
    */
    bool songFromEdit (te::Edit&, Song&, TempoMap&, juce::String& whyNot);
}
