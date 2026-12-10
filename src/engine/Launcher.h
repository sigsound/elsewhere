// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>

namespace elsewhere::engine
{
class TempoMap;

/**
    Launching clips: when a clip launched or stopped in the Session starts or stops playing, and
    which stretch of each block it plays.

    Places are in beats: song beats (where the song is, which go round with its loop) and
    monotonic beats (how many beats have gone by since playback started, which never go back),
    so a launch can wait for a bar line however the song loops.
*/
namespace Launcher
{
    /** A stretch of beats, the end excluded. */
    struct Beats
    {
        double start = 0.0, end = 0.0;

        double length() const noexcept                  { return end - start; }
        bool isEmpty() const noexcept                   { return end <= start; }
        bool contains (double beat) const noexcept      { return beat >= start && beat < end; }

        /** The same start, this long (never less than nothing). */
        Beats withLength (double newLength) const noexcept  { return { start, start + (newLength > 0.0 ? newLength : 0.0) }; }

        static Beats endingAt (double end, double length) noexcept     { return { end - length, end }; }
        static Beats from (double start, double length) noexcept       { return { start, start + length }; }
    };

    /** A block, in song beats and monotonic beats. */
    struct Block
    {
        Beats song, monotonic;
    };

    //==============================================================================
    /**
        Whether one clip is playing, and what's queued for it: launched or stopped by the main
        thread, now or at a monotonic beat, and moved on block by block by the audio thread,
        which learns from it which stretch of each block the clip plays, and from where.

        Threads: play(), stop() and the rest on the main thread; advance() on the audio thread,
        which never waits (if the main thread is queueing something just then, it's picked up a
        block later).
    */
    class LaunchHandle
    {
    public:
        enum class PlayState : char { stopped, playing };
        enum class QueueState : char { stopQueued, playQueued };

        LaunchHandle() = default;

        /** A handle playing as another is (the same start, so far). */
        LaunchHandle (const LaunchHandle&);
        LaunchHandle& operator= (const LaunchHandle&) = delete;

        PlayState getPlayingStatus() const noexcept;
        std::optional<QueueState> getQueuedStatus() const noexcept;
        std::optional<double> getQueuedPosition() const noexcept;

        /** Plays from a monotonic beat, or as soon as it can. */
        void play (std::optional<double> monotonicBeat) noexcept;

        /** Stops at a monotonic beat, or as soon as it can; a launch still waiting is called off. */
        void stop (std::optional<double> monotonicBeat) noexcept;

        /** Plays as if it had started when another did, from a monotonic beat or as soon as it can. */
        void playSynced (const LaunchHandle&, std::optional<double> monotonicBeat) noexcept;

        /** Starts it again every so many beats as it plays, or not. */
        void setLooping (std::optional<double> beats) noexcept;

        /** Moves where it's playing from by some beats, if it's playing. */
        void nudge (double beats) noexcept;

        /** A block in up to two parts, which may play or not, each from where the clip started. */
        struct Split
        {
            bool playing1 = false, playing2 = false;
            Beats range1, range2;       ///< song beats
            bool isSplit = false;
            std::optional<double> playStart1, playStart2;  ///< the song beat the clip started playing at
        };

        /** Moves it on by a block, starting or stopping anything queued that falls in it.
            Returns the block's song beats, split where the clip starts or stops. Audio thread. */
        Split advance (const Block&) noexcept;

        /** The song beats it's been playing for since it started (as if the song hadn't looped,
            so it only grows), and the same in monotonic beats; nothing if it's stopped. */
        std::optional<Beats> getPlayedRange() const noexcept;
        std::optional<Beats> getPlayedMonotonicRange() const noexcept;

        /** The song beats it played for the time before. */
        std::optional<Beats> getLastPlayedRange() const noexcept;

        /** One time it played: numbered from 1 in the order they started, and the song beats it
            played for (as if the song hadn't looped). Each start is a new time, whether it was
            launched or started again as it loops. */
        struct Run
        {
            uint64_t number = 0;
            Beats played;
        };

        static constexpr int maxFinished = 32;

        /** The times it's played: the latest it's finished (up to maxFinished, oldest first),
            how many it's finished in all, and the one it's playing now, if it is. Each is kept
            as it plays, so whoever looks now and then misses none, however short. Any thread. */
        struct Runs
        {
            std::array<Run, maxFinished> finished {};
            int numFinished = 0;
            uint64_t totalFinished = 0;
            std::optional<Run> playing;
        };

        Runs getRuns() const noexcept;

    private:
        /** A copy of T, written and read whole by any thread, never torn; each holds it only
            for the copy. */
        template <typename T>
        class Locked
        {
        public:
            T load() const noexcept
            {
                lock();
                auto v = value;
                unlock();
                return v;
            }

            void store (const T& v) noexcept
            {
                lock();
                value = v;
                unlock();
            }

            /** Takes the lock if it's free, and says if it did. */
            bool tryLock() const noexcept      { return ! flag.test_and_set (std::memory_order_acquire); }
            void lock() const noexcept         { while (flag.test_and_set (std::memory_order_acquire)) {} }
            void unlock() const noexcept       { flag.clear (std::memory_order_release); }

            T value {};     ///< only with the lock held

        private:
            mutable std::atomic_flag flag;
        };

        struct Next
        {
            QueueState state = QueueState::playQueued;
            std::optional<double> position;
        };

        struct Current
        {
            double startBeat = 0.0, startMonotonicBeat = 0.0, duration = 0.0;
            uint64_t run = 0;
        };

        struct Finished
        {
            std::array<Run, maxFinished> runs {};     ///< a ring: the latest is at (total - 1) % maxFinished
            uint64_t total = 0;
        };

        std::atomic<PlayState> playState { PlayState::stopped };
        Locked<std::optional<Next>> next;
        Locked<std::optional<Beats>> lastPlayed;
        Locked<std::optional<Current>> current, syncFrom;
        Locked<std::optional<double>> loopLength;
        Locked<Finished> finished;
        uint64_t runsStarted = 0;       ///< audio thread only
        std::atomic<double> nudgeBeats { 0.0 };

        /** A run starting now, and the one it ends (played for so long), if any. Audio thread. */
        Current startRun (double startBeat, double startMonotonicBeat, double duration) noexcept;
        void finishRun (const std::optional<Current>&, double duration) noexcept;

        std::optional<Next> peekNext() const noexcept;
        void pushNext (QueueState, std::optional<double>) noexcept;
    };

    //==============================================================================
    /** How launches are quantised, as a fraction of a bar: 8 is every 8 bars, 0.25 every
        quarter of a bar, 1/6 every quarter-note triplet; 0 is not at all. */
    using Quantisation = double;

    /** The next quantised song beat at or after this one. */
    double nextLaunchBeat (Quantisation, const TempoMap&, double beat) noexcept;

    /** How many beats from a song beat until a launch quantised by `next`, going round the
        song's loop (song beats) if it loops. */
    double launchOffset (const std::function<double (double)>& next, double beat, std::optional<Beats> loop);

    /** How long a take recorded into a clip slot loops: what was recorded rounded to the
        nearest whole number of bars, a bar at least. */
    double slotLoopBeats (double recordedBeats, double beatsPerBar) noexcept;
}

} // namespace elsewhere::engine
