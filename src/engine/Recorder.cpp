// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Recorder.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine
{
namespace
{
    float gainToDb (float gain) noexcept
    {
        return gain > 0.0f ? 20.0f * std::log10 (gain) : -100.0f;
    }

    int64_t toSamples (double seconds, double sampleRate) noexcept
    {
        return static_cast<int64_t> (seconds * sampleRate + (seconds >= 0.0 ? 0.5 : -0.5));
    }
}

//==============================================================================
Recorder::Recorder() = default;

Recorder::~Recorder()
{
    exiting = true;
    notify();

    if (writer.joinable())
        writer.join();
}

std::unique_ptr<Recorder::Take> Recorder::startTake (TakeSettings settings, std::unique_ptr<RecordingFile> file)
{
    std::unique_ptr<Take> take (new Take (*this, settings, std::move (file)));
    add (*take);
    return take;
}

int Recorder::getNumTakes() const
{
    const std::scoped_lock sl (lock);
    return static_cast<int> (takes.size());
}

void Recorder::add (Take& take)
{
    bool start = false;

    {
        const std::scoped_lock sl (lock);
        takes.push_back (&take);
        start = ! writer.joinable();
    }

    if (start)
    {
        exiting = false;
        writer = std::thread ([this] { writeUntilStopped(); });
    }
}

void Recorder::remove (Take& take)
{
    bool stop = false;

    {
        const std::scoped_lock sl (lock);
        takes.erase (std::remove (takes.begin(), takes.end(), &take), takes.end());
        stop = takes.empty();
    }

    // The thread runs while anything records, as the recording thread always has
    if (stop && writer.joinable())
    {
        exiting = true;
        notify();
        writer.join();
    }
}

void Recorder::notify() noexcept
{
    wake.fetch_add (1, std::memory_order_release);
    wake.notify_one();
}

void Recorder::writeUntilStopped()
{
    while (! exiting.load (std::memory_order_acquire))
    {
        const auto seen = wake.load (std::memory_order_acquire);
        bool wrote = false;

        {
            const std::scoped_lock sl (lock);

            for (auto* take : takes)
                wrote = take->drain() || wrote;
        }

        if (! wrote)
            wake.wait (seen, std::memory_order_acquire);
    }
}

//==============================================================================
Recorder::Take::Take (Recorder& r, TakeSettings s, std::unique_ptr<RecordingFile> f)
    : recorder (r), settings (s), file (std::move (f)),
      adjustSamples (s.adjustSamples),
      punchIn (s.punch.start), blocksEnd (s.blocks.end),
      hitThreshold (s.triggerDb <= -50.0f),
      capacity (std::max<int64_t> (1 << 16, static_cast<int64_t> (s.sampleRate * s.bufferSeconds))),
      ring (static_cast<size_t> (std::max (0, s.numChannels)), std::vector<float> (static_cast<size_t> (capacity))),
      overflow (ring.size())
{
}

Recorder::Take::~Take()
{
    finish();
}

void Recorder::Take::setBlocksEnd (double end) noexcept
{
    blocksEnd.store (end, std::memory_order_release);
}

bool Recorder::Take::addBlock (double blockStart, const float* const* channels, int numSamples) noexcept
{
    const Range block { blockStart, blockStart + static_cast<double> (numSamples) / settings.sampleRate };
    const bool mute = settings.mute.overlaps (block);

    if (block.end > offeredUpTo.load (std::memory_order_relaxed))
        offeredUpTo.store (block.end, std::memory_order_release);

    if (stopped.load (std::memory_order_acquire))
        return mute;

    if (! Range { settings.blocks.start, getBlocksEnd() }.overlaps (block))
        return mute;

    if (! hasHitThreshold())
    {
        float magnitude = 0.0f;

        for (int c = 0; c < settings.numChannels; ++c)
            for (int i = 0; i < numSamples; ++i)
                magnitude = std::max (magnitude, std::abs (channels[c][i]));

        if (! (gainToDb (magnitude) > settings.triggerDb))
            return mute;

        // The take starts with this block, so it isn't late
        punchIn.store (block.start, std::memory_order_release);
        hitThreshold.store (true, std::memory_order_release);
        firstBlock = false;
    }

    if (firstBlock)
    {
        // However late the first block is, that much less is dropped
        firstBlock = false;
        adjustSamples -= static_cast<int> (toSamples (block.start - settings.blocks.start, settings.sampleRate));
    }

    if (adjustSamples < 0)
    {
        // Later still: silence stands in for what came before it, and the block follows
        pushSilence (-adjustSamples);
        push (channels, 0, numSamples);
        adjustSamples = 0;
    }
    else if (adjustSamples > 0)
    {
        if (adjustSamples >= numSamples)
        {
            adjustSamples -= numSamples;
        }
        else
        {
            push (channels, adjustSamples, numSamples - adjustSamples);
            adjustSamples = 0;
        }
    }
    else
    {
        push (channels, 0, numSamples);
    }

    return mute;
}

void Recorder::Take::push (const float* const* channels, int offset, int numSamples) noexcept
{
    const auto w = written.load (std::memory_order_relaxed);

    if (numSamples <= 0)
        return;

    // The writer has fallen the whole buffer behind (a disk that stalls, or recording far faster
    // than real time): rather than lose anything, what comes in waits in memory found for it
    // now, in order, until the writer catches up. Only then does the audio thread allocate
    if (overflowing.load (std::memory_order_acquire)
         || w - read.load (std::memory_order_acquire) + numSamples > capacity)
    {
        const std::scoped_lock sl (overflowLock);

        try
        {
            for (size_t c = 0; c < overflow.size(); ++c)
                for (int i = 0; i < numSamples; ++i)
                    overflow[c].push_back (channels != nullptr ? channels[c][offset + i] : 0.0f);

            overflowed.fetch_add (numSamples, std::memory_order_relaxed);
        }
        catch (...)
        {
            dropped.fetch_add (numSamples, std::memory_order_relaxed);
        }

        overflowing.store (true, std::memory_order_release);
        recorder.notify();
        return;
    }

    for (size_t c = 0; c < ring.size(); ++c)
    {
        auto& r = ring[c];

        for (int i = 0; i < numSamples; ++i)
            r[static_cast<size_t> ((w + i) % capacity)] = channels != nullptr ? channels[c][offset + i] : 0.0f;
    }

    written.store (w + numSamples, std::memory_order_release);
    recorder.notify();
}

void Recorder::Take::pushSilence (int numSamples) noexcept
{
    push (nullptr, 0, numSamples);
}

bool Recorder::Take::drain()
{
    std::vector<const float*> pointers (ring.size());
    bool wrote = false;

    auto writeOut = [&] (int numSamples)
    {
        if (! failed.load (std::memory_order_relaxed)
             && ! file->write (pointers.data(), static_cast<int> (ring.size()), numSamples))
            failed.store (true, std::memory_order_relaxed);

        wrote = true;
    };

    auto drainRing = [&]
    {
        auto r = read.load (std::memory_order_relaxed);
        const auto w = written.load (std::memory_order_acquire);

        while (r < w)
        {
            const auto start = r % capacity;
            const auto chunk = std::min (w - r, capacity - start);

            for (size_t c = 0; c < ring.size(); ++c)
                pointers[c] = ring[c].data() + start;

            writeOut (static_cast<int> (chunk));
            r += chunk;
            read.store (r, std::memory_order_release);
        }
    };

    drainRing();

    if (overflowing.load (std::memory_order_acquire))
    {
        // Nothing goes into the ring while it overflows, so what's left in it came before the
        // overflow: that first, then the overflow, and only then may the ring fill again
        drainRing();
        std::vector<std::vector<float>> waiting (ring.size());

        {
            const std::scoped_lock sl (overflowLock);
            std::swap (waiting, overflow);
            overflowing.store (false, std::memory_order_release);
        }

        if (! waiting.empty() && ! waiting[0].empty())
        {
            for (size_t c = 0; c < waiting.size(); ++c)
                pointers[c] = waiting[c].data();

            writeOut (static_cast<int> (waiting[0].size()));
        }
    }

    return wrote;
}

void Recorder::Take::finish()
{
    if (finished)
        return;

    finished = true;
    stopTaking();

    {
        const std::scoped_lock sl (recorder.lock);
        drain();
    }

    recorder.remove (*this);
    file.reset();
}

} // namespace elsewhere::engine
