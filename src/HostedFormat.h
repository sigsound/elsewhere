// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere
{
namespace host { class Format; }

//==============================================================================
/**
    Elsewhere's own plug-in hosts (src/host, src/clap, src/vst3, src/au) in the engine.

    The hosts themselves are plain C++ with no framework types. This is the thin layer that presents
    each one to the engine as a plug-in format: the engine's external plug-in hosting then scans,
    lists, plays, automates, saves and shows their plug-ins. When the engine is replaced, this file
    is the part to rewrite.
*/
class HostedPluginFormat : public juce::AudioPluginFormat
{
public:
    explicit HostedPluginFormat (std::unique_ptr<host::Format>);
    ~HostedPluginFormat() override;

    juce::String getName() const override;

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

private:
    std::unique_ptr<host::Format> format;
    const juce::String name;
};

//==============================================================================
namespace PluginFormats
{
    static constexpr const char* clap = "CLAP";
    static constexpr const char* vst3 = "VST3";
    static constexpr const char* audioUnit = "AudioUnit";

    /** True when VST3 and Audio Units go through Elsewhere's own hosts. Builds made with
        -DELSEWHERE_OWN_PLUGIN_HOSTS=OFF, or launched with --juce-plugins (or with
        ELSEWHERE_JUCE_PLUGINS set), use JUCE's instead. CLAP is always Elsewhere's own. Projects
        and the plug-in list are the same either way. */
    bool ownHosts();

    /** Adds every format Elsewhere hosts to a manager (once). Call on the message thread. */
    void addTo (juce::AudioPluginFormatManager&);

    /** Elsewhere's own host for a format (whichever ownHosts() says), for tests. */
    std::unique_ptr<juce::AudioPluginFormat> createOwn (const juce::String& formatName);
}

} // namespace elsewhere
