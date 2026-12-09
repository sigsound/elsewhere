// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "ProcessorPlugin.h"
#include "../HostedDevice.h"
#include "../HostedPluginState.h"
#include "../../host/HostPlugin.h"

#include <optional>

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere's own device type for a plug-in hosted by Elsewhere's own hosts (CLAP, VST3, Audio
    Units), in place of Tracktion's: made for a project's `type="vst"` devices, kept in the same
    form (engine/HostedPluginState), with the same controls and ids, so projects open as they
    always have.

    It plays the plug-in as one of the engine's processors: through engine/HostedDevice, its
    controls and dry and wet levels engine::Parameters that follow Tracktion's (automation, the
    views, undo and collaboration still go through those until the song is the engine's). The
    engine plays it directly, moving its controls as it moves Elsewhere's own devices'. A
    change made in the plug-in's own window comes back to its control.

    Made only while the engine plays songs and Elsewhere's own hosts host plug-ins (on both
    builds' defaults); otherwise, and for any plug-in made in some other format, Tracktion's
    type is made as before.

    Like Tracktion's, it makes its plug-in once (when the song asks it to be played) and keeps
    the same controls for as long as it lasts, a plug-in that changes its list being given new
    values, never new controls; it activates the plug-in when first played, and again only for a
    new sample rate or block size.
*/
class HostedPlugin : public ProcessorPlugin,
                     public engine::Processor,
                     private host::Plugin::Listener,
                     private juce::Timer
{
public:
    explicit HostedPlugin (te::PluginCreationInfo);
    ~HostedPlugin() override;

    static constexpr const char* xmlTypeName = "vst";

    /** Whether a project's hosted plug-ins are made as this type: whenever the engine and
        Elsewhere's own hosts are on, unless launched with --tracktion-hosted-type (or with
        ELSEWHERE_TRACKTION_HOSTED_TYPE set), which makes them as Tracktion's, or a test says. */
    static bool isOn();
    static void setOnForTests (std::optional<bool>);

    /** Whether a device's state is one to make as this type: a hosted plug-in, while it's on,
        that's in a format Elsewhere's own hosts play (or is missing). */
    static bool shouldMake (te::Engine&, const juce::ValueTree& state);

    //==============================================================================
    /** The plug-in as the list describes it (as the project names it while it's missing). */
    const juce::PluginDescription& getDescription() const noexcept     { return desc; }

    /** The plug-in, once it's made; nullptr while it's missing. */
    host::Plugin* getHostedPlugin() const noexcept                      { return plugin.load(); }

    juce::String getLoadError() const                                   { return loadError; }

    /** Its controls: the dry and wet levels, then the plug-in's, each as Tracktion's parameter
        and the engine's, in the same order. */
    size_t getNumControls() const noexcept                              { return controls.size(); }
    te::AutomatableParameter& getTracktionControl (size_t i) const      { return *controls[i].tracktion; }
    engine::Parameter& getEngineControl (size_t i) const                { return *controls[i].engine; }

    /** The plug-in's parameter a control moves; -1 for the dry and wet levels. */
    int getHostedIndexOf (const te::AutomatableParameter&) const;

    te::AutomatableParameter::Ptr dryGain, wetGain;

    //==============================================================================
    // te::Plugin
    juce::String getName() const override                   { return desc.name; }
    juce::String getVendor() override                       { return desc.manufacturerName; }
    juce::String getTooltip() override                      { return getName() + "$vstfilter"; }
    juce::String getPluginType() override                   { return xmlTypeName; }
    juce::String getIdentifierString() override;
    juce::String getSelectableDescription() override;
    bool isSynth() override                                 { return desc.isInstrument; }
    bool takesMidiInput() override;
    bool takesAudioInput() override                         { return ! isSynth() || dryGain->getCurrentValue() > 0.0f; }
    bool producesAudioWhenNoAudioInput() override           { return isAutomationNeeded() || isSynth() || ! noTail(); }
    bool isMissing() override;
    bool isDisabled() override;
    double getLatencySeconds() override;
    bool noTail() override                                  { return getTailLength() <= 0.0; }
    double getTailLength() const override;
    int getNumOutputChannelsGivenInputs (int) override;
    BusLayout getBusses() const override;
    void getChannelNames (juce::StringArray* ins, juce::StringArray* outs) override;

    void initialiseFully() override;
    void processingChanged() override;
    void setEnabled (bool) override;
    void flushPluginStateToValueTree() override;

    /** Played by Tracktion's playback, for a song the engine doesn't take yet: as the engine plays
        it, with its controls moved by Tracktion (they come to the plug-in as they move). */
    void initialise (const te::PluginInitialisationInfo&) override;
    void deinitialise() override                            {}
    void applyToBuffer (const te::PluginRenderContext&) override;
    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    /** The plug-in's own editor, for the plug-in window; nullptr when it has none or isn't loaded.
        The plug-in's asks to be resized go to the one open. */
    std::unique_ptr<te::Plugin::EditorComponent> createHostedEditor();

    /** Before a render: what was left sounding cleared. */
    void flushToSilence();

    //==============================================================================
    // engine::Processor
    void prepare (const engine::ProcessSpec&) override;
    void process (engine::ProcessContext&) override;
    void reset() override;
    void allNotesOff() override                             { panicNeeded.store (true); }
    int getLatencySamples() const override                  { return (int) latency.load(); }

private:
    class Control;

    struct Pair
    {
        te::AutomatableParameter* tracktion = nullptr;
        engine::Parameter* engine = nullptr;
        int index = -1;             // the plug-in's parameter; -1 for the dry and wet levels
        float lastGiven = -1.0f;    // what the plug-in was last given from it (audio thread)
    };

    juce::PluginDescription desc;
    engine::hosted::SavedPlugin saved;
    juce::String loadError;
    std::unique_ptr<host::Plugin> owned;
    std::atomic<host::Plugin*> plugin { nullptr };
    bool triedLoading = false;

    juce::CachedValue<float> dryValue, wetValue;
    std::vector<juce::ReferenceCountedObjectPtr<Control>> hostedControls;
    std::vector<std::unique_ptr<engine::Parameter>> engineParams;
    std::vector<Pair> controls;

    engine::HostedDevice device;
    double sampleRate = 0.0;
    int blockSize = 0;
    bool active = false;
    std::atomic<uint32_t> latency { 0 };
    std::atomic<bool> panicNeeded { false };
    const te::MPESourceID midiSourceID = te::createUniqueMPESourceID();

    // For Tracktion's playback
    engine::MidiBuffer tracktionMidi;
    std::optional<te::tempo::Sequence::Position> tracktionPosition;

    void load();
    void addControl (te::AutomatableParameter&, int index);
    void restoreState (const juce::ValueTree&);
    void refreshControlValues();
    bool anyModifiers();

    // host::Plugin::Listener (message thread)
    void paramChangedByPlugin (size_t index, double value) override;
    void paramGestureBegan (size_t index) override;
    void paramGestureEnded (size_t index) override;
    void paramInfoChanged() override        { pluginChangedItself(); }
    void stateChanged() override            { pluginChangedItself(); }
    void latencyChanged (uint32_t) override;
    bool editorResizeRequested (uint32_t width, uint32_t height) override;
    void pluginChangedItself();

    class Editor;
    Editor* openEditor = nullptr;

    void timerCallback() override;

    Control* controlFor (size_t index) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostedPlugin)
};

} // namespace elsewhere
