// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Elsewhere's plug-in host core: what every hosted plug-in looks like to the rest of Elsewhere,
// whatever its format (CLAP, VST3, Audio Unit). Plain C++20 with no JUCE or Tracktion types, so it
// carries over unchanged when the engine underneath changes (see src/host/README.md).

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace elsewhere::host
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
/** Which thread is the main (UI) thread. The host calls markMainThread() once, on that thread,
    before loading any plug-in. */
void markMainThread();
bool isMainThread();

/** How the host introduces itself to plug-ins. Set once, before creating any. */
struct HostDetails
{
    std::string name = "Elsewhere", vendor = "Fuzz LLC", url, version = "1";
};

HostDetails& hostDetails();

//==============================================================================
/** One parameter, in the plug-in's own (plain) units. */
struct Param
{
    uint32_t id = 0;
    std::string name, module, units;
    double min = 0.0, max = 1.0, defaultValue = 0.0;
    /** How many values a stepped parameter can take (2 for a switch); 0 for a continuous one. */
    uint32_t steps = 0;
    bool automatable = true, hidden = false, readOnly = false, bypass = false;

    bool isStepped() const          { return steps >= 2; }
    bool isAutomatable() const      { return automatable && ! hidden && ! readOnly; }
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
    int64_t samples = 0;
    int32_t barNumber = 0;
    uint16_t timeSigNumerator = 4, timeSigDenominator = 4;
};

//==============================================================================
/**
    One hosted plug-in instance, of any format.

    Threads:
    - main thread: create, activate, deactivate, state, parameters' text, the editor, and idle()
      (which the host calls every few milliseconds to hand on what the plug-in did);
    - audio thread: process() and reset(). Any thread that calls process() counts as the audio
      thread while it does (an offline render runs on its own thread, for example).

    Parameter changes from the host can come from any thread: they reach the plug-in at the start
    of its next block (or on the main thread when no audio is running). Changes the plug-in makes
    itself (from its editor) reach the Listener on the main thread.

    The audio thread never blocks: a plug-in that's busy (being reactivated, say) outputs silence
    for that block.
*/
class Plugin
{
public:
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
        /** The editor wants a new size (in the units editorGetSize() uses). Return true if it was resized. */
        virtual bool editorResizeRequested (uint32_t /*width*/, uint32_t /*height*/) { return false; }
        virtual void editorClosed() {}
    };

    virtual ~Plugin() = default;

    void setListener (Listener* l)                              { listener = l; }

    //==============================================================================
    virtual uint32_t getMainInputChannels() const = 0;
    virtual uint32_t getMainOutputChannels() const = 0;
    virtual bool acceptsMidi() const = 0;
    virtual bool producesMidi() const = 0;
    virtual bool isInstrument() const = 0;
    /** Takes and makes notes, with no audio of its own. */
    virtual bool isMidiEffect() const                           { return false; }

    //==============================================================================
    /** Main thread. */
    virtual bool activate (double sampleRate, uint32_t maxFramesPerBlock) = 0;
    virtual void deactivate() = 0;
    virtual bool isActive() const = 0;

    /** Call often (every 10 ms or so) on the main thread. */
    virtual void idle() = 0;

    /** Audio thread. Inputs and outputs may be the same memory. MIDI in must be in time order. */
    virtual void process (const float* const* inputs, uint32_t numInputs, float* const* outputs, uint32_t numOutputs,
                          uint32_t numFrames, const MidiMessage* midiIn, size_t numMidiIn,
                          std::vector<MidiMessage>& midiOut, const Transport&) = 0;

    /** Silences voices and tails, e.g. after a jump in the timeline. Audio thread. */
    virtual void reset() = 0;

    //==============================================================================
    /** In the order projects store them (their automation is kept by position). */
    size_t getNumParams() const                                 { return params.size(); }
    const Param& getParam (size_t index) const                  { return params[index]; }
    double getParamValue (size_t index) const                   { return values[index].load (std::memory_order_relaxed); }

    /** Any thread: the plug-in gets the new value at its next block (or on the main thread). */
    virtual void setParamValue (size_t index, double plainValue) = 0;

    /** Main thread (other threads get a plain number). */
    virtual std::string paramValueToText (size_t index, double plainValue) const = 0;
    virtual std::optional<double> paramTextToValue (size_t index, const std::string& text) const = 0;

    //==============================================================================
    /** Main thread. The bytes are the plug-in's state in the form Elsewhere projects keep it. */
    virtual bool saveState (std::vector<uint8_t>& out) = 0;
    virtual bool loadState (const void* data, size_t size) = 0;

    virtual uint32_t getLatency() const = 0;
    /** In samples; UINT32_MAX for an endless tail. */
    virtual uint32_t getTail() const = 0;

    //==============================================================================
    /** The plug-in's own editor, embedded in a host window. Main thread.
        Sizes are in the editor's own units: points on a Mac, physical pixels on Windows. */
    virtual bool hasEditor() const = 0;
    /** scale: the display's scale factor (only used where editors work in physical pixels). */
    virtual bool editorCreate (double scale) = 0;
    /** nativeParentView: an NSView on a Mac, an HWND on Windows. */
    virtual bool editorAttach (void* nativeParentView) = 0;
    virtual bool editorGetSize (uint32_t& width, uint32_t& height) const = 0;
    virtual bool editorCanResize() const = 0;
    /** Asks for a size; the plug-in may adjust it to one it can take. */
    virtual bool editorSetSize (uint32_t& width, uint32_t& height) = 0;
    virtual void editorDestroy() = 0;
    virtual bool isEditorOpen() const = 0;

protected:
    Plugin() = default;

    /** Sets the parameter list, with every value at its default. */
    void setParams (std::vector<Param>);

    /** For a parameter's value that changed on the plug-in's side. Any thread. */
    void storeValue (size_t index, double plainValue)           { values[index].store (plainValue, std::memory_order_relaxed); }

    // Changes the plug-in made, waiting for the main thread
    struct ParamEvent { enum Type : uint8_t { changed, began, ended } type = changed; uint32_t index = 0; double value = 0.0; };
    SpscQueue<ParamEvent, 4096> fromPlugin;

    /** Hands queued ParamEvents to the listener. Main thread. */
    void deliverParamEvents();

    std::vector<Param> params;
    std::unique_ptr<std::atomic<double>[]> values;
    Listener* listener = nullptr;
};

//==============================================================================
/** The order a grouped parameter list is kept in: each group's parameters together, where the
    group's first parameter appears, groups nested in their parents. This is the order Elsewhere
    projects have always stored VST3 and Audio Unit parameters in.

    groupOf[i] is parameter i's group (rootGroup for none); parentOf (group) is a group's parent, or
    nullopt for a group it doesn't know (which is then treated as the root). */
std::vector<size_t> groupedOrder (const std::vector<int64_t>& groupOf, int64_t rootGroup,
                                  const std::function<std::optional<int64_t> (int64_t)>& parentOf);

} // namespace elsewhere::host
