// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "ClapBundle.h"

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
/** A small wait-free queue for one producer thread and one consumer thread. */
template <typename T, size_t capacity>
class SpscQueue
{
public:
    bool push (const T& item)
    {
        auto w = writePos.load (std::memory_order_relaxed);
        auto next = (w + 1) % capacity;

        if (next == readPos.load (std::memory_order_acquire))
            return false;   // full: dropped

        items[w] = item;
        writePos.store (next, std::memory_order_release);
        return true;
    }

    bool pop (T& item)
    {
        auto r = readPos.load (std::memory_order_relaxed);

        if (r == writePos.load (std::memory_order_acquire))
            return false;

        item = items[r];
        readPos.store ((r + 1) % capacity, std::memory_order_release);
        return true;
    }

private:
    std::array<T, capacity> items {};
    std::atomic<size_t> writePos { 0 }, readPos { 0 };
};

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
class Plugin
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

    struct Param
    {
        clap_id id = CLAP_INVALID_ID;
        std::string name, module;
        double min = 0.0, max = 1.0, defaultValue = 0.0;
        uint32_t flags = 0;
        void* cookie = nullptr;

        bool is (uint32_t flag) const   { return (flags & flag) != 0; }
        bool isStepped() const          { return is (CLAP_PARAM_IS_STEPPED); }
        bool isAutomatable() const      { return is (CLAP_PARAM_IS_AUTOMATABLE) && ! is (CLAP_PARAM_IS_HIDDEN) && ! is (CLAP_PARAM_IS_READONLY); }
        double toNormalised (double plain) const;
        double fromNormalised (double normalised) const;
    };

    /** A short (up to 3 byte) MIDI message at a sample offset in the block. */
    struct MidiMessage
    {
        uint32_t time = 0;
        uint8_t size = 0;
        uint8_t bytes[3] = {};
    };

    /** Where the song is, for tempo-synced plug-ins. Leave `valid` false when there's no timeline. */
    struct Transport
    {
        bool valid = false, playing = false, recording = false, looping = false;
        double bpm = 120.0, beats = 0.0, seconds = 0.0, barStartBeats = 0.0;
        double loopStartBeats = 0.0, loopEndBeats = 0.0;
        int32_t barNumber = 0;
        uint16_t timeSigNumerator = 4, timeSigDenominator = 4;
    };

    /** What the plug-in tells the host. Called on the main thread. */
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void paramChangedByPlugin (size_t /*paramIndex*/, double /*plainValue*/) {}
        virtual void paramGestureBegan (size_t /*paramIndex*/) {}
        virtual void paramGestureEnded (size_t /*paramIndex*/) {}
        virtual void paramInfoChanged() {}
        virtual void latencyChanged (uint32_t /*samples*/) {}
        virtual void stateChanged() {}
        /** The editor wants a new size (in the units guiGetSize() uses). Return true if it was resized. */
        virtual bool editorResizeRequested (uint32_t /*width*/, uint32_t /*height*/) { return false; }
        virtual void editorClosed() {}
    };

    //==============================================================================
    /** Creates and initialises a plug-in from the bundle. Main thread. */
    static std::unique_ptr<Plugin> create (std::shared_ptr<Bundle>, const std::string& pluginId, std::string& error);
    ~Plugin();

    /** How the host introduces itself to plug-ins. Call once, before creating any. */
    static void setHostDetails (const std::string& name, const std::string& vendor, const std::string& url, const std::string& version);

    const PluginInfo& getInfo() const                           { return info; }
    const std::vector<AudioPort>& getAudioInputs() const        { return audioInputs; }
    const std::vector<AudioPort>& getAudioOutputs() const       { return audioOutputs; }
    const std::vector<NotePort>& getNoteInputs() const          { return noteInputs; }
    const std::vector<NotePort>& getNoteOutputs() const         { return noteOutputs; }
    uint32_t getMainInputChannels() const                       { return audioInputs.empty() ? 0 : audioInputs[0].channels; }
    uint32_t getMainOutputChannels() const                      { return audioOutputs.empty() ? 0 : audioOutputs[0].channels; }

    void setListener (Listener* l)                              { listener = l; }

    //==============================================================================
    /** Main thread. */
    bool activate (double sampleRate, uint32_t maxFramesPerBlock);
    void deactivate();
    bool isActive() const                                       { return active.load(); }

    /** Call often (every 10 ms or so) on the main thread. */
    void idle();

    /** Audio thread. Inputs and outputs may be the same memory. MIDI in must be in time order. */
    void process (const float* const* inputs, uint32_t numInputs, float* const* outputs, uint32_t numOutputs,
                  uint32_t numFrames, const MidiMessage* midiIn, size_t numMidiIn,
                  std::vector<MidiMessage>& midiOut, const Transport&);

    /** Silences voices and tails, e.g. after a jump in the timeline. Audio thread. */
    void reset();

    //==============================================================================
    size_t getNumParams() const                                 { return params.size(); }
    const Param& getParam (size_t index) const                  { return params[index]; }
    double getParamValue (size_t index) const                   { return values[index].load (std::memory_order_relaxed); }

    /** Any thread: the plug-in gets the new value at its next block (or flush). */
    void setParamValue (size_t index, double plainValue);

    /** Main thread (other threads get a plain number). */
    std::string paramValueToText (size_t index, double plainValue) const;
    std::optional<double> paramTextToValue (size_t index, const std::string& text) const;

    //==============================================================================
    /** Main thread. */
    bool saveState (std::vector<uint8_t>& out);
    bool loadState (const void* data, size_t size);

    uint32_t getLatency() const;
    /** In samples; UINT32_MAX for an endless tail. */
    uint32_t getTail() const;

    //==============================================================================
    /** The plug-in's own editor, embedded in a host window. Main thread. */
    bool hasEditor() const;
    bool editorCreate (double scale);
    bool editorAttach (void* nativeParentView);
    bool editorGetSize (uint32_t& width, uint32_t& height) const;
    bool editorCanResize() const;
    /** Asks for a size; the plug-in may adjust it to one it can take. */
    bool editorSetSize (uint32_t& width, uint32_t& height);
    void editorDestroy();
    bool isEditorOpen() const                                   { return editorCreated; }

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
    Listener* listener = nullptr;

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
    std::vector<Param> params;
    std::unordered_map<clap_id, size_t> paramIndexById;
    std::unique_ptr<std::atomic<double>[]> values, pendingValues;
    std::unique_ptr<std::atomic<bool>[]> pendingFlags;
    std::atomic<bool> anyPending { false };

    // From the plug-in, to the main thread
    struct ParamEvent { enum Type : uint8_t { changed, began, ended } type = changed; uint32_t index = 0; double value = 0.0; };
    SpscQueue<ParamEvent, 4096> fromPlugin;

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
