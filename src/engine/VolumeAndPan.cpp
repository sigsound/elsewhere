// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "VolumeAndPan.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

// The fader and pan maths gives exactly the gains Elsewhere has always used. Each formula is
// written as one expression just as it always has been, so the compiler fuses the same multiplies
// into adds as it always has (see TempoMap.cpp).

namespace elsewhere::engine
{
namespace Fader
{
    static constexpr float scale = 20.0f;

    float positionFromDecibels (float db) noexcept
    {
        return db > -100.0f ? std::exp ((db - 6.0f) * (1.0f / scale)) : 0.0f;
    }

    float decibelsFromPosition (float position) noexcept
    {
        return position > 0.0f ? (scale * std::log (position)) + 6.0f : -100.0f;
    }

    float panSnappedToCentre (float pan) noexcept
    {
        return pan >= -0.005f && pan <= 0.005f ? 0.0f : std::clamp (pan, -1.0f, 1.0f);
    }

    float gainFromDecibels (float db) noexcept
    {
        return std::pow (10.0f, db * (1.0f / 20.0f));
    }

    float gainFromPosition (float position) noexcept
    {
        return position > 0.0f ? std::pow (10.0f, ((scale * logf (position)) + 6.0f) * (1.0f / 20.0f)) : 0.0f;
    }

    void gainsFromPositionAndPan (float position, float pan, PanLaw law, float& left, float& right) noexcept
    {
        const float gain = gainFromPosition (position);

        if (law == PanLaw::linear || law == PanLaw::projectDefault)
        {
            const float pv = pan * gain;
            left = gain - pv;
            right = gain + pv;
            return;
        }

        const float halfPi = 3.141592653589793238f * 0.5f;
        const float panned = (pan + 1.0f) * 0.5f;

        left = std::sin ((1.0f - panned) * halfPi);
        right = std::sin (panned * halfPi);

        float ratio = 1.0f;

        switch (law)
        {
            case PanLaw::centre2point5dB:   ratio = 2.5f / 3.0f; break;
            case PanLaw::centre4point5dB:   ratio = 1.5f; break;
            case PanLaw::centre6dB:         ratio = 2.0f; break;
            default:                        break;
        }

        left = std::pow (left, ratio) * gain;
        right = std::pow (right, ratio) * gain;
    }
}

//==============================================================================
bool asGoodAsEqual (float a, float b) noexcept
{
    if (! (std::isfinite (a) && std::isfinite (b)))
        return a == b;

    const auto diff = std::abs (a - b);
    return diff <= FLT_MIN || diff <= FLT_EPSILON * std::max (std::abs (a), std::abs (b));
}

void SmoothedGain::reset (double sampleRate, double rampSeconds) noexcept
{
    stepsToTarget = (int) std::floor (rampSeconds * sampleRate);
    current = target;
    countdown = 0;
}

void SmoothedGain::setTarget (float v) noexcept
{
    if (asGoodAsEqual (v, target))
        return;

    if (stepsToTarget <= 0)
    {
        current = target = v;
        countdown = 0;
        return;
    }

    target = v;
    countdown = stepsToTarget;
    step = (target - current) / (float) countdown;
}

float SmoothedGain::next() noexcept
{
    if (countdown <= 0)
        return target;

    --countdown;
    current = countdown > 0 ? current + step : target;
    return current;
}

void SmoothedGain::apply (float* samples, int numSamples) noexcept
{
    if (isMoving())
    {
        for (int i = 0; i < numSamples; ++i)
            samples[i] *= next();
    }
    else
    {
        for (int i = 0; i < numSamples; ++i)
            samples[i] *= target;
    }
}

//==============================================================================
static std::string decibelText (float position)
{
    // As the mixer has always shown it: two places, with a sign
    const auto db = Fader::decibelsFromPosition (position) + 0.001;

    // Silence, all the way down (anything at or below -100 dB)
    if (db <= -100.0)
        return "-INF dB";

    char text[32];
    std::snprintf (text, sizeof (text), "%s%.2f dB", db >= 0.0 ? "+" : "", db);
    return text;
}

static std::string panText (float pan)
{
    if (std::abs (pan) < 0.001f)
        return "Centre";

    char text[32];
    std::snprintf (text, sizeof (text), pan < 0.0f ? "%.3f Left" : "+%.3f Right", (double) pan);
    return text;
}

VolumeAndPan::VolumeAndPan (bool isSongOutput)
    : volume (isSongOutput ? "master volume" : "volume", isSongOutput ? "Master volume" : "Volume",
              Fader::positionFromDecibels (0.0f), { 0.0f, 1.0f }, decibelText),
      pan (isSongOutput ? "master pan" : "pan", isSongOutput ? "Master pan" : "Pan",
           0.0f, { -1.0f, 1.0f }, panText)
{
    listParameter (volume);
    listParameter (pan);
}

Fader::PanLaw VolumeAndPan::resolvedPanLaw() const noexcept
{
    const auto law = (Fader::PanLaw) panLaw.load();
    return law == Fader::PanLaw::projectDefault ? Fader::PanLaw::linear : law;
}

void VolumeAndPan::setTargets (double seconds, bool includeOthers) noexcept
{
    float position = volume.get();

    if (faderOffset)
        position += faderOffset (seconds);

    float l, r;
    Fader::gainsFromPositionAndPan (position, pan.get(), resolvedPanLaw(), l, r);

    const bool invert = invertPolarity.load();

    if (invert)
    {
        l = -l;
        r = -r;
    }

    left.setTarget (l);
    right.setTarget (r);

    if (includeOthers)
    {
        auto gain = Fader::gainFromPosition (position);

        if (invert)
            gain = -gain;

        others.setTarget (gain);
    }
}

void VolumeAndPan::prepare (const ProcessSpec& spec)
{
    setTargets (spec.startSeconds, true);
    left.reset (spec.sampleRate, rampSeconds);
    right.reset (spec.sampleRate, rampSeconds);
    others.reset (spec.sampleRate, rampSeconds);
}

void VolumeAndPan::process (ProcessContext& context)
{
    if (auto& audio = context.audio)
    {
        if (audio.numChannels < 1)
            return;

        setTargets (context.startSeconds, audio.numChannels > 2);
        left.apply (audio.channel (0), context.numSamples);

        if (audio.numChannels > 1)
        {
            right.apply (audio.channel (1), context.numSamples);

            // Every channel past the second gets the same ramp
            const auto start = others;

            for (int c = 2; c < audio.numChannels; ++c)
            {
                others = start;
                others.apply (audio.channel (c), context.numSamples);
            }
        }
    }

    if (scaleVelocities.load() && context.midi != nullptr)
        context.midi->multiplyVelocities (Fader::gainFromPosition (volume.get()));
}

} // namespace elsewhere::engine
