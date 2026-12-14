// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Processor.h"
#include "../HostedDevice.h"
#include "../HostedPluginState.h"
#include "../../host/HostPlugin.h"

namespace elsewhere
{
class HostedPluginFormat;

//==============================================================================
/**
    A plug-in hosted by Elsewhere's own hosts (CLAP, VST3, Audio Units) as the engine keeps
    it, for its node in the song (SongDevices): the plug-in once it's loaded, its controls as
    the engine's (the dry and wet levels, then the plug-in's), and its sound, played through
    engine/HostedDevice.

    Tracktion's plug-in for it (HostedPlugin) shows it while Tracktion keeps the song: it
    has it loaded, makes Tracktion's controls to match, and hears the plug-in's own changes.

    Threads: made, loaded and let go on the message thread; prepare() there too, never at
    the same time as process(); process(), reset() and allNotesOff() on the audio thread.
*/
class HostedSound final : public engine::Processor,
                          private juce::Timer
{
public:
    /** Made for a node: the plug-in it names (as projects keep it), not loaded yet. */
    explicit HostedSound (const juce::ValueTree& state);
    ~HostedSound() override;

    //==============================================================================
    /** The plug-in as the list describes it (as the project names it while it's missing). */
    const juce::PluginDescription& getDescription() const noexcept     { return desc; }

    /** The plug-in, once it's loaded; nullptr until then, or while it's missing. */
    host::Plugin* getHostedPlugin() const noexcept                      { return plugin.load(); }

    juce::String getLoadError() const                                   { return loadError; }

    /** Whether loading's been tried (once, however it went). */
    bool triedLoading() const noexcept                                  { return tried; }

    /** Loads the plug-in from those the engine's hosts know (once): true if it's loaded. Its
        saved state isn't given to it yet (restoreState()). */
    bool load (te::Engine&);

    /** Gives the plug-in a saved state, as projects keep it. */
    void restoreState (const juce::ValueTree&);

    /** The plug-in's state, as projects keep it, into a node (with an UndoManager, or none),
        with anything else to write before its state and layout (`between`). */
    void saveState (juce::ValueTree&, juce::UndoManager*, const std::function<void()>& between = {}) const;

    //==============================================================================
    /** Its controls, the engine's, in order: the dry and wet levels, then the plug-in's once
        it's loaded. Each is added once, and kept as long as it lasts. */
    engine::Parameter& addControl (const std::string& id, const std::string& name, float defaultValue,
                                   engine::Parameter::Range, int index);
    size_t getNumControls() const noexcept                              { return controls.size(); }
    engine::Parameter& getEngineControl (size_t i) const                { return *controls[i].engine; }

    /** The plug-in's parameter a control moves; -1 for the dry and wet levels. */
    int getHostedIndex (size_t i) const                                 { return controls[i].index; }

    /** Whether it's played (switched off, it leaves its input as it is), as whatever shows
        it says, asked on the audio thread; played if nothing's said. Set on the message thread
        while it isn't playing. */
    void setEnabledBy (std::function<bool()> f)                         { isEnabled = std::move (f); }

    double getSampleRate() const noexcept                               { return sampleRate; }
    void setLatency (uint32_t samples) noexcept                         { latency.store (samples); }
    uint32_t getLatency() const noexcept                                { return latency.load(); }

    /** Its tail, in seconds, as the plug-in says. */
    double getTailSeconds() const;

    /** Before a render: what was left sounding cleared. */
    void flushToSilence()                                               { reset(); }

    //==============================================================================
    // engine::Processor
    void prepare (const engine::ProcessSpec&) override;
    void process (engine::ProcessContext&) override;
    void reset() override;
    void allNotesOff() override                             { panicNeeded.store (true); }
    int getLatencySamples() const override                  { return (int) latency.load(); }

    /** Prepares it again as it was last (for a plug-in just loaded), if it's been prepared. */
    void prepareAgain();

    /** For tests: how many have been made. */
    static int getNumMade() noexcept;

    //==============================================================================
    /** The plug-in a node names, as projects keep it. */
    static engine::hosted::SavedPlugin savedIn (const juce::ValueTree&);

    /** The engine's host for a format, by its name; nullptr if none of its hosts plays it. */
    static HostedPluginFormat* formatNamed (te::Engine&, const juce::String&);

private:
    struct Control
    {
        engine::Parameter* engine = nullptr;
        int index = -1;             // the plug-in's parameter; -1 for the dry and wet levels
        float lastGiven = -1.0f;    // what the plug-in was last given from it (audio thread)
    };

    juce::PluginDescription desc;
    engine::hosted::SavedPlugin saved;
    juce::String loadError;
    std::unique_ptr<host::Plugin> owned;
    std::atomic<host::Plugin*> plugin { nullptr };
    bool tried = false;

    std::vector<std::unique_ptr<engine::Parameter>> engineParams;
    std::vector<Control> controls;

    engine::HostedDevice device;
    double sampleRate = 0.0;
    int blockSize = 0;
    bool active = false;
    std::function<bool()> isEnabled;
    std::atomic<uint32_t> latency { 0 };
    std::atomic<bool> panicNeeded { false };
    const te::MPESourceID midiSourceID = te::createUniqueMPESourceID();

    void timerCallback() override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostedSound)
};

} // namespace elsewhere
