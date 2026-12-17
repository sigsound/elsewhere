// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"

#include <atomic>
#include <functional>

namespace elsewhere::engine
{
/** Whether two values are as good as equal: within the smallest normal float of each other, or
    within a float's precision of the larger. */
bool asGoodAsEqual (float a, float b) noexcept;

//==============================================================================
/**
    Faders. A fader's position runs from 0 (silent) to 1 (+6 dB), with 0 dB at about 0.74; the
    project file keeps volumes as positions.
*/
namespace Fader
{
    /** The position for a level in dB; 0 for -100 dB and below. */
    float positionFromDecibels (float db) noexcept;

    /** The level in dB at a position; -100 for 0. */
    float decibelsFromPosition (float position) noexcept;

    /** The gain at a position. */
    float gainFromPosition (float position) noexcept;

    /** A pan setting, with one within half a percent of the centre put on it. */
    float panSnappedToCentre (float pan) noexcept;

    /** The gain for a level in dB. */
    float gainFromDecibels (float db) noexcept;

    /** How a pan setting splits a signal between left and right. */
    enum class PanLaw
    {
        projectDefault = -1,    ///< the song's default: linear, for now
        linear = 0,             ///< gain - pan × gain and gain + pan × gain: +6 dB at the sides
        centre2point5dB,        ///< the centre 2.5 dB down from the sides
        centre3dB,              ///< equal power
        centre4point5dB,
        centre6dB
    };

    /** The left and right gains for a position and a pan from -1 (left) to 1 (right). */
    void gainsFromPositionAndPan (float position, float pan, PanLaw, float& left, float& right) noexcept;
}

//==============================================================================
/** A gain that moves in a straight line to each new value over a set number of samples, so
    changes don't click. */
class SmoothedGain
{
public:
    /** Takes the ramp length for a sample rate, and jumps to the target. */
    void reset (double sampleRate, double rampSeconds) noexcept;

    /** Ramps to a new value (unless it's as good as the one it's going to already). */
    void setTarget (float) noexcept;

    float getTarget() const noexcept            { return target; }
    bool isMoving() const noexcept              { return countdown > 0; }

    /** Multiplies samples by the gain, moving one step a sample. */
    void apply (float* samples, int numSamples) noexcept;

private:
    float current = 0.0f, target = 0.0f, step = 0.0f;
    int countdown = 0, stepsToTarget = 0;

    float next() noexcept;
};

//==============================================================================
/**
    A volume and pan stage: the fader on every track and on the song's output, and a clip's
    volume effect. Left and right take the panned gains; any further channels take the volume
    alone. The gains glide to each new setting over 15 ms. Optionally it scales note velocities
    by the volume too.

    A folder's volume can ride on top of the fader (a folder working as a VCA): faderOffset, if
    set, gives the position to add at a time in the song.
*/
class VolumeAndPan : public Processor
{
public:
    /** The song's output fader names its controls apart from a track's. */
    explicit VolumeAndPan (bool isSongOutput = false);

    Parameter volume;   ///< a fader position, 0 to 1
    Parameter pan;      ///< -1 (left) to 1 (right)

    std::atomic<bool> invertPolarity { false };
    std::atomic<bool> scaleVelocities { false };
    std::atomic<int> panLaw { (int) Fader::PanLaw::projectDefault };

    /** The fader position to add at a time in the song (seconds); none if empty. Called on the
        audio thread. */
    std::function<float (double)> faderOffset;

    static constexpr double rampSeconds = 0.015;

    //==============================================================================
    void prepare (const ProcessSpec&) override;
    void process (ProcessContext&) override;

private:
    SmoothedGain left, right, others;

    Fader::PanLaw resolvedPanLaw() const noexcept;
    void setTargets (double seconds, bool includeOthers) noexcept;
};

} // namespace elsewhere::engine
