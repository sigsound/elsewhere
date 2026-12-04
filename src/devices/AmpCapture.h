// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Captures: a neural network trained on a real amplifier (a .nam file), played by Neural Amp Modeler's
// core library (MIT licence, libs/NeuralAmpModelerCore). A capture is the amp at the settings it was
// recorded at; Elsewhere puts its own gate in front and its cabinet, mic and room after.
//
// Plain C++ (the standard library and the NAM core only), like AmpCore.

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#ifndef NAM_SAMPLE_FLOAT
 #define NAM_SAMPLE_FLOAT 1
#endif
#include "NAM/dsp.h"
#include "NAM/get_dsp.h"

namespace elsewhere::amp
{
//==============================================================================
/**
    Streams audio from one sample rate to another: windowed-sinc interpolation, 32 points, so
    it stays clean to about 20 kHz. Each output sample waits for 16 input samples past it.
*/
class RateConverter
{
public:
    static constexpr int half = 16, taps = 2 * half, phases = 512;

    /** inRate to outRate. Allocates. */
    void prepare (double inRate, double outRate)
    {
        step = inRate / outRate;
        const double cutoff = std::min (1.0, outRate / inRate) * 0.94;     // just under the lower Nyquist
        table.assign ((size_t) (phases + 1) * taps, 0.0f);

        for (int p = 0; p <= phases; ++p)
        {
            double sum = 0.0;
            for (int j = 0; j < taps; ++j)
            {
                const double x = (double) p / phases + half - 1 - j;          // distance from the output time
                const double s = std::abs (x) < 1.0e-9 ? 1.0 : std::sin (3.141592653589793 * cutoff * x) / (3.141592653589793 * cutoff * x);
                const double u = x / half;
                const double w = std::abs (u) >= 1.0 ? 0.0 : 0.42 + 0.5 * std::cos (3.141592653589793 * u) + 0.08 * std::cos (2.0 * 3.141592653589793 * u);
                table[(size_t) (p * taps + j)] = (float) (s * w);
                sum += s * w;
            }
            for (int j = 0; j < taps; ++j)
                table[(size_t) (p * taps + j)] = (float) (table[(size_t) (p * taps + j)] / sum);
        }
        reset();
    }

    void reset() noexcept
    {
        history.fill (0.0f);
        written = 0;
        next = 0.0;
    }

    /** Takes n input samples; writes the outputs they complete (at most maxOut) and returns how many. */
    int process (const float* in, int n, float* out, int maxOut) noexcept
    {
        int made = 0;
        for (int i = 0; i < n; ++i)
        {
            history[(size_t) (written & mask)] = in[i];
            ++written;

            // Every output whose last needed input (16 past it) has now arrived
            while (next + half < (double) written && made < maxOut)
            {
                const auto base = (long long) std::floor (next);
                const double frac = next - (double) base;
                const double pos = frac * phases;
                const int p = std::min (phases - 1, (int) pos);
                const float f = (float) (pos - p);
                const float* t0 = table.data() + (size_t) p * taps;
                const float* t1 = t0 + taps;

                float sum = 0.0f;
                for (int j = 0; j < taps; ++j)
                {
                    const float k = t0[j] + f * (t1[j] - t0[j]);
                    sum += k * history[(size_t) ((base - half + 1 + j) & mask)];
                }
                out[made++] = sum;
                next += step;
            }
        }
        return made;
    }

    /** Output samples per input sample. */
    double ratio() const noexcept   { return 1.0 / step; }

private:
    static constexpr int ring = 64, mask = ring - 1;
    std::vector<float> table;
    std::array<float, ring> history {};
    long long written = 0;
    double step = 1.0, next = 0.0;
};

//==============================================================================
/** One loaded capture, set up to run at the session's rate. Built off the audio thread. */
class Capture
{
public:
    std::string name, gearType, error;
    double modelRate = 48000.0;
    bool calibrated = false;        // the file says what input level it was captured at
    double inputDbu = 0.0;          // the input level that reads as full scale
    float outputTrim = 1.0f;        // brings the capture to a common loudness

    /** Reads a .nam file. On failure returns null and says why in error. */
    static std::unique_ptr<Capture> load (const std::filesystem::path& file, double hostRate, int maxBlock, std::string& error)
    {
        auto c = std::unique_ptr<Capture> (new Capture());
        try
        {
            nam::dspData data;
            c->dsp = nam::get_dsp (file, data, nam::DspLoadOptions { false });
            if (c->dsp == nullptr)
            {
                error = "That file isn't a capture Elsewhere can play.";
                return nullptr;
            }

            const auto& meta = data.metadata;
            auto text = [&] (const char* key) -> std::string
            {
                if (meta.is_object() && meta.contains (key) && meta[key].is_string())
                    return meta[key].get<std::string>();
                return {};
            };
            c->name = text ("name");
            if (c->name.empty())
                c->name = file.stem().string();
            c->gearType = text ("gear_type");

            c->modelRate = c->dsp->GetExpectedSampleRate() > 0.0 ? c->dsp->GetExpectedSampleRate() : 48000.0;
            if (c->dsp->HasInputLevel())
            {
                c->calibrated = true;
                c->inputDbu = c->dsp->GetInputLevel();
            }
            // Bring every capture to about the same loudness (what the trainer measured, when it did)
            c->outputTrim = c->dsp->HasLoudness() ? (float) std::pow (10.0, (-18.0 - c->dsp->GetLoudness()) / 20.0) : 1.0f;

            c->prepare (hostRate, maxBlock);
        }
        catch (const std::exception& e)
        {
            error = std::string ("That file couldn't be read as a capture: ") + e.what();
            return nullptr;
        }
        return c;
    }

    /** True when the capture includes a cabinet (so Elsewhere's own is best left off). */
    bool includesCabinet() const
    {
        std::string g = gearType;
        std::transform (g.begin(), g.end(), g.begin(), [] (unsigned char ch) { return (char) std::tolower (ch); });
        return g.find ("cab") != std::string::npos || g.find ("full") != std::string::npos;
    }

    /** Samples of delay the rate conversion adds at the session's rate. */
    int latencySamples() const noexcept     { return latency; }

    void reset() noexcept
    {
        up.reset(); down.reset();
        fifoCount = 0;
        std::fill (fifo.begin(), fifo.end(), 0.0f);
        fifoCount = primed;
    }

    /** Mono, at the session's rate. n must not be more than the block size it was loaded for. */
    void process (const float* in, float* out, int n) noexcept
    {
        if (! converting)
        {
            std::copy (in, in + n, modelIn.data());
            run (n);
            std::copy (modelOut.begin(), modelOut.begin() + n, out);
            return;
        }

        const int m = up.process (in, n, modelIn.data(), (int) modelIn.size());
        if (m > 0)
            run (m);
        const int space = (int) fifo.size() - fifoCount;
        fifoCount += down.process (modelOut.data(), m, fifo.data() + fifoCount, space);

        const int take = std::min (n, fifoCount);
        std::copy (fifo.begin(), fifo.begin() + take, out);
        std::fill (out + take, out + n, 0.0f);
        std::copy (fifo.begin() + take, fifo.begin() + fifoCount, fifo.begin());
        fifoCount -= take;
    }

private:
    std::unique_ptr<nam::DSP> dsp;
    RateConverter up, down;
    bool converting = false;
    std::vector<float> modelIn, modelOut, fifo;
    int fifoCount = 0, primed = 0, latency = 0;

    Capture() = default;

    void prepare (double hostRate, int maxBlock)
    {
        converting = std::abs (hostRate - modelRate) > 0.5;
        const int modelBlock = converting ? (int) std::ceil (maxBlock * modelRate / hostRate) + 4 : maxBlock;
        modelIn.assign ((size_t) modelBlock, 0.0f);
        modelOut.assign ((size_t) modelBlock, 0.0f);
        dsp->Reset (converting ? modelRate : hostRate, modelBlock);

        latency = 0;
        if (converting)
        {
            up.prepare (hostRate, modelRate);
            down.prepare (modelRate, hostRate);
            // A few samples in hand so the output never runs short when the two rates don't divide evenly
            primed = 4;
            fifo.assign ((size_t) (maxBlock * 2 + 64), 0.0f);
            latency = (int) std::ceil (RateConverter::half * hostRate / modelRate) + RateConverter::half + primed;
        }
        reset();
    }

    void run (int n) noexcept
    {
        float* i = modelIn.data();
        float* o = modelOut.data();
        dsp->process (&i, &o, n);
        for (int k = 0; k < n; ++k)
            if (! std::isfinite (o[k])) o[k] = 0.0f;
    }
};

} // namespace elsewhere::amp
