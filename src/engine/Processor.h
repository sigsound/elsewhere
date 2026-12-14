// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace elsewhere::engine
{
class TempoMap;

//==============================================================================
/** A block of audio to work on in place: one pointer per channel, each at the block's first
    sample. */
struct AudioBlock
{
    float* const* channels = nullptr;   ///< null when there's no audio to work on at all
    int numChannels = 0;
    int numSamples = 0;

    explicit operator bool() const noexcept     { return channels != nullptr; }
    float* channel (int c) const noexcept       { return channels[c]; }
};

//==============================================================================
/**
    The MIDI in a block, in the order it arrived, each message with its time (in seconds from
    the block's start) and the source that sent it (0 for none; see LiveMidi.h). Messages can be
    any length.

    It keeps its storage between blocks, so adding to it on the audio thread only allocates
    when a block holds more MIDI than any before it.
*/
class MidiBuffer
{
public:
    MidiBuffer();

    struct Message
    {
        const uint8_t* data = nullptr;
        uint32_t size = 0;
        double time = 0.0;
        uint32_t source = 0;

        /** A byte of the message; 0 past its end. */
        uint8_t byte (uint32_t i) const noexcept    { return i < size ? data[i] : 0; }

        bool isNoteOn() const noexcept          { return (byte (0) & 0xf0) == 0x90 && byte (2) != 0; }
        /** Note-offs, and note-ons with no velocity (which mean the same). */
        bool isNoteOff() const noexcept         { return (byte (0) & 0xf0) == 0x80 || ((byte (0) & 0xf0) == 0x90 && byte (2) == 0); }
    };

    size_t size() const noexcept                { return events.size(); }
    bool empty() const noexcept                 { return events.empty(); }
    Message operator[] (size_t i) const noexcept;

    struct Iterator
    {
        const MidiBuffer* buffer;
        size_t index;

        Message operator*() const noexcept              { return (*buffer)[index]; }
        Iterator& operator++() noexcept                 { ++index; return *this; }
        bool operator!= (const Iterator& o) const       { return index != o.index; }
    };

    Iterator begin() const noexcept             { return { this, 0 }; }
    Iterator end() const noexcept               { return { this, events.size() }; }

    //==============================================================================
    void add (const uint8_t* data, size_t size, double time, uint32_t source = 0);
    void add (const Message& m)                 { add (m.data, m.size, m.time, m.source); }

    /** Empties it, and clears allNotesOff. */
    void clear() noexcept;

    /** Swaps contents (and allNotesOff) without copying. */
    void swapWith (MidiBuffer&) noexcept;

    /** Scales the velocity of every note-on and note-off by a factor, rounding to the nearest
        whole velocity (halves to even) and keeping it within 0 to 127. */
    void multiplyVelocities (float factor) noexcept;

    /** Into time order, keeping the order of messages at the same time, except that a note-off
        goes before a note-on at the same time. Doesn't allocate. */
    void sortByTime();

    /** Into time order the way the MIDI from several places is put together where they meet:
        note-offs ahead of everything else at the same time, and otherwise no promise about the
        order of messages at the same time (though always the same one for the same messages in
        the same order). */
    void sortForMixing();

    /** Adds another buffer's messages after these (each moved later by timeOffset seconds),
        in the order they're in, and takes on its allNotesOff. */
    void append (const MidiBuffer& other, double timeOffset = 0.0);

    /** Adds another buffer's messages (each moved later by timeOffset seconds) into their
        places in time, as sortByTime() would order them, with messages already here first among
        equals. If this buffer was in time order it stays so. Doesn't allocate unless it needs
        more room than it has. */
    void mergeFrom (const MidiBuffer& other, double timeOffset = 0.0);

    /** Makes room for this many messages and bytes, so adding up to them won't allocate. */
    void reserve (size_t numEvents, size_t numBytes);

    /** Everything that was sounding should stop (the transport jumped, or a panic). */
    bool allNotesOff = false;

    /** Goes up with every change, so whoever handed the buffer over can tell if it changed. */
    uint64_t changes() const noexcept           { return changeCount; }

private:
    struct Event { double time; uint32_t source, offset, size; };
    std::vector<Event> events;
    std::vector<uint8_t> bytes;
    uint64_t changeCount = 0;
};

//==============================================================================
/** Where the song is at the start of a block, in beats, and its tempo there. */
struct MusicalPosition
{
    bool valid = false;     ///< false when there's no song to follow
    double bpm = 120.0;
    double beats = 0.0;
};

/** What the transport's set to do as a block plays, for processors (hosted plug-ins) that
    follow it: whether it's recording, and the loop, if it's on, in seconds. */
struct TransportState
{
    bool recording = false, looping = false;
    double loopStartSeconds = 0.0, loopEndSeconds = 0.0;
};

/** Everything a processor gets for one block. */
struct ProcessContext
{
    AudioBlock audio;
    MidiBuffer* midi = nullptr;     ///< null when there's no MIDI to work on at all
    int numSamples = 0;

    /** The block's place in the song, in seconds. While the song is stopped both are where
        it's stopped. A processor whose output is late (its own latency, or what feeds it)
        is given the place that output belongs at: earlier by that much. */
    double startSeconds = 0.0, endSeconds = 0.0;
    MusicalPosition musical;

    /** The block's first sample's place in the song, in samples (as it is before any
        processor's lateness is allowed for). */
    int64_t startSample = 0;

    bool playing = false;
    bool rendering = false;         ///< part of an export or bounce rather than heard live

    /** How many beats have gone by since playing started, at the block's start: a count that
        never goes back, however the song loops or jumps, for launching Session clips. */
    double monotonicBeat = 0.0;

    /** The song moved somewhere new, or started playing, at this block, so whatever was
        sounding should stop: a graph gives every processor its MIDI with allNotesOff set. */
    bool jumped = false;

    /** The song is going round a loop, and this block starts a pass round it (it comes straight
        after the end of the loop), or ends one at the loop's end. */
    bool firstOfLoop = false, lastOfLoop = false;

    TransportState transport;

    /** The song's tempo map, from which a graph works out each processor's musical position;
        null to leave `musical` as it's given. */
    const TempoMap* tempo = nullptr;

    /** What moves once a block for a whole graph (Graph::beforeEachBlock) has already moved
        for this one: a render moves it once for each whole block, and plays a block cut where
        the tempo changes as two. */
    bool movedOn = false;
};

struct ProcessSpec
{
    double sampleRate = 48000.0;
    int maxBlockSize = 512;
    double startSeconds = 0.0;      ///< where in the song the first block will be
};

//==============================================================================
/**
    One of a processor's controls. Its value is read on the audio thread with get(), and is
    whatever the control is set to now, automation and modulation included.

    While Tracktion holds the song the value comes from Tracktion's parameter (follow()); later
    the engine sets it itself.
*/
class Parameter
{
public:
    struct Range
    {
        float start = 0.0f, end = 1.0f;
        float interval = 0.0f;              ///< 0 for a continuous control
        float skew = 1.0f;
        bool symmetricSkew = false;
    };

    Parameter (std::string id, std::string name, float defaultValue, Range,
               std::function<std::string (float)> toText = {});

    const std::string& getId() const noexcept           { return id; }
    const std::string& getName() const noexcept         { return name; }
    float getDefault() const noexcept                   { return defaultValue; }
    const Range& getRange() const noexcept              { return range; }
    std::string toText (float v) const;

    /** The units its value is in ("dB", "Hz"), if they aren't part of its text; often none. */
    std::string getLabel() const                        { return labelFunction ? labelFunction() : std::string(); }

    /** How its value reads, and its units, for a control that learns them after it's made (a
        hosted plug-in's, from the plug-in). Message thread, before it's read. */
    void setText (std::function<std::string (float)> f)  { textFunction = std::move (f); }
    void setLabel (std::function<std::string()> f)       { labelFunction = std::move (f); }

    float get() const noexcept
    {
        if (automated.load (std::memory_order_relaxed))
            return automatedValue.load (std::memory_order_relaxed);

        return source != nullptr ? source->load() : value.load();
    }

    operator float() const noexcept                     { return get(); }

    /** Sets the value (when it isn't following another). */
    void set (float v) noexcept                         { value.store (v); }

    /** Takes its value from somewhere else from now on (null to stop). */
    void follow (const std::atomic<float>* s) noexcept  { source = s; }

    /** From the audio thread: where the song's automation has it now, in place of its own
        value (or the one it follows) until stopAutomating(). */
    void setAutomated (float v) noexcept
    {
        automatedValue.store (v, std::memory_order_relaxed);
        automated.store (true, std::memory_order_relaxed);
    }

    void stopAutomating() noexcept                      { automated.store (false, std::memory_order_relaxed); }
    bool isAutomated() const noexcept                   { return automated.load (std::memory_order_relaxed); }

private:
    std::string id, name;
    float defaultValue;
    Range range;
    std::function<std::string (float)> textFunction;
    std::function<std::string()> labelFunction;
    std::atomic<float> value;
    const std::atomic<float>* source = nullptr;
    std::atomic<float> automatedValue { 0.0f };
    std::atomic<bool> automated { false };
};

//==============================================================================
/**
    One thing that makes or changes sound: one of Elsewhere's devices now, later hosted plug-ins
    and the mixer's own stages.

    Threads: prepare() and release() on the main thread, never at the same time as process();
    process(), reset() and allNotesOff() on the audio thread (or the thread rendering offline).
    Whatever runs a processor makes sure of that, so a processor needs no locks of its own for it.
*/
class Processor
{
public:
    virtual ~Processor() = default;

    /** Before the first block, and again whenever the sample rate or block size changes. */
    virtual void prepare (const ProcessSpec&) {}

    /** What preparing it prepares. A processor that wraps something played by one graph after
        another as the song changes (a device, played through a wrapper made for each graph)
        names what it wraps, so the next graph doesn't prepare it again (resetting it, while the
        last graph may still be playing it): see adopt(). By default, itself. */
    virtual const void* preparationKey() const noexcept     { return this; }

    /** Called in place of prepare() when what it wraps (its preparationKey()) is already
        prepared for this spec and still held by a processor that prepared it: set up only
        what's its own, without preparing what it shares. By default, nothing. */
    virtual void adopt (const ProcessSpec&) {}

    /** It won't be processing for a while; let go of anything big. */
    virtual void release() {}

    /** Works on one block: changes the audio in place, and reads or rewrites the MIDI. */
    virtual void process (ProcessContext&) {}

    /** Clears delays, tails and voices, after a jump in the song. */
    virtual void reset() {}

    /** Stops every note now. */
    virtual void allNotesOff() {}

    /** How many samples late its output is (as when it looks ahead). Read when a graph is
        compiled; whoever changes it compiles again. */
    virtual int getLatencySamples() const { return 0; }

    /** Its controls, in the order the song keeps them. */
    const std::vector<Parameter*>& parameters() const noexcept      { return parameterList; }

protected:
    /** Lists a control (which the processor owns). */
    Parameter& listParameter (Parameter& p)                         { parameterList.push_back (&p); return p; }

private:
    std::vector<Parameter*> parameterList;
};

} // namespace elsewhere::engine
