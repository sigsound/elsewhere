// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere
{
namespace host { class Format; class Plugin; struct Transport; struct Description; }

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

    /** The host itself, for Elsewhere's own device type for hosted plug-ins to make them with. */
    host::Format& getHostFormat() noexcept      { return *format; }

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
/**
    Where the song is, for Elsewhere's own hosts to hand their plug-ins: given by whoever plays a
    plug-in (the engine), for the plug-ins it plays on this thread, in place of the play head
    the plug-in wrapper would give them. Without one, the play head's used.
*/
namespace HostedTransport
{
    /** Gives this thread's plug-ins a transport for as long as it lasts. */
    struct Scoped
    {
        explicit Scoped (const host::Transport&) noexcept;
        ~Scoped() noexcept;

        const host::Transport* previous;
    };

    /** For tests: whether, given a transport, to work out the play head's as well and count
        the blocks where the two differ in any way. */
    void setChecking (bool);
    juce::int64 getNumChecked() noexcept;
    juce::int64 getNumDiffering() noexcept;
    juce::String getFirstDifference();
}

/** A hosted plug-in's own editor, in a native view, for Elsewhere's plug-in window. It takes
    the plug-in's size, and offers the plug-in the size it's given (taking what the plug-in can
    do). Plug-ins that ask to be resized are passed on through resizeFromPlugin(). */
class HostedEditorView final : public juce::Component
{
public:
    /** nullptr when the plug-in has no editor, or it can't be shown. */
    static std::unique_ptr<HostedEditorView> create (host::Plugin&);
    ~HostedEditorView() override;

    bool canResize() const;
    bool resizeFromPlugin (uint32_t width, uint32_t height);
    void resized() override;
    void childBoundsChanged (juce::Component*) override;

private:
    explicit HostedEditorView (host::Plugin&);
    class Native;
    host::Plugin& plugin;
    std::unique_ptr<Native> native;
};

/** A plug-in list's description as the hosts keep it, and back. */
host::Description toHostDescription (const juce::PluginDescription&);
juce::PluginDescription fromHostDescription (const host::Description&, bool fileBased);

/** The channel set a hosted plug-in with this many channels on its main bus has. */
juce::AudioChannelSet channelSetForHosted (uint32_t channels);

/** The plug-in one of Elsewhere's own hosts plays inside an instance, for the engine to play
    it directly; nullptr for any other instance (one of JUCE's hosts, say). */
host::Plugin* hostedPluginOf (juce::AudioPluginInstance*) noexcept;

/** For tests (while HostedTransport is checking): counts a block where the transport the
    engine gives a plug-in it plays directly differs from what its play head would give. */
void checkAgainstPlayHead (juce::AudioPluginInstance*, const host::Transport&);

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
