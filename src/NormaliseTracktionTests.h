// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Normalise.h"

namespace elsewhere
{
/** Where Normalize reads a part of a clip, on Tracktion's clip, as the app did before it read
    them by id: kept for the checks, which find the same part both ways. */
namespace Normalise
{
    inline std::unique_ptr<juce::AudioFormatReader> openPart (te::AudioClipBase& clip, engine::TimeRange range, juce::int64& start, juce::int64& end)
    {
        auto file = clip.getPlaybackFile().getFile();
        auto offset = clip.getPosition().getOffset().inSeconds();
        auto from = range.start - clip.getPosition().getStart().inSeconds();
        auto to = range.end - clip.getPosition().getStart().inSeconds();
        auto speed = (clip.usesTimeStretchedProxy() || clip.isLooping()) ? 1.0 : clip.getSpeedRatio();
        double s0 = (offset + from) * speed, s1 = (offset + to) * speed;

        // A rendered file that isn't ready yet: the whole source is the closest we can get
        if (! file.existsAsFile())
        {
            file = clip.getOriginalFile();
            s0 = 0.0;
            s1 = std::numeric_limits<double>::max();
        }

        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (clip.edit.engine, file));

        if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels == 0)
            return {};

        auto length = reader->lengthInSamples;
        auto sr = reader->sampleRate;
        start = juce::jlimit<juce::int64> (0, length, (juce::int64) (s0 * sr));
        end = s1 >= (double) length / sr ? length : juce::jlimit<juce::int64> (start, length, (juce::int64) std::ceil (s1 * sr));
        return reader;
    }
}

} // namespace elsewhere
