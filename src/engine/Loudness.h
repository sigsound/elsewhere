// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Measures how loud a piece of audio is, as ITU-R BS.1770-4 and EBU R128 say: K-weighted,
    in 400 ms blocks a 100 ms step apart, gated at -70 LUFS and then 10 LU below the level of
    what passed. The loudness range is EBU Tech 3342's, from 3 s blocks gated at -70 LUFS and
    20 LU below, between their 10th and 95th percentiles. The true peak is found four times
    oversampled.

    It's for a whole piece measured from start to end, such as a render: every block is kept,
    so the gates are applied exactly rather than to blocks sorted into bins. Allocates as it
    goes; not for the audio thread.
*/
class Loudness
{
public:
    static constexpr double silence = -100.0;

    /** How much each channel counts: surround channels 1.41 (+1.5 dB), the LFE not at all, the
        rest 1. Taken from a WAV channel mask when there is one; otherwise 6 channels are taken
        to be 5.1 and 8 to be 7.1 (L R C LFE, then the surrounds), and fewer all count fully. */
    static std::vector<double> weightsFor (int numChannels, uint32_t channelMask = 0);

    void prepare (double sampleRate, std::vector<double> channelWeights);

    void process (const float* const* channels, int numSamples);

    struct Readings
    {
        double integratedLufs = silence;
        double rangeLu = 0.0;
        double maxMomentaryLufs = silence, maxShortTermLufs = silence;
        double truePeakDb = silence, samplePeakDb = silence;
        bool integratedValid = false;       ///< false when no block passed the gates
    };

    /** What's been measured so far (whole blocks only). */
    Readings getReadings() const;

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;

        double process (double x) noexcept
        {
            const auto y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }
    };

    struct Channel
    {
        Biquad shelf, highpass;
        double weight = 1.0;
        std::vector<float> line;            // the last few samples, then a chunk's, for oversampling
    };

    static constexpr int chunk = 512;       // measured a channel at a time, this much at once
    std::vector<double> power, filtered;    // a chunk's weighted power, and one phase's points

    double sampleRate = 48000.0;
    std::vector<Channel> channels;
    std::vector<double> taps;               // the oversampling filter, phase by phase
    int tapsPerPhase = 0;

    int hopSamples = 4800, intoHop = 0;
    double hopEnergy = 0.0;
    std::vector<double> hops;               // each 100 ms step's mean weighted power
    double peak = 0.0, truePeak = 0.0;
};
}
