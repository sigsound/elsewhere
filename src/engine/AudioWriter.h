// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Dither for one channel: triangular (TPDF) noise a step of the file's resolution either side,
    added just before a sample's rounded, so what's too quiet for the file's bits is kept as
    noise rather than lost as distortion. It adds no offset, and exact silence stays exact
    silence.

    Each channel's noise comes from its own generator, started the same way every time, so the
    same render makes the same file and channels aren't correlated.
*/
class Dither
{
public:
    explicit Dither (int channel = 0) noexcept;

    /** The next noise, in steps of the file's resolution: from -1 to 1, triangular. */
    double next() noexcept;

private:
    uint64_t state;
    double uniform() noexcept;
};

/** A sample as a whole number of `bits` (8 to 32): rounded to the nearest step, with dither
    when given, and held within the range the bits can hold. */
int32_t quantise (float sample, int bits, Dither* dither) noexcept;

//==============================================================================
/**
    Writes an audio file a block at a time, from float samples. Files with whole-number
    samples are rounded (with dither, if asked) as they're written; 32 bits is float.
*/
class AudioWriter
{
public:
    virtual ~AudioWriter() = default;

    /** Adds `numSamples` of each channel. False if it couldn't be written. */
    virtual bool write (const float* const* channels, int numSamples) = 0;

    /** Finishes the file. False if it couldn't be. Called when it's dropped if not before. */
    virtual bool close() = 0;

    /** Measured loudness, for a file that keeps it (a WAV's broadcast chunk); before close(). */
    struct Loudness
    {
        double integratedLufs = 0.0, rangeLu = 0.0, truePeakDb = 0.0, maxMomentaryLufs = 0.0, maxShortTermLufs = 0.0;
    };

    virtual void setLoudness (const Loudness&) {}
};

namespace AudioWriters
{
    struct Options
    {
        double sampleRate = 44100.0;
        int numChannels = 2;
        int bitDepth = 24;                  ///< 8, 16, 24, or 32 (float)
        bool dither = false;                ///< for whole-number samples

        /** Which speakers the channels are for, as a WAV's channel mask: 0 for plain mono,
            stereo or no layout in particular. */
        uint32_t channelMask = 0;

        /** Where it starts in the song, in samples (a WAV's broadcast time reference). */
        int64_t timeReference = 0;
        bool hasTimeReference = false;

        /** Who made it and when, for the broadcast chunk: "yyyy-mm-dd" and "hh:mm:ss". */
        std::string originator, originationDate, originationTime;

        /** Tags: "title", "artist", "album", "genre", "date", "comment", "trackNumber". */
        std::vector<std::pair<std::string, std::string>> tags;
    };

    /** A WAV file: PCM, or float at 32 bits; with a channel mask when it has one; a broadcast
        (bext) chunk with the time reference and, if given, the loudness; the tags in a LIST
        INFO chunk. Past 4 GB it becomes RF64. Null, with why, if it can't be made. */
    std::unique_ptr<AudioWriter> wav (const std::string& path, const Options&, std::string& error);

    /** An AIFF file: PCM, or (at 32 bits) float in an AIFF-C; the tags as NAME, AUTH and ANNO
        chunks. Null, with why, if it can't be made. */
    std::unique_ptr<AudioWriter> aiff (const std::string& path, const Options&, std::string& error);

    /** The bit depths each can write. */
    inline const std::vector<int>& wavBitDepths()  { static const std::vector<int> d { 8, 16, 24, 32 }; return d; }
    inline const std::vector<int>& aiffBitDepths() { static const std::vector<int> d { 8, 16, 24, 32 }; return d; }
}
}
