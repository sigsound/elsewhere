// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../AudioReader.h"

#include <memory>

#if JUCE_MAC
 #include <fcntl.h>
 #include <unistd.h>
#endif

namespace elsewhere::engine
{
//==============================================================================
/** An audio file, read as Tracktion's file cache reads it.

    A WAV or AIFF file is mapped into memory, and the system is asked to start loading it as
    it's opened, so that reading it while playing is copying memory: no call into the system
    for each block, nor a wait for the disk on the audio thread. Other files are read as a
    stream. */
struct FileReader : AudioReader
{
    static std::shared_ptr<FileReader> open (te::Engine& engine, const juce::File& f)
    {
        if (! f.existsAsFile())
            return {};

        auto& formats = engine.getAudioFileFormatManager().readFormatManager;
        std::unique_ptr<juce::AudioFormatReader> r;

        if (auto* format = formats.findFormatForFileExtension (f.getFileExtension()))
        {
            std::unique_ptr<juce::MemoryMappedAudioFormatReader> mapped (format->createMemoryMappedReader (f));

            if (mapped != nullptr && mapped->sampleRate > 0.0 && mapped->mapEntireFile())
            {
                loadAhead (f);
                r = std::move (mapped);
            }
        }

        if (r == nullptr)
            r.reset (formats.createReaderFor (f));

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

private:
    /** Asks the system to read the whole file in, in the background, without waiting for it. */
    static void loadAhead (const juce::File& f)
    {
       #if JUCE_MAC
        if (const auto fd = ::open (f.getFullPathName().toRawUTF8(), O_RDONLY); fd >= 0)
        {
            radvisory advice {};
            advice.ra_offset = 0;
            advice.ra_count = (int) std::min<int64_t> (f.getSize(), std::numeric_limits<int>::max());
            ::fcntl (fd, F_RDADVISE, &advice);
            ::close (fd);
        }
       #else
        juce::ignoreUnused (f);
       #endif
    }
};

} // namespace elsewhere::engine
