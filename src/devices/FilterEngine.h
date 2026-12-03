// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Dsp.h"

namespace elsewhere
{
//==============================================================================
/**
    The sound of Elsewhere Filter, on its own, in plain C++ (the standard library and Dsp.h).

    A low pass, high pass or band pass filter at 12, 24 or 48 dB an octave, built from one,
    two or four state-variable stages. With Resonance at its starting point (a Q of 0.71) the
    steeper slopes are Butterworth, as flat as a filter can be before it falls away; turning
    it up lifts the stage that already peaks most, so the filter sings at the cutoff without
    the other stages piling up.

    State-variable stages stay well behaved while the cutoff moves, so Frequency can be swept
    and automated freely: the cutoff glides there over a few milliseconds and the filter is
    worked out again every sample. Drive rounds off the sound before the filter; Mix blends
    the filtered sound with the sound coming in.

    Call prepare() first, then process() for each block. Neither allocates nor locks after
    prepare().
*/
class FilterEngine
{
public:
    enum Type { lowPass, highPass, bandPass, numTypes };
    enum Slope { slope12, slope24, slope48, numSlopes };
    static constexpr int maxStages = 4;
    static constexpr float defaultQ = 0.70710678f;

    /** Every control, in the units the device shows. */
    struct Params
    {
        int type = lowPass;
        int slope = slope12;
        float frequency = 4000.0f;      // Hz
        float resonance = defaultQ;     // Q
        float drive = 0.0f;             // %
        float mix = 100.0f;             // %
    };

    void prepare (double sampleRate)
    {
        rate = sampleRate;
        freqSmooth.setTimeMs (8.0f, rate);
        qSmooth.setTimeMs (20.0f, rate);
        mixSmooth.setTimeMs (20.0f, rate);
        driveSmooth.setTimeMs (20.0f, rate);
        reset();
    }

    void reset()
    {
        for (auto& ch : state)
            for (auto& s : ch) s = {};
        primed = false;
    }

    static int numStagesFor (int slope)     { return slope <= slope12 ? 1 : slope == slope24 ? 2 : 4; }

    /** The Q of each stage for a slope and a Resonance. */
    static std::array<float, maxStages> stageQs (int slope, float resonance)
    {
        // Butterworth: the poles of a 2nd, 4th and 8th order filter in pairs
        static const float q12[] = { 0.70710678f };
        static const float q24[] = { 0.54119610f, 1.30656296f };
        static const float q48[] = { 0.50979558f, 0.60134489f, 0.89997622f, 2.56291545f };
        const float* q = slope <= slope12 ? q12 : slope == slope24 ? q24 : q48;
        const int n = numStagesFor (slope);
        std::array<float, maxStages> out {};
        for (int s = 0; s < n; ++s) out[(size_t) s] = q[s];
        // The sharpest stage takes the resonance
        out[(size_t) (n - 1)] *= dspmath::jlimit (0.1f, 40.0f, resonance) / defaultQ;
        return out;
    }

    /** The filter's gain at a frequency, in dB (for drawing the curve; ignores Drive and Mix). */
    static double magnitudeDb (const Params& p, double freq, double sampleRate)
    {
        using cd = std::complex<double>;
        const double fc = dspmath::jlimit (10.0, sampleRate * 0.49, (double) p.frequency);
        const double pi = dspmath::MathConstants<double>::pi;
        // (a bilinear filter's response at f is the analogue one at the prewarped frequency)
        const double wn = std::tan (pi * dspmath::jmin (freq, sampleRate * 0.4999) / sampleRate) / std::tan (pi * fc / sampleRate);
        const cd s (0.0, wn);
        const auto qs = stageQs (p.slope, p.resonance);
        cd h = 1.0;

        for (int st = 0; st < numStagesFor (p.slope); ++st)
        {
            const double k = 1.0 / qs[(size_t) st];
            const cd den = s * s + k * s + 1.0;
            h *= p.type == lowPass ? 1.0 / den : p.type == highPass ? s * s / den : k * s / den;
        }

        return 20.0 * std::log10 (dspmath::jmax (1.0e-9, std::abs (h)));
    }

    /** `right` may be null for a mono signal. */
    void process (float* left, float* right, int numSamples, const Params& p) noexcept
    {
        const int numCh = right != nullptr ? 2 : 1;
        float* io[2] = { left, right };
        const int stages = numStagesFor (p.slope);
        const auto qs = stageQs (p.slope, defaultQ);
        const float nyquistSafe = (float) (rate * 0.49);

        freqSmooth.target = std::log (dspmath::jlimit (10.0f, nyquistSafe, p.frequency));
        qSmooth.target = dspmath::jlimit (0.1f, 40.0f, p.resonance) / defaultQ;
        mixSmooth.target = dspmath::jlimit (0.0f, 100.0f, p.mix) * 0.01f;
        driveSmooth.target = dspmath::jlimit (0.0f, 100.0f, p.drive) * 0.01f;

        if (! primed || p.type != lastType || p.slope != lastSlope)
        {
            if (primed)
                for (auto& ch : state) for (auto& s : ch) s = {};
            if (! primed)
            {
                freqSmooth.reset (freqSmooth.target);
                qSmooth.reset (qSmooth.target);
                mixSmooth.reset (mixSmooth.target);
                driveSmooth.reset (driveSmooth.target);
            }
            primed = true;
            lastType = p.type;
            lastSlope = p.slope;
        }

        const float pi = dspmath::MathConstants<float>::pi;

        for (int i = 0; i < numSamples; ++i)
        {
            const float fc = std::exp (freqSmooth.next());
            const float qScale = qSmooth.next();
            const float m = mixSmooth.next();
            const float dr = driveSmooth.next();
            const float g = std::tan (pi * dspmath::jmin (fc, nyquistSafe) / (float) rate);
            const float driveGain = 1.0f + 15.0f * dr * dr;
            const float driveMakeup = 1.0f / std::pow (driveGain, 0.7f);

            std::array<float, maxStages> k {}, a1 {};
            for (int s = 0; s < stages; ++s)
            {
                const float q = qs[(size_t) s] * (s == stages - 1 ? qScale : 1.0f);
                k[(size_t) s] = 1.0f / q;
                a1[(size_t) s] = 1.0f / (1.0f + g * (g + k[(size_t) s]));
            }

            for (int ch = 0; ch < numCh; ++ch)
            {
                const float in = io[ch][i];
                // (blended in, so the first touch of Drive is a touch)
                float x = dr > 0.0f ? in + dr * (std::tanh (in * driveGain) * driveMakeup - in) : in;

                for (int s = 0; s < stages; ++s)
                {
                    // Trapezoidal state-variable filter: low, band and high from one pair of states
                    auto& st = state[(size_t) ch][(size_t) s];
                    const float ks = k[(size_t) s], A1 = a1[(size_t) s], A2 = g * A1, A3 = g * A2;
                    const float v3 = x - st.ic2;
                    const float v1 = A1 * st.ic1 + A2 * v3;
                    const float v2 = st.ic2 + A2 * st.ic1 + A3 * v3;
                    st.ic1 = 2.0f * v1 - st.ic1;
                    st.ic2 = 2.0f * v2 - st.ic2;
                    x = p.type == lowPass ? v2 : p.type == highPass ? x - ks * v1 - v2 : ks * v1;
                }

                io[ch][i] = in + m * (x - in);
            }
        }

        for (auto& ch : state)
            for (auto& s : ch)
            {
                if (std::abs (s.ic1) < 1.0e-15f) s.ic1 = 0.0f;
                if (std::abs (s.ic2) < 1.0e-15f) s.ic2 = 0.0f;
            }
    }

private:
    struct Stage { float ic1 = 0.0f, ic2 = 0.0f; };

    double rate = 48000.0;
    std::array<std::array<Stage, maxStages>, 2> state {};
    Smoothed freqSmooth, qSmooth, mixSmooth, driveSmooth;
    int lastType = -1, lastSlope = -1;
    bool primed = false;
};

} // namespace elsewhere
