// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "ClapBundle.h"
#include "../host/HostPlugin.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace elsewhere::clap
{
//==============================================================================
/**
    One CLAP plug-in instance and the host side it talks to.

    Threads, as CLAP defines them:
    - main thread: create, activate, deactivate, state, parameters' text, the editor, and idle()
      (which the host calls every few milliseconds to run the plug-in's timers, file descriptors
      and requested callbacks);
    - audio thread: process(). Any thread that calls process() counts as the audio thread while it
      does (an offline render runs on its own thread, for example).

    Parameter changes from the host can come from any thread: they're queued and reach the plug-in
    at the start of the next block (or through a flush when no audio is running). Changes the
    plug-in makes itself (from its editor) reach the Listener on the main thread.
*/
class Plugin final : public host::Plugin
{
public:
    struct AudioPort
    {
        uint32_t id = 0;
        std::string name;
        uint32_t channels = 0;
        bool isMain = false;
    };

    struct NotePort
    {
        uint32_t id = 0;
        std::string name;
        uint32_t dialects = 0, preferredDialect = 0;
    };

    using MidiMessage = host::MidiMessage;
    using Transport = host::Transport;

    //==============================================================================
    /** Creates and initialises a plug-in from the bundle. Main thread. */
    static std::unique_ptr<Plugin> create (std::shared_ptr<Bundle>, const std::string& pluginId, std::string& error);
    ~Plugin() override;

    const PluginInfo& getInfo() const                           { return info; }
    const std::vector<AudioPort>& getAudioInputs() const        { return audioInputs; }
    const std::vector<AudioPort>& getAudioOutputs() const       { return audioOutputs; }
    const std::vector<NotePort>& getNoteInputs() const          { return noteInputs; }
    const std::vector<NotePort>& getNoteOutputs() const         { return noteOutputs; }
    uint32_t getMainInputChannels() const override              { return audioInputs.empty() ? 0 : audioInputs[0].channels; }
    uint32_t getMainOutputChannels() const override             { return audioOutputs.empty() ? 0 : audioOutputs[0].channels; }
    bool acceptsMidi() const override                           { return ! noteInputs.empty(); }
    bool producesMidi() const override                          { return ! noteOutputs.empty(); }
    bool isInstrument() const override                          { return info.isInstrument(); }
    bool isMidiEffect() const override                          { return info.isNoteEffect() && audioOutputs.empty(); }

    //==============================================================================
    /** Main thread. */
    bool activate (double sampleRate, uint32_t maxFramesPerBlock) override;
    void deactivate() override;
    bool isActive() const override                              { return active.load(); }

    /** Call often (every 10 ms or so) on the main thread. */
    void idle() override;

    /** Audio thread. Inputs and outputs may be the same memory. MIDI in must be in time order. */
    void process (const float* const* inputs, uint32_t numInputs, float* const* outputs, uint32_t numOutputs,
                  uint32_t numFrames, const MidiMessage* midiIn, size_t numMidiIn,
                  std::vector<MidiMessage>& midiOut, const Transport&) override;

    /** Silences voices and tails, e.g. after a jump in the timeline. Audio thread. */
    void reset() override;

    //==============================================================================
    /** Any thread: the plug-in gets the new value at its next block (or flush). */
    void setParamValue (size_t index, double plainValue) override;

    /** Main thread (other threads get a plain number). */
    std::string paramValueToText (size_t index, double plainValue) const override;
    std::optional<double> paramTextToValue (size_t index, const std::string& text) const override;

    //==============================================================================
    /** Main thread. */
    bool saveState (std::vector<uint8_t>& out) override;
    bool loadState (const void* data, size_t size) override;

    uint32_t getLatency() const override;
    /** In samples; UINT32_MAX for an endless tail. */
    uint32_t getTail() const override;

    //==============================================================================
    /** The plug-in's own editor, embedded in a host window. Main thread. */
    bool hasEditor() const override;
    bool editorCreate (double scale) override;
    bool editorAttach (void* nativeParentView) override;
    bool editorGetSize (uint32_t& width, uint32_t& height) const override;
    bool editorCanResize() const override;
    /** Asks for a size; the plug-in may adjust it to one it can take. */
    bool editorSetSize (uint32_t& width, uint32_t& height) override;
    void editorDestroy() override;
    bool isEditorOpen() const override                          { return editorCreated; }

private:
    union AnyEvent
    {
        clap_event_header_t header;
        clap_event_note_t note;
        clap_event_midi_t midi;
        clap_event_param_value_t param;
    };

    Plugin() = default;
    void queryPorts();
    void queryParams();
    void refreshParamValues (bool notify);
    bool flushParamsOnMainThread();
    void restartNow();
    void stopProcessingLocked();
    void processChunk (uint32_t start, uint32_t frames, uint32_t numOutputs,
                       const MidiMessage* midiIn, size_t numMidiIn, size_t& midiIndex,
                       const clap_event_transport_t*, bool firstChunk, bool lastChunk);
    void handleOutputEvent (const clap_event_header_t&);
    bool pushEvent (const AnyEvent&);
    void takePendingParams();
    bool audioIsIdle() const;
    std::optional<size_t> indexOfParam (clap_id) const;

    // Host callbacks
    static Plugin* from (const clap_host_t*);
    static const void* getHostExtension (const clap_host_t*, const char*);
    static void requestRestart (const clap_host_t*);
    static void requestProcess (const clap_host_t*);
    static void requestCallback (const clap_host_t*);

    //==============================================================================
    std::shared_ptr<Bundle> bundle;
    PluginInfo info;
    clap_host_t host {};
    const clap_plugin_t* plugin = nullptr;

    struct Extensions
    {
        const clap_plugin_params_t* params = nullptr;
        const clap_plugin_audio_ports_t* audioPorts = nullptr;
        const clap_plugin_note_ports_t* notePorts = nullptr;
        const clap_plugin_state_t* state = nullptr;
        const clap_plugin_latency_t* latency = nullptr;
        const clap_plugin_tail_t* tail = nullptr;
        const clap_plugin_gui_t* gui = nullptr;
        const clap_plugin_timer_support_t* timers = nullptr;
        const clap_plugin_posix_fd_support_t* fds = nullptr;
    } ext;

    std::vector<AudioPort> audioInputs, audioOutputs;
    std::vector<NotePort> noteInputs, noteOutputs;
    bool sendClapNotes = false, sendMidi = false;

    // Parameters: plain values, and changes from the host waiting for the next block
    struct ParamDetail { uint32_t flags = 0; void* cookie = nullptr; };
    std::vector<ParamDetail> paramDetails;      // beside params
    std::unordered_map<clap_id, size_t> paramIndexById;
    std::unique_ptr<std::atomic<double>[]> pendingValues;
    std::unique_ptr<std::atomic<bool>[]> pendingFlags;
    std::atomic<bool> anyPending { false };

    // Activation and processing. The audio thread only ever try-locks processLock.
    std::mutex processLock;
    std::atomic<bool> active { false };
    bool processing = false;
    double sampleRate = 44100.0;
    uint32_t maxFrames = 512;
    int64_t steadyTime = 0;
    std::atomic<int64_t> lastProcessMs { 0 };

    std::atomic<bool> restartRequested { false }, callbackRequested { false }, flushRequested { false },
                      latencyChangedFlag { false }, stateDirty { false };
    std::atomic<uint32_t> rescanFlags { 0 };

    // Audio buffers: our own copies of the inputs, and space for ports the host doesn't use
    std::vector<std::vector<float>> inputScratch, outputScratch;
    std::vector<std::vector<float*>> inputPointers, outputPointers;
    std::vector<clap_audio_buffer_t> inputBuffers, outputBuffers;

    // Events for one block
    std::vector<AnyEvent> inEvents;
    clap_input_events_t inList {};
    clap_output_events_t outList {};
    std::vector<MidiMessage>* currentMidiOut = nullptr;
    uint32_t currentChunkStart = 0;

    // Main-thread services the plug-in asked for
    struct Timer { clap_id id; uint32_t periodMs; std::chrono::steady_clock::time_point due; };
    std::vector<Timer> timers;
    clap_id nextTimerId = 1;
    struct Fd { int fd; uint32_t flags; };
    std::vector<Fd> fds;

    bool editorCreated = false;
    const char* editorApi = nullptr;
    std::atomic<uint32_t> pendingResizeW { 0 }, pendingResizeH { 0 };
    std::atomic<bool> editorClosedFlag { false };

    friend struct HostExtensions;
};

} // namespace elsewhere::clap
