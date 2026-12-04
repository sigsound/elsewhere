// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The interpolation itself follows JUCE's LagrangeInterpolator (juce_GenericInterpolator.h and
// juce_LagrangeInterpolator.cpp), used under JUCE's AGPLv3 option:
//
//   This file is part of the JUCE framework.
//   Copyright (c) Raw Material Software Limited
//   You may also use this code under the terms of the AGPLv3:
//   https://www.gnu.org/licenses/agpl-3.0.en.html
//   THE JUCE FRAMEWORK IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
//   EXPRESSED OR IMPLIED, INCLUDING WARRANTY OF MERCHANTABILITY OR FITNESS FOR A PARTICULAR
//   PURPOSE, ARE DISCLAIMED.

#pragma once

#include <algorithm>
#include <iterator>

namespace elsewhere::engine
{
/**
    Resamples a stream of samples with a five-point Lagrange curve, the way audio clips have
    always been played at a rate or speed other than their file's: to the last bit the same.

    It's stateful: give each channel its own, and reset() it where the stream breaks.
*/
class Lagrange
{
public:
    /** How far behind its input its output is, in input samples. */
    static constexpr int latency = 2;

    Lagrange() noexcept     { reset(); }

    void reset() noexcept
    {
        index = 0;
        position = 1.0;
        std::fill (std::begin (history), std::end (history), 0.0f);
    }

    /** Makes `num` samples, reading `ratio` input samples for each, and writes them. Returns
        how many input samples it used. */
    int process (double ratio, const float* input, float* output, int num) noexcept
    {
        return run (ratio, input, output, num, [] (float, float v) { return v; });
    }

    /** The same, adding each to what's in `output` at a gain. */
    int processAdding (double ratio, const float* input, float* output, int num, float gain) noexcept
    {
        return run (ratio, input, output, num, [gain] (float old, float v) { return old + gain * v; });
    }

private:
    float history[5];
    double position = 1.0;
    int index = 0;

    template <typename Write>
    int run (double ratio, const float* input, float* output, int num, Write write) noexcept
    {
        int used = 0;
        auto pos = position;

        for (int i = 0; i < num; ++i)
        {
            while (pos >= 1.0)
            {
                history[index] = input[used++];

                if (++index == 5)
                    index = 0;

                pos -= 1.0;
            }

            *output = write (*output, valueAt ((float) pos));
            ++output;
            pos += ratio;
        }

        position = pos;
        return used;
    }

    template <int k>
    static void scale (float& a, float b) noexcept
    {
        if constexpr (k != 0)
            a *= b * (1.0f / k);
    }

    template <int k>
    static float coefficient (float input, float offset) noexcept
    {
        scale<0 - k> (input, -2.0f - offset);
        scale<1 - k> (input, -1.0f - offset);
        scale<2 - k> (input,  0.0f - offset);
        scale<3 - k> (input,  1.0f - offset);
        scale<4 - k> (input,  2.0f - offset);
        return input;
    }

    float valueAt (float offset) const noexcept
    {
        int i = index;
        float result = 0.0f;

        result += coefficient<0> (history[i], offset); if (++i == 5) i = 0;
        result += coefficient<1> (history[i], offset); if (++i == 5) i = 0;
        result += coefficient<2> (history[i], offset); if (++i == 5) i = 0;
        result += coefficient<3> (history[i], offset); if (++i == 5) i = 0;
        result += coefficient<4> (history[i], offset);

        return result;
    }
};

} // namespace elsewhere::engine
