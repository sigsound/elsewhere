// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Recorder.h"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    A WAV file being recorded: 16- or 24-bit, or 32-bit floating point, with a broadcast
    extension (where in the song it starts) and, for a layout other than mono or stereo, which
    speaker each channel is. Written as recordings always have been, byte for byte: a header
    room enough for a file of any size (one over 4 GB becomes RF64 when it's closed), the
    header brought up to date every six seconds or so (so a recording cut off by a crash is
    still a file), and samples rounded as they always were.

    One thread at a time: whoever writes it (the recorder's writer thread) closes it.
*/
class WavFile final : public RecordingFile
{
public:
    struct Broadcast
    {
        std::string description, originator, originatorRef;
        std::string date;               ///< "2026-12-09"
        std::string time;               ///< "14:30:05"
        int64_t timeReference = 0;      ///< where in the song it starts, in samples
        std::string codingHistory;
    };

    struct Format
    {
        double sampleRate = 48000.0;
        int numChannels = 2;
        int bitsPerSample = 24;         ///< 16, 24, or 32 (floating point)
        uint32_t channelMask = 0;       ///< which speakers; 0 for mono, stereo or channels with none
        bool broadcast = true;
        Broadcast bext;
    };

    /** Opens a new file (replacing any there); null if it couldn't. */
    static std::unique_ptr<WavFile> create (const std::string& path, const Format&);

    ~WavFile() override;

    bool write (const float* const* channels, int numChannels, int numSamples) override;

    /** Brings the header up to date and closes the file; false if anything failed to write. */
    bool close();

    int64_t getNumSamplesWritten() const noexcept     { return (int64_t) lengthInSamples; }

    /** How often (in samples) the header's brought up to date as it's written. */
    static constexpr int samplesPerHeaderUpdate = 48000 * 6;

    /** Sets where in the song a file written earlier starts (its broadcast extension's time
        reference, in samples), found by walking its chunks. False if it has no broadcast
        extension or couldn't be changed. */
    static bool setTimeReference (const std::string& path, int64_t samples);

    /** The broadcast extension's bytes, as written. */
    static std::vector<uint8_t> broadcastChunk (const Broadcast&);

    /** How each sample is written: rounded to the nearest (halves to even), as always. */
    static int32_t toInt32 (float) noexcept;

private:
    WavFile (std::FILE*, const Format&);

    std::FILE* file = nullptr;
    Format format;
    std::vector<uint8_t> bext, scratch;
    uint64_t lengthInSamples = 0, bytesWritten = 0;
    int samplesUntilHeaderUpdate = samplesPerHeaderUpdate;
    bool failed = false;

    bool writeHeader();
    bool put (const void*, size_t);
};
}
