// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine::RecordedMidiPlacement
{
    /** Has the engine put what a MIDI recording made into the song (`song::mergeRecorded`,
        `addRecordedTake` and the engine's clip edits), in place of Tracktion's input device,
        when the engine is switched on: merged into a MIDI clip it overlaps, a new clip
        (replacing what was there, if the input says to), or another take of a clip. Recordings
        into a Session clip slot, to note expression or quantised are still Tracktion's. */
    void install (te::Engine&);

    /** Leaves a song's recordings to Tracktion, for tests that put the same in twin songs. */
    void leaveToTracktion (te::Edit&, bool);

    /** How many recordings the engine has put in songs since launch. */
    int getNumPlaced();
}
