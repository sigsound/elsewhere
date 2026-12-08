// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Modulation.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace elsewhere::engine
{
namespace
{
    constexpr float pi = 3.14159265358979323846f;

    float clamp01 (float v) noexcept        { return std::clamp (v, 0.0f, 1.0f); }
}

//==============================================================================
float toProportion (const Parameter::Range& r, float v) noexcept
{
    const auto proportion = clamp01 ((v - r.start) / (r.end - r.start));

    if (r.skew == 1.0f)
        return proportion;

    if (! r.symmetricSkew)
        return std::pow (proportion, r.skew);

    const auto fromMiddle = 2.0f * proportion - 1.0f;
    return (1.0f + std::pow (std::abs (fromMiddle), r.skew) * (fromMiddle < 0.0f ? -1.0f : 1.0f)) / 2.0f;
}

float fromProportion (const Parameter::Range& r, float proportion) noexcept
{
    proportion = clamp01 (proportion);

    if (! r.symmetricSkew)
    {
        if (r.skew != 1.0f && proportion > 0.0f)
            proportion = std::exp (std::log (proportion) / r.skew);

        return r.start + (r.end - r.start) * proportion;
    }

    auto fromMiddle = 2.0f * proportion - 1.0f;

    if (r.skew != 1.0f && fromMiddle != 0.0f)
        fromMiddle = std::exp (std::log (std::abs (fromMiddle)) / r.skew) * (fromMiddle < 0.0f ? -1.0f : 1.0f);

    return r.start + (r.end - r.start) / 2.0f * (1.0f + fromMiddle);
}

float ModulationAmount::movement (float output) const noexcept
{
    // From 0 to `amount`, along a quadratic bezier whose middle point the curve moves
    auto curved = [this] (float v) -> float
    {
        if (curve == 0.0f)
            return amount * v;

        const auto c = std::clamp (curve * 2.0f, -1.0f, 1.0f);
        float control;

        if (amount > 0.0f)
        {
            control = amount / 2 + amount / 2 * -c;
        }
        else
        {
            const auto rise = -amount;
            control = (amount + rise / 2) - rise / 2 * -c;
        }

        if (amount == 0.0f)
            return 0.0f;

        const double t = v;
        return (float) ((std::pow (1.0 - t, 2.0) * 0.0) + 2 * t * (1 - t) * control + std::pow (t, 2.0) * amount);
    };

    return output < 0.0f ? offset - curved (-output) : offset + curved (output);
}

float modulatedValue (const Parameter::Range& r, float base, float movement) noexcept
{
    auto clip = [&r] (float v) { return std::clamp (v, std::min (r.start, r.end), std::max (r.start, r.end)); };
    const auto held = clip (base);

    if (movement == 0.0f)
        return held;

    const auto moved = fromProportion (r, clamp01 (toProportion (r, base) + movement)) - base;

    if (moved == 0.0f)
        return held;

    return clip (held + moved);
}

//==============================================================================
void ModulatorHistory::prepare (double sampleRate)
{
    rate = sampleRate;
    values.assign ((size_t) (seconds * sampleRate + 0.5), 0.0f);
    head = 0;
    last = 0.0f;
}

void ModulatorHistory::add (int numSamples, float value) noexcept
{
    if (values.empty() || numSamples <= 0)
        return;

    const float step = (value - last) / float (numSamples);
    float v = last;

    while (--numSamples >= 0)
    {
        if (++head == values.size())
            head = 0;

        v += step;
        values[head] = v;
    }

    last = value;
}

float ModulatorHistory::at (double secondsAgo) const noexcept
{
    const auto back = (size_t) (int64_t) ((secondsAgo * rate) + (secondsAgo >= 0.0 ? 0.5 : -0.5));

    if (values.empty() || back > values.size())
        return 0.0f;

    const auto size = (int) values.size();
    auto index = (int) head - (int) back;
    index = ((index % size) + size) % size;
    return values[(size_t) index];
}

//==============================================================================
double Lfo::barFraction (int rateType) noexcept
{
    constexpr auto dot = 1.5;
    constexpr auto triplet = 2.0 / 3.0;

    switch (rateType)
    {
        case fourBars:      return 4.0;
        case twoBars:       return 2.0;
        case bar:           return 1.0;
        case halfT:         return 1.0 / 2.0 * triplet;
        case half:          return 1.0 / 2.0;
        case halfD:         return 1.0 / 2.0 * dot;
        case quarterT:      return 1.0 / 4.0 * triplet;
        case quarter:       return 1.0 / 4.0;
        case quarterD:      return 1.0 / 4.0 * dot;
        case eighthT:       return 1.0 / 8.0 * triplet;
        case eighth:        return 1.0 / 8.0;
        case eighthD:       return 1.0 / 8.0 * dot;
        case sixteenthT:    return 1.0 / 16.0 * triplet;
        case sixteenth:     return 1.0 / 16.0;
        case sixteenthD:    return 1.0 / 16.0 * dot;
        case thirtySecondT: return 1.0 / 32.0 * triplet;
        case thirtySecond:  return 1.0 / 32.0;
        case thirtySecondD: return 1.0 / 32.0 * dot;
        case sixtyFourthT:  return 1.0 / 64.0 * triplet;
        case sixtyFourth:   return 1.0 / 64.0;
        case sixtyFourthD:  return 1.0 / 64.0 * dot;
        default:            return 1.0;
    }
}

void Lfo::Ramp::setDuration (float d) noexcept
{
    if (d > 0.0f && std::isfinite (d))
        duration = d;

    process (0.0f);
}

void Lfo::Ramp::setPosition (float p) noexcept
{
    // Times before the song's start wrap round too
    p = std::fmod (p, duration);

    if (p < 0.0f)
        p += duration;

    pos = std::clamp (p, 0.0f, duration) / duration;
}

void Lfo::Ramp::process (float seconds) noexcept
{
    pos += seconds / duration;

    if (! std::isfinite (pos))
        pos = 0.0f;
    else if (pos > 1.0e6f)
        pos = std::fmod (pos, 1.0f);

    while (pos > 1.0f)
        pos -= 1.0f;
}

void Lfo::advance (double seconds, int numSamples, double sampleRate, const TempoMap& tempo, const Settings& s) noexcept
{
    const double blockLength = numSamples / sampleRate;

    if (s.rateType == hertz)
    {
        const float durationPerPattern = 1.0f / s.rate;
        ramp.setDuration (durationPerPattern);

        if (s.sync == transport)
            ramp.setPosition (std::fmod ((float) seconds, ramp.duration));

        setPhase (ramp.pos, s);
        ramp.process ((float) blockLength);
        return;
    }

    const auto numerator = tempo.timeSignatureAt (seconds).numerator;
    const auto proportionOfBar = barFraction (s.rateType);

    if (s.sync == transport)
    {
        const auto bars = (tempo.toBeats (seconds) / numerator) * s.rate;
        const double virtualBars = bars / proportionOfBar;
        setPhase ((float) std::fmod (virtualBars, 1.0f), s);
        return;
    }

    const double bpm = (tempo.bpmAt (seconds) * s.rate) / proportionOfBar;
    const double secondsPerBeat = 60.0 / bpm;
    ramp.setDuration (static_cast<float> (secondsPerBeat * numerator));
    setPhase (ramp.pos, s);
    ramp.process ((float) blockLength);
}

void Lfo::restart (double pieceSeconds, const Settings& s) noexcept
{
    if (s.sync != note)
        return;

    ramp.setPosition (0.0f);
    setPhase (0.0f, s);
    ramp.process ((float) pieceSeconds);
}

float Lfo::nextRandom() noexcept
{
    // A 48-bit linear congruential generator, seeded the same for every play of the song
    randomSeed = (int64_t) ((((uint64_t) randomSeed) * 0x5deece66dULL + 11) & 0xffffffffffffULL);
    const auto n = (uint32_t) (int) (randomSeed >> 16);
    const auto f = static_cast<float> (n) / (static_cast<float> (std::numeric_limits<uint32_t>::max()) + 1.0f);
    return std::min (f, 1.0f - std::numeric_limits<float>::epsilon());
}

void Lfo::setPhase (float newPhase, const Settings& s) noexcept
{
    newPhase += s.phase;

    if (! std::isfinite (newPhase))
        newPhase = 0.0f;

    while (newPhase >= 1.0f)    newPhase -= 1.0f;
    while (newPhase < 0.0f)     newPhase += 1.0f;

    // Each time round, a new random value
    if (newPhase < currentPhase)
    {
        previousRandom = currentRandom;
        currentRandom = nextRandom();
        randomDifference = currentRandom - previousRandom;
    }

    currentPhase = newPhase;

    auto steps = [] (float phase, int numSteps)
    {
        const float stage = 1.0f / float (numSteps - 1);
        return stage * float (std::clamp ((int) std::floor (phase * float (numSteps)), 0, numSteps - 1));
    };

    float v = 0.0f;

    switch (s.wave)
    {
        case sine:              v = (std::sin (newPhase * pi * 2.0f) + 1.0f) / 2.0f; break;
        case triangle:          v = newPhase < 0.5f ? 2.0f * newPhase : -2.0f * newPhase + 2.0f; break;
        case sawUp:             v = newPhase; break;
        case sawDown:           v = 1.0f - newPhase; break;
        case square:            v = newPhase < 0.5f ? 1.0f : 0.0f; break;
        case fourStepsUp:       v = steps (newPhase, 4); break;
        case fourStepsDown:     v = steps (1.0f - newPhase, 4); break;
        case eightStepsUp:      v = steps (newPhase, 8); break;
        case eightStepsDown:    v = steps (1.0f - newPhase, 8); break;
        case random:            v = currentRandom; break;
        case smooth:            v = (randomDifference * newPhase) + previousRandom; break;
        default:                break;
    }

    v *= s.depth;
    v += s.offset;

    if (s.bipolar)
        v = (v * 2.0f) - 1.0f;

    output.phase.store (newPhase, std::memory_order_relaxed);
    output.value.store (v, std::memory_order_relaxed);
}

//==============================================================================
void EnvelopeFollower::prepare (double newRate, int maxBlockSize)
{
    scratch.assign ((size_t) std::max (maxBlockSize, 1), 0.0f);
    channel.assign (scratch.size(), 0.0f);

    if (newRate != sampleRate)
    {
        sampleRate = newRate;
        reset();
    }
}

void EnvelopeFollower::reset() noexcept
{
    envelope = 0.0f;
    holdLeft = 0;
    for (auto* filters : { lowPassFilter, highPassFilter })
        for (int c = 0; c < maxFilteredChannels; ++c)
            filters[c].v1 = filters[c].v2 = 0.0f;

    output.value.store (0.0f, std::memory_order_relaxed);
}

float EnvelopeFollower::delta (float ms) const noexcept
{
    constexpr float timeConstant = -2.0f;   // to within 1%
    return std::exp (timeConstant / (ms * (float) sampleRate * 0.001f));
}

void EnvelopeFollower::Biquad::process (float* samples, int numSamples) noexcept
{
    auto lv1 = v1, lv2 = v2;

    for (int i = 0; i < numSamples; ++i)
    {
        const auto in = samples[i];
        const auto out = c[0] * in + lv1;
        samples[i] = out;
        lv1 = c[1] * in - c[3] * out + lv2;
        lv2 = c[2] * in - c[4] * out;
    }

   #if defined (__x86_64__) || defined (_M_X64) || defined (__i386__)
    if (! (lv1 < -1.0e-8f || lv1 > 1.0e-8f)) lv1 = 0;
    if (! (lv2 < -1.0e-8f || lv2 > 1.0e-8f)) lv2 = 0;
   #endif

    v1 = lv1;
    v2 = lv2;
}

void EnvelopeFollower::process (const float* const* channels, int numChannels, int numSamples, const Settings& s) noexcept
{
    if (sampleRate <= 0.0 || numSamples <= 0)
        return;

    const auto attack = delta (s.attackMs);
    const auto release = delta (s.releaseMs);
    const auto holdSamples = (int) (s.holdMs * 0.001 * sampleRate);
    const auto gain = s.gainDb > -100.0f ? std::pow (10.0f, s.gainDb * 0.05f) : 0.0f;

    // Biquads of Q 1/√2, worked out as they always have been
    auto setFilter = [this] (Biquad& f, double hz, bool high)
    {
        const auto q = 1.0 / 1.41421356237309504880;
        const auto n = high ? std::tan (3.14159265358979323846 * hz / sampleRate)
                            : 1.0 / std::tan (3.14159265358979323846 * hz / sampleRate);
        const auto nSquared = n * n;
        const auto c1 = 1.0 / (1.0 + 1.0 / q * n + nSquared);
        f.c[0] = (float) c1;
        f.c[1] = (float) (c1 * (high ? -2.0 : 2.0));
        f.c[2] = (float) c1;
        f.c[3] = (float) (high ? c1 * 2.0 * (nSquared - 1.0) : c1 * 2.0 * (1.0 - nSquared));
        f.c[4] = (float) (c1 * (1.0 - 1.0 / q * n + nSquared));
    };

    if (s.lowPassHz != lowPassAt)
    {
        lowPassAt = s.lowPassHz;

        for (auto& f : lowPassFilter)
            setFilter (f, lowPassAt, false);
    }

    if (s.highPassHz != highPassAt)
    {
        highPassAt = s.highPassHz;

        for (auto& f : highPassFilter)
            setFilter (f, highPassAt, true);
    }

    const auto filtered = s.lowPass || s.highPass;

    for (int done = 0; done < numSamples;)
    {
        const auto n = std::min (numSamples - done, (int) scratch.size());
        auto* data = scratch.data();

        if (! filtered)
        {
            for (int i = 0; i < n; ++i)
            {
                float sample = 0.0f;

                for (int c = 0; c < numChannels; ++c)
                    sample = std::max (sample, std::abs (channels[c][done + i]));

                data[i] = sample * gain;
            }
        }
        else
        {
            // Each channel filtered, then the loudest taken
            std::fill (data, data + n, 0.0f);

            for (int c = 0; c < numChannels; ++c)
            {
                auto* ch = channel.data();
                const auto f = std::min (c, maxFilteredChannels - 1);

                for (int i = 0; i < n; ++i)
                    ch[i] = channels[c][done + i] * gain;

                if (s.lowPass)
                    lowPassFilter[f].process (ch, n);

                if (s.highPass)
                    highPassFilter[f].process (ch, n);

                for (int i = 0; i < n; ++i)
                    data[i] = std::max (data[i], std::abs (ch[i]));
            }
        }

        for (int i = 0; i < n; ++i)
        {
            const auto input = data[i];

            if (input > envelope)
            {
                envelope = attack * (envelope - input) + input;
                holdLeft = holdSamples;
            }
            else if (holdLeft > 0)
            {
                --holdLeft;
            }
            else
            {
                envelope = release * (envelope - input) + input;
            }

            envelope = std::clamp (envelope, 0.0f, 1.0f);
        }

        done += n;
    }

    output.value.store (envelope * s.depth + s.offset, std::memory_order_relaxed);
}
}
