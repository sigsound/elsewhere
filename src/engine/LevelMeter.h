// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>

namespace elsewhere::engine
{
/**
    How loud something is as it plays: the peak of each channel, and for MIDI the loudest note
    played, for meters to show. The audio thread hands it each block; each meter reading it
    (a Reader) gets the loudest since it last looked, on its own, so meters showing the same
    thing at different rates don't take each other's peaks.

    Nothing locks: the audio thread never waits for a meter, and a meter never waits for it.
    Up to maxReaders meters may read one at a time (any more read nothing until one goes).

    Levels are in decibels, -100 for silence.
*/
class LevelMeter
{
public:
    static constexpr int maxChannels = 16;
    static constexpr int maxReaders = 16;
    static constexpr float silence = -100.0f;

    /** Decibels from a gain, as meters have always shown them. */
    static float toDecibels (float gain) noexcept       { return gain > 0.0f ? 20.0f * std::log10 (gain) : silence; }

    //==============================================================================
    /** A block of audio (audio thread): each channel's peak. */
    void addBlock (const float* const* channels, int numChannels, int numSamples) noexcept
    {
        numChannels = std::clamp (numChannels, 0, maxChannels);
        channelsUsed.store (numChannels, std::memory_order_relaxed);

        if (! anyReaders())
            return;

        for (int c = 0; c < numChannels; ++c)
        {
            float peak = 0.0f;

            if (const auto* data = channels[c])
                for (int i = 0; i < numSamples; ++i)
                    peak = std::max (peak, std::abs (data[i]));

            for (auto& r : readers)
                if (r.inUse.load (std::memory_order_acquire))
                    raise (r.audio[(size_t) c], peak);
        }
    }

    /** The loudest note played in a block, its velocity from 0 to 1 (audio thread). */
    void addNoteLevel (float velocity) noexcept
    {
        if (! showMidi.load (std::memory_order_relaxed))
            return;

        for (auto& r : readers)
            if (r.inUse.load (std::memory_order_acquire))
                raise (r.midi, velocity);
    }

    /** Whether notes played show (as on a MIDI track's meter). */
    void setShowsNotes (bool shows) noexcept            { showMidi.store (shows, std::memory_order_relaxed); }

    /** How many channels the last block had. */
    int getNumChannels() const noexcept                 { return channelsUsed.load (std::memory_order_relaxed); }

    //==============================================================================
    /** One meter's view of it: the loudest since it last looked. Keeps the LevelMeter alive. */
    class Reader
    {
    public:
        Reader() = default;
        explicit Reader (std::shared_ptr<LevelMeter> m) : meter (std::move (m))   { claim(); }
        ~Reader()                                       { let(); }

        Reader (Reader&& o) noexcept : meter (std::move (o.meter)), slot (o.slot)    { o.slot = -1; }
        Reader& operator= (Reader&& o) noexcept
        {
            if (this != &o)
            {
                let();
                meter = std::move (o.meter);
                slot = o.slot;
                o.slot = -1;
            }

            return *this;
        }

        Reader (const Reader&) = delete;
        Reader& operator= (const Reader&) = delete;

        bool isReading() const noexcept                 { return slot >= 0; }
        LevelMeter* getMeter() const noexcept           { return meter.get(); }

        /** A channel's loudest (dB) since last asked, and starts again. */
        float takeLevel (int channel) noexcept
        {
            if (slot < 0 || channel < 0 || channel >= maxChannels)
                return silence;

            return toDecibels (meter->readers[(size_t) slot].audio[(size_t) channel].exchange (0.0f, std::memory_order_acq_rel));
        }

        /** The loudest note (dB of its velocity) since last asked, and starts again. */
        float takeNoteLevel() noexcept
        {
            if (slot < 0)
                return silence;

            return toDecibels (meter->readers[(size_t) slot].midi.exchange (0.0f, std::memory_order_acq_rel));
        }

    private:
        std::shared_ptr<LevelMeter> meter;
        int slot = -1;

        void claim() noexcept
        {
            if (meter == nullptr)
                return;

            for (int i = 0; i < maxReaders; ++i)
            {
                auto& r = meter->readers[(size_t) i];
                bool expected = false;

                if (r.inUse.compare_exchange_strong (expected, true, std::memory_order_acq_rel))
                {
                    for (auto& a : r.audio)
                        a.store (0.0f, std::memory_order_relaxed);

                    r.midi.store (0.0f, std::memory_order_relaxed);
                    slot = i;
                    meter->readerCount.fetch_add (1, std::memory_order_acq_rel);
                    return;
                }
            }
        }

        void let() noexcept
        {
            if (slot >= 0 && meter != nullptr)
            {
                meter->readers[(size_t) slot].inUse.store (false, std::memory_order_release);
                meter->readerCount.fetch_sub (1, std::memory_order_acq_rel);
            }

            slot = -1;
        }
    };

private:
    struct Slot
    {
        std::atomic<bool> inUse { false };
        std::array<std::atomic<float>, maxChannels> audio {};
        std::atomic<float> midi { 0.0f };
    };

    std::array<Slot, maxReaders> readers;
    std::atomic<int> readerCount { 0 }, channelsUsed { 0 };
    std::atomic<bool> showMidi { false };

    bool anyReaders() const noexcept                    { return readerCount.load (std::memory_order_acquire) > 0; }

    static void raise (std::atomic<float>& level, float v) noexcept
    {
        auto was = level.load (std::memory_order_relaxed);

        while (v > was && ! level.compare_exchange_weak (was, v, std::memory_order_acq_rel))
        {
        }
    }
};

} // namespace elsewhere::engine
