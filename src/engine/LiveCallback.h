// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    The engine's own callback from the audio device: everything that plays through the device
    comes through here, block by block.

    What plays are its guests: the song's playing (the main guest) and whatever else wants the
    device (a preview of a file, a monitor of another app, a talk mic). Each is told when the
    device starts and stops, and in each block gets the device's inputs and plays into the
    outputs, every guest's sound added together. Guests come and go while the device runs; one
    added then is told it's starting first, as if the device had just started.

    It measures how much of each block's time the work takes (the load), the way the app shows
    it and decides when the computer can't keep up.

    The device calls starting(), process() and stopped(); guests are added and taken away on any
    other thread, never the device's.
*/
class LiveCallback
{
public:
    /** What the device is running at. */
    struct Setup
    {
        double sampleRate = 0;
        int blockSize = 0, numInputs = 0, numOutputs = 0;
    };

    /** Something that plays through the device. */
    struct Guest
    {
        virtual ~Guest() = default;

        /** Before its first block (not on the device's thread). */
        virtual void starting (const Setup&) = 0;

        /** A block: the device's inputs, and outputs to play into (cleared before it's called). */
        virtual void process (const float* const* inputs, int numInputs,
                              float* const* outputs, int numOutputs, int numSamples,
                              std::uint64_t hostTimeNs) = 0;

        /** After its last block (not on the device's thread). */
        virtual void stopped() = 0;
    };

    explicit LiveCallback (int maxGuests = 32)
    {
        guests.reserve ((size_t) maxGuests);
    }

    //==============================================================================
    /** The song's playing, which plays first (null for none). */
    void setMain (Guest* g)
    {
        Guest* old = nullptr;

        if (g != nullptr && isRunning())
            g->starting (setup);

        {
            const Hold hold (lock);
            old = mainGuest;
            mainGuest = g;
        }

        if (old != nullptr && old != g && isRunning())
            old->stopped();
    }

    /** Adds a guest (once), told it's starting if the device is running. */
    void add (Guest& g)
    {
        if (contains (g))
            return;

        if (isRunning())
            g.starting (setup);

        const Hold hold (lock);

        if (guests.size() < guests.capacity())
            guests.push_back (&g);
    }

    /** Takes a guest away, told it's stopped if the device is running. */
    void remove (Guest& g)
    {
        bool found = false;

        {
            const Hold hold (lock);

            for (auto it = guests.begin(); it != guests.end(); ++it)
            {
                if (*it == &g)
                {
                    guests.erase (it);
                    found = true;
                    break;
                }
            }
        }

        if (found && isRunning())
            g.stopped();
    }

    bool contains (const Guest& g) const
    {
        const Hold hold (lock);

        for (auto* x : guests)
            if (x == &g)
                return true;

        return false;
    }

    //==============================================================================
    /** The device is starting (not on its thread). */
    void starting (const Setup& s)
    {
        std::vector<Guest*> all;

        {
            const Hold hold (lock);
            setup = s;
            scratch.assign ((size_t) std::max (0, s.numOutputs), std::vector<float> ((size_t) std::max (1, s.blockSize)));
            scratchPointers.resize (scratch.size());

            for (size_t i = 0; i < scratch.size(); ++i)
                scratchPointers[i] = scratch[i].data();

            inputPieces.assign ((size_t) std::max (64, s.numInputs), nullptr);
            all = everyone();
            running.store (true);
        }

        load.store (0.0);

        for (auto* g : all)
            g->starting (s);
    }

    /** The device has stopped (not on its thread). */
    void stopped()
    {
        std::vector<Guest*> all;

        {
            const Hold hold (lock);
            running.store (false);
            all = everyone();
        }

        load.store (0.0);

        for (auto* g : all)
            g->stopped();
    }

    bool isRunning() const noexcept     { return running.load(); }
    const Setup& getSetup() const       { return setup; }

    /** A block from the device (on its thread). */
    void process (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs,
                  int numSamples, std::uint64_t hostTimeNs = 0) noexcept
    {
        const auto began = std::chrono::steady_clock::now();
        clear (outputs, numOutputs, 0, numSamples);

        {
            const Hold hold (lock);

            if (mainGuest != nullptr)
                mainGuest->process (inputs, numInputs, outputs, numOutputs, numSamples, hostTimeNs);

            const int scratchSize = scratch.empty() ? 0 : (int) scratch.front().size();
            const int outs = std::min (numOutputs, (int) scratchPointers.size());

            for (auto* g : guests)
            {
                if (mainGuest == nullptr && g == guests.front())
                {
                    g->process (inputs, numInputs, outputs, numOutputs, numSamples, hostTimeNs);
                    continue;
                }

                // Each other guest plays into the scratch outputs, added to the device's; a
                // block longer than the scratch goes in pieces
                for (int start = 0; start < numSamples; start += scratchSize)
                {
                    const int n = std::min (scratchSize, numSamples - start);
                    pointersFrom (inputs, numInputs, start, inputPieces);
                    clear (scratchPointers.data(), outs, 0, n);
                    g->process (inputPieces.data(), numInputs, scratchPointers.data(), outs, n, hostTimeNs);

                    for (int c = 0; c < outs; ++c)
                        if (outputs[c] != nullptr)
                            for (int i = 0; i < n; ++i)
                                outputs[c][start + i] += scratchPointers[(size_t) c][i];
                }
            }
        }

        measure (began, numSamples);
    }

    //==============================================================================
    /** How much of a block's time the last blocks took (0 to 1, and over 1 when they took
        longer than the block lasts), smoothed over a few blocks. */
    double getLoad() const noexcept     { return load.load (std::memory_order_relaxed); }

private:
    struct SpinLock
    {
        mutable std::atomic_flag flag = ATOMIC_FLAG_INIT;
        void enter() const noexcept     { while (flag.test_and_set (std::memory_order_acquire)) {} }
        void exit() const noexcept      { flag.clear (std::memory_order_release); }
    };

    struct Hold
    {
        explicit Hold (const SpinLock& l) noexcept : lock (l)  { lock.enter(); }
        ~Hold()                                                 { lock.exit(); }
        const SpinLock& lock;
    };

    std::vector<Guest*> everyone() const
    {
        std::vector<Guest*> all;

        if (mainGuest != nullptr)
            all.push_back (mainGuest);

        all.insert (all.end(), guests.begin(), guests.end());
        return all;
    }

    static void clear (float* const* channels, int num, int start, int n) noexcept
    {
        for (int c = 0; c < num; ++c)
            if (channels[c] != nullptr)
                std::memset (channels[c] + start, 0, sizeof (float) * (size_t) n);
    }

    void pointersFrom (const float* const* inputs, int num, int start, std::vector<const float*>& into) noexcept
    {
        if ((int) into.capacity() < num)
            return;     // reserved at starting(); a device with more inputs gets none here

        into.resize ((size_t) num);

        for (int c = 0; c < num; ++c)
            into[(size_t) c] = inputs[c] != nullptr ? inputs[c] + start : nullptr;
    }

    /** As the device manager's measurer has always worked it out: the block's share, eased in
        at a fifth a block. */
    void measure (std::chrono::steady_clock::time_point began, int numSamples) noexcept
    {
        if (setup.sampleRate <= 0 || numSamples <= 0)
            return;

        const double taken = std::chrono::duration<double> (std::chrono::steady_clock::now() - began).count();
        const double share = taken / (numSamples / setup.sampleRate);
        const double was = load.load (std::memory_order_relaxed);
        load.store (was + 0.2 * (share - was), std::memory_order_relaxed);
    }

    SpinLock lock;
    Guest* mainGuest = nullptr;
    std::vector<Guest*> guests;
    Setup setup;
    std::vector<std::vector<float>> scratch;
    std::vector<float*> scratchPointers;
    std::vector<const float*> inputPieces = std::vector<const float*> (64);     // sized at starting()
    std::atomic<bool> running { false };
    std::atomic<double> load { 0.0 };
};

} // namespace elsewhere::engine
