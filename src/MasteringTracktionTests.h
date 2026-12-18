// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Mastering.h"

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
