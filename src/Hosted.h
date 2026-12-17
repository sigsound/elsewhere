// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "DeviceEditor.h"

namespace elsewhere
{
/**
    A hosted plug-in, whichever device type the project made it as: Elsewhere's own
    (HostedPlugin), or Tracktion's, kept behind the fallback until the song is the engine's.
    What the app asks of one goes through here, so its windows, presets and device view don't
    need to know which it is.
*/
namespace hosted
{
    /** Whether it's a hosted plug-in, loaded or not. */
    bool isHosted (te::Plugin&);

    /** Whether the plug-in itself is loaded and can play. */
    bool isLoaded (te::Plugin&);

    /** Why it isn't, when there's a reason. */
    juce::String loadErrorOf (te::Plugin&);

    /** The plug-in list's entry it was made from; nullptr when it isn't hosted. */
    const juce::PluginDescription* descriptionOf (te::Plugin&);

    /** The plug-in's own state, as it saves it. */
    juce::MemoryBlock stateOf (te::Plugin&);

    /** One of its controls, by name, as the plug-in itself has it: between 0 and 1, and as it
        shows it. Nothing when it has no such control or isn't loaded. */
    std::optional<std::pair<float, juce::String>> pluginValueOf (te::Plugin&, const juce::String& controlName);

    /** Its own editor, for the plug-in window; nullptr when it has none or isn't loaded. */
    std::unique_ptr<DeviceEditor> createEditor (te::Plugin&);

    /** Which type a project's hosted plug-ins are made as now: "Elsewhere" or "Tracktion". */
    juce::String typeInUse();
}

} // namespace elsewhere
