// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Loudness.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine
{
namespace
{
    constexpr double pi = 3.14159265358979323846;
    constexpr int oversampling = 4;

    double toLufs (double power)            { return power > 0.0 ? -0.691 + 10.0 * std::log10 (power) : Loudness::silence; }
    double toDb (double gain)               { return gain > 0.0 ? std::max (Loudness::silence, 20.0 * std::log10 (gain)) : Loudness::silence; }

    double besselI0 (double x)
    {
        double sum = 1.0, term = 1.0;

        for (int k = 1; k < 50; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;

            if (term < sum * 1.0e-17)
                break;
        }

        return sum;
    }
}

std::vector<double> Loudness::weightsFor (int numChannels, uint32_t mask)
{
    std::vector<double> w ((size_t) std::max (0, numChannels), 1.0);

    if (mask != 0)
    {
        // Each channel is the next speaker in the mask, in the mask's order
        int c = 0;

        for (int bit = 0; bit < 32 && c < numChannels; ++bit)
            if ((mask >> bit) & 1u)
            {
                if (bit == 3)                                       w[(size_t) c] = 0.0;    // LFE
                else if (bit == 4 || bit == 5 || bit == 9 || bit == 10) w[(size_t) c] = 1.41;   // back and side
                ++c;
            }

        return w;
    }

    if (numChannels == 6 || numChannels == 8)
        for (int c = 3; c < numChannels; ++c)
            w[(size_t) c] = c == 3 ? 0.0 : 1.41;

    return w;
}

void Loudness::prepare (double rate, std::vector<double> weights)
{
    sampleRate = rate;
    channels.assign (weights.size(), {});

    // K-weighting: BS.1770's head-effect shelf, then its high-pass, from their analog prototypes
    // (these give the standard's 48 kHz coefficients exactly)
    Biquad shelf, highpass;
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan (pi * f0 / rate);
        const double Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        shelf.b0 = (Vh + Vb * K / Q + K * K) / a0;
        shelf.b1 = 2.0 * (K * K - Vh) / a0;
        shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
        shelf.a1 = 2.0 * (K * K - 1.0) / a0;
        shelf.a2 = (1.0 - K / Q + K * K) / a0;
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan (pi * f0 / rate);
        const double a0 = 1.0 + K / Q + K * K;
        highpass.b0 = 1.0;
        highpass.b1 = -2.0;
        highpass.b2 = 1.0;
        highpass.a1 = 2.0 * (K * K - 1.0) / a0;
        highpass.a2 = (1.0 - K / Q + K * K) / a0;
    }

    // Four times oversampling for the true peak: a Kaiser-windowed sinc low-pass, cut just
    // below the original rate's Nyquist, split into its four phases
    tapsPerPhase = 24;
    const int numTaps = tapsPerPhase * oversampling;
    const double cutoff = 0.5 / oversampling * 0.92, beta = 8.0, middle = (numTaps - 1) / 2.0;
    std::vector<double> prototype ((size_t) numTaps);
    double sum = 0.0;

    for (int n = 0; n < numTaps; ++n)
    {
        const auto t = n - middle;
        const auto sinc = t == 0.0 ? 2.0 * cutoff : std::sin (2.0 * pi * cutoff * t) / (pi * t);
        const auto r = t / middle;
        prototype[(size_t) n] = sinc * besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (beta);
        sum += prototype[(size_t) n];
    }

    taps.assign ((size_t) numTaps, 0.0);

    for (int p = 0; p < oversampling; ++p)
        for (int k = 0; k < tapsPerPhase; ++k)
            taps[(size_t) (p * tapsPerPhase + k)] = prototype[(size_t) (p + oversampling * k)] * oversampling / sum;

    for (size_t c = 0; c < channels.size(); ++c)
    {
        channels[c].shelf = shelf;
        channels[c].highpass = highpass;
        channels[c].weight = weights[c];
        channels[c].line.assign ((size_t) (tapsPerPhase - 1 + chunk), 0.0f);
    }

    power.assign ((size_t) chunk, 0.0);
    filtered.assign ((size_t) chunk, 0.0);
    hopSamples = std::max (1, (int) std::lround (rate * 0.1));
    intoHop = 0;
    hopEnergy = 0.0;
    hops.clear();
    peak = truePeak = 0.0;
}

void Loudness::process (const float* const* data, int numSamples)
{
    // A channel at a time over a chunk, so each loop runs straight through memory; every sum
    // is added up in the same order as one sample at a time would
    const auto past = (size_t) tapsPerPhase - 1;

    for (int start = 0; start < numSamples; start += chunk)
    {
        const auto n = (size_t) std::min (chunk, numSamples - start);
        std::fill (power.begin(), power.begin() + (ptrdiff_t) n, 0.0);

        for (auto& ch : channels)
        {
            const auto* x = data[&ch - channels.data()] + start;
            auto* line = ch.line.data();
            std::copy (x, x + n, line + past);

            for (size_t i = 0; i < n; ++i)
                peak = std::max (peak, (double) std::abs (x[i]));

            // True peak: each of the four points between one sample and the next, a phase at a
            // time (output i's taps reach back from line[past + i])
            for (int p = 0; p < oversampling; ++p)
            {
                const auto* h = taps.data() + p * tapsPerPhase;
                auto* y = filtered.data();
                std::fill (y, y + n, 0.0);

                for (int k = 0; k < tapsPerPhase; ++k)
                {
                    const auto hk = h[k];
                    const auto* in = line + past - (size_t) k;

                    for (size_t i = 0; i < n; ++i)
                        y[i] += hk * in[i];
                }

                for (size_t i = 0; i < n; ++i)
                    truePeak = std::max (truePeak, std::abs (y[i]));
            }

            // Keep the last few for the next chunk
            std::copy (line + n, line + n + past, line);

            for (size_t i = 0; i < n; ++i)
            {
                const auto f = ch.highpass.process (ch.shelf.process ((double) x[i]));
                power[i] += ch.weight * f * f;
            }
        }

        for (size_t i = 0; i < n; ++i)
        {
            hopEnergy += power[i];

            if (++intoHop >= hopSamples)
            {
                hops.push_back (hopEnergy / hopSamples);
                hopEnergy = 0.0;
                intoHop = 0;
            }
        }
    }
}

Loudness::Readings Loudness::getReadings() const
{
    Readings r;
    r.samplePeakDb = toDb (peak);
    r.truePeakDb = toDb (std::max (peak, truePeak));

    auto meanOf = [this] (size_t end, size_t count)
    {
        double s = 0.0;

        for (auto k = end + 1 - count; k <= end; ++k)
            s += hops[k];

        return s / (double) count;
    };

    // 400 ms blocks, gated
    std::vector<double> blocks;

    for (size_t k = 3; k < hops.size(); ++k)
        blocks.push_back (meanOf (k, 4));

    for (auto b : blocks)
        r.maxMomentaryLufs = std::max (r.maxMomentaryLufs, toLufs (b));

    auto gatedMean = [] (const std::vector<double>& powers, double relativeLu, double& threshold)
    {
        double sum = 0.0;
        size_t n = 0;

        for (auto p : powers)
            if (toLufs (p) > -70.0)
            {
                sum += p;
                ++n;
            }

        if (n == 0)
            return -1.0;

        threshold = toLufs (sum / (double) n) - relativeLu;
        sum = 0.0;
        n = 0;

        for (auto p : powers)
            if (const auto l = toLufs (p); l > -70.0 && l > threshold)
            {
                sum += p;
                ++n;
            }

        return n > 0 ? sum / (double) n : -1.0;
    };

    double threshold = 0.0;

    if (const auto gated = gatedMean (blocks, 10.0, threshold); gated > 0.0)
    {
        r.integratedLufs = toLufs (gated);
        r.integratedValid = true;
    }

    // 3 s blocks, for the range
    std::vector<double> shortTerm;

    for (size_t k = 29; k < hops.size(); ++k)
        shortTerm.push_back (meanOf (k, 30));

    for (auto b : shortTerm)
        r.maxShortTermLufs = std::max (r.maxShortTermLufs, toLufs (b));

    if (gatedMean (shortTerm, 20.0, threshold) > 0.0)
    {
        std::vector<double> levels;

        for (auto p : shortTerm)
            if (const auto l = toLufs (p); l > -70.0 && l > threshold)
                levels.push_back (l);

        std::sort (levels.begin(), levels.end());

        auto percentile = [&] (double fraction)
        {
            const auto i = (size_t) std::clamp ((double) std::lround (fraction * (double) (levels.size() - 1)), 0.0, (double) levels.size() - 1);
            return levels[i];
        };

        if (! levels.empty())
            r.rangeLu = percentile (0.95) - percentile (0.10);
    }

    return r;
}
}
