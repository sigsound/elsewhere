// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../host/HostPlugin.h"

#include <AudioToolbox/AudioToolbox.h>

#include <mutex>
#include <unordered_map>

namespace elsewhere::au
{
/** Where an Audio Unit is: its component description, as the identifier spells it. */
struct ComponentId
{
    OSType type = 0, subtype = 0, manufacturer = 0;
};

std::string identifierFor (const AudioComponentDescription&);
bool parseIdentifier (const std::string&, ComponentId&);
int32_t uniqueIdFor (const ComponentId&);
AudioComponent findComponent (const ComponentId&);

//==============================================================================
/**
    One Audio Unit instance and the host side it talks to.

    Threads follow host::Plugin. Changes the unit makes itself (from its view) arrive through an
    event listener on the main run loop.
*/
class Plugin final : public host::Plugin
{
public:
    /** Main thread. Units that load out of process are waited for (up to a few seconds). */
    static std::unique_ptr<Plugin> create (const ComponentId&, std::string& error);
    ~Plugin() override;

    AudioUnit getUnit() const                                   { return unit; }
    const std::string& getName() const                          { return name; }
    const std::string& getManufacturer() const                  { return manufacturer; }
    const std::string& getVersion() const                       { return version; }

    uint32_t getMainInputChannels() const override              { return inputChannels; }
    uint32_t getMainOutputChannels() const override             { return outputChannels; }
    /** Across every bus (as the plug-in list counts them). */
    uint32_t getTotalInputChannels() const                      { return totalInputChannels; }
    uint32_t getTotalOutputChannels() const                     { return totalOutputChannels; }
    bool acceptsMidi() const override;
    bool producesMidi() const override                          { return midiOutput; }
    bool isInstrument() const override                          { return id.type == kAudioUnitType_MusicDevice; }
    bool isMidiEffect() const override                          { return id.type == kAudioUnitType_MIDIProcessor; }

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

    /** The unit's class info, as a binary property list. */
    bool saveState (std::vector<uint8_t>& out) override;
    bool loadState (const void* data, size_t size) override;

    uint32_t getLatency() const override;
    uint32_t getTail() const override;

    bool hasEditor() const override                             { return true; }
    bool editorCreate (double scale) override;
    bool editorAttach (void* nativeParentView) override;
    bool editorGetSize (uint32_t& width, uint32_t& height) const override;
    bool editorCanResize() const override;
    bool editorSetSize (uint32_t& width, uint32_t& height) override;
    void editorDestroy() override;
    bool isEditorOpen() const override                          { return view != nullptr; }

    // Called from the unit (see AuPlugin.mm)
    void unitEvent (const AudioUnitEvent&, AudioUnitParameterValue);
    void viewResized (uint32_t width, uint32_t height);
    OSStatus renderInput (AudioUnitRenderActionFlags*, UInt32 frames, AudioBufferList*);
    void midiFromUnit (const MIDIPacketList*);
    // The unit's questions about the song, during a render
    void beatAndTempo (Float64* beat, Float64* tempo) const;
    void musicalTime (UInt32* samplesToNextBeat, Float32* numerator, UInt32* denominator, Float64* measureDownbeat) const;
    void transportState (Boolean* playing, Boolean* recording, Boolean* changed, Float64* sample,
                         Boolean* cycling, Float64* cycleStart, Float64* cycleEnd);

private:
    Plugin() = default;
    bool setUp (std::string& error);
    void queryChannels();
    void queryParams();
    void listenForEvents();
    void refreshParamValues (bool notify);
    std::optional<size_t> indexOf (AudioUnitParameterID) const;
    void applyPendingParams();
    bool audioIsIdle() const;

    ComponentId id;
    AudioComponent component = nullptr;
    AudioUnit unit = nullptr;
    bool isV3 = false, midiOutput = false;
    std::string name, manufacturer, version;
    uint32_t inputChannels = 0, outputChannels = 0, totalInputChannels = 0, totalOutputChannels = 0;
    UInt32 numInputElements = 0, numOutputElements = 0;

    std::unordered_map<AudioUnitParameterID, size_t> indexById;
    std::vector<std::vector<std::string>> valueStrings;    // a name for each step, for indexed parameters
    std::vector<bool> hasStrings;                          // the unit turns values into text itself
    std::unique_ptr<std::atomic<double>[]> pendingValues;
    std::unique_ptr<std::atomic<bool>[]> pendingFlags, notifyFlags;
    std::atomic<bool> anyPending { false }, anyNotify { false };
    std::atomic<bool> latencyChangedFlag { false }, paramListChangedFlag { false };
    AUEventListenerRef eventListener = nullptr;

    // Activation and processing. The audio thread only ever try-locks processLock.
    std::mutex processLock;
    std::atomic<bool> active { false };
    double sampleRate = 44100.0;
    uint32_t maxFrames = 512;
    Float64 sampleTime = 0;
    std::atomic<int64_t> lastProcessMs { 0 };

    // Some plug-ins take a loaded state at their next block, without saying their values changed:
    // values are read again once a block has run since the load
    std::atomic<uint64_t> blocksProcessed { 0 };
    uint64_t blocksAtLoad = 0;
    bool refreshAfterLoad = false;

    std::vector<std::vector<float>> inputScratch, outputScratch;
    std::vector<uint8_t> outputListStorage;
    AudioBufferList* outputList = nullptr;

    // For the unit's host callbacks, during a render
    host::Transport transport;
    std::vector<host::MidiMessage>* currentMidiOut = nullptr;
    uint32_t currentChunkStart = 0, currentChunkFrames = 0;
    bool wasPlaying = false;

    // The view (an NSView*, retained), the view controller it may come from, and what watches its size
    void* view = nullptr;
    void* viewController = nullptr;
    void* viewObserver = nullptr;
    bool viewResizable = false, settingSize = false;
};

} // namespace elsewhere::au
