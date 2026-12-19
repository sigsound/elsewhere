// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Imports.h"
#include "EngineHelpersTracktionTests.h"

namespace elsewhere
{
//==============================================================================
/**
    Files imported on Tracktion's tracks and slots, as the app did it before it worked on the
    song by id: kept for the checks that compare against them.
*/
namespace Imports
{
    inline te::Clip* importFile (te::Edit& edit, Project& project, const juce::File& f, te::Track& t, double time)
    {
        auto* at = dynamic_cast<te::AudioTrack*> (&t);

        if (at == nullptr || ! f.existsAsFile())
            return nullptr;

        edit.getUndoManager().beginNewTransaction ("Import " + f.getFileName());

        if (f.hasFileExtension (FileTypes::audio))
        {
            auto local = project.importAudioFile (f);
            auto af = engine::FileInfo::of (edit.engine, local);

            if (! af->valid)
                return nullptr;

            const te::TimeRange placed (te::TimePosition::fromSeconds (time), te::TimePosition::fromSeconds (time + af->lengthInSeconds()));
            return engine::edits::insertWaveClip (*at, f.getFileNameWithoutExtension(), local, { placed, {} }).get();
        }

        if (f.hasFileExtension (FileTypes::midi))
            if (auto clip = te::createClipFromFile (f, *at, te::MidiList::looksLikeMPEData (f)))
            {
                engine::edits::setClipStart (*clip, te::TimePosition::fromSeconds (time), false, true);
                return clip.get();
            }

        return nullptr;
    }

    inline void importFileToSlot (te::Edit& edit, Project& project, const juce::File& f, te::ClipSlot& slot)
    {
        edit.getUndoManager().beginNewTransaction ("Import " + f.getFileName());

        if (auto existing = slot.getClip())
            engine::edits::removeClip (*existing);

        if (f.hasFileExtension (FileTypes::audio))
        {
            auto local = project.importAudioFile (f);
            auto af = engine::FileInfo::of (edit.engine, local);

            if (! af->valid)
                return;

            if (auto wc = engine::edits::insertWaveClip (slot, f.getFileNameWithoutExtension(), local,
                                                          { { 0_tp, te::TimeDuration::fromSeconds (af->lengthInSeconds()) } }, true))
            {
                engine::edits::setAutoTempo (*wc, true);
                engine::edits::setLoopRangeBeats (*wc, { 0_bp, wc->getLengthInBeats() });
            }
        }
        else if (f.hasFileExtension (FileTypes::midi))
        {
            if (auto mc = te::createClipFromFile (f, slot, te::MidiList::looksLikeMPEData (f)))
                engine::edits::setLoopRangeBeats (*mc, mc->getEditBeatRange());
        }
    }

    inline Made makeTracks (te::Edit& edit, const juce::Array<juce::File>& originals, const juce::Array<juce::File>& local,
                            double start, te::Track* preceding)
    {
        edit.getUndoManager().beginNewTransaction ("Import " + juce::String (local.size()) + " files");
        Made made;
        te::Track* lastTrack = nullptr;

        for (int i = 0; i < local.size(); ++i)
        {
            auto f = local[i];
            bool isMidi = f.hasFileExtension (FileTypes::midi);
            auto track = engine::edits::insertNewAudioTrack (edit, nullptr, lastTrack != nullptr ? lastTrack : preceding);

            if (track == nullptr)
                continue;

            auto index = te::getAudioTracks (edit).indexOf (track.get());
            engine::edits::setName (*track, originals[i].getFileNameWithoutExtension());
            engine::edits::setColour (*track, EngineHelpers::trackColourFor (index));
            track->getClipSlotList().ensureNumberOfSlots (edit.getSceneList().getScenes().size());
            engine::edits::ensureSends (*track);
            lastTrack = track.get();

            if (isMidi)
            {
                EngineHelpers::insertBuiltInPlugin (*track, EngineHelpers::defaultInstrumentType, 0);

                if (auto clip = te::createClipFromFile (f, *track, te::MidiList::looksLikeMPEData (f)))
                    engine::edits::setClipStart (*clip, te::TimePosition::fromSeconds (start), false, true);

                continue;
            }

            auto af = engine::FileInfo::of (edit.engine, f);

            if (! af->valid)
            {
                made.failed.add (originals[i].getFileName());
                engine::edits::deleteTrack (track.get());
                lastTrack = nullptr;
                continue;
            }

            auto rate = af->sampleRate;
            if (made.firstRate == 0.0) made.firstRate = rate;
            else if (! juce::approximatelyEqual (rate, made.firstRate)) made.mixedRates = true;

            if (auto clip = engine::edits::insertWaveClip (*track, originals[i].getFileNameWithoutExtension(), f,
                                                           { { te::TimePosition::fromSeconds (start), te::TimeDuration::fromSeconds (af->lengthInSeconds()) }, {} }))
            {
                engine::edits::setAutoTempo (*clip, false);
                engine::edits::setFadeIn (*clip, {});
                engine::edits::setFadeOut (*clip, {});
            }
        }

        made.lastTrack = lastTrack != nullptr ? lastTrack->itemID.getRawID() : 0;
        return made;
    }

    inline juce::String addPhoneTake (EditViewState& view, te::Edit& edit, const juce::File& f, double beat, const juce::String& phoneName)
    {
        auto name = "Somewhere (" + phoneName + ")";
        te::AudioTrack* track = nullptr;

        for (auto* t : te::getAudioTracks (edit))
            if (t->getName() == name)
                track = t;

        if (track == nullptr)
            if ((track = dynamic_cast<te::AudioTrack*> (view.song().tracktionTrack (NewTrack::add (view, false)))) != nullptr)
                engine::edits::setName (*track, name);

        if (track == nullptr)
            return {};

        edit.getUndoManager().beginNewTransaction ("Somewhere take");
        auto af = engine::FileInfo::of (edit.engine, f);
        auto start = edit.tempoSequence.toTime (te::BeatPosition::fromBeats (beat));

        if (auto clip = engine::edits::insertWaveClip (*track, f.getFileNameWithoutExtension(), f,
                                                       { { start, te::TimeDuration::fromSeconds (af->lengthInSeconds()) }, {} }))
            engine::edits::setAutoTempo (*clip, false);

        return name;
    }
}

} // namespace elsewhere
