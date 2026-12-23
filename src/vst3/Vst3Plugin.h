// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Vst3Module.h"
#include "../host/HostPlugin.h"

#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstevents.h>
#include <pluginterfaces/vst/ivstmessage.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>
#include <pluginterfaces/vst/ivstprocesscontext.h>
#include <pluginterfaces/gui/iplugview.h>

#include <mutex>
#include <unordered_map>

namespace elsewhere::vst3
{
class ComponentHandler;
class PlugFrame;
class ParameterChanges;
class EventList;

//==============================================================================
/**
    One VST3 plug-in instance (its component, audio processor and edit controller) and the host
    side they talk to.

    Threads follow host::Plugin. The controller is only ever called on the main thread: parameter
    changes for it (from the host, or from the processor's output) are handed over in idle().
*/
class Plugin final : public host::Plugin
{
public:
    static std::unique_ptr<Plugin> create (std::shared_ptr<Module>, const ClassInfo&, std::string& error);
    ~Plugin() override;

    const ClassInfo& getInfo() const                            { return info; }

    uint32_t getMainInputChannels() const override              { return mainChannels (audioInputs); }
    uint32_t getMainOutputChannels() const override             { return mainChannels (audioOutputs); }
    bool acceptsMidi() const override                           { return numEventInputs > 0; }
    bool producesMidi() const override                          { return numEventOutputs > 0; }
    bool isInstrument() const override                          { return info.isInstrument(); }

    bool activate (double sampleRate, uint32_t maxFramesPerBlock) override;
    void deactivate() override;
    bool isActive() const override                              { return active.load(); }
    void idle() override;

    void process (const float* const* inputs, uint32_t numInputs, float* const* outputs, uint32_t numOutputs,
                  uint32_t numFrames, const host::MidiMessage* midiIn, size_t numMidiIn,
                  std::vector<host::MidiMessage>& midiOut, const host::Transport&) override;
    void reset() override;

    void setParamValue (size_t index, double plainValue) override;
    std::string paramValueToText (size_t index, double plainValue) const override;
    std::optional<double> paramTextToValue (size_t index, const std::string& text) const override;

    /** In the form Elsewhere projects keep VST3 state (see encodeState). */
    bool saveState (std::vector<uint8_t>& out) override;
    bool loadState (const void* data, size_t size) override;

    uint32_t getLatency() const override;
    uint32_t getTail() const override;

    bool hasEditor() const override;
    bool editorCreate (double scale) override;
    bool editorAttach (void* nativeParentView) override;
    bool editorGetSize (uint32_t& width, uint32_t& height) const override;
    bool editorCanResize() const override;
    bool editorSetSize (uint32_t& width, uint32_t& height) override;
    void editorDestroy() override;
    bool isEditorOpen() const override                          { return view != nullptr; }

private:
    friend class ComponentHandler;
    friend class PlugFrame;

    struct Bus
    {
        std::string name;
        uint32_t channels = 0;
        Steinberg::Vst::SpeakerArrangement arrangement = 0;
        bool isMain = false;
    };

    Plugin() = default;
    static uint32_t mainChannels (const std::vector<Bus>& buses)    { return buses.empty() ? 0 : buses[0].channels; }

    bool setUp (std::string& error);
    void queryBuses();
    void queryParams();
    void queryMidiMapping();
    void syncController();      // gives the controller the processor's state as it is now
    void refreshParamValues (bool notify);
    std::optional<size_t> indexOf (Steinberg::Vst::ParamID) const;

    void prepareBuffers();
    void stopProcessingLocked();
    bool audioIsIdle() const;
    void restartNow();
    void flushToProcessor();
    void processLocked (uint32_t numFrames, const host::MidiMessage* midiIn, size_t numMidiIn,
                        std::vector<host::MidiMessage>* midiOut, const Steinberg::Vst::ProcessContext*);
    void takePendingParams (Steinberg::int32 sampleOffset);
    void addMidi (const host::MidiMessage&, uint32_t sampleOffset);
    void readOutputs (uint32_t chunkStart, std::vector<host::MidiMessage>* midiOut);

    // Calls from the plug-in's controller
    void controllerBeganEdit (Steinberg::Vst::ParamID);
    void controllerEdited (Steinberg::Vst::ParamID, double value);
    void controllerEndedEdit (Steinberg::Vst::ParamID);
    void controllerRestart (Steinberg::int32 flags);
    bool viewResizeRequested (Steinberg::IPlugView*, Steinberg::ViewRect*);

    //==============================================================================
    std::shared_ptr<Module> module;
    ClassInfo info;

    Steinberg::Vst::IComponent* component = nullptr;
    Steinberg::Vst::IAudioProcessor* processor = nullptr;
    Steinberg::Vst::IEditController* controller = nullptr;
    Steinberg::Vst::IConnectionPoint* componentConnection = nullptr;
    Steinberg::Vst::IConnectionPoint* controllerConnection = nullptr;
    bool controllerIsComponent = false, componentInitialised = false, controllerInitialised = false;

    ComponentHandler* handler = nullptr;
    PlugFrame* frame = nullptr;

    std::vector<Bus> audioInputs, audioOutputs;
    Steinberg::int32 numEventInputs = 0, numEventOutputs = 0;

    // Parameters: the plug-in's normalised values
    std::unordered_map<Steinberg::Vst::ParamID, size_t> indexById;
    std::unique_ptr<std::atomic<double>[]> pendingValues, pendingForController;
    std::unique_ptr<std::atomic<bool>[]> pendingFlags, pendingControllerFlags;
    std::atomic<bool> anyPending { false }, anyPendingForController { false };

    // MIDI controllers mapped to parameters: [channel][controller] -> parameter id
    static constexpr int numMidiControllers = 132;
    std::vector<std::array<Steinberg::int64, numMidiControllers>> midiMap;   // -1: not mapped

    // Changes from a controller called away from the main thread
    std::mutex deferredLock;
    std::vector<ParamEvent> deferred;

    // Activation and processing. The audio thread only ever try-locks processLock.
    std::mutex processLock;
    std::atomic<bool> active { false };
    bool processing = false;
    double sampleRate = 44100.0;
    uint32_t maxFrames = 512;
    int64_t continuousSamples = 0;
    std::atomic<int64_t> lastProcessMs { 0 };

    // Some plug-ins take a loaded state at their next block, without saying their values changed:
    // values are read again once a block has run since the load
    std::atomic<uint64_t> blocksProcessed { 0 };
    uint64_t blocksAtLoad = 0;
    bool refreshAfterLoad = false;
    std::atomic<bool> restartRequested { false }, latencyChangedFlag { false }, paramValuesChangedFlag { false },
                      paramInfoChangedFlag { false }, midiMapChangedFlag { false }, stateDirty { false };

    // Buffers for one block: our own copies of inputs, and space for buses the host doesn't use
    std::vector<std::vector<float>> inputScratch, outputScratch;
    std::vector<std::vector<float*>> inputPointers, outputPointers;
    std::vector<Steinberg::Vst::AudioBusBuffers> inputBuffers, outputBuffers;
    ParameterChanges* inChanges = nullptr;
    ParameterChanges* outChanges = nullptr;
    EventList* inEvents = nullptr;
    EventList* outEvents = nullptr;

    // Plug-in output for the controller, waiting for the main thread
    struct ControllerUpdate { uint32_t index = 0; double value = 0.0; };
    host::SpscQueue<ControllerUpdate, 4096> toController;

    // The editor
    mutable std::optional<bool> hasView;
    Steinberg::IPlugView* view = nullptr;
    std::atomic<uint32_t> pendingResizeW { 0 }, pendingResizeH { 0 };
};

} // namespace elsewhere::vst3
