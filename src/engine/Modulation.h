// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"
#include "TempoMap.h"

#include <atomic>
#include <cstdint>
#include <vector>

/** Modulators (LFOs and envelope followers) and how they move the controls they're
    assigned to. */
namespace elsewhere::engine
{
//==============================================================================
/** A control's value as a proportion of its travel (0 to 1, as its knob turns), and back. */
float toProportion (const Parameter::Range&, float value) noexcept;
float fromProportion (const Parameter::Range&, float proportion) noexcept;

/** How far one modulator moves a control it's assigned to: its output (0 to 1, or -1 to 1)
    scaled to `amount` of the control's travel, bent by `curve` and moved by `offset`. */
struct ModulationAmount
{
    float amount = 0.0f, offset = 0.0f, curve = 0.0f;

    /** The movement, as a proportion of the control's travel, for a modulator's output. */
    float movement (float output) const noexcept;
};

/** Where a control set to `base` goes when its modulators move it by `movement` (their
    movements summed, as proportions of its travel): moved along its travel, kept within it. */
float modulatedValue (const Parameter::Range&, float base, float movement) noexcept;

//==============================================================================
/** The last few seconds of a modulator's output, a value for each sample (straight from the
    value it had at the end of one block or piece to the next). */
class ModulatorHistory
{
public:
    static constexpr double seconds = 3.0;

    /** Empty, at a sample rate. Allocates. */
    void prepare (double sampleRate);

    /** Its output at the end of the next `numSamples`. */
    void add (int numSamples, float value) noexcept;

    /** What it was `secondsAgo` before the end of what was last added (0 past what it holds). */
    float at (double secondsAgo) const noexcept;

    double getSampleRate() const noexcept       { return rate; }

private:
    std::vector<float> values;
    size_t head = 0;
    float last = 0.0f;
    double rate = 0.0;
};

/** What a modulator gives the controls it moves, and the views that draw it: written on the
    audio thread, read anywhere (its history by the controls it moves, on the audio thread). */
struct ModulatorOutput
{
    std::atomic<float> value { 0.0f };
    std::atomic<float> phase { 0.0f };     ///< an LFO's place in its cycle, 0 to 1
    std::atomic<bool> enabled { true };
    std::atomic<double> time { 0.0 };      ///< where in the song it's moved to, in seconds
    ModulatorHistory history;

    /** Its output for a control read for a place in the song: as it was then, if that's
        before where it's moved to (a late device's controls, read for where its sound
        belongs), otherwise as it is. */
    float valueFor (double seconds) const noexcept
    {
        const auto ago = time.load (std::memory_order_relaxed) - seconds;

        if (ago > 0.0 && ago < ModulatorHistory::seconds && history.getSampleRate() > 0.0)
            return history.at (ago);

        return value.load (std::memory_order_relaxed);
    }
};

//==============================================================================
/**
    A low-frequency oscillator: a wave repeating at a rate in hertz or a length of the bar,
    running freely, following the song's position, or started again by each note. Moved on
    once a block, before anything in the block plays; a note started again partway through a
    block restarts it there for whatever plays after it.

    The random waves are the same every time a song plays from the same place, so a render
    sounds as the song did.
*/
class Lfo
{
public:
    enum Wave { sine, triangle, sawUp, sawDown, square, fourStepsUp, fourStepsDown,
                eightStepsUp, eightStepsDown, random, smooth };
    enum Sync { free, transport, note };
    enum Rate { hertz, fourBars, twoBars, bar, halfT, half, halfD, quarterT, quarter, quarterD,
                eighthT, eighth, eighthD, sixteenthT, sixteenth, sixteenthD, thirtySecondT,
                thirtySecond, thirtySecondD, sixtyFourthT, sixtyFourth, sixtyFourthD };

    struct Settings
    {
        int wave = sine, sync = free, rateType = bar;
        float rate = 1.0f, depth = 1.0f, phase = 0.0f, offset = 0.0f;
        bool bipolar = false;
    };

    /** The length of a bar each rate stands for (1 for hertz). */
    static double barFraction (int rateType) noexcept;

    explicit Lfo (uint64_t seed = 1) noexcept : randomSeed ((int64_t) seed) {}

    /** Moves it to a block starting at `seconds`, `numSamples` long. */
    void advance (double seconds, int numSamples, double sampleRate, const TempoMap&, const Settings&) noexcept;

    /** A note started it again in a piece of a block `pieceSeconds` long (when it follows notes). */
    void restart (double pieceSeconds, const Settings&) noexcept;

    float getValue() const noexcept     { return output.value.load (std::memory_order_relaxed); }
    float getPhase() const noexcept     { return output.phase.load (std::memory_order_relaxed); }

    ModulatorOutput output;

private:
    struct Ramp
    {
        float pos = 0.0f, duration = 1.0f;
        void setDuration (float) noexcept;
        void setPosition (float) noexcept;
        void process (float) noexcept;
    };

    void setPhase (float, const Settings&) noexcept;
    float nextRandom() noexcept;

    Ramp ramp;
    float currentPhase = 0.0f;
    float previousRandom = 0.0f, currentRandom = 0.0f, randomDifference = 0.0f;
    int64_t randomSeed = 1;
};

//==============================================================================
/**
    Follows the level of the sound passing through it (the loudest of its channels), with
    attack, hold and release times and optional filters on what it hears: each channel is
    filtered before its level is taken, so a low-pass has it follow the bass alone. (Tracktion
    filtered the level instead, which only smoothed or sharpened it.)
*/
class EnvelopeFollower
{
public:
    struct Settings
    {
        float gainDb = 0.0f, attackMs = 100.0f, holdMs = 0.0f, releaseMs = 500.0f;
        float depth = 1.0f, offset = 0.0f;
        bool lowPass = false, highPass = false;
        float lowPassHz = 2000.0f, highPassHz = 500.0f;
    };

    /** Ready to follow at a sample rate (starting from silence when it changes). `maxBlockSize`
        sizes the scratch space, so following never allocates. */
    void prepare (double sampleRate, int maxBlockSize);
    void reset() noexcept;

    /** Follows a piece of sound. */
    void process (const float* const* channels, int numChannels, int numSamples, const Settings&) noexcept;

    float getValue() const noexcept     { return output.value.load (std::memory_order_relaxed); }

    ModulatorOutput output;

private:
    struct Biquad
    {
        float c[5] {};
        float v1 = 0.0f, v2 = 0.0f;
        void process (float* samples, int numSamples) noexcept;
    };

    float delta (float ms) const noexcept;

    static constexpr int maxFilteredChannels = 16;

    double sampleRate = 0.0;
    std::vector<float> scratch, channel;
    float envelope = 0.0f;
    int holdLeft = 0;
    Biquad lowPassFilter[maxFilteredChannels], highPassFilter[maxFilteredChannels];
    float lowPassAt = -1.0f, highPassAt = -1.0f;
};
}
