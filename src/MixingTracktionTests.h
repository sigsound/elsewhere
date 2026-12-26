// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "engine/adapters/EditSongWriterTracktionTests.h"
#include "Mixing.h"

namespace elsewhere
{
//==============================================================================
/**
    Return tracks, solo and meters on Tracktion's tracks, as the app did them before it worked
    on the song by id: kept for the checks that compare against them, and that build songs
    with them.
*/
namespace Mixing
{
    inline bool isReturnTrack (const te::Track& t)      { return engine::returnBusOf (t) >= 0; }

    inline te::AuxSendPlugin* findSend (te::Track& t, int bus)
    {
        for (auto p : t.pluginList)
            if (auto s = dynamic_cast<te::AuxSendPlugin*> (p))
                if (s->getBusNumber() == bus)
                    return s;

        return nullptr;
    }

    /** Makes sure the track has a (silent, post-fader) send for every return bus. */
    inline void ensureSends (te::Track& t)
    {
        engine::edits::ensureSends (t);
    }

    inline void ensureSendsOnAllTracks (te::Edit& edit)
    {
        engine::edits::ensureSendsOnAllTracks (edit);
    }

    /** Every send on a track, in bus order. */
    inline juce::Array<te::AuxSendPlugin*> getSends (te::Track& t)
    {
        juce::Array<te::AuxSendPlugin*> sends;
        for (auto p : t.pluginList)
            if (auto s = dynamic_cast<te::AuxSendPlugin*> (p))
                sends.add (s);
        std::sort (sends.begin(), sends.end(), [] (auto* a, auto* b) { return a->getBusNumber() < b->getBusNumber(); });
        return sends;
    }

    inline te::VolumeAndPanPlugin* findVolume (te::Track& t);

    /** A pre-fader send sits before the track's fader, so the fader doesn't change how much is sent. */
    inline bool isPreFader (te::Track& t, te::AuxSendPlugin& send)
    {
        auto vol = findVolume (t);
        return vol != nullptr && t.pluginList.indexOf (&send) < t.pluginList.indexOf (vol);
    }

    inline void setPreFader (te::Track& t, te::AuxSendPlugin& send, bool pre)
    {
        if (findVolume (t) == nullptr || isPreFader (t, send) == pre)
            return;

        t.edit.getUndoManager().beginNewTransaction (pre ? "Pre-fader send" : "Post-fader send");
        engine::edits::setPreFader (t, send, pre);
    }

    inline te::VolumeAndPanPlugin* findVolume (te::Track& t)
    {
        if (auto at = dynamic_cast<te::AudioTrack*> (&t))
            return at->getVolumePlugin();

        if (auto ft = dynamic_cast<te::FolderTrack*> (&t))
            return ft->getVolumePlugin();

        return nullptr;
    }
    inline int getReturnBus (const te::Track& t)
    {
        return engine::returnBusOf (t);
    }

    inline juce::Array<te::AudioTrack*> getReturnTracks (te::Edit& edit)
    {
        juce::Array<te::AudioTrack*> result;

        for (auto t : te::getAudioTracks (edit))
            if (isReturnTrack (*t))
                result.add (t);

        return result;
    }

    inline juce::Array<int> getReturnBuses (te::Edit& edit)
    {
        juce::Array<int> buses;

        for (auto t : getReturnTracks (edit))
            buses.addIfNotAlreadyThere (getReturnBus (*t));

        buses.sort();
        return buses;
    }

    /** A click on a track's solo button. Solos add up, so soloing a
        guitar and then its return plays both. Cmd-click solos just this track (or, when it's
        already the only one, un-solos it). */
    inline void clickSolo (te::Track& track)
    {
        engine::edits::clickSolo (track, juce::ModifierKeys::currentModifiers.isCommandDown());
    }

    inline te::LevelMeterPlugin* findMeter (te::Track& t)
    {
        for (auto p : t.pluginList)
            if (auto m = dynamic_cast<te::LevelMeterPlugin*> (p))
                return m;

        return nullptr;
    }

    /** Creates return track A, B, C... with a reverb or delay already loaded. */
    inline te::AudioTrack* createReturnTrack (te::Edit& edit)
    {
        auto buses = getReturnBuses (edit);
        int bus = 0;
        while (buses.contains (bus))
            ++bus;

        if (bus >= 8)
            return nullptr;

        // Returns live at the end of the track list
        auto track = engine::edits::insertNewAudioTrack (edit, nullptr, te::getAllTracks (edit).getLast());

        if (track == nullptr)
            return nullptr;

        bool isReverb = bus % 2 == 0;
        auto name = busLetter (bus) + " " + (isReverb ? "Reverb" : "Delay");
        engine::edits::setProperty (track->edit, track->state, returnBusProp, bus, false);
        engine::edits::setName (*track, name);
        engine::edits::setColour (*track, juce::Colour (0xff8b8e94));
        edit.setAuxBusName (bus, name);

        engine::edits::addDevice (track->pluginList, te::AuxReturnPlugin::xmlTypeName, 0, nullptr,
                                  [bus] (juce::ValueTree& v) { v.setProperty (te::IDs::busNum, bus, nullptr); });

        // Elsewhere's Reverb or Tape Echo, fully wet as a return should be
        if (auto* fx = engine::edits::addDevice (track->pluginList, isReverb ? "elsewhereReverb" : "elsewhereEcho", 1))
        {

            for (auto param : fx->getAutomatableParameters())
            {
                if (param->paramID == "mix" || param->paramID == "echo")
                    SongControl (*param).set (param->getValueRange().getEnd());
                else if (param->paramID == "dry")
                    SongControl (*param).set (param->getValueRange().getStart());
            }
        }

        ensureSendsOnAllTracks (edit);
        return track.get();
    }
    /** Wraps the given tracks in a new submix group track, inserted where the first one was. */
    inline te::FolderTrack* groupTracks (te::Edit& edit, juce::Array<te::Track*> tracks)
    {
        tracks.removeIf ([] (te::Track* t) { return t->isMasterTrack() || isReturnTrack (*t) || ! (t->isAudioTrack() || t->isFolderTrack()); });

        if (tracks.isEmpty())
            return nullptr;

        // Keep the on-screen order
        auto all = te::getAllTracks (edit);
        std::sort (tracks.begin(), tracks.end(), [&all] (auto* a, auto* b) { return all.indexOf (a) < all.indexOf (b); });

        auto first = tracks.getFirst();
        auto allIndex = all.indexOf (first);
        te::Track* preceding = nullptr;

        for (int i = allIndex; --i >= 0;)
            if (all[i]->getParentTrack() == first->getParentTrack())
            {
                preceding = all[i];
                break;
            }

        auto folder = engine::edits::insertNewFolderTrack (edit, first->getParentTrack(), preceding, true);

        if (folder == nullptr)
            return nullptr;

        engine::edits::setName (*folder, "Group");
        engine::edits::setColour (*folder, first->getColour());

        te::Track* last = nullptr;

        for (auto t : tracks)
        {
            engine::edits::moveTrack (*t, folder.get(), last);
            last = t;

            // Children send through the group now
            engine::edits::removeSends (*t);
        }

        ensureSends (*folder);
        return folder.get();
    }

    /** Moves a group's tracks back out and deletes the group. */
    inline void ungroup (te::Edit&, te::FolderTrack& folder)
    {
        auto children = folder.getAllSubTracks (false);
        te::Track* preceding = &folder;

        for (auto t : children)
        {
            engine::edits::moveTrack (*t, folder.getParentTrack(), preceding);
            preceding = t;
            ensureSends (*t);
        }

        engine::edits::deleteTrack (&folder);
    }

    /** The tracks of a drag that can move: tracks and groups, not returns or the master, and not a
        track whose group is moving too (it goes with its group). In on-screen order. */
    inline juce::Array<te::Track*> movableTracks (te::Edit& edit, juce::Array<te::Track*> tracks)
    {
        return engine::edits::movableTracks (edit, tracks);
    }

    /** Can these tracks go there? Not onto or into themselves, and not among the returns (just
        before the first return is fine: that's the end of the other tracks). */
    inline bool canMoveTracks (te::Edit& edit, const juce::Array<te::Track*>& tracks, te::Track& target, TrackDrop where)
    {
        return engine::edits::canMoveTracks (edit, tracks, target, where);
    }

    /** Moves tracks (keeping their order) and keeps their sends right: a track that joins a group
        sends through the group, and one that leaves a group gets its own sends back. */
    inline void moveTracks (te::Edit& edit, const juce::Array<te::Track*>& tracks, te::Track& target, TrackDrop where)
    {
        engine::edits::moveTracks (edit, tracks, target, where, [] (te::Track& t, bool wasGrouped)
        {
            if (engine::isPartOfSubmix (t))
            {
                if (! wasGrouped)
                    engine::edits::removeSends (t);
            }
            else
            {
                ensureSends (t);
            }
        });
    }

    /** Tracks by id as Tracktion's. */
    inline juce::Array<te::Track*> tracktionTracksOf (engine::OpenSong& song, const std::vector<uint64_t>& ids)
    {
        juce::Array<te::Track*> tracks;

        for (auto id : ids)
            if (auto* t = song.tracktionTrack (id))
                tracks.add (t);

        return tracks;
    }
}

} // namespace elsewhere
