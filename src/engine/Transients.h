// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioReader.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Where the hits are in an audio file: the times, in seconds into the file, where its
    sound jumps up.

    Its first channel is read twice, a chunk at a time: once for its loudest sample, then
    scaled so that's full level, followed by an envelope (twice), differentiated, followed
    again, and wherever that goes over -25 dB with nothing found in the 50 ms before, a hit
    is put half a millisecond earlier (but not before the start of the chunk it's in).
    Hits closer than 100 ms to the next one kept are then dropped, working back from the
    end, until none are (or ten times round). This is how transients have always been
    found, so markers placed by them land where they did.
*/
namespace Transients
{
    /** Finds them, reading the file from the start. `stop` is asked between chunks: if it
        says to, it gives up and returns what it has. */
    std::vector<double> find (AudioReader&, const std::function<bool()>& stop = {});

    //==============================================================================
    /**
        Finds files' transients in the background, one at a time, and keeps them.

        Threads: get() on any thread; the finding on a thread of its own.
    */
    class Finder
    {
    public:
        Finder();
        ~Finder();

        /** A file's transients, by a key that changes whenever the file does, or nothing yet:
            the first time a file is asked about, they're found in the background, from the
            reader `open` makes (if it makes none, it has none). */
        std::optional<std::vector<double>> get (const std::string& key, const std::function<std::shared_ptr<AudioReader>()>& open);

        /** Waits until all that's been asked for is found (for tests). */
        void waitUntilDone();

    private:
        std::mutex lock;
        std::condition_variable wake, done;
        std::map<std::string, std::vector<double>> found;
        std::deque<std::pair<std::string, std::shared_ptr<AudioReader>>> queue;
        std::string working;
        std::atomic<bool> quitting { false };
        std::thread thread;

        void run();
    };
}

} // namespace elsewhere::engine
