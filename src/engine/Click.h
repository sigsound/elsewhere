// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <vector>

namespace elsewhere::engine
{
class TempoMap;

//==============================================================================
/**
    The click: a sound on every beat, a bigger one on the first beat of each bar if bars are
    emphasised. It plays the way Elsewhere's click always has, to the sample, and only while
    the song plays.

    Threads: setSounds() on the main thread before it plays; process() on the audio thread.
*/
class Click
{
public:
    /** The two sounds, already at the rate it plays at: one vector of samples per channel. */
    struct Sounds
    {
        std::vector<std::vector<float>> big, little;
    };

    /** How it's set to play, read afresh for each block. */
    struct Settings
    {
        bool on = false;                ///< the click is switched on
        bool recordingOnly = false;     ///< heard only while recording
        bool recording = false;         ///< something is recording now
        bool emphasiseBars = true;
        float gain = 1.0f;

        /** Where it plays even when it's switched off (a count-in, say), and before which it
            never plays; empty for none. Seconds, the end excluded. */
        double rangeStart = 0.0, rangeEnd = 0.0;
    };

    void setSounds (Sounds);

    /** Plays a block from startSeconds to endSeconds in the song into the channels, writing over
        them where it sounds and leaving the rest as it is. */
    void process (float* const* channels, int numChannels, int numSamples, double sampleRate,
                  double startSeconds, double endSeconds, const TempoMap&, const Settings&) noexcept;

    /** Stops a sound partway through. */
    void reset() noexcept;

private:
    Sounds sounds;
    const std::vector<std::vector<float>>* current = nullptr;
    int position = -1;

    bool isMutedAt (double seconds, const Settings&) const noexcept;
    int samplesRemaining() const noexcept;
    void render (float* const* channels, int numChannels, int offset, int num, float gain) noexcept;
};

} // namespace elsewhere::engine
