// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Launcher.h"

namespace elsewhere::engine { class OpenSong; }

namespace elsewhere::engine::Launching
{
    /** Has the engine keep every clip's launch handle made while it's switched on
        (`engine::Launcher::LaunchHandle`): what's launched and stopped, and when each clip
        starts and stops playing, block by block. */
    void install();

    /** How many handles the engine has made since launch, and how many blocks it's moved them on. */
    int getNumHandlesMade();
    int64_t getNumBlocksAdvanced();

    /** The engine's own handle inside one of Tracktion's, or null if the
        engine doesn't keep it (it was made while the engine was switched off). */
    std::shared_ptr<Launcher::LaunchHandle> engineHandleOf (const std::shared_ptr<te::LaunchHandle>&);

    /** A clip's launch handle, by its id, kept by the engine for the song (Tracktion's handle
        for the clip shares it); or null if the song's isn't the engine's (made or opened
        while it was switched off). */
    std::shared_ptr<Launcher::LaunchHandle> handleFor (te::Edit&, uint64_t clip);

    /** How many of Tracktion's clips' handles have shared the engine's, for tests. */
    int getNumHandlesShared();

    //==============================================================================
    // Launching Session clips, as the app does: through the engine's own handles while it
    // keeps them, and through Tracktion's when the engine's switched off.

    /** Where a clip launched now would start, as a beat counted since the song started
        playing: the next launch point of its quantisation (its own, or the song's), going round
        the loop if it loops. None while the song's stopped, so it starts at once. */
    std::optional<double> launchBeatOf (te::Clip&);

    /** Launches a clip: stops the track's others, and starts the song if it's stopped. */
    void launch (te::Clip&);

    /** Stops a clip at its next launch point (at once while the song's stopped). */
    void stop (te::Clip&);

    void stopTrack (te::AudioTrack&);
    void stopAll (te::Edit&);

    /** Launches every track's clip in a row of slots, and stops the tracks with nothing there. */
    void launchScene (te::Edit&, int sceneIndex);

    /** Stops a track's Session clips at once, and has it play its Arrangement again. */
    void backToArrangement (te::AudioTrack&);

    /** Whether a clip's playing or queued to, and what of it has played since it started. */
    struct Status
    {
        bool playing = false, queued = false;   ///< playing, and not queued to start again; queued to start
        bool running = false;                   ///< playing now, queued to start again or not
        std::optional<Launcher::Beats> played;
    };

    Status statusOf (te::Clip&);

    //==============================================================================
    // The same by the song's ids (a clip, a track that plays clips), as the views ask

    void launch (OpenSong&, uint64_t clip);
    void stop (OpenSong&, uint64_t clip);
    void stopTrack (OpenSong&, uint64_t track);
    void stopAll (OpenSong&);
    void launchScene (OpenSong&, int sceneIndex);
    Status statusOf (OpenSong&, uint64_t clip);
    /** Where a clip launched now would start (see launchBeatOf), by its id. */
    std::optional<double> launchBeatOf (OpenSong&, uint64_t clip);
    void backToArrangement (OpenSong&, uint64_t track);

    /** How many launches and stops went through the engine's handles, for the tests. */
    int getNumEngineLaunches();

    /** Conversions, for the tests. */
    Launcher::Block toEngine (const te::SyncRange&);
    te::LaunchHandle::SplitStatus fromEngine (const Launcher::LaunchHandle::Split&);
}
