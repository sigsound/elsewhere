// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioReader.h"

#include <memory>
#include <string_view>
#include <vector>

namespace elsewhere::engine
{
/** Where one of a file's channels is meant to be heard. */
enum class Speaker
{
    unknown,        ///< a channel that doesn't say
    left, right, centre,
    lfe,            ///< low frequencies only
    leftBack, rightBack, centreBack,        ///< the surrounds, at the side or behind
    leftHigh, rightHigh, centreHigh,        ///< above
    ambisonicW,     ///< the sound from every direction (ACN 0)
    ambisonicY,     ///< left against right (ACN 1)
    ambisonicOther  ///< front against back, up against down, and higher orders
};

/** The speaker a channel's abbreviated name says it's for, as files and songs name them ("L",
    "R", "C", "Lfe", "Ls", "Tfl", "ACN0" and so on); unknown for one that doesn't say, or a
    channel named by its number. */
Speaker speakerNamed (std::string_view abbreviation) noexcept;

/** How much of a channel goes to each side of a stereo pair. */
struct Fold
{
    float left = 0.0f, right = 0.0f;
};

/**
    How a file with more than two channels is heard in stereo, channel by channel.

    Surround (and height) channels fold down the standard way: left and right as they are; the
    centre into both at -3 dB; each surround and height channel into its own side at -3 dB (one
    in the middle into both at -6 dB); the low-frequency channel left out. Ambisonic channels are
    heard as by two cardioid microphones facing left and right. Channels that don't say where
    they go take turns, left then right, as they are.
*/
std::vector<Fold> foldToStereo (const std::vector<Speaker>& speakers);

/**
    A file with more than two channels read as stereo: channel 0 is its left, 1 its right, each
    the file's channels (those given) folded in as `foldToStereo()` says.

    Reads in pieces of its own, into what it allocates as it's made, so reading allocates nothing.
*/
class FoldedReader : public AudioReader
{
public:
    FoldedReader (std::shared_ptr<AudioReader> file, std::vector<int> channels, std::vector<Speaker> speakers);

    int getNumChannels() const override             { return 2; }
    double getSampleRate() const override           { return file->getSampleRate(); }
    int64_t getLengthInSamples() const override     { return file->getLengthInSamples(); }

    bool read (const int* channels, float* const* dest, int numChannels, int64_t start, int numSamples) override;

    const std::vector<Fold>& getFolds() const noexcept      { return folds; }

private:
    static constexpr int pieceSize = 2048;

    std::shared_ptr<AudioReader> file;
    std::vector<int> sourceChannels;
    std::vector<Fold> folds;
    std::vector<std::vector<float>> scratch;
    std::vector<float*> scratchChannels;
};

} // namespace elsewhere::engine
