// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Dsp.h"

namespace elsewhere
{
//==============================================================================
/**
    The sound of Elsewhere Phaser, on its own, in plain C++ (the standard library and Dsp.h).

    Two ways of carving moving notches out of a sound, both swept slowly up and down:

      - Flange: the sound mixed with a copy of itself delayed by a fraction of a millisecond
        to ten. The delay cuts a comb of evenly spaced notches, and as it shortens and
        lengthens the whole comb glides up and down together: the slow, metallic sweep of an
        old analogue machine. The delayed copy is a little dark and a little soft at the top,
        as a bucket-brigade delay would make it, and feeding it back (Colour) sharpens the
        comb's teeth until it rings.
      - Phase: the sound mixed with itself passed through a chain of all-pass filters, which
        leaves a few broad notches that are not evenly spaced. Gentler and more vocal.

    Manual sets where the notches sit; the sweep goes Range octaves around that point, at the
    Rate, rising and falling evenly in pitch. Hold stops the sweep and leaves the notches where
    Manual puts them, so the device becomes a fixed, tunable filter: turn Manual by hand or
    automate it to play the sweep yourself.

    Call prepare() first, then process() for each block. Neither allocates nor locks after
    prepare(), and the same audio in always gives the same audio out.
*/
class PhaserEngine
{
public:
    enum Mode { flange, phase, numModes };
    static constexpr int maxStages = 12;

    /** Lowest notch of the flange comb, and the all-pass corner, at Manual 0 and 100 %. */
    static constexpr double flangeLowHz = 100.0, flangeOctaves = 6.0;
    static constexpr double phaseLowHz = 60.0, phaseOctaves = 7.0;

    /** Every control, in the units the device shows. */
    struct Params
    {
        int mode = flange;
        float rate = 0.25f;         // Hz, one whole sweep up and down
        float range = 3.0f;         // octaves the sweep covers
        float manual = 45.0f;       // %, where the sweep is centred (and where Hold leaves it)
        float colour = 50.0f;       // %, feedback; negative feeds back inverted
        int stages = 6;             // all-pass stages in Phase mode: 4, 6, 8 or 12
        float stereo = 25.0f;       // % of half a sweep between left and right
        float mix = 50.0f;          // %
        float output = 0.0f;        // dB
        bool hold = false;
    };

    void prepare (double sampleRate)
    {
        rate = sampleRate;
        for (auto& l : lines)
            l.assign ((size_t) dspmath::jmax (64, (int) std::ceil (0.025 * rate) + 8), 0.0f);
        for (auto* s : { &mixSmooth, &colourSmooth, &outSmooth, &holdSmooth })
            s->setTimeMs (40.0f, rate);
        // The sweep follows its target through a short lag, which rounds off the corners of
        // the triangle and keeps Manual from zipping
        sweepA = std::exp (-1.0f / (0.012f * (float) rate));
        bbdA = std::exp (-dspmath::MathConstants<float>::twoPi * 6500.0f / (float) rate);
        reset();
    }

    void reset()
    {
        for (auto& l : lines) std::fill (l.begin(), l.end(), 0.0f);
        writePos = 0;
        lfo = 0.0;
        for (auto& c : chans) c = {};
        primed = false;
    }

    /** Where the left channel is in its sweep (0 to 1), and the notch position each side is at
        now, as a fraction of Manual's travel (0 to 1; may go past either end): for drawing. */
    double getLfoPhase() const noexcept         { return lfo; }
    float getPosition (int channel) const noexcept  { return chans[(size_t) (channel & 1)].pos; }

    /** The frequency a position (a fraction of Manual's travel) puts the notches at: the lowest
        notch of the comb in Flange, the all-pass corner in Phase. */
    static double positionToHz (int mode, double position)
    {
        return mode == flange ? flangeLowHz * std::pow (2.0, position * flangeOctaves)
                              : phaseLowHz * std::pow (2.0, position * phaseOctaves);
    }

    /** Gain of the effect at a frequency, with the notches at `position` (for drawing the curve). */
    static double magnitude (const Params& p, double position, double freq, double sampleRate)
    {
        using cd = std::complex<double>;
        const double w = dspmath::MathConstants<double>::twoPi * freq / sampleRate;
        const cd z1 = std::polar (1.0, -w);
        const double m = dspmath::jlimit (0.0f, 100.0f, p.mix) * 0.01;
        const double fb = feedbackFor (p.mode, p.colour);
        cd wet;

        if (p.mode == flange)
        {
            const double d = clampDelay (sampleRate / (2.0 * positionToHz (flange, position)), sampleRate);
            const cd zd = std::polar (1.0, -w * d);
            // (the darkening of the delayed copy, a one-pole low pass)
            const double a = std::exp (-dspmath::MathConstants<double>::twoPi * 6500.0 / sampleRate);
            const cd lp = (1.0 - a) / (1.0 - a * z1);
            wet = zd * lp / (1.0 - fb * zd * lp);
        }
        else
        {
            const double c = allpassCoeff (positionToHz (phase, position), sampleRate);
            const cd ap = (c + z1) / (1.0 + c * z1);
            cd chain = 1.0;
            for (int s = 0; s < validStages (p.stages); ++s) chain *= ap;
            wet = chain / (1.0 - fb * chain);
        }

        return std::abs ((1.0 - m) + m * wet) * mixMakeup (m) * std::pow (10.0, p.output / 20.0);
    }

    /** `right` may be null for a mono signal. */
    void process (float* left, float* right, int numSamples, const Params& p) noexcept
    {
        if (lines[0].empty())
            return;

        const int numCh = right != nullptr ? 2 : 1;
        float* io[2] = { left, right };
        const int stages = validStages (p.stages);
        const double step = (double) dspmath::jlimit (0.0f, 20.0f, p.rate) / rate;
        const double stereoOffset = (double) dspmath::jlimit (0.0f, 100.0f, p.stereo) * 0.005;
        const float centre = dspmath::jlimit (0.0f, 100.0f, p.manual) * 0.01f;
        const float octaves = p.mode == flange ? (float) flangeOctaves : (float) phaseOctaves;
        const float halfRange = dspmath::jlimit (0.0f, 8.0f, p.range) * 0.5f / octaves;   // in Manual's travel

        mixSmooth.target = dspmath::jlimit (0.0f, 100.0f, p.mix) * 0.01f;
        colourSmooth.target = (float) feedbackFor (p.mode, p.colour);
        outSmooth.target = std::pow (10.0f, dspmath::jlimit (-24.0f, 24.0f, p.output) / 20.0f);
        holdSmooth.target = p.hold ? 0.0f : 1.0f;

        if (! primed || p.mode != lastMode)
        {
            // (a new mode starts clean rather than ringing with what the other one left)
            if (primed)
                for (auto& c : chans) { c.ap.fill (0.0f); c.fbSample = 0.0f; c.bbd = 0.0f; }
            if (! primed)
            {
                mixSmooth.reset (mixSmooth.target);
                colourSmooth.reset (colourSmooth.target);
                outSmooth.reset (outSmooth.target);
                holdSmooth.reset (holdSmooth.target);
            }
            for (int ch = 0; ch < 2; ++ch)
                chans[(size_t) ch].pos = centre + halfRange * holdSmooth.value * triangle (lfo + (ch == 1 ? stereoOffset : 0.0));
            primed = true;
            lastMode = p.mode;
        }

        const int len = (int) lines[0].size();

        for (int i = 0; i < numSamples; ++i)
        {
            const float m = mixSmooth.next(), fb = colourSmooth.next(), out = outSmooth.next(), sweeping = holdSmooth.next();
            const float wetG = m * mixMakeup (m), dryG = (1.0f - m) * mixMakeup (m);

            for (int ch = 0; ch < numCh; ++ch)
            {
                auto& c = chans[(size_t) ch];
                const float target = centre + halfRange * sweeping * triangle (lfo + (ch == 1 ? stereoOffset : 0.0));
                c.pos = target + sweepA * (c.pos - target);

                const float in = io[ch][i];
                float wet;

                if (p.mode == flange)
                {
                    // The delayed copy: read from the line, darkened, and fed back softly
                    const double hz = positionToHz (flange, c.pos);
                    // (the lowest notch is where the delayed copy is half a cycle behind)
                    const float d = (float) clampDelay (rate / (2.0 * hz), rate);
                    auto& line = lines[(size_t) ch];
                    line[(size_t) writePos] = softClip (in + fb * c.fbSample);
                    float y = readCubic (line, writePos, d, len);
                    c.bbd = y + bbdA * (c.bbd - y);
                    wet = c.bbd;
                    c.fbSample = wet;
                }
                else
                {
                    const float a = (float) allpassCoeff (positionToHz (phase, c.pos), rate);
                    float x = softClip (in + fb * c.fbSample);
                    for (int s = 0; s < stages; ++s)
                    {
                        // First-order all-pass: y = a x + x1 - a y1, in one state (transposed form)
                        const float y = a * x + c.ap[(size_t) s];
                        c.ap[(size_t) s] = x - a * y;
                        x = y;
                    }
                    wet = x;
                    c.fbSample = wet;
                }

                io[ch][i] = (in * dryG + wet * wetG) * out;
            }

            if (++writePos >= len) writePos = 0;
            lfo += step;
            if (lfo >= 1.0) lfo -= 1.0;
        }

        for (auto& c : chans)
        {
            if (std::abs (c.fbSample) < 1.0e-15f) c.fbSample = 0.0f;
            if (std::abs (c.bbd) < 1.0e-15f) c.bbd = 0.0f;
            for (auto& s : c.ap) if (std::abs (s) < 1.0e-15f) s = 0.0f;
        }
    }

    static int validStages (int s)  { return s <= 4 ? 4 : s <= 6 ? 6 : s <= 8 ? 8 : 12; }

private:
    struct Channel
    {
        float pos = 0.45f, fbSample = 0.0f, bbd = 0.0f;
        std::array<float, maxStages> ap {};
    };

    double rate = 48000.0, lfo = 0.0;
    std::array<std::vector<float>, 2> lines;
    int writePos = 0;
    std::array<Channel, 2> chans;
    Smoothed mixSmooth, colourSmooth, outSmooth, holdSmooth;
    float sweepA = 0.99f, bbdA = 0.5f;
    int lastMode = -1;
    bool primed = false;

    /** Up and down evenly, -1 to 1, starting from the middle going up. */
    static float triangle (double ph) noexcept
    {
        ph -= std::floor (ph);
        return (float) (ph < 0.25 ? 4.0 * ph : ph < 0.75 ? 2.0 - 4.0 * ph : 4.0 * ph - 4.0);
    }

    /** Colour as a feedback gain: the comb can ring hard, the all-pass chain more gently. */
    static double feedbackFor (int mode, float colour)
    {
        return (double) dspmath::jlimit (-100.0f, 100.0f, colour) * 0.01 * (mode == flange ? 0.92 : 0.85);
    }

    /** Keeps a dry/wet blend about as loud as the sound going in. */
    static float mixMakeup (float m) noexcept   { return 1.0f / std::sqrt ((1.0f - m) * (1.0f - m) + m * m); }
    static double mixMakeup (double m) noexcept { return 1.0 / std::sqrt ((1.0 - m) * (1.0 - m) + m * m); }

    static double clampDelay (double samples, double sampleRate)
    {
        return dspmath::jlimit (2.0, sampleRate * 0.02, samples);
    }

    /** First-order all-pass coefficient for a corner frequency (bilinear, prewarped). */
    static double allpassCoeff (double hz, double sampleRate)
    {
        const double t = std::tan (dspmath::MathConstants<double>::pi * dspmath::jlimit (10.0, sampleRate * 0.45, hz) / sampleRate);
        return (t - 1.0) / (t + 1.0);
    }

    /** A ceiling on what goes round the loop, so high Colour rings rather than runs away:
        untouched up to full scale, then rounding off towards twice that. */
    static float softClip (float x) noexcept
    {
        const float a = std::abs (x);
        if (a <= 1.0f) return x;
        const float over = a - 1.0f;
        return std::copysign (1.0f + over / (1.0f + over), x);
    }

    /** The line `d` samples before the one just written, between samples by a cubic. */
    static float readCubic (const std::vector<float>& line, int write, float d, int len) noexcept
    {
        float rp = (float) write - d;
        while (rp < 0.0f) rp += (float) len;
        const int i1 = (int) rp;
        const float t = rp - (float) i1;
        auto at = [&] (int k) { k %= len; if (k < 0) k += len; return line[(size_t) k]; };
        const float a = at (i1 - 1), b = at (i1), c = at (i1 + 1), e = at (i1 + 2);
        const float c1 = 0.5f * (c - a);
        const float c2 = a - 2.5f * b + 2.0f * c - 0.5f * e;
        const float c3 = 0.5f * (e - a) + 1.5f * (b - c);
        return ((c3 * t + c2) * t + c1) * t + b;
    }
};

} // namespace elsewhere
