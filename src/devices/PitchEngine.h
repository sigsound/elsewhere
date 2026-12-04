// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Dsp.h"

namespace elsewhere
{
//==============================================================================
/**
    The sound of Elsewhere Pitch, on its own, in plain C++ (the standard library and Dsp.h).

    Moves a sound up or down in pitch without changing its length, as it plays. The sound is
    kept for a moment and read back in short overlapping grains, each one read faster (to go up)
    or slower (to go down) than it was recorded, and faded in and out so that two grains always
    add up to one. Every new grain starts at whichever nearby point of the recording looks most
    like the place the last grain is reading, so the waves of one grain line up with the next
    rather than fighting it: that is what keeps a held note from warbling.

    Character sets the grain length: Tight (short grains) keeps drums and plucks crisp, Wide
    (long grains) is smoothest on chords and pads, Smooth sits between and suits most things.
    The grains take their time, so the shifted sound comes a few milliseconds behind the dry.

    Call prepare() first, then process() for each block. Neither allocates nor locks after
    prepare(), and the same audio in always gives the same audio out.
*/
class PitchEngine
{
public:
    enum Character { tight, smooth, wide, numCharacters };
    static constexpr float maxSemitones = 24.0f;

    /** Every control, in the units the device shows. */
    struct Params
    {
        float semitones = 0.0f;     // -24 to 24
        float cents = 0.0f;         // -100 to 100
        int character = smooth;
        float mix = 100.0f;         // %
    };

    static float grainMs (int character)    { return character <= tight ? 25.0f : character == smooth ? 50.0f : 90.0f; }

    /** How much faster than recorded the grains are read for a setting. */
    static double ratioFor (const Params& p)
    {
        const double st = dspmath::jlimit (-maxSemitones, maxSemitones, p.semitones)
                        + dspmath::jlimit (-100.0f, 100.0f, p.cents) * 0.01;
        return std::pow (2.0, st / 12.0);
    }

    void prepare (double sampleRate)
    {
        rate = sampleRate;
        int size = 1;
        while (size < (int) (rate * 1.0)) size <<= 1;
        mask = size - 1;
        for (auto& b : buf) b.assign ((size_t) size, 0.0f);
        mono.assign ((size_t) size, 0.0f);
        mixSmooth.setTimeMs (30.0f, rate);
        engageSmooth.setTimeMs (30.0f, rate);
        reset();
    }

    void reset()
    {
        for (auto& b : buf) std::fill (b.begin(), b.end(), 0.0f);
        std::fill (mono.begin(), mono.end(), 0.0f);
        now = 0;
        untilNextGrain = 0;
        for (auto& g : grains) g = {};
        primed = false;
    }

    /** `right` may be null for a mono signal. */
    void process (float* left, float* right, int numSamples, const Params& p) noexcept
    {
        if (mono.empty())
            return;

        const double ratio = ratioFor (p);
        const int grainLen = dspmath::jmax (64, (int) (grainMs (p.character) * 0.001 * rate));
        const int hop = grainLen / 2;
        const bool shifting = std::abs (ratio - 1.0) > 1.0e-6;

        mixSmooth.target = dspmath::jlimit (0.0f, 100.0f, p.mix) * 0.01f;
        engageSmooth.target = shifting ? 1.0f : 0.0f;

        if (! primed)
        {
            primed = true;
            mixSmooth.reset (mixSmooth.target);
            engageSmooth.reset (engageSmooth.target);
        }

        const int numCh = right != nullptr ? 2 : 1;
        float* io[2] = { left, right };

        for (int i = 0; i < numSamples; ++i)
        {
            const float inL = left[i], inR = right != nullptr ? right[i] : inL;
            const auto w = (size_t) (now & mask);
            buf[0][w] = inL;
            buf[1][w] = inR;
            mono[w] = inL + inR;

            if (--untilNextGrain <= 0)
            {
                untilNextGrain = hop;
                startGrain (ratio, grainLen);
            }

            float out[2] = { 0.0f, 0.0f };

            for (auto& g : grains)
            {
                if (! g.active) continue;
                const float s = std::sin (dspmath::MathConstants<float>::pi * (float) g.age / (float) g.length);
                const float win = s * s;
                out[0] += win * read (buf[0], g.pos);
                if (numCh > 1) out[1] += win * read (buf[1], g.pos);
                g.pos += g.ratio;
                if (++g.age >= g.length) g.active = false;
            }

            const float m = mixSmooth.next() * engageSmooth.next();
            for (int ch = 0; ch < numCh; ++ch)
                io[ch][i] = io[ch][i] + m * (out[ch] - io[ch][i]);

            ++now;
        }
    }

private:
    struct Grain
    {
        double pos = 0.0, ratio = 1.0;  // where it reads (in samples since the start) and how fast
        int age = 0, length = 1;
        bool active = false;
    };

    static constexpr int margin = 4;    // the nearest a grain reads, in samples (room for the interpolation)

    double rate = 48000.0;
    std::array<std::vector<float>, 2> buf;
    std::vector<float> mono;
    long long now = 0, mask = 0;
    int untilNextGrain = 0;
    std::array<Grain, 3> grains {};
    Smoothed mixSmooth, engageSmooth;
    bool primed = false;

    /** Begins a grain: as late as it can start and still never catch up with what is being
        recorded, then nudged further back to where the sound best matches the grain playing now. */
    void startGrain (double ratio, int grainLen) noexcept
    {
        // Going up, a grain gains (ratio - 1) samples on the recording every sample
        const double drift = (ratio - 1.0) * grainLen;
        const double latest = (double) now - margin - dspmath::jmax (0.0, drift);
        double start = latest;

        // The grain at the top of its fade is the one to match
        const Grain* playing = nullptr;
        for (auto& g : grains)
            if (g.active && (playing == nullptr || std::abs (g.age - g.length / 2) < std::abs (playing->age - playing->length / 2)))
                playing = &g;

        if (playing != nullptr)
        {
            const int searchMax = dspmath::jmin (grainLen / 2, (int) (rate * 0.015));
            const int window = dspmath::jmin (grainLen / 2, (int) (rate * 0.008));
            const auto target = (long long) std::floor (playing->pos);
            const auto first = (long long) std::floor (latest);

            auto score = [&] (int s) noexcept
            {
                double cross = 0.0, energy = 1.0e-9;
                for (int k = 0; k < window; k += 2)
                {
                    const float a = mono[(size_t) ((target - k) & mask)];
                    const float b = mono[(size_t) ((first - s - k) & mask)];
                    cross += (double) a * b;
                    energy += (double) b * b;
                }
                return cross / std::sqrt (energy);
            };

            int best = 0;
            double bestScore = score (0);
            for (int s = 2; s <= searchMax; s += 2)
                if (const double sc = score (s); sc > bestScore) { bestScore = sc; best = s; }
            for (int s : { best - 1, best + 1 })
                if (s >= 0 && s <= searchMax)
                    if (const double sc = score (s); sc > bestScore) { bestScore = sc; best = s; }

            start = (double) first - best + (latest - (double) first);
        }

        for (auto& g : grains)
        {
            if (g.active) continue;
            g.active = true;
            g.pos = start;
            g.ratio = ratio;
            g.age = 0;
            g.length = grainLen;
            return;
        }
    }

    /** The recording at a point between samples, by a cubic. */
    float read (const std::vector<float>& b, double pos) const noexcept
    {
        const auto i1 = (long long) std::floor (pos);
        const float t = (float) (pos - (double) i1);
        const float a = b[(size_t) ((i1 - 1) & mask)], c0 = b[(size_t) (i1 & mask)];
        const float c = b[(size_t) ((i1 + 1) & mask)], d = b[(size_t) ((i1 + 2) & mask)];
        const float c1 = 0.5f * (c - a);
        const float c2 = a - 2.5f * c0 + 2.0f * c - 0.5f * d;
        const float c3 = 0.5f * (d - a) + 1.5f * (c0 - c);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }
};

} // namespace elsewhere
