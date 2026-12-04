// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

namespace elsewhere::engine
{
/**
    Reads an audio file's samples, for the engine to play.

    Samples come as floats: a fixed-point file's as its value over 2^31 - 1 once widened to
    32 bits, as audio files have always been read; a floating-point file's as they are.
    Anything before the file's start or past its end is silence.

    Made on the main thread; read from whichever thread plays it, one at a time.
*/
class AudioReader
{
public:
    virtual ~AudioReader() = default;

    virtual int getNumChannels() const = 0;
    virtual double getSampleRate() const = 0;
    virtual int64_t getLengthInSamples() const = 0;

    /** Reads `numSamples` from `start` (in the file's samples). `channels` says which of the
        file's channels goes into each of the `numChannels` destinations. Returns false if
        they couldn't be read, leaving the destinations silent. */
    virtual bool read (const int* channels, float* const* dest, int numChannels, int64_t start, int numSamples) = 0;
};

} // namespace elsewhere::engine
