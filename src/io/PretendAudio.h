// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioIo.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace elsewhere::io
{
//==============================================================================
/**
    A pretend audio device, for tests: listed with the system's devices once it's switched on,
    it runs like one, on its own thread, a block at a time at the pace of its rate (or faster).
    What its inputs bring in is made up by a function, and what's played to its outputs is
    kept, so a test can play a song through the whole of the real path (the device layer and
    everything above it) and look at what came out, sample by sample.

    Everything here is for the main thread, except the input function, which runs on the
    device's own.
*/
namespace PretendAudio
{
    struct Settings
    {
        std::string name = "Pretend Device";
        int inputs = 2, outputs = 2;
        double sampleRate = 48000.0;
        int bufferSize = 512;

        /** The latency it reports, in samples. */
        int inputLatency = 0, outputLatency = 0;

        /** How fast it runs: 1 at the pace of its rate, 2 twice as fast, and so on. */
        double speed = 1.0;
    };

    /** Lists it (as the "Pretend" backend) from now on, as it's set. */
    void enable (const Settings&);
    void disable();
    bool isEnabled();
    Settings settings();

    /** Makes what each input brings in: (channel, where to write, how many samples, the
        position of the first since the device started). Silence without one. */
    void setInput (std::function<void (int channel, float* dest, int numSamples, std::uint64_t position)>);

    /** Keeps what's played to the outputs from now on, up to a length; kept() gives it, one
        vector a channel, from the first block after the call. */
    void keep (double seconds);
    std::vector<std::vector<float>> kept();

    /** Blocks played since the device last started. */
    std::uint64_t blocksPlayed();
}

/** The pretend device's backend, made by AudioBackend::createAll while it's switched on. */
std::unique_ptr<AudioBackend> createPretendBackend();

} // namespace elsewhere::io
