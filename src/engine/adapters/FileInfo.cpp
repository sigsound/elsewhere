// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "FileInfo.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine::FileInfo
{
namespace
{
    FileKind kindOf (te::Engine& engine, const juce::AudioFormat* format)
    {
        auto& m = engine.getAudioFileFormatManager();
        auto is = [format] (const juce::AudioFormat* f) { return f != nullptr && format != nullptr && f->getFormatName() == format->getFormatName(); };

        if (is (m.getWavFormat()))              return FileKind::wav;
        if (is (m.getAiffFormat()))             return FileKind::aiff;
        if (is (m.getFlacFormat()))             return FileKind::flac;
        if (is (m.getOggFormat()))              return FileKind::ogg;
        if (is (m.getNativeAudioFormat()))      return FileKind::native;
        if (format != nullptr && format->getFormatName().containsIgnoreCase ("MP3"))   return FileKind::mp3;
        return FileKind::other;
    }
}

namespace
{
    /** The engine whose formats read the file being asked about: the one the caller has, as
        engines come and go (one app has one, but tests make many). */
    thread_local te::Engine* probingWith = nullptr;
}

AudioFiles& files (te::Engine&)
{
    static AudioFiles all ([] (const std::string& path) -> std::optional<AudioFiles::Probe>
    {
        if (probingWith == nullptr)
            return std::nullopt;

        auto& engine = *probingWith;
        juce::AudioFormat* format = nullptr;
        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFindingFormat (engine, juce::File (juce::String::fromUTF8 (path.c_str())), format));

        if (reader == nullptr)
            return std::nullopt;

        AudioFiles::Probe p;
        p.kind = kindOf (engine, format);
        p.sampleRate = reader->sampleRate;
        p.lengthInSamples = reader->lengthInSamples;
        p.numChannels = (int) reader->numChannels;
        p.bitsPerSample = (int) reader->bitsPerSample;
        p.floatingPoint = reader->usesFloatingPointData;

        for (auto& key : reader->metadataValues.getAllKeys())
            p.metadata[key.toStdString()] = reader->metadataValues[key].toStdString();

        // What each channel's for, if the file says
        if (const auto layout = reader->getChannelLayout(); layout.size() > 0 && ! layout.isDiscreteLayout())
            for (int i = 0; i < layout.size(); ++i)
                p.speakers.push_back (speakerNamed (juce::AudioChannelSet::getAbbreviatedChannelTypeName (layout.getTypeOfChannel (i)).toStdString()));

        return p;
    });

    return all;
}

std::shared_ptr<const AudioFileInfo> of (te::Engine& engine, const juce::File& file)
{
    auto* was = std::exchange (probingWith, &engine);
    auto info = files (engine).get (file.getFullPathName().toStdString());
    probingWith = was;
    return info;
}

void changed (te::Engine& engine, const juce::File& file)
{
    files (engine).changed (file.getFullPathName().toStdString());
    te::AudioFile af (engine, file);
    engine.getAudioFileManager().releaseFile (af);
    engine.getAudioFileManager().forceFileUpdate (af);
}

void release (te::Engine& engine, const juce::File& file)
{
    engine.getAudioFileManager().releaseFile (te::AudioFile (engine, file));
}

bool deleteFile (te::Engine& engine, const juce::File& file)
{
    release (engine, file);
    const bool ok = file.deleteFile();
    changed (engine, file);
    return ok;
}

std::unique_ptr<Node> loopInfoNode (const AudioFileInfo& info)
{
    const auto& l = info.loopInfo;
    const auto& m = info.metadata;
    auto has = [&m] (const char* key) { return m.find (key) != m.end(); };
    auto n = std::make_unique<Node> ("LOOPINFO");

    auto set = [&n, &l] (const std::string& name)
    {
        if (n->has (name))
            return;

        if (name == "numBeats")         n->set (name, engine::toText (juce::var (l.numBeats)));
        else if (name == "denominator") n->set (name, engine::toText (juce::var (l.denominator)));
        else if (name == "numerator")   n->set (name, engine::toText (juce::var (l.numerator)));
        else if (name == "oneShot")     n->set (name, engine::toText (juce::var (l.oneShot)));
        else if (name == "bpm")         n->set (name, engine::toText (juce::var (l.bpm)));
        else if (name == "rootNote")    n->set (name, engine::toText (juce::var (l.rootNote)));
        else if (name == "inMarker")    n->set (name, engine::toText (juce::var ((juce::int64) l.inMarker)));
        else if (name == "outMarker")   n->set (name, engine::toText (juce::var ((juce::int64) l.outMarker)));
    };

    auto setAll = [&set] (std::initializer_list<const char*> names) { for (auto* name : names) set (name); };
    const bool saved = (info.kind == FileKind::wav || info.kind == FileKind::native) && has ("tracktion loop info") && ! m.at ("tracktion loop info").empty();

    // In the order each kind of file's loop info is read in
    if (saved)
        setAll ({ "numBeats", "numerator", "denominator", "rootNote", "oneShot", "bpm", "inMarker", "outMarker" });
    else if (info.kind == FileKind::aiff)
        setAll ({ "rootNote", "oneShot", "denominator", "numerator", "numBeats", "bpm" });
    else if (info.kind == FileKind::native)
    {
        set ("bpm");

        if (has ("tempo") || has ("beat count"))  set ("numBeats");
        if (has ("time signature"))  setAll ({ "denominator", "numerator" });
        if (has ("key signature"))  set ("rootNote");
    }
    else if (info.kind == FileKind::wav || has ("acid beats") || has ("acid numerator"))
        setAll ({ "rootNote", "numBeats", "oneShot", "denominator", "numerator", "bpm" });
    else if (l.rootNote > 0 && has ("MidiUnityNote"))
        set ("rootNote");

    // Its tempo from a cue or its name
    if (! saved && l != loopInfoFrom (info.kind, m, info.sampleRate, info.lengthInSamples))
        setAll ({ "numBeats", "oneShot", "denominator", "numerator", "bpm", "rootNote" });

    setAll ({ "numBeats", "denominator", "numerator", "oneShot", "bpm", "rootNote", "inMarker", "outMarker" });

    if (! l.loopPoints.empty())
    {
        auto points = std::make_unique<Node> ("LOOPPOINTS");

        for (auto p : l.loopPoints)
        {
            auto point = std::make_unique<Node> ("LOOPPOINT");
            point->set ("value", engine::toText ((juce::int64) p.at));
            point->set ("type", engine::toText (p.type));
            points->insert (std::move (point));
        }

        n->insert (std::move (points));
    }

    if (! l.tags.empty())
    {
        auto tags = std::make_unique<Node> ("TAGS");

        for (auto& t : l.tags)
        {
            auto tag = std::make_unique<Node> ("TAG");
            tag->set ("name", t);
            tags->insert (std::move (tag));
        }

        n->insert (std::move (tags));
    }

    return n;
}
}
