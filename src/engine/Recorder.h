// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Where a take's audio goes: a file, opened by whoever started the take. The recorder's
    writer thread writes to it, never the audio thread.
*/
class RecordingFile
{
public:
    virtual ~RecordingFile() = default;

    /** Adds samples to the end, one pointer per channel. Returns false if it couldn't. */
    virtual bool write (const float* const* channels, int numChannels, int numSamples) = 0;
};

//==============================================================================
/**
    Records audio inputs to disk. Each take is one input recording onto one track: the audio
    thread hands it every block the input brings in, it keeps the samples that fall in the
    take (allowing for the time the input takes to arrive and the song's latency), and the
    recorder's writer thread writes them to the take's file, so the audio thread never waits
    on the disk. Samples are kept to the sample the way recordings have always been, and none
    is lost if the writer falls behind: once it's the whole buffer behind, what comes in waits
    in memory found for it then.

    Threads: start a take and finish it on the main thread; addBlock() on the audio thread.
*/
class Recorder
{
public:
    Recorder();
    ~Recorder();

    /** A stretch of the song in seconds, the end excluded. */
    struct Range
    {
        double start = 0.0, end = 0.0;

        bool overlaps (Range other) const noexcept   { return other.start < end && start < other.end; }
        bool operator== (const Range&) const = default;
    };

    /** How a take records. */
    struct TakeSettings
    {
        double sampleRate = 44100.0;
        int numChannels = 2;

        Range punch;            ///< where the recording goes in the song
        Range mute;             ///< where the track's own clips are silenced while it records over them
        Range blocks;           ///< the blocks to record from: the punch range, later by the input's delay

        /** Samples to drop from the start of what comes in (the input's delay and the song's
            latency): the first block's lateness is taken off, and if that leaves it negative,
            silence goes in first instead. */
        int adjustSamples = 0;

        /** Nothing is kept until the input is louder than this (in dB), and the take then starts
            from that block; none if it's at or below -50 dB. */
        float triggerDb = -100.0f;

        /** How much the take holds, without the audio thread allocating or waiting, for the
            writer to catch up. */
        double bufferSeconds = 10.0;
    };

    //==============================================================================
    class Take
    {
    public:
        ~Take();

        /** A block of the input, starting this far into the song (seconds, as if it hadn't
            looped). Keeps what belongs in the take. Returns whether the track's own clips should
            be silent for this block. Audio thread. */
        bool addBlock (double blockStart, const float* const* channels, int numSamples) noexcept;

        /** Where it starts in the song: the punch-in, or where the trigger was reached. */
        double getPunchIn() const noexcept          { return punchIn.load (std::memory_order_acquire); }

        bool hasHitThreshold() const noexcept       { return hitThreshold.load (std::memory_order_acquire); }

        /** Records on up to this point (seconds into the song, as if it hadn't looped). */
        void setBlocksEnd (double) noexcept;
        double getBlocksEnd() const noexcept        { return blocksEnd.load (std::memory_order_acquire); }

        /** Whether it's been handed every block up to where it records to: it has all it'll
            keep, and can be finished. Any thread. */
        bool isComplete() const noexcept
        {
            return offeredUpTo.load (std::memory_order_acquire) >= getBlocksEnd();
        }

        /** Keeps nothing more from now on. */
        void stopTaking() noexcept                  { stopped.store (true, std::memory_order_release); }

        /** Waits until everything kept has been written, and lets go of the file. Main thread,
            once nothing more will be added. */
        void finish();

        /** Samples that waited in memory found for them as they came, because the writer had
            fallen the whole buffer behind (none, normally). */
        int64_t getOverflowedSamples() const noexcept   { return overflowed.load (std::memory_order_relaxed); }

        /** Samples lost because not even that memory could be found (none, ever, normally). */
        int64_t getDroppedSamples() const noexcept  { return dropped.load (std::memory_order_relaxed); }

        /** Whether the file refused something. */
        bool hasFailed() const noexcept             { return failed.load (std::memory_order_relaxed); }

    private:
        friend class Recorder;
        Take (Recorder&, TakeSettings, std::unique_ptr<RecordingFile>);

        Recorder& recorder;
        const TakeSettings settings;
        std::unique_ptr<RecordingFile> file;

        // Audio thread only
        int adjustSamples;
        bool firstBlock = true;

        std::atomic<double> punchIn, blocksEnd;
        std::atomic<double> offeredUpTo { -1.0e300 };   // the end of the furthest block it's been handed
        std::atomic<bool> hitThreshold, stopped { false }, failed { false };
        std::atomic<int64_t> dropped { 0 }, overflowed { 0 };

        // One ring per channel: the audio thread writes, the writer thread reads
        const int64_t capacity;
        std::vector<std::vector<float>> ring;
        std::atomic<int64_t> written { 0 }, read { 0 };
        bool finished = false;

        // What comes in once the writer's the whole ring behind, after the ring
        std::mutex overflowLock;
        std::vector<std::vector<float>> overflow;
        std::atomic<bool> overflowing { false };

        void push (const float* const* channels, int offset, int numSamples) noexcept;
        void pushSilence (int numSamples) noexcept;
        bool drain();       // writer thread: true if it wrote anything
    };

    /** Starts a take writing to this file. */
    std::unique_ptr<Take> startTake (TakeSettings, std::unique_ptr<RecordingFile>);

    /** How many takes are recording. */
    int getNumTakes() const;

private:
    mutable std::mutex lock;        // the takes, and a take's draining
    std::vector<Take*> takes;
    std::thread writer;
    std::atomic<uint32_t> wake { 0 };
    std::atomic<bool> exiting { false };

    void add (Take&);
    void remove (Take&);
    void notify() noexcept;
    void writeUntilStopped();
};

} // namespace elsewhere::engine
