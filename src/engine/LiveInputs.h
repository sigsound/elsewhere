// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    The audio device's inputs as the engine reads them live: the device's input channels for
    the block that's playing, and what one of the song's inputs (one channel of the device, or
    a pair) brings into a track from them.

    Threads: the audio thread hands it each block's channels (setBlock()) before the song's
    graph plays that block, and the graph reads them (addInto()) while it does. It keeps a copy
    of them, as a device may hand over its inputs in the same buffers its outputs go in, which
    are cleared before the song plays into them.
*/
class LiveInputs
{
public:
    /** One of the song's inputs: which of the device's channels it reads, in its own order
        (-1 for one the device doesn't have), and its gain in decibels. */
    struct Input
    {
        std::vector<int> deviceChannels;
        std::atomic<float> gainDb { 0.0f };

        Input() = default;
        explicit Input (std::vector<int> channels, float db = 0.0f) : deviceChannels (std::move (channels)), gainDb (db) {}
    };

    //==============================================================================
    LiveInputs()
    {
        // Enough for most devices, so the audio thread rarely has to make more room
        reserve (8, 4096);
    }

    /** Makes room for a device's channels and its biggest block, ahead of time. */
    void reserve (int numChannels, int numSamples)
    {
        if ((int) copies.size() < numChannels)
            copies.resize ((size_t) numChannels);

        for (auto& c : copies)
            if ((int) c.size() < numSamples)
                c.resize ((size_t) numSamples);

        pointers.resize (copies.size());

        for (size_t i = 0; i < copies.size(); ++i)
            pointers[i] = copies[i].data();
    }

    /** The device's input channels for the block about to play, or null once it's played
        (audio thread). */
    void setBlock (const float* const* channels, int numChannels, int numSamples)
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
        {
            numDeviceChannels = blockSamples = 0;
            return;
        }

        if ((int) copies.size() < numChannels || (int) copies.front().size() < numSamples)
            reserve (numChannels, numSamples);      // a device bigger than was made room for

        for (int c = 0; c < numChannels; ++c)
        {
            if (channels[c] != nullptr)
                std::copy (channels[c], channels[c] + numSamples, copies[(size_t) c].begin());
            else
                std::fill (copies[(size_t) c].begin(), copies[(size_t) c].begin() + numSamples, 0.0f);
        }

        numDeviceChannels = numChannels;
        blockSamples = numSamples;
        blocks.fetch_add (1, std::memory_order_relaxed);
    }

    /** Where one reader (a song played live) is in the block: a song may be played a block in
        pieces (where it goes round a loop), each reading on from where the last left off. */
    struct Reader
    {
        int64_t block = -1;
        int offset = 0;
    };

    /** Where a reader's next piece starts in the block (from the start in a new one). */
    int pieceStart (Reader& r) const noexcept
    {
        const auto b = blocks.load (std::memory_order_relaxed);

        if (r.block != b)
        {
            r.block = b;
            r.offset = 0;
        }

        return r.offset;
    }

    /** A reader's piece has been played. */
    static void pieceEnd (Reader& r, int numSamples) noexcept    { r.offset += numSamples; }

    /** How many blocks it's been handed. */
    int64_t getNumBlocks() const noexcept       { return blocks.load (std::memory_order_relaxed); }
    int getNumDeviceChannels() const noexcept   { return numDeviceChannels; }
    int getBlockSamples() const noexcept        { return blockSamples; }

    //==============================================================================
    /** Adds what an input brings in this block into a track's channels: its channels with its
        gain (left as they are within a hundredth of a decibel of none), and copies of its last
        channel into any more of the track's channels than it has, from a point in the block.
        `scratch` holds a block of one channel. Returns how many samples it added (0 with no
        block, or none of the device's channels). */
    int addInto (const Input& in, float* const* dest, int destChannels, int numSamples, float* scratch, int offset = 0) const noexcept
    {
        const int n = std::min (numSamples, blockSamples - std::max (0, offset));
        const int own = (int) in.deviceChannels.size();

        if (n <= 0 || own == 0 || numDeviceChannels == 0)
            return 0;

        const float db = in.gainDb.load (std::memory_order_relaxed);
        const bool gained = db > 0.01f || db < -0.01f;
        const float gain = gained ? std::pow (10.0f, db * (1.0f / 20.0f)) : 1.0f;

        for (int c = 0; c < destChannels; ++c)
        {
            // A track with more channels than the input hears its last one again
            const int from = in.deviceChannels[(size_t) std::min (c, own - 1)];
            const float* src = from >= 0 && from < numDeviceChannels ? pointers[(size_t) from] + offset : nullptr;

            if (src == nullptr || dest[c] == nullptr)
                continue;

            if (gained)
            {
                for (int i = 0; i < n; ++i)
                    scratch[i] = src[i] * gain;

                src = scratch;
            }

            for (int i = 0; i < n; ++i)
                dest[c][i] += src[i];
        }

        return n;
    }

private:
    std::vector<std::vector<float>> copies;
    std::vector<const float*> pointers;
    int numDeviceChannels = 0, blockSamples = 0;
    std::atomic<int64_t> blocks { 0 };
};

} // namespace elsewhere::engine
