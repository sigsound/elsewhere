// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioReader.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    An audio file in brief, for drawing its waveform: each channel's lowest and highest
    sample in every 256, as whole numbers from -128 to 127 (a level times 127, rounded to
    the nearest even when halfway, and never the same, so every point shows). The last
    few samples, if the file's length isn't a whole number of 256s, are left out.

    It's made a block at a time (see addFrom), and can be drawn from while it's made: what's
    not made yet is silent. Columns works out what each column of pixels shows.

    Threads: made on one thread; read from any, as it's made.
*/
class Summary
{
public:
    static constexpr int samplesPerPoint = 256;

    /** A run of samples' range, -128 to 127. "Nothing" is high below low. */
    struct Level
    {
        int8_t low = 0, high = 0;

        bool showsAnything() const noexcept     { return high > low; }

        /** From a range of levels (-1 to 1). */
        static Level of (float lowest, float highest) noexcept;
        bool operator== (const Level&) const = default;
    };

    Summary (int numChannels, double sampleRate, int64_t lengthInSamples);

    int getNumChannels() const noexcept             { return numChannels; }
    double getSampleRate() const noexcept           { return sampleRate; }
    int64_t getLengthInSamples() const noexcept     { return length; }
    double getLengthInSeconds() const noexcept      { return sampleRate > 0.0 ? (double) length / sampleRate : 0.0; }

    /** How far it's made, in the file's samples. */
    int64_t getNumDone() const noexcept             { return done.load (std::memory_order_acquire); }
    bool isDone() const noexcept                    { return getNumDone() >= length; }
    double getProportionDone() const noexcept;

    /** Makes the next block (65536 samples) from the file. Returns true once it's all made. */
    bool addFrom (AudioReader&);

    /** Makes the rest, asking `stop` between blocks. Returns true if it's all made. */
    bool makeFrom (AudioReader&, const std::function<bool()>& stop = {});

    /** The range of a channel's points from `first` to `last` (both included), or nothing. */
    Level range (int channel, int first, int last) const noexcept;

    /** A channel's range between two times in seconds, as levels (the points' values over 128). */
    void approximateRange (double startSeconds, double endSeconds, int channel, float& lowest, float& highest) const noexcept;

    /** The loudest point, 0 to 1. */
    float getApproximatePeak() const noexcept;

    //==============================================================================
    /** What each column of pixels shows, across a stretch of time. */
    class Columns
    {
    public:
        /** Works them out for `width` columns from `startSeconds` to `endSeconds` (unless they're
            as they were), for every channel. Zoomed in further than a point a column, they're
            read from the file, through `reader`. Returns false if there's nothing to show. */
        bool refill (const Summary&, AudioReader* reader, int width, double startSeconds, double endSeconds);

        int getWidth() const noexcept                       { return width; }
        int getNumChannels() const noexcept                 { return numChannels; }
        const Level* get (int channel) const noexcept       { return data.data() + (size_t) channel * (size_t) width; }

        /** Works them out again next time. */
        void invalidate() noexcept                          { valid = false; }

    private:
        std::vector<Level> data;
        const Summary* from = nullptr;
        int64_t fromDone = -1;
        double start = 0.0, secondsPerColumn = 0.0;
        int width = 0, numChannels = 0;
        bool valid = false;
    };

    /** A run of the file's samples' range on each channel (silence past its end), as levels. */
    static void readRange (AudioReader&, int64_t start, int64_t num, std::vector<std::pair<float, float>>& perChannel);

private:
    const int numChannels;
    const double sampleRate;
    const int64_t length;
    const int numPoints;
    std::vector<Level> points;                  // channel by channel
    std::atomic<int64_t> done { 0 };

    Level point (int channel, int index, int pointsDone) const noexcept;
};

//==============================================================================
/**
    Makes files' summaries in the background, one at a time, and keeps them.

    Threads: get() on any thread; the making on a thread of its own.
*/
class Summaries
{
public:
    Summaries();
    ~Summaries();

    /** A file's summary, by a key that changes whenever the file does: the first time a file's
        asked about it's made in the background from the reader `open` makes, and can be drawn
        while it is. None if `open` makes no reader. */
    std::shared_ptr<const Summary> get (const std::string& key, const std::function<std::shared_ptr<AudioReader>()>& open);

    /** Waits until all that's been asked for is made (for tests). */
    void waitUntilDone();

    /** Forgets every summary nobody's using. */
    void forgetUnused();

private:
    struct Making
    {
        std::shared_ptr<Summary> summary;
        std::shared_ptr<AudioReader> reader;
    };

    std::mutex lock;
    std::condition_variable wake, idle;
    std::map<std::string, std::shared_ptr<Summary>> made;
    std::deque<Making> queue;
    bool working = false;
    std::atomic<bool> quitting { false };
    std::thread thread;

    void run();
};

} // namespace elsewhere::engine
