// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Tree.h"

namespace elsewhere
{
//==============================================================================
/**
    Presets of the song's devices, each known by its id: made of its node by the engine
    (engine::song::presetOf) and put back on it (engine::song::putPreset). SongDevice asks for
    the views, and a device's host (SongDeviceHost) for its own panel.

    Tracktion's plug-in is asked only for what the engine doesn't keep a device for: its own
    kinds, and plug-ins it hosts behind the fallback (until 15h's done).
*/
namespace presets
{
    /** The folder a device's presets are kept in: its kind's name, or a hosted plug-in's maker
        and name. */
    juce::String folderOf (te::Edit&, uint64_t device);

    /** A preset of a device as it is now: its settings and every control's value. Null if it's
        not in the song. */
    std::unique_ptr<engine::Node> presetOf (te::Edit&, uint64_t device);

    /** Puts a preset on a device as one step to undo; false if it's not in the song or the
        preset's another kind of device's. A hosted plug-in is given the settings itself. */
    bool put (te::Edit&, uint64_t device, const juce::ValueTree& preset);
}

} // namespace elsewhere
