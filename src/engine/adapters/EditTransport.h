// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../SongTransport.h"

#include <cstdint>
#include <optional>

// Included from Common.h (through Playback.h), so it can't include it back
namespace tracktion::inline engine { class Edit; class Engine; }

namespace elsewhere::engine
{
    /** A song's transport (engine/SongTransport.h), made the first time it's asked for and
        kept for as long as the song is. What it tells to play the song is Tracktion's
        transport, until the engine plays the song from its own callback. Main thread. */
    SongTransport& transportOf (tracktion::Edit&);

    /** Stops every song playing (and recording, keeping what was recorded); and lets go of the
        audio devices if asked. Main thread. */
    void stopEverySong (tracktion::Engine&, bool letGoOfDevices);

    /** The song's transport if it has one and the song isn't going, without making one. */
    SongTransport* existingTransportOf (tracktion::Edit&);

    /** Where the play head's been heard, kept by the engine (written to the song as Tracktion's
        transport would copy it from its play head), if the song's connected and has a
        transport: given what Tracktion would have written, which it's compared with. True if
        the engine kept it. Main thread, as Tracktion's transport asks it. */
    bool keepHeardPosition (tracktion::Edit&, std::optional<double> tracktionWould);

    /** For tests: how many times the engine has kept it, how many of those it and Tracktion
        would have written the same, and how many one would have written where the other
        wouldn't; and whether the engine keeps it at all (true, unless a test has Tracktion's
        transport keep it, to compare). */
    /** Whether the song's playing and recording, as the engine's transport has it while the
        song's connected (Tracktion's otherwise); each read compared with Tracktion's. Main
        thread. */
    bool isPlayingNow (tracktion::Edit&);
    bool isRecordingNow (tracktion::Edit&);

    /** Where playing (or recording) last started, as the song's transport keeps it (Tracktion's
        transport's, for a song without one); each read compared with Tracktion's. Main thread. */
    double timeWhenStarted (tracktion::Edit&);

    /** For tests: how many times where it started has been read, and how many of those
        Tracktion's transport had otherwise. */
    std::pair<int64_t, int64_t> getStartReads() noexcept;

    struct HeardPositions { int64_t kept = 0, written = 0, valuesDiffer = 0, choicesDiffer = 0, aBlockApart = 0; };
    HeardPositions getHeardPositions() noexcept;
    void keepHeardPositions (bool) noexcept;
}
