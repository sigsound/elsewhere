// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "BeatAudio.h"
#include "Clips.h"
#include "Launcher.h"
#include "Processor.h"
#include "TempoMap.h"

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace elsewhere::engine
{
/**
    The Session: clips launched from slots, playing on their tracks in place of the
    Arrangement.

    Each track that has Session clips plays through a Switch: its Arrangement clips, and a Slot
    for each Session clip, which plays it from wherever its launch handle (see Launcher.h) says
    it started, looping, until it stops. The track plays its Session clips while any is playing
    or about to, and its Arrangement as well unless it's set to play only its slots (which it
    is from soon after a clip launches until the Arrangement is brought back), cutting off the
    Arrangement where a clip starts.

    A Session MIDI clip plays its notes in beats, round its loop, from where it was launched
    (a LoopingMidi), sending note-offs for whatever it leaves held: where it stops, where its
    loop goes round, and where playing starts afresh. A Session audio clip plays its file in
    beats the same way, stretched to the song's tempo as it plays (a BeatAudio).

    Threads: made on the main thread; process() on the audio thread.
*/
namespace Session
{
    using Beats = Launcher::Beats;

    /** Which notes are held, on which channels. */
    struct ActiveNotes
    {
        uint16_t channels[128] = {};    // for each note, a bit for each channel it's held on

        void reset() noexcept;
        bool isActive (int channel, int note) const noexcept;
        void start (int channel, int note) noexcept;
        void clear (int channel, int note) noexcept;
        bool any() const noexcept;
    };

    /** Note-offs for every note held (then forgets them), and the pedals let go on each
        channel they were on (and, while stopped, all notes off there), all at one time. */
    void noteOffs (ActiveNotes&, MidiBuffer&, uint32_t source, double time, bool playing);

    /** A list of MIDI messages in time order, each with its time (in beats here). */
    struct Sequence
    {
        struct Event
        {
            double time = 0.0;
            uint32_t offset = 0, size = 0;
        };

        std::vector<Event> events;
        std::vector<uint8_t> bytes;

        void add (const uint8_t* data, size_t size, double time);
        const uint8_t* data (const Event& e) const noexcept     { return bytes.data() + e.offset; }
    };

    /** Rounding notes to a grid, in beats: to the nearest `fraction` of a beat, moved that
        proportion of the way there (1 all the way). */
    struct Quantise
    {
        bool enabled = false;
        double fraction = 1.0;
        float proportion = 1.0f;

        double roundToNearest (double beat) const noexcept;
    };

    /** A feel a MIDI clip's notes are played with: each beat split into notesPerBeat steps,
        step n played late (or early) by latenesses[n % size] of a step, those in between
        stretched to fit. The clip's strength is already in the latenesses. */
    struct Groove
    {
        int notesPerBeat = 0;
        std::vector<double> latenesses;

        bool isActive() const noexcept;
        double apply (double beat) const noexcept;
    };

    //==============================================================================
    /**
        A MIDI clip played in beats: its messages round its loop (if it has one), from its
        offset, quantised as they play, for as long as the song's beats are within where it
        sits (moved later by a dynamic offset: where it was launched, for a Session clip).

        Each pass round the loop is cut to the loop (notes running over its ends shortened to
        fit). Wherever it starts playing afresh it sends what sets the scene (each channel's
        controllers, program and pitch bend so far, and the notes already held there) and
        note-offs for what it had held; and note-offs where it stops or leaves where it sits.
    */
    class LoopingMidi
    {
    public:
        struct Level { float gain = 1.0f; bool mute = false; };

        struct Clip
        {
            /** Its messages, in beats from its content's start, as they come (note-ons matched
                with their note-offs as they're played). */
            Sequence sequence;

            /** Its MIDI channels, from the first up to but not including the last. */
            int firstChannel = 1, endChannel = 2;

            /** Whether its notes have expression of their own (MPE), each on a member channel
                (2 to 16) besides its own: each note's expression moves with it as it's
                quantised or grooved, and a note already held where it starts playing afresh
                is started again with the expression it started with, then what it's reached. */
            bool mpe = false;

            /** Where it sits in the song, in beats: from 0 for ever, for a Session clip. */
            Beats range { 0.0, std::numeric_limits<double>::max() };

            /** The part of it that loops, in its own beats; empty for none. */
            Beats loop;

            /** Where in it its start is, in beats. */
            double offset = 0.0;

            Quantise quantise;

            /** The feel its notes are played with, after they're quantised; inactive for none. */
            Groove groove;

            /** Its level, read each block. */
            std::function<Level()> level;

            /** Whether it's not played at all (its track silenced, without passing on MIDI). */
            bool skipped = false;
        };

        /** What carries on from one of a song's graphs to the next while the clip plays: the
            notes it has held, where it was launched, and what it was. */
        struct Kept
        {
            std::shared_ptr<ActiveNotes> notes;
            std::shared_ptr<double> dynamicOffset;
            uint32_t source = 0;
            uint64_t contentHash = 0, sequenceHash = 0;
        };

        LoopingMidi (Clip, std::shared_ptr<Kept>);

        /** Moves where it sits later by this many beats (where it was launched). */
        void setDynamicOffset (double beats) noexcept;

        /** Plays part of a block: its MIDI, timed from the part's start, into `out`. */
        struct Section
        {
            int numSamples = 0;
            Beats beats;                        ///< the part's song beats
            double startSeconds = 0.0, endSeconds = 0.0;
            bool playing = false;
            bool contiguous = true;             ///< carrying on from the part before
            bool lastOfLoop = false;
        };

        void process (MidiBuffer& out, const Section&);

        /** Note-offs for what it has held, at a time. */
        void killActiveNotes (MidiBuffer&, double time, bool playing);

        uint32_t getSource() const noexcept     { return source; }

    private:
        Clip clip;
        std::shared_ptr<ActiveNotes> notes;
        std::shared_ptr<double> dynamicOffset;
        uint32_t source = 0;
        Sequence messages;                      // its messages, cut to its loop

        // The pass round the loop being played: its messages in the song's beats, quantised
        std::vector<Sequence::Event> current;
        std::vector<std::pair<size_t, size_t>> noteOffMap;
        double cachedOffset = 0.0;
        size_t currentIndex = 0;
        int loopIndex = 0;

        bool shouldSetScene = false, shouldSendStaleNoteOffs = false, wasMute = false;

        struct Short { uint8_t data[3]; uint32_t size; double time; };
        std::vector<Short> scratch, cleaned;
        std::vector<mpe::Message> mpeScratch;
        std::vector<double> unmoved;

        void cacheSequence (double offset, std::optional<Beats> clipTo);
        void setSequenceTime (double sequenceBeat);
        void setLoopIndex (int);
        void setTime (double editBeat);
        double toSequenceBeat (double editBeat) const;
        double offsetNow() const noexcept;
        bool exhausted() const noexcept;
        double eventTime() const noexcept;
        void advance();
        void setScene (MidiBuffer&, double editBeat);
        ActiveNotes notesOnAt (double editBeat) const;
    };

    //==============================================================================
    /**
        One Session clip on its track: moved on block by block by its launch handle, it plays
        from where the clip was launched in each part of the block it's playing for, fading
        out over 40 samples where it stops (and where it jumps back to its start while playing)
        and sending note-offs for what it leaves held. If it's set to stop after so many beats,
        it stops there, with its follow action (if any) told when.
    */
    class Slot
    {
    public:
        struct Kept
        {
            std::shared_ptr<std::vector<float>> lastSamples;     ///< each channel's last sample played
        };

        /** It plays a MIDI clip or an audio clip (the other null). */
        Slot (std::shared_ptr<Launcher::LaunchHandle>, std::optional<double> stopAfterBeats,
              std::function<void (double monotonicBeat)> followAction,
              std::unique_ptr<LoopingMidi>, std::unique_ptr<BeatAudio>, std::shared_ptr<Kept>);

        Launcher::LaunchHandle& getLaunchHandle() const noexcept    { return *handle; }

        /** How many channels of sound it makes. */
        int getNumChannels() const noexcept     { return audio != nullptr ? audio->getNumChannels() : 0; }

        void prepare (double sampleRate, int maxBlockSize);

        struct Block
        {
            AudioBlock audio;
            MidiBuffer* midi = nullptr;
            int numSamples = 0;
            int64_t startSample = 0;            ///< in the song
            double sampleRate = 48000.0;
            bool playing = false;
            Launcher::Block beats;
            const TempoMap* tempo = nullptr;
        };

        void process (const Block&);

    private:
        std::shared_ptr<Launcher::LaunchHandle> handle;
        std::optional<double> stopAfter;
        std::function<void (double)> followAction;
        std::unique_ptr<LoopingMidi> midi;
        std::unique_ptr<BeatAudio> audio;
        std::shared_ptr<std::vector<float>> lastSamples;
        MidiBuffer sectionMidi;
        std::vector<float*> sectionChannels;

        bool wasPlaying = false, jumped = false, firstOfLoop = false;
        double lastOffset = 0.0;

        void processSplit (const Block&, const Launcher::LaunchHandle::Split&);
        void processSection (const Block&, int startFrame, int endFrame, Beats editBeats, double startSeconds, double endSeconds,
                             Beats clipBeats, bool isPlaying, std::optional<double> playStart, double midiTimeOffset);
        void processStop (const Block&, int startFrame, int endFrame, double noteOffTime);
    };

    //==============================================================================
    /** Fades out from a block's last sample over a few samples, added to what's played next. */
    struct SampleFader
    {
        std::vector<float> samples;
        size_t length = 0, countdown = 0;

        void push (const float* const* channels, int numChannels, int numFrames);
        void trigger (size_t numFrames)     { length = countdown = numFrames; }
        void apply (float* const* channels, int numChannels, int from, int numFrames);
    };

    /**
        A track's Session clips and its Arrangement, switched between as they're launched (see
        the namespace).
    */
    class Switch : public Processor
    {
    public:
        struct Kept
        {
            std::shared_ptr<SampleFader> launcher, arranger;
            std::shared_ptr<ActiveNotes> arrangerNotes;
            uint32_t source = 0;
        };

        /** `arranger` may be null; `playsArranger` is read each block. */
        Switch (TempoMap, std::shared_ptr<Clips> arranger, std::vector<std::unique_ptr<Slot>>,
                std::function<bool()> playsArranger, std::shared_ptr<Kept>);
        ~Switch() override;

        int getNumChannels() const noexcept;
        const std::vector<std::unique_ptr<Slot>>& getSlots() const noexcept    { return slots; }

        void prepare (const ProcessSpec&) override;
        void process (ProcessContext&) override;

    private:
        TempoMap tempo;
        std::shared_ptr<Clips> arranger;
        std::vector<std::unique_ptr<Slot>> slots;
        std::vector<Slot*> order;               // playing first, then about to, then stopping
        std::function<bool()> playsArranger;
        std::shared_ptr<SampleFader> launcherFader, arrangerFader;
        std::shared_ptr<ActiveNotes> arrangerNotes;
        uint32_t source = 0;
        double sampleRate = 48000.0;
        int numChannels = 0;

        std::vector<std::vector<float>> arrangerAudio, slotAudio;
        std::vector<float*> arrangerChannels, slotChannels;
        MidiBuffer arrangerMidi, slotMidi;
    };

    /** How many blocks Session clips have been played for, by every slot (for the tests). */
    int64_t getNumSlotBlocks() noexcept;

    //==============================================================================
    /** What carries on from one of a song's graphs to the next, for every Session clip and
        track, by their ids: kept while a graph holds it. Main thread. */
    class Memory
    {
    public:
        std::shared_ptr<LoopingMidi::Kept> midi (uint64_t id)   { return get (midis, id); }
        std::shared_ptr<Slot::Kept> slot (uint64_t id)          { return get (slotsKept, id); }
        std::shared_ptr<Switch::Kept> track (uint64_t id)       { return get (tracks, id); }
        std::shared_ptr<BeatAudio::Kept> audio (uint64_t id)    { return get (audios, id); }

    private:
        std::map<uint64_t, std::weak_ptr<LoopingMidi::Kept>> midis;
        std::map<uint64_t, std::weak_ptr<Slot::Kept>> slotsKept;
        std::map<uint64_t, std::weak_ptr<Switch::Kept>> tracks;
        std::map<uint64_t, std::weak_ptr<BeatAudio::Kept>> audios;

        template <typename T>
        static std::shared_ptr<T> get (std::map<uint64_t, std::weak_ptr<T>>& m, uint64_t id)
        {
            for (auto i = m.begin(); i != m.end();)
                i = i->second.expired() ? m.erase (i) : std::next (i);

            if (auto existing = m[id].lock())
                return existing;

            auto made = std::make_shared<T>();
            m[id] = made;
            return made;
        }
    };
}

} // namespace elsewhere::engine
