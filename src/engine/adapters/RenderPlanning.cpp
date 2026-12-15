// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RenderPlanning.h"
#include "../AudioWriter.h"

namespace elsewhere::engine::RenderPlanning
{
namespace
{
    RenderPlan::Scene::Clip clipOf (te::Clip& c)
    {
        auto range = c.getEditTimeRange();
        auto* track = c.getTrack();
        return { idOf (c.itemID), track != nullptr ? idOf (track->itemID) : 0,
                 range.getStart().inSeconds(), range.getEnd().inSeconds() };
    }
}

//==============================================================================
RenderPlan::Scene sceneOf (te::Edit& edit, const std::vector<std::uint64_t>& clipsAskedFor)
{
    RenderPlan::Scene scene;
    scene.length = edit.getLength().inSeconds();

    for (auto* t : te::getAllTracks (edit))
    {
        RenderPlan::Scene::Track track;
        track.id = idOf (t->itemID);
        track.name = t->getName().toStdString();
        track.audio = dynamic_cast<te::AudioTrack*> (t) != nullptr;
        track.partOfSubmix = t->isPartOfSubmix();

        for (auto* sub : t->getAllSubTracks (true))
            track.subTracks.push_back (idOf (sub->itemID));

        for (auto* p : t->getAllPlugins())
        {
            if (auto source = p->getSidechainSourceID(); source.isValid())
                track.sidechainSources.push_back (idOf (source));

            if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p))
                track.sendBuses.push_back (send->getBusNumber());

            if (auto* ret = dynamic_cast<te::AuxReturnPlugin*> (p))
                track.returnBuses.push_back (ret->busNumber.get());

            if (auto* rack = dynamic_cast<te::RackInstance*> (p); rack != nullptr && rack->type != nullptr)
                for (auto* other : te::getRackInstancesInEditForType (*rack->type))
                    if (other != rack)
                        if (auto* owner = other->getOwnerTrack())
                            track.sharesRackWith.push_back (idOf (owner->itemID));
        }

        for (auto* p : t->pluginList)
            track.deviceTails.push_back (p->getTailLength());

        if (! t->isPartOfSubmix())
            if (auto* output = te::getTrackOutput (*t))
                if (auto* device = dynamic_cast<te::WaveOutputDevice*> (output->getOutputDevice (true)); device != nullptr && device->isEnabled())
                    track.outputChannels = device->getChannels().getNumChannels();

        if (auto* ct = dynamic_cast<te::ClipTrack*> (t))
            for (auto* c : ct->getClips())
                scene.clips.push_back (clipOf (*c));

        scene.tracks.push_back (std::move (track));
    }

    for (auto* p : edit.getMasterPluginList())
        scene.masterDeviceTails.push_back (p->getTailLength());

    for (auto id : clipsAskedFor)
        if (scene.findClip (id) == nullptr)
            if (auto* c = te::findClipForID (edit, itemIdOf (id)))
                scene.clips.push_back (clipOf (*c));

    return scene;
}

juce::AudioFormat* writerFor (te::Engine& engine, Format format)
{
    auto& formats = engine.getAudioFileFormatManager();

    switch (format)
    {
        case Format::wav:   return formats.getWavFormat();
        case Format::aiff:  return formats.getAiffFormat();
        case Format::flac:  return formats.getFlacFormat();
        case Format::ogg:   return formats.getOggFormat();
        case Format::mp3:   return formats.getLameFormat();
        case Format::midi:  break;
    }

    return nullptr;
}

RenderPlan::Abilities abilitiesOf (te::Engine& engine, Format format)
{
    RenderPlan::Abilities a;
    auto* writer = writerFor (engine, format);
    a.available = writer != nullptr;

    if (writer != nullptr)
    {
        for (auto r : writer->getPossibleSampleRates())
            a.sampleRates.push_back (r);

        // WAV and AIFF are written by the engine, at the depths it can write
        if (format == Format::wav)          a.bitDepths = AudioWriters::wavBitDepths();
        else if (format == Format::aiff)    a.bitDepths = AudioWriters::aiffBitDepths();
        else
            for (auto d : writer->getPossibleBitDepths())
                a.bitDepths.push_back (d);
    }

    return a;
}

juce::String check (te::Edit& edit, const Spec& spec)
{
    if (! spec.destination.empty() && juce::File (spec.destination).isDirectory())
        return "It's to be written where there's a folder";

    return RenderPlan::check (sceneOf (edit, spec.clips), spec, abilitiesOf (edit.engine, spec.format));
}

juce::StringPairArray metadataFor (const std::vector<std::pair<std::string, std::string>>& metadata, Format format)
{
    auto riffKeyFor = [] (const std::string& tag) -> const char*
    {
        // ICMT is the comment readers look for (CMNT is rarer), ICRD the date
        if (tag == "id3album")          return juce::WavAudioFormat::riffInfoProductName;
        if (tag == "id3artist")         return juce::WavAudioFormat::riffInfoArtist;
        if (tag == "id3comment")        return juce::WavAudioFormat::riffInfoComment2;
        if (tag == "id3date")           return juce::WavAudioFormat::riffInfoDateCreated;
        if (tag == "id3genre")          return juce::WavAudioFormat::riffInfoGenre;
        if (tag == "id3title")          return juce::WavAudioFormat::riffInfoTitle;
        if (tag == "id3trackNumber")    return juce::WavAudioFormat::riffInfoTrackNumber;
        return nullptr;
    };

    juce::StringPairArray result;

    for (auto& [key, value] : metadata)
    {
        if (! juce::String (key).startsWith ("id3"))
            result.set (key, value);
        else if (format == Format::ogg || format == Format::mp3)
            result.set (key, value);
        else if (format == Format::wav)
            if (auto* riff = riffKeyFor (key))
                result.set (riff, value);
    }

    return result;
}

std::optional<SongRender> plan (te::Edit& edit, const Spec& spec, juce::String& error)
{
    error = check (edit, spec);

    if (error.isNotEmpty())
        return {};

    const auto scene = sceneOf (edit, spec.clips);
    SongRender r;
    r.edit = &edit;
    r.job.spec = spec;
    r.job.plan = RenderPlan::plan (scene, spec);
    r.job.name = r.job.plan.name;
    return r;
}

te::PlannedRenderJob tracktionJobFor (const SongRender& r)
{
    auto& edit = *r.edit;
    const auto& spec = r.job.spec;
    const auto& p = r.job.plan;

    te::Renderer::Parameters params (edit);
    params.audioFormat = p.midi ? nullptr : writerFor (edit.engine, spec.format);
    params.createMidiFile = p.midi;
    params.sampleRateForAudio = spec.sampleRate;
    params.time = te::TimeRange (te::TimePosition::fromSeconds (p.start), te::TimePosition::fromSeconds (p.end));
    params.realTimeRender = spec.realTime;
    params.usePlugins = spec.usePlugins;
    params.useMasterPlugins = spec.useMasterPlugins;
    params.canRenderInMono = false;
    params.destFile = juce::File (spec.destination);

    if (! p.midi)
    {
        params.bitDepth = spec.bitDepth;
        params.quality = spec.quality;
        params.shouldNormalise = spec.normalise;
        params.shouldNormaliseByRMS = spec.normaliseByRMS;
        params.shouldNormaliseByLUFS = spec.normaliseByLUFS;
        params.normaliseToLevelDb = spec.normaliseToLevelDb;
        params.limitTruePeak = spec.limitTruePeak;
        params.truePeakCeilingDb = spec.truePeakCeilingDb;
        params.trimSilenceAtEnds = p.trimSilence;
        params.ditheringEnabled = spec.dither;
        params.metadata = metadataFor (spec.metadata, spec.format);
        params.wrapRemainder = p.wrapRemainder;
        params.endAllowance = te::TimeDuration::fromSeconds (p.endAllowance);

        if (p.mono)                                 params.mustRenderInMono = true;
        else if (spec.channelLayout == "stereo")    params.channelConfig = te::ChannelConfiguration::stereo();
        else if (spec.channelLayout == "5.1")       params.channelConfig = te::ChannelConfiguration::surround5_1();
        else if (spec.channelLayout == "7.1")       params.channelConfig = te::ChannelConfiguration::surround7_1();
        else                                        params.channelConfig = te::ChannelConfiguration::canonical (p.numChannels);
    }

    for (auto i : p.tracksToDo)
        params.tracksToDo.setBit (i);

    for (auto id : p.clips)
        if (auto* c = te::findClipForID (edit, itemIdOf (id)))
            params.allowedClips.add (c);

    juce::Array<te::EditItemID> muted;

    for (auto id : p.tracksToMute)
        muted.add (itemIdOf (id));

    if (! p.tracksToDo.empty())
        params.tracksToProcessWhileMuted = muted;

    for (auto id : r.job.alsoMuted)
        muted.addIfNotAlreadyThere (itemIdOf (id));

    return te::PlannedRenderJob { juce::String (r.job.name), std::move (params), muted };
}
}
