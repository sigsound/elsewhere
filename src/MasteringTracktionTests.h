// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Mastering.h"
#include "EngineHelpersTracktionTests.h"
#include "engine/adapters/DevicePluginTracktionTests.h"

namespace elsewhere
{
//==============================================================================
/**
    An album's songs added, moved, pointed elsewhere and spaced on Tracktion's tracks, as the
    app did them before it worked on the song by id: kept for the checks that compare against
    them, and that build albums with them.
*/
namespace Mastering
{
    inline bool isMastering (const te::Edit& edit)     { return (bool) edit.state.getProperty (masteringId, false); }

    inline juce::File folderOf (const te::Edit& edit)
    {
        return edit.editFileRetriever ? edit.editFileRetriever().getParentDirectory() : juce::File();
    }

    inline juce::String nameOf (const te::Edit& edit)
    {
        return edit.editFileRetriever ? edit.editFileRetriever().getFileNameWithoutExtension() : juce::String ("Album");
    }

    //==============================================================================
    // Songs in the album

    inline bool isSong (const te::Track& t)
    {
        return t.state.hasProperty (songPathId) || t.state.hasProperty (songFileId);
    }

    /** The songs, in album order. */
    inline juce::Array<te::AudioTrack*> getSongs (te::Edit& edit)
    {
        juce::Array<te::AudioTrack*> songs;

        for (auto t : te::getAudioTracks (edit))
            if (isSong (*t))
                songs.add (t);

        return songs;
    }

    inline SongRef refOf (const te::Track& t)      { return { t.state[songPathId].toString(), t.state[songFileId].toString() }; }

    inline juce::File songFileOf (te::Track& t)    { return resolve (refOf (t), folderOf (t.edit)); }

    inline juce::String songNameOf (te::Track& t)
    {
        auto name = t.getName().trim();
        return name.isNotEmpty() ? name : songFileOf (t).getFileNameWithoutExtension();
    }

    inline te::WaveAudioClip* clipOf (te::AudioTrack& t)
    {
        for (auto c : t.getClips())
            if (auto w = dynamic_cast<te::WaveAudioClip*> (c))
                return w;

        return nullptr;
    }

    inline double gapOf (const te::Track& t)       { return (double) t.state.getProperty (gapId, defaultGap); }

    /** The song's length on the timeline: its clip, or its last render before there's a clip. */
    inline double lengthOf (te::AudioTrack& t)
    {
        if (auto c = clipOf (t))
            return c->getPosition().getLength().inSeconds();

        return (double) t.state.getProperty (lengthId, 0.0);
    }

    inline std::optional<double> getProperty (const te::Track& t, const juce::Identifier& id)
    {
        if (! t.state.hasProperty (id))
            return std::nullopt;

        return (double) t.state[id];
    }

    inline double targetOf (const te::Edit& edit)   { return (double) edit.state.getProperty (targetId, defaultTarget); }

    /** The song's own mastering chain, and the album's (the master track's). */
    inline MasterDevice* chainOf (te::Track& t)
    {
        for (auto p : t.pluginList)
            if (auto m = deviceOf<MasterDevice> (p))
                return m;

        return nullptr;
    }

    inline MasterDevice* albumChainOf (te::Edit& edit)
    {
        for (auto p : edit.getMasterPluginList())
            if (auto m = deviceOf<MasterDevice> (p))
                return m;

        return nullptr;
    }

    /** Puts every song's clip where the order and the gaps say. */
    inline void arrange (te::Edit& edit)
    {
        auto songs = getSongs (edit);
        std::vector<Slot> slots;

        for (auto t : songs)
            slots.push_back ({ gapOf (*t), lengthOf (*t) });

        auto starts = layout (slots);

        for (int i = 0; i < songs.size(); ++i)
            if (auto c = clipOf (*songs[i]))
                if (std::abs (c->getPosition().getStart().inSeconds() - starts[(size_t) i]) > 1.0e-6)
                    engine::edits::setClipStart (*c, te::TimePosition::fromSeconds (starts[(size_t) i]), false, true);
    }

    inline te::TimeRange rangeOf (te::AudioTrack& t)
    {
        if (auto c = clipOf (t))
            return c->getEditTimeRange();

        return {};
    }

    /** A time on the timeline, in seconds, as a render's asked for it. */
    inline std::pair<double, double> secondsOf (te::TimeRange r)
    {
        return { r.getStart().inSeconds(), r.getEnd().inSeconds() };
    }

    /** The end of the last song to finish. */
    inline te::TimePosition albumEnd (te::Edit& edit)
    {
        te::TimePosition end;

        for (auto t : getSongs (edit))
            end = std::max (end, rangeOf (*t).getEnd());

        return end;
    }

    inline Export::Plan planExport (te::Edit& edit, const Export::Settings& s, const juce::File& folder,
                                    bool eachSong, bool wholeAlbum)
    {
        Export::Plan p;
        p.folder = folder;
        auto ext = Export::extensionFor (s.format);

        if (s.reserveRights)
            p.notice = RightsNotice::Notice { edit.getEditMetadata().artist };

        auto add = [&] (engine::RenderPlan::Spec spec, const juce::String& what)
        {
            juce::String problem;

            if (auto job = engine::RenderPlanning::plan (edit, spec, problem); ! job.has_value())
                p.problems.add (what + ": " + problem);
            else
            {
                job->job.name = what.toStdString();
                p.jobs.push_back (std::move (*job));
            }
        };

        juce::Array<te::AudioTrack*> songs;
        juce::StringArray names;

        for (auto t : getSongs (edit))
        {
            if (clipOf (*t) == nullptr)
            {
                p.problems.add (songNameOf (*t) + ": not rendered yet");
                continue;
            }

            songs.add (t);
            names.add (songNameOf (*t));
        }

        if (eachSong)
        {
            auto files = songFileNames (names, ext);

            for (int i = 0; i < songs.size(); ++i)
            {
                auto spec = Export::renderSpecFor (s);
                spec.tracks = { engine::RenderPlanning::idOf (songs[i]->itemID) };
                spec.time = secondsOf (rangeOf (*songs[i]));
                spec.includeTails = false;      // the song ends where its clip (and fade) does
                spec.useMasterPlugins = true;
                spec.destination = folder.getChildFile (files[i]).getFullPathName().toStdString();
                add (spec, names[i]);
                ++p.numStems;
            }
        }

        if (wholeAlbum && ! songs.isEmpty())
        {
            auto spec = Export::renderSpecFor (s);
            spec.time = std::pair { 0.0, albumEnd (edit).inSeconds() };
            spec.useMasterPlugins = true;

            for (auto t : te::getAudioTracks (edit))
                if (! isSong (*t))
                    spec.mutedTracks.push_back (engine::RenderPlanning::idOf (t->itemID));

            spec.destination = folder.getChildFile (albumFileName (nameOf (edit), ext)).getFullPathName().toStdString();
            p.mixFile = juce::File (spec.destination);
            add (spec, "Full album");
        }

        return p;
    }

    /** Puts a finished render on the song's track, as Tracktion's way did. */
    inline void applyRender (te::AudioTrack& t, const juce::File& render, juce::int64 renderedFrom, double seconds)
    {
        auto length = te::TimeDuration::fromSeconds (seconds);

        if (auto clip = clipOf (t))
        {
            clip->getSourceFileReference().setToFile (render, te::SourceFileReference::PathStyle::alwaysRelative, false);
            engine::edits::setClipOffset (*clip, {});
            engine::edits::setClipLength (*clip, length, true);
        }
        else if (auto c = engine::edits::insertWaveClip (t, songNameOf (t), render, { { te::TimePosition(), length }, {} }))
        {
            engine::edits::setAutoTempo (*c, false);    // a song's mix plays as it was rendered
            engine::edits::setFadeIn (*c, te::TimeDuration());
            engine::edits::setFadeOut (*c, te::TimeDuration());
        }

        engine::edits::setProperty (t.edit, t.state, renderedFromId, renderedFrom, true);
        engine::edits::setProperty (t.edit, t.state, lengthId, seconds, true);
        engine::edits::removeProperty (t.edit, t.state, masterLufsId, true);    // measured from the old one
        engine::edits::removeProperty (t.edit, t.state, masterPeakId, true);
        arrange (t.edit);
    }

    inline void setTarget (te::Edit& edit, double lufs)
    {
        engine::edits::setProperty (edit, edit.state, targetId, juce::jlimit (-24.0, -6.0, lufs), true);
    }

    /** Moves a song to a place in the order (0 = first). The album's lead-in (the first song's gap)
        stays at the start. */
    inline void moveSong (te::Edit& edit, te::AudioTrack& song, int newIndex)
    {
        auto songs = getSongs (edit);
        auto from = songs.indexOf (&song);
        newIndex = juce::jlimit (0, juce::jmax (0, songs.size() - 1), newIndex);

        if (from < 0 || from == newIndex)
            return;

        auto* oldFirst = songs.getFirst();
        songs.remove (from);
        te::Track* preceding = newIndex > 0 ? songs[newIndex - 1] : nullptr;

        // First: after whatever comes before the songs (nothing, normally)
        if (preceding == nullptr)
        {
            auto all = te::getTopLevelTracks (edit);

            for (int j = all.indexOf (songs.getFirst()); --j >= 0;)
                if (dynamic_cast<te::AudioTrack*> (all[j]) != nullptr || dynamic_cast<te::FolderTrack*> (all[j]) != nullptr)
                {
                    preceding = all[j];
                    break;
                }
        }

        engine::edits::moveTrack (song, nullptr, preceding);

        if (auto* newFirst = getSongs (edit).getFirst(); newFirst != oldFirst)
        {
            auto& um = edit.getUndoManager();
            auto leadIn = gapOf (*oldFirst);
            engine::edits::setProperty (oldFirst->edit, oldFirst->state, gapId, gapOf (*newFirst), true);
            engine::edits::setProperty (newFirst->edit, newFirst->state, gapId, leadIn, true);
        }

        arrange (edit);
    }

    /** Adds a song at the end (or at `index`), with its own mastering chain. The clip comes when
        the song has been rendered. */
    inline te::AudioTrack* addSong (te::Edit& edit, const juce::File& song, int index = -1)
    {
        auto songs = getSongs (edit);
        te::Track* preceding = songs.isEmpty() ? nullptr : songs.getLast();

        if (preceding == nullptr)
            for (auto t : te::getTopLevelTracks (edit))
                if (dynamic_cast<te::AudioTrack*> (t) != nullptr || dynamic_cast<te::FolderTrack*> (t) != nullptr)
                    preceding = t;

        auto track = engine::edits::insertNewAudioTrack (edit, nullptr, preceding);

        if (track == nullptr)
            return nullptr;

        auto ref = makeRef (song, folderOf (edit));
        auto& um = edit.getUndoManager();
        engine::edits::setName (*track, song.getFileNameWithoutExtension());
        engine::edits::setColour (*track, EngineHelpers::trackColourFor (songs.size()));
        engine::edits::setProperty (track->edit, track->state, songPathId, ref.relative, true);
        engine::edits::setProperty (track->edit, track->state, songFileId, ref.absolute, true);
        engine::edits::setProperty (track->edit, track->state, gapId, songs.isEmpty() ? 0.0 : defaultGap, true);

        if (auto* chain = engine::edits::addDevice (track->pluginList, MasterDevice::xmlTypeName, 0))
        {
            if (auto m = deviceOf<MasterDevice> (chain))
                SongControl (m->target.param()).set ((float) juce::jlimit (-20.0, -6.0, targetOf (edit)));
        }

        if (index >= 0 && index < songs.size())
            moveSong (edit, *track, index);

        return track.get();
    }

    /** Points a song at its project somewhere else (after it moved). */
    inline void relink (te::Track& t, const juce::File& song)
    {
        auto ref = makeRef (song, folderOf (t.edit));
        auto& um = t.edit.getUndoManager();
        engine::edits::setProperty (t.edit, t.state, songPathId, ref.relative, true);
        engine::edits::setProperty (t.edit, t.state, songFileId, ref.absolute, true);
        engine::edits::removeProperty (t.edit, t.state, renderedFromId, true);   // render it again from there
    }

    inline void setGap (te::AudioTrack& song, double seconds)
    {
        engine::edits::setProperty (song.edit, song.state, gapId, juce::jlimit (-30.0, 120.0, seconds), true);
        arrange (song.edit);
    }

}
}
