// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/PluginList.h"

namespace elsewhere
{
/**
    The plug-ins Elsewhere has found (engine/PluginList.h), kept in the app's settings where
    they always have been. Everything that lists, finds or scans plug-ins goes through here: the
    add-device menu, opening a project's plug-ins, the plug-in manager and its scans.

    Until Tracktion goes (15h), its own list is kept the same, for its type of hosted plug-in
    (behind --tracktion-hosted-type) and anything of its that looks one up; it's filled in an
    order that it saves back exactly as Elsewhere does.
*/
namespace KnownPlugins
{
    using Entry = engine::plugins::Entry;
    using List = engine::plugins::List;

    /** Read from the settings, once the engine's up. */
    void load (te::Engine&);

    /** The list as it is now (message thread). */
    const List& get();

    /** Changes it, then saves it, keeps Tracktion's the same and tells listeners (message thread). */
    void change (const std::function<void (List&)>&);

    /** Told when it changes. */
    juce::ChangeBroadcaster& changes();

    /** Saved again, and Tracktion's made the same again (after a test changed Tracktion's). */
    void resync();

    /** One found by JUCE's hosts (or a test), added. */
    void add (const juce::PluginDescription&);

    /** Between the list's entries and JUCE's descriptions, at the edges. */
    juce::PluginDescription toJuce (const Entry&);
    Entry fromJuce (const juce::PluginDescription&);
}

} // namespace elsewhere
