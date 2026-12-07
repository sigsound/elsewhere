// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Mackie.h"

/**
    Mackie Control through the engine: the engine's surface (engine/Mackie.h) as the control
    surface the app's surface manager drives, under the name it's always had, so the ports
    chosen for it are kept. What it asks for is done through the surface manager, as before.

    With Tracktion's engine (--tracktion-engine), Tracktion's own surface is used.
*/
namespace elsewhere::engine::mackie
{
    /** The name a Mackie Control surface goes by, and its ports are kept under. */
    inline constexpr const char* surfaceName = "Mackie Control Universal";

    /** Whether the engine's surface is used (else Tracktion's). */
    bool isOwn();

    /** Adds the engine's surface to the engine's surface manager, if it's used. Once, at launch. */
    void addSurface (te::Engine&);

    /** A new surface (for tests, which drive it on its own). */
    te::ControlSurface* createSurface (te::ExternalControllerManager&);

    /** For tests: whether one of the engine's surfaces has something still to show later (a
        timer running, the CPU meter's aside, or its displays to send). */
    bool isWaiting (te::ControlSurface&);
}
