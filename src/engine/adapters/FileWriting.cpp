// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "FileWriting.h"

namespace elsewhere::engine::FileWriting
{
namespace
{
    /** One encoded by a JUCE codec. */
    class CodecWriter final : public AudioWriter
    {
    public:
        CodecWriter (std::unique_ptr<juce::AudioFormatWriter> w, int bits, bool dither, bool integerSamples)
            : writer (std::move (w)), bitDepth (bits), whole (integerSamples)
        {
            const auto numChannels = (int) writer->getNumChannels();

            if (dither && whole)
                for (int c = 0; c < numChannels; ++c)
                    dithers.emplace_back (c);

            ints.resize ((size_t) numChannels);
            pointers.resize ((size_t) numChannels + 1, nullptr);
        }

        ~CodecWriter() override     { close(); }

        bool write (const float* const* channels, int numSamples) override
        {
            if (writer == nullptr)
                return false;

            if (numSamples <= 0)
                return true;

            if (! whole)
                return writer->writeFromFloatArrays (channels, (int) ints.size(), numSamples);

            // Rounded (and dithered) here, then handed over as the codec takes them: at the
            // top of a 32-bit word, so taking them back down to its bits is exact
            const auto shift = 32 - bitDepth;

            for (size_t c = 0; c < ints.size(); ++c)
            {
                ints[c].resize ((size_t) numSamples);

                for (int i = 0; i < numSamples; ++i)
                    ints[c][(size_t) i] = (int) ((uint32_t) quantise (channels[c][i], bitDepth, dithers.empty() ? nullptr : &dithers[c]) << shift);

                pointers[c] = ints[c].data();
            }

            return writer->write (const_cast<const int**> (pointers.data()), numSamples);
        }

        bool close() override
        {
            if (writer == nullptr)
                return closedOk;

            writer->flush();
            writer.reset();
            closedOk = true;
            return closedOk;
        }

    private:
        std::unique_ptr<juce::AudioFormatWriter> writer;
        int bitDepth;
        bool whole, closedOk = false;
        std::vector<Dither> dithers;
        std::vector<std::vector<int>> ints;
        std::vector<int*> pointers;
    };

    /** Takes it out of Tracktion's cache while it's written, and says it's changed after. */
    class Cached final : public AudioWriter
    {
    public:
        Cached (te::Engine& e, const juce::File& f, std::unique_ptr<AudioWriter> w)
            : engine (e), file (f), inner (std::move (w)) {}

        ~Cached() override          { close(); }

        bool write (const float* const* c, int n) override      { return inner != nullptr && inner->write (c, n); }
        void setLoudness (const Loudness& l) override           { if (inner != nullptr) inner->setLoudness (l); }

        bool close() override
        {
            if (inner == nullptr)
                return closedOk;

            closedOk = inner->close();
            inner.reset();

            te::AudioFile af (engine, file);
            engine.getAudioFileManager().releaseFile (af);
            engine.getAudioFileManager().checkFileForChanges (af);
            return closedOk;
        }

    private:
        te::Engine& engine;
        juce::File file;
        std::unique_ptr<AudioWriter> inner;
        bool closedOk = false;
    };

    std::vector<std::pair<std::string, std::string>> tagsFrom (const juce::StringPairArray& metadata)
    {
        static const std::pair<const char*, const char*> keys[] {
            { juce::WavAudioFormat::riffInfoTitle, "title" }, { juce::WavAudioFormat::riffInfoArtist, "artist" },
            { juce::WavAudioFormat::riffInfoProductName, "album" }, { juce::WavAudioFormat::riffInfoGenre, "genre" },
            { juce::WavAudioFormat::riffInfoDateCreated, "date" }, { juce::WavAudioFormat::riffInfoComment2, "comment" },
            { juce::WavAudioFormat::riffInfoTrackNumber, "trackNumber" },
            { "id3title", "title" }, { "id3artist", "artist" }, { "id3album", "album" }, { "id3genre", "genre" },
            { "id3date", "date" }, { "id3comment", "comment" }, { "id3trackNumber", "trackNumber" } };

        std::vector<std::pair<std::string, std::string>> tags;

        for (auto& [key, tag] : keys)
            if (auto v = metadata.getValue (key, {}); v.isNotEmpty())
                if (std::none_of (tags.begin(), tags.end(), [t = std::string (tag)] (auto& p) { return p.first == t; }))
                    tags.push_back ({ tag, v.toStdString() });

        return tags;
    }
}

uint32_t channelMaskOf (const juce::AudioChannelSet& layout)
{
    if (layout.isDisabled() || layout.isDiscreteLayout() || layout == juce::AudioChannelSet::mono() || layout == juce::AudioChannelSet::stereo())
        return 0;

    uint32_t mask = 0;

    // The layout's speakers are numbered as a WAV's mask counts them, from 1
    for (auto type : layout.getChannelTypes())
        if (auto bit = (int) type - 1; bit >= 0 && bit < 32)
            mask |= 1u << bit;

    return mask;
}

std::unique_ptr<AudioWriter> open (te::Engine& engine, const Request& r, juce::String& error)
{
    if (r.format == nullptr)
    {
        error = "There's no file format";
        return {};
    }

    te::AudioFile af (engine, r.file);
    engine.getAudioFileManager().releaseFile (af);

    if (! r.file.getParentDirectory().createDirectory())
    {
        error = "Couldn't make the folder for it";
        return {};
    }

    r.file.deleteFile();

    const bool isWav = dynamic_cast<juce::WavAudioFormat*> (r.format) != nullptr;
    const bool isAiff = dynamic_cast<juce::AiffAudioFormat*> (r.format) != nullptr;
    std::unique_ptr<AudioWriter> writer;

    if (isWav || isAiff)
    {
        AudioWriters::Options o;
        o.sampleRate = r.sampleRate;
        o.numChannels = r.numChannels;
        o.bitDepth = r.bitDepth;
        o.dither = r.dither;
        o.channelMask = r.layout.size() == r.numChannels ? channelMaskOf (r.layout) : 0;
        o.tags = tagsFrom (r.metadata);

        if (isWav)
        {
            const auto now = juce::Time::getCurrentTime();
            o.originator = "Elsewhere";
            o.originationDate = now.formatted ("%Y-%m-%d").toStdString();
            o.originationTime = now.formatted ("%H:%M:%S").toStdString();

            if (auto t = r.metadata.getValue (juce::WavAudioFormat::bwavTimeReference, {}); t.isNotEmpty())
            {
                o.timeReference = t.getLargeIntValue();
                o.hasTimeReference = true;
            }
        }

        std::string why;
        writer = isWav ? AudioWriters::wav (r.file.getFullPathName().toStdString(), o, why)
                       : AudioWriters::aiff (r.file.getFullPathName().toStdString(), o, why);

        if (writer == nullptr)
            error = why;
    }
    else
    {
        std::unordered_map<juce::String, juce::String> tags;

        for (auto& [k, v] : tagsFrom (r.metadata))
            tags["id3" + juce::String (k)] = v;

        for (auto& key : r.metadata.getAllKeys())
            if (tags.count (key) == 0 && ! key.startsWith ("bwav") && key.length() != 4)
                tags[key] = r.metadata[key];

        std::unique_ptr<juce::OutputStream> stream (r.file.createOutputStream().release());
        auto options = juce::AudioFormatWriterOptions{}.withSampleRate (r.sampleRate).withNumChannels (r.numChannels)
                                                       .withBitsPerSample (r.bitDepth).withMetadataValues (tags).withQualityOptionIndex (r.quality);

        if (r.layout.size() == r.numChannels)
            options = options.withChannelLayout (r.layout);

        std::unique_ptr<juce::AudioFormatWriter> w;

        if (stream != nullptr)
            w = r.format->createWriterFor (stream, options);

        if (w == nullptr)
        {
            error = "Couldn't write a " + r.format->getFormatName() + " file like that";
            r.file.deleteFile();
            return {};
        }

        const bool integerSamples = dynamic_cast<juce::FlacAudioFormat*> (r.format) != nullptr;
        writer = std::make_unique<CodecWriter> (std::move (w), r.bitDepth, r.dither, integerSamples);
    }

    if (writer == nullptr)
        return {};

    return std::make_unique<Cached> (engine, r.file, std::move (writer));
}
}
