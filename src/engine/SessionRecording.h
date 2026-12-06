// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Launcher.h"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    What's played from the Session while the song records, to be written into the
    Arrangement: each time a clip played, as a take, at the song beats it played.

    It's told now and then what each clip has played (its launch handle's runs, see
    Launcher::LaunchHandle::getRuns), whether the song's recording or not, so it knows
    which runs are new. Every run that plays while it's recording becomes a take, however
    short, as long as no more than LaunchHandle::maxFinished finish between looks: a clip
    launched and stopped, launched again as it plays, started again as it loops, and one
    already playing when recording starts (whose take begins before the record point, for
    whoever writes it to cut). A clip that goes while it's playing keeps what it played.

    Threads: main thread.
*/
class SessionRecording
{
public:
    using Beats = Launcher::Beats;
    using Runs = Launcher::LaunchHandle::Runs;

    struct Take
    {
        uint64_t clip = 0;
        Beats played;           ///< song beats, as if the song hadn't looped
    };

    /** Starts recording at a song beat. */
    void start (double recordStartBeat);

    /** Stops recording: what's still playing ends where it had got to when last looked at. */
    void stop();

    bool isRecording() const noexcept       { return recording; }
    double getStart() const noexcept        { return recordStart; }

    /** What a clip has played so far. Look at every clip each time round, then say it's done. */
    void look (uint64_t clip, const Runs&);

    /** Done looking at the clips: one not looked at this time round has gone, and what it was
        playing ends where it had got to. */
    void doneLooking();

    /** The takes finished since this was last asked, in the order they finished. */
    std::vector<Take> takeFinished();

private:
    struct Clip
    {
        uint64_t seen = 0;                          ///< the latest finished run it's been told of
        std::optional<Launcher::LaunchHandle::Run> playing;
        bool looked = false;
    };

    std::map<uint64_t, Clip> clips;
    std::vector<Take> finished;
    bool recording = false;
    double recordStart = 0.0;

    void keep (uint64_t clip, Beats played);
};

} // namespace elsewhere::engine
