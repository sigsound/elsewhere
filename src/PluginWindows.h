// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/adapters/OpenSong.h"

namespace elsewhere
{
/**
    Devices' windows (a hosted plug-in's own editor, or a grid of knobs for one without), kept by
    Elsewhere: one per device, opened where it was left (the project keeps that as the device's
    `windowX` and `windowY`) and always where it can be grabbed (engine/WindowPlacement.h),
    closed as its device goes.
*/
namespace PluginWindows
{
    /** Opens its window, or brings it to the front. Nothing for a hosted plug-in that isn't
        loaded, or a device with nothing to show. */
    void show (te::Plugin&);

    /** Closes its window if it's open. */
    void close (te::Plugin&);

    /** Whether its window is open. */
    bool isShowing (te::Plugin&);

    /** Its window, if it's open. */
    juce::DocumentWindow* windowFor (te::Plugin&);

    /** Its window's contents made again, after the plug-in changed what it shows. */
    void recreateContentAsync (te::Plugin&);

    /** How many are open, and closing them all (when the app quits). */
    int numOpen();
    void closeAll();

    /** The same for one of the song's devices, by its id (the device playing is Tracktion's
        until 15h). */
    void show (engine::OpenSong&, uint64_t device);
    void close (engine::OpenSong&, uint64_t device);
    bool isShowing (engine::OpenSong&, uint64_t device);

    /** Where a device's window opens next: where it was left, as the song has it, if it's been
        anywhere. */
    std::optional<juce::Point<int>> savedPosition (engine::OpenSong&, uint64_t device);
}

} // namespace elsewhere
