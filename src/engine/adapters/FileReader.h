// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../AudioReader.h"

#include <memory>

namespace elsewhere::engine
{
//==============================================================================
/** An audio file read as Tracktion's file cache reads it. */
struct FileReader : AudioReader
{
    static std::shared_ptr<FileReader> open (te::Engine& engine, const juce::File& f)
    {
        if (! f.existsAsFile())
            return {};

        std::unique_ptr<juce::AudioFormatReader> r (engine.getAudioFileFormatManager().readFormatManager.createReaderFor (f));

        if (r == nullptr || r->sampleRate <= 0.0)
            return {};

        auto result = std::make_shared<FileReader>();
        result->reader = std::move (r);
        return result;
    }

    int getNumChannels() const override         { return (int) reader->numChannels; }
    double getSampleRate() const override       { return reader->sampleRate; }
    int64_t getLengthInSamples() const override { return reader->lengthInSamples; }

    bool read (const int* channels, float* const* dest, int numChannels, int64_t start, int numSamples) override
    {
        // Read as 32-bit whole numbers (or floats, for a floating-point file) straight into
        // the destinations, then scaled, so they come out as they always have
        constexpr int maxChannels = 32;
        int* chans[maxChannels] = {};
        int highest = 0;

        for (int d = 0; d < numChannels; ++d)
        {
            if (const auto source = channels[d]; source >= 0 && source < maxChannels)
            {
                chans[source] = reinterpret_cast<int*> (dest[d]);
                highest = std::max (highest, source);
            }
            else
            {
                juce::FloatVectorOperations::clear (dest[d], numSamples);
            }
        }

        if (! reader->read (chans, highest + 1, start, numSamples, true))
        {
            for (int d = 0; d < numChannels; ++d)
                juce::FloatVectorOperations::clear (dest[d], numSamples);

            return false;
        }

        if (! reader->usesFloatingPointData)
            for (int i = 0; i <= highest; ++i)
                if (auto* chan = chans[i])
                    juce::FloatVectorOperations::convertFixedToFloat (reinterpret_cast<float*> (chan), chan, 1.0f / (float) 0x7fffffff, numSamples);

        return true;
    }

    std::unique_ptr<juce::AudioFormatReader> reader;
};

} // namespace elsewhere::engine
