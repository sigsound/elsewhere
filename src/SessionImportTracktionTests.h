// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SessionImport.h"
#include "EngineHelpersTracktionTests.h"
#include "engine/adapters/FileInfo.h"
#include "engine/adapters/SongState.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/EditSongWriterTracktionTests.h"
#include "engine/adapters/EditSelection.h"
#include "engine/adapters/OpenSong.h"
#include "Project.h"

namespace elsewhere::SessionImport::tracktionWay
{
    /** For the checks: the importers' shared steps as they were done on Tracktion's edit, before
        they were done in the song, by id (SongBuilder), to compare the two. */

    inline void removePlaceholderTracks (te::Edit& edit)
    {
        for (auto t : te::getAudioTracks (edit))
            if (! (engine::returnBusOf (*t) >= 0) && t->getClips().isEmpty())
                engine::edits::deleteTrack (t);
    }

    inline te::WaveAudioClip::Ptr addAudioClip (te::AudioTrack& track, const juce::String& name, const juce::File& file,
                                                double start, double end, double sourceStart, double speed = 1.0, bool stretch = true)
    {
        if (std::abs (speed - 1.0) < 1.0e-4)
            speed = 1.0;

        te::ClipPosition position { { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) },
                                    te::TimeDuration::fromSeconds (sourceStart / speed) };
        auto clip = engine::edits::insertWaveClip (track, name, file, position);

        if (clip == nullptr)
            return {};

        engine::edits::setAutoTempo (*clip, false);

        if (speed != 1.0)
        {
            engine::edits::setTimeStretchMode (*clip, stretch ? te::TimeStretcher::defaultMode : te::TimeStretcher::disabled);
            engine::edits::setSpeedRatio (*clip, speed);
            engine::edits::setClipPosition (*clip, position);     // the length may have been capped before the speed was set
        }

        engine::edits::setFadeIn (*clip, {});
        engine::edits::setFadeOut (*clip, {});
        return clip;
    }

    inline te::WaveAudioClip::Ptr addWarpedAudioClip (te::AudioTrack& track, const juce::String& name, const juce::File& file,
                                                      const std::vector<std::pair<double, double>>& points)
    {
        if (points.size() < 2)
            return {};

        auto start = points.front().first, end = points.back().first;
        auto clip = addAudioClip (track, name, file, start, end, 0.0);

        if (clip == nullptr)
            return {};

        auto offset = points.front().second;
        auto& warp = clip->getWarpTimeManager();
        warp.state.getChildWithName (te::IDs::WARPMARKERS).removeAllChildren (nullptr);
        warp.insertMarker ({});

        for (auto& [t, s] : points)
            if (s > 1.0e-9)
                warp.insertMarker ({ te::TimePosition::fromSeconds (s), te::TimePosition::fromSeconds (offset + t - start) });

        warp.setWarpEndMarkerTime (te::TimePosition::fromSeconds (offset + end - start));
        engine::edits::setTimeStretchMode (*clip, te::TimeStretcher::defaultMode);
        clip->setWarpTime (true);
        clip->updateSourceFile();
        engine::edits::setClipPosition (*clip, { { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) },
                                                 te::TimeDuration::fromSeconds (offset) });
        return clip;
    }

    inline void finish (te::Edit& edit, const std::vector<te::AudioTrack*>& midiTracks, const juce::Array<juce::File>& audioFiles, Summary& summary)
    {
        for (auto* t : midiTracks)
        {
            bool hasAudio = false;

            for (auto* c : t->getClips())
                hasAudio = hasAudio || dynamic_cast<te::WaveAudioClip*> (c) != nullptr;

            if (! hasAudio)
                EngineHelpers::insertBuiltInPlugin (*t, EngineHelpers::defaultInstrumentType, 0);
        }

        for (auto t : te::getAudioTracks (edit))
            t->getClipSlotList().ensureNumberOfSlots (edit.getSceneList().getScenes().size());

        engine::edits::ensureSendsOnAllTracks (edit);

        for (auto& f : audioFiles)
        {
            auto af = engine::FileInfo::of (edit.engine, f);

            if (! af->valid)
                continue;

            if (summary.firstSampleRate == 0.0)
                summary.firstSampleRate = af->sampleRate;
            else if (! juce::approximatelyEqual (summary.firstSampleRate, af->sampleRate))
                summary.mixedSampleRates = true;
        }
    }

    //==============================================================================
    /** The importers building as they did on Tracktion's edit. */
    class TracktionBuilder  : public Builder
    {
    public:
        explicit TracktionBuilder (te::Edit& e) : edit (e) {}

        te::TempoSequence& ts() const                   { return edit.tempoSequence; }

        void setFirstBpm (double bpm) override          { engine::edits::setBpm (*ts().getTempo (0), bpm); }
        void setFirstTempo (double bpm, float curve) override { engine::edits::setTempo (*ts().getTempo (0), bpm, curve); }
        void insertTempo (double beat, double bpm, float curve) override
        {
            engine::edits::insertTempo (ts(), te::BeatPosition::fromBeats (beat), bpm, curve);
        }

        void setFirstTimeSignature (int n, int d) override
        {
            engine::edits::setTimeSignature (*ts().getTimeSig (0), juce::String (n) + "/" + juce::String (d));
        }

        void insertTimeSignature (double beat, int n, int d) override
        {
            if (auto s = engine::edits::insertTimeSig (ts(), te::BeatPosition::fromBeats (beat)))
                engine::edits::setTimeSignature (*s, juce::String (n) + "/" + juce::String (d));
        }

        double toSeconds (double beats) const override  { return ts().toTime (te::BeatPosition::fromBeats (beats)).inSeconds(); }
        double toBeats (double seconds) const override  { return ts().toBeats (te::TimePosition::fromSeconds (seconds)).inBeats(); }
        double bpmAt (double seconds) const override    { return ts().getBpmAt (te::TimePosition::fromSeconds (seconds)); }

        std::vector<engine::TempoChange> tempos() const override
        {
            std::vector<engine::TempoChange> out;

            for (int i = 0; i < ts().getNumTempos(); ++i)
                out.push_back ({ ts().getTempo (i)->getStartBeat().inBeats(), ts().getTempo (i)->getBpm(), ts().getTempo (i)->getCurve() });

            return out;
        }

        void removePlaceholderTracks() override         { tracktionWay::removePlaceholderTracks (edit); }

        te::Track* track (uint64_t id) const            { return id == 0 ? nullptr : te::findTrackForID (edit, te::EditItemID::fromRawID (id)); }
        te::AudioTrack* audioTrack (uint64_t id) const  { return dynamic_cast<te::AudioTrack*> (track (id)); }
        te::Clip* clip (uint64_t id) const              { return te::findClipForID (edit, te::EditItemID::fromRawID (id)); }

        uint64_t insertTrack (uint64_t folder, uint64_t preceding) override
        {
            auto at = engine::edits::insertNewAudioTrack (edit, track (folder), track (preceding));
            return at != nullptr ? at->itemID.getRawID() : 0;
        }

        uint64_t insertGroup (uint64_t folder, uint64_t preceding) override
        {
            auto ft = engine::edits::insertNewFolderTrack (edit, track (folder), track (preceding), true);
            return ft != nullptr ? ft->itemID.getRawID() : 0;
        }

        void setName (uint64_t id, const juce::String& name) override       { if (auto* t = track (id)) engine::edits::setName (*t, name); }
        void setColour (uint64_t id, juce::Colour c) override               { if (auto* t = track (id)) engine::edits::setColour (*t, c); }
        juce::String nameOf (uint64_t id) const override                    { auto* t = track (id); return t != nullptr ? t->getName() : juce::String(); }
        int indexAmongAllTracks (uint64_t id) const override                { return te::getAllTracks (edit).indexOf (track (id)); }
        int indexAmongAudioTracks (uint64_t id) const override              { return te::getAudioTracks (edit).indexOf (audioTrack (id)); }

        te::VolumeAndPanPlugin* volumeOf (uint64_t id) const
        {
            if (id == 0)
                return edit.getMasterVolumePlugin().get();

            if (auto* at = audioTrack (id))
                return at->getVolumePlugin();

            if (auto* ft = dynamic_cast<te::FolderTrack*> (track (id)))
                return ft->getVolumePlugin();

            return nullptr;
        }

        void setVolumeDb (uint64_t id, float db) override   { if (auto* v = volumeOf (id)) engine::edits::setVolumeDb (*v, db); }
        void setPan (uint64_t id, float pan) override       { if (auto* v = volumeOf (id)) engine::edits::setPan (*v, pan); }
        void setMuted (uint64_t id, bool on) override       { if (auto* t = track (id)) engine::edits::setMuted (*t, on); }
        void setSoloed (uint64_t id, bool on) override      { if (auto* t = track (id)) engine::edits::setSoloed (*t, on); }

        uint64_t insertMidiClip (uint64_t id, const juce::String& name, double start, double end) override
        {
            if (auto* at = audioTrack (id))
                if (auto c = engine::edits::insertMIDIClip (*at, name, { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) }))
                    return c->itemID.getRawID();

            return 0;
        }

        void replaceNotes (uint64_t id, const std::vector<engine::song::NewNote>& notes) override
        {
            if (auto* c = dynamic_cast<te::MidiClip*> (clip (id)))
                engine::edits::replaceNotes (*c, notes, false);
        }

        uint64_t addAudioClip (uint64_t id, const juce::String& name, const juce::File& file,
                               double start, double end, double sourceStart, double speed, bool stretch) override
        {
            if (auto* at = audioTrack (id))
                if (auto c = tracktionWay::addAudioClip (*at, name, file, start, end, sourceStart, speed, stretch))
                    return c->itemID.getRawID();

            return 0;
        }

        uint64_t addWarpedAudioClip (uint64_t id, const juce::String& name, const juce::File& file,
                                     const std::vector<std::pair<double, double>>& points) override
        {
            if (auto* at = audioTrack (id))
                if (auto c = tracktionWay::addWarpedAudioClip (*at, name, file, points))
                    return c->itemID.getRawID();

            return 0;
        }

        void setClipMuted (uint64_t id, bool on) override       { if (auto* c = clip (id)) engine::edits::setClipMuted (*c, on); }
        void setClipGain (uint64_t id, float db) override       { if (auto* c = clip (id)) engine::edits::setClipGain (*c, db); }

        void setFadeIn (uint64_t id, double s) override
        {
            if (auto* c = dynamic_cast<te::AudioClipBase*> (clip (id)))
                engine::edits::setFadeIn (*c, te::TimeDuration::fromSeconds (s));
        }

        void setFadeOut (uint64_t id, double s) override
        {
            if (auto* c = dynamic_cast<te::AudioClipBase*> (clip (id)))
                engine::edits::setFadeOut (*c, te::TimeDuration::fromSeconds (s));
        }

        void setPitchChange (uint64_t id, float semitones) override
        {
            if (auto* c = dynamic_cast<te::AudioClipBase*> (clip (id)))
                engine::edits::setPitchChange (*c, semitones);
        }

        void finish (const std::set<uint64_t>& midiTracks, const juce::Array<juce::File>& audioFiles, Summary& summary) override
        {
            // (in the order of their ids: a set of Tracktion's tracks went in the order they were in memory)
            std::vector<te::AudioTrack*> tracks;
            for (auto id : midiTracks)
                if (auto* at = audioTrack (id))
                    tracks.push_back (at);

            tracktionWay::finish (edit, tracks, audioFiles, summary);
        }

        std::shared_ptr<const engine::AudioFileInfo> infoOf (const juce::File& f) const override  { return engine::FileInfo::of (edit.engine, f); }

    private:
        te::Edit& edit;
    };

    //==============================================================================
    /** Imports a session into two copies of one new project, Tracktion's way into one and by id
        (as the app does) into the other, and says whether the songs and the summaries came out
        the same; `detail` says what was made, or where they first differ (and the songs are
        written beside the projects). */
    inline bool importedByIdAsTracktion (te::Engine& engine, const juce::File& session, const juce::File& dir, juce::String& detail)
    {
        dir.deleteRecursively();
        auto fileA = Project::createProjectFolder (dir.getChildFile ("A"), "Imported");
        { Project p (engine, fileA); p.save (false); }
        const auto folderName = fileA.getParentDirectory().getFileName();
        fileA.getParentDirectory().copyDirectoryTo (dir.getChildFile ("B").getChildFile (folderName));
        auto fileB = dir.getChildFile ("B").getChildFile (folderName).getChildFile (fileA.getFileName());

        juce::String xml[2], summary[2];

        for (int way = 0; way < 2; ++way)
        {
            auto file = way == 0 ? fileA : fileB;
            auto importer = SessionImport::open (session);

            if (importer == nullptr || importer->getError().isNotEmpty()
                 || ! importer->extractAudio (file.getParentDirectory().getChildFile ("Samples/Imported")))
            {
                detail = "couldn't open or copy " + session.getFileName();
                return false;
            }

            Project p (engine, file);
            Summary s;

            if (way == 0)
            {
                TracktionBuilder b (p.getEdit());
                s = importer->build (b);
            }
            else
            {
                elsewhere::engine::EditSelection selection (p.getEdit());
                elsewhere::engine::OpenSong song (p.getEdit(), selection);
                s = importer->build (song);
            }

            auto copy = p.getEdit().state.createCopy();
            copy.removeProperty ("lastSignificantChange", nullptr);

            // A tempo change on Tracktion's edit wrote the transport's place and loop where they
            // already were, at the start
            if (auto transport = copy.getChildWithName ("TRANSPORT"); transport.isValid())
                for (auto name : { "start", "loopPoint1", "loopPoint2" })
                    if (transport.hasProperty (name) && (double) transport[name] == 0.0)
                        transport.removeProperty (name, nullptr);
            xml[way] = copy.toXmlString().replace (p.getFolder().getFullPathName(), "<project>");
            summary[way] = s.describe();
        }

        int tracks = 0, clips = 0;
        for (auto at = xml[1].indexOf ("<TRACK "); at >= 0; at = xml[1].indexOf (at + 1, "<TRACK "))   ++tracks;
        for (auto at = xml[1].indexOf ("CLIP "); at >= 0; at = xml[1].indexOf (at + 1, "CLIP "))      ++clips;
        detail = juce::String (tracks) + " tracks, " + juce::String (clips) + " clips";

        if (xml[0] != xml[1])
        {
            int at = 0;
            while (at < xml[0].length() && at < xml[1].length() && xml[0][at] == xml[1][at])
                ++at;

            detail << "; the songs differ from: " << xml[1].substring (std::max (0, at - 120), at + 80).replace ("\n", " ");
            dir.getChildFile ("tracktion's way.xml").replaceWithText (xml[0]);
            dir.getChildFile ("by id.xml").replaceWithText (xml[1]);
            return false;
        }

        if (summary[0] != summary[1])
        {
            detail << "; the summaries differ: " << summary[0] << " vs " << summary[1];
            return false;
        }

        return true;
    }
}
