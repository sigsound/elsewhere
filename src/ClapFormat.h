// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere
{
//==============================================================================
/**
    CLAP plug-ins in the engine.

    The CLAP host itself lives in src/clap/ (plain C++, no framework types). This is the thin layer
    that presents it to the engine as one more plug-in format, beside VST3 and AU: the engine's
    external plug-in hosting then scans, lists, plays, automates, saves and shows CLAP plug-ins the
    same way it does the others. When the engine is replaced, this file is the part to rewrite.
*/
class ClapPluginFormat : public juce::AudioPluginFormat
{
public:
    static constexpr const char* formatName = "CLAP";

    /** Adds the format to a format manager (once). Call on the message thread. */
    static void addTo (juce::AudioPluginFormatManager&);

    juce::String getName() const override       { return formatName; }

    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String& fileOrIdentifier) override;
    bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override;
    juce::String getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier) override;
    bool pluginNeedsRescanning (const juce::PluginDescription&) override;
    bool doesPluginStillExist (const juce::PluginDescription&) override;
    bool canScanForPlugins() const override     { return true; }
    bool isTrivialToScan() const override       { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool recursive, bool allowAsync) override;
    juce::FileSearchPath getDefaultLocationsToSearch() override;
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override   { return false; }

protected:
    void createPluginInstance (const juce::PluginDescription&, double initialSampleRate, int initialBufferSize,
                               PluginCreationCallback) override;
};

} // namespace elsewhere
