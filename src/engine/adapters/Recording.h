// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine::Recording
{
    /** Has the engine record audio inputs in place of Tracktion's input devices, when the engine
        is switched on: each take's audio is kept and written by `engine::Recorder`. Tracktion
        still decides when takes start and stop, and turns them into clips. */
    void install (te::Engine&);

    /** How many takes the engine has recorded since launch, and how many it's recording now. */
    int getNumTakesStarted();
    int getNumTakesRecording();
}
