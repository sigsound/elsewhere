// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../InputRouting.h"

namespace elsewhere::engine
{
    /**
        The engine's store of every input's settings (inputs::Store), for an engine. The app and
        what plays the inputs read and change an input's settings here.

        Each input's settings start from what Tracktion saved for it. Every change is written on
        to Tracktion's input as well, which saves it, and which records until 15d-4d. Main thread.
    */
    inputs::Store& inputSettingsFor (te::Engine&);

    /** An input's key in the store. */
    std::string inputSettingsKey (te::InputDevice&);

    /** An input's settings: the engine's, read from Tracktion's the first time. */
    inputs::Settings inputSettingsOf (te::InputDevice&);

    /** An input's entry in the store (for its gain on the audio thread). */
    std::shared_ptr<inputs::Store::Entry> inputSettingsEntryOf (te::InputDevice&);

    /** Changes an input's settings. */
    void setInputSettings (te::InputDevice&, const inputs::Settings&);

    void setInputMonitor (te::InputDevice&, inputs::Monitor);
    void setInputGainDb (te::InputDevice&, float);
    void setInputEnabled (te::InputDevice&, bool);

    /** The audio device's channels an input reads, in its own order (-1 where it has none). */
    std::vector<int> deviceChannelsOf (te::WaveInputDevice&);

    /** Tracktion's monitor mode and the engine's, each way. */
    inputs::Monitor monitorOf (te::InputDevice::MonitorMode) noexcept;
    te::InputDevice::MonitorMode tracktionMonitorOf (inputs::Monitor) noexcept;
}
