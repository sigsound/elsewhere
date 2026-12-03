// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Dsp.h"

namespace elsewhere
{
//==============================================================================
/**
    The sound of Elsewhere Chorus, on its own, in plain C++ (the standard library and Dsp.h).

    Each channel goes into a short delay that is read back by up to three voices. Every voice
    reads a little further back, then a little nearer, swinging between Delay and Delay + Depth
    at the Rate, evenly spaced around the cycle; the right channel's voices swing behind the
    left's, at full Width as far as halfway to the next voice (half a cycle with one voice), so
    the two sides are never quite the same. The voices
    can be fed back into the delay (Feedback) and darkened (Tone), then mixed with the sound
    coming in (Mix, an equal-power crossfade).

    Call prepare() first, then process() for each block. Neither allocates nor locks after
    prepare(), and the same audio in always gives the same audio out.
*/
class ChorusEngine
{
public:
    static constexpr int maxVoices = 3;
    static constexpr double maxDelayMs = 60.0;

    /** Every control, in the units the device shows. */
    struct Params
    {
        float rate = 0.8f;          // Hz
        float depth = 3.0f;         // ms of swing
        float delay = 12.0f;        // ms, the nearest a voice reads
        int voices = 2;             // 1 to 3
        float width = 50.0f;        // % of the way from one voice to halfway to the next, between left and right
        float feedback = 0.0f;      // %, negative inverts what goes back
        float tone = 20000.0f;      // Hz, the voices' high cut (20 kHz is open)
        float mix = 50.0f;          // %
    };

    void prepare (double sampleRate)
    {
        rate = sampleRate;
        for (auto& l : lines)
            l.setSize ((int) std::ceil (maxDelayMs * 0.001 * rate) + 8);
        for (auto* s : { &delaySmooth, &depthSmooth, &mixSmooth, &fbSmooth })
            s->setTimeMs (40.0f, rate);
        reset();
    }

    void reset()
    {
        for (auto& l : lines) l.clear();
        phase = 0.0;
        last[0] = last[1] = 0.0f;
        lp[0] = lp[1] = 0.0f;
        primed = false;
    }

    /** Where the left channel's first voice is in its swing (0 to 1), for drawing. */
    double getPhase() const noexcept    { return phase; }

    /** How far back each voice of a channel reads, in ms, at a point in the cycle (for drawing). */
    static float voiceDelayMs (const Params& p, double ph, int voice, int channel)
    {
        const int n = dspmath::jlimit (1, maxVoices, p.voices);
        double v = ph + (double) voice / (double) n + (channel == 1 ? rightOffset (p.width, n) : 0.0);
        const double s = std::sin (dspmath::MathConstants<double>::twoPi * v);
        return p.delay + p.depth * (float) (0.5 + 0.5 * s);
    }

    /** `right` may be null for a mono signal. */
    void process (float* left, float* right, int numSamples, const Params& p) noexcept
    {
        if (lines[0].data.empty())
            return;

        const int n = dspmath::jlimit (1, maxVoices, p.voices);
        const double step = (double) dspmath::jlimit (0.0f, 40.0f, p.rate) / rate;
        const double widthOffset = rightOffset (p.width, n);
        const float voiceGain = 1.0f / std::sqrt ((float) n);
        const float loopGain = 1.0f / (float) n;    // (what goes back is the voices' average, so it can't build past Feedback)
        const float msToSamples = (float) (rate * 0.001);
        const float lpA = p.tone >= 19900.0f ? 0.0f
                        : std::exp (-dspmath::MathConstants<float>::twoPi * dspmath::jlimit (200.0f, 20000.0f, p.tone) / (float) rate);

        delaySmooth.target = dspmath::jlimit (0.5f, 30.0f, p.delay);
        depthSmooth.target = dspmath::jlimit (0.0f, 25.0f, p.depth);
        mixSmooth.target = dspmath::jlimit (0.0f, 100.0f, p.mix) * 0.01f;
        fbSmooth.target = dspmath::jlimit (-90.0f, 90.0f, p.feedback) * 0.01f;

        if (! primed)
        {
            primed = true;
            delaySmooth.reset (delaySmooth.target);
            depthSmooth.reset (depthSmooth.target);
            mixSmooth.reset (mixSmooth.target);
            fbSmooth.reset (fbSmooth.target);
        }

        const int numCh = right != nullptr ? 2 : 1;
        float* io[2] = { left, right };

        for (int i = 0; i < numSamples; ++i)
        {
            const float base = delaySmooth.next(), swing = depthSmooth.next();
            const float m = mixSmooth.next(), fb = fbSmooth.next();
            const float wetG = std::sin (m * dspmath::MathConstants<float>::halfPi);
            const float dryG = std::cos (m * dspmath::MathConstants<float>::halfPi);

            for (int ch = 0; ch < numCh; ++ch)
            {
                const float in = io[ch][i];
                auto& line = lines[(size_t) ch];
                line.push (in + fb * last[ch]);

                float wet = 0.0f;
                for (int v = 0; v < n; ++v)
                {
                    const double ph = phase + (double) v / (double) n + (ch == 1 ? widthOffset : 0.0);
                    const float s = (float) std::sin (dspmath::MathConstants<double>::twoPi * ph);
                    // (+1: the sample just written is 0 samples back, so a delay of d reads d + 1 behind the write position)
                    wet += line.read ((base + swing * (0.5f + 0.5f * s)) * msToSamples + 1.0f);
                }
                lp[ch] = wet + lpA * (lp[ch] - wet);
                last[ch] = lp[ch] * loopGain;
                io[ch][i] = in * dryG + lp[ch] * voiceGain * wetG;
            }

            phase += step;
            if (phase >= 1.0) phase -= 1.0;
        }

        // (keeps the feedback path from settling into denormals)
        for (auto& v : last) if (std::abs (v) < 1.0e-15f) v = 0.0f;
        for (auto& v : lp) if (std::abs (v) < 1.0e-15f) v = 0.0f;
    }

    /** How far behind the left side's voices the right side's are, as a fraction of a cycle. */
    static double rightOffset (float width, int voices)
    {
        return (double) dspmath::jlimit (0.0f, 100.0f, width) * 0.01 * 0.5 / (double) dspmath::jmax (1, voices);
    }

private:
    double rate = 48000.0, phase = 0.0;
    std::array<DelayLine, 2> lines;
    Smoothed delaySmooth, depthSmooth, mixSmooth, fbSmooth;
    float last[2] {}, lp[2] {};
    bool primed = false;
};

} // namespace elsewhere
