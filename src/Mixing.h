// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/adapters/EditSongWriter.h"

namespace elsewhere
{
//==============================================================================
/**
    Return tracks, sends and group tracks.

    A return track is an audio track carrying an AuxReturnPlugin for one bus, tagged with
    the `elsewhereReturnBus` property. Every other track gets a post-fader AuxSendPlugin for
    each bus, starting silent, and the mixer shows those sends as knobs (A, B, ...).
*/
namespace Mixing
{
    inline const juce::Identifier returnBusProp { "elsewhereReturnBus" };

    inline int getReturnBus (const te::Track& t)
    {
        return t.state.hasProperty (returnBusProp) ? (int) t.state[returnBusProp] : -1;
    }

    inline bool isReturnTrack (const te::Track& t)      { return getReturnBus (t) >= 0; }

    inline juce::String busLetter (int bus)             { return juce::String::charToString ((juce::juce_wchar) ('A' + bus)); }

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
        if (isReturnTrack (t) || t.isMasterTrack() || ! (t.isAudioTrack() || t.isFolderTrack()))
            return;

        // Tracks inside a group send via the group
        if (t.isPartOfSubmix())
            return;

        for (auto bus : getReturnBuses (t.edit))
        {
            if (findSend (t, bus) != nullptr)
                continue;

            if (auto p = t.edit.getPluginCache().createNewPlugin (te::AuxSendPlugin::xmlTypeName, {}))
            {
                if (auto send = dynamic_cast<te::AuxSendPlugin*> (p.get()))
                {
                    send->busNumber = bus;
                    send->setGainDb (-100.0f);
                }

                // After the fader (post-fader send), before the meter
                int index = t.pluginList.size();

                for (int i = 0; i < t.pluginList.size(); ++i)
                    if (dynamic_cast<te::LevelMeterPlugin*> (t.pluginList[i]) != nullptr)
                        index = i;

                t.pluginList.insertPlugin (p, index, nullptr);
            }
        }
    }

    inline void ensureSendsOnAllTracks (te::Edit& edit)
    {
        for (auto t : te::getAllTracks (edit))
            ensureSends (*t);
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
        auto track = edit.insertNewAudioTrack (te::TrackInsertPoint (nullptr, te::getAllTracks (edit).getLast()), nullptr);

        if (track == nullptr)
            return nullptr;

        bool isReverb = bus % 2 == 0;
        auto name = busLetter (bus) + " " + (isReverb ? "Reverb" : "Delay");
        track->state.setProperty (returnBusProp, bus, nullptr);
        track->setName (name);
        track->setColour (juce::Colour (0xff8b8e94));
        edit.setAuxBusName (bus, name);

        if (auto ret = edit.getPluginCache().createNewPlugin (te::AuxReturnPlugin::xmlTypeName, {}))
        {
            if (auto r = dynamic_cast<te::AuxReturnPlugin*> (ret.get()))
                r->busNumber = bus;

            track->pluginList.insertPlugin (ret, 0, nullptr);
        }

        // Elsewhere's Reverb or Tape Echo, fully wet as a return should be
        if (auto fx = edit.getPluginCache().createNewPlugin (isReverb ? "elsewhereReverb" : "elsewhereEcho", {}))
        {
            track->pluginList.insertPlugin (fx, 1, nullptr);

            for (auto param : fx->getAutomatableParameters())
            {
                if (param->paramID == "mix" || param->paramID == "echo")
                    param->setParameter (param->getValueRange().getEnd(), juce::sendNotification);
                else if (param->paramID == "dry")
                    param->setParameter (param->getValueRange().getStart(), juce::sendNotification);
            }
        }

        ensureSendsOnAllTracks (edit);
        return track.get();
    }

    //==============================================================================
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

        auto folder = edit.insertNewFolderTrack (te::TrackInsertPoint (first->getParentTrack(), preceding), nullptr, true);

        if (folder == nullptr)
            return nullptr;

        folder->setName ("Group");
        folder->setColour (first->getColour());

        te::Track* last = nullptr;

        for (auto t : tracks)
        {
            engine::edits::moveTrack (*t, folder.get(), last);
            last = t;

            // Children send through the group now
            for (auto p : t->pluginList.getPlugins())
                if (dynamic_cast<te::AuxSendPlugin*> (p) != nullptr)
                    p->deleteFromParent();
        }

        ensureSends (*folder);
        return folder.get();
    }

    /** Moves a group's tracks back out and deletes the group. */
    inline void ungroup (te::Edit& edit, te::FolderTrack& folder)
    {
        auto children = folder.getAllSubTracks (false);
        te::Track* preceding = &folder;

        for (auto t : children)
        {
            engine::edits::moveTrack (*t, folder.getParentTrack(), preceding);
            preceding = t;
            ensureSends (*t);
        }

        edit.deleteTrack (&folder);
    }

    //==============================================================================
    /** Where dragged tracks land: just before or after another track (alongside it, so in its
        group if it has one), or into a group, after the tracks already in it. */
    using TrackDrop = engine::song::Drop;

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
            if (t.isPartOfSubmix())
            {
                if (! wasGrouped)
                    for (auto p : t.pluginList.getPlugins())
                        if (dynamic_cast<te::AuxSendPlugin*> (p) != nullptr)
                            p->deleteFromParent();
            }
            else
            {
                ensureSends (t);
            }
        });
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
        auto vol = findVolume (t);
        if (vol == nullptr || isPreFader (t, send) == pre)
            return;

        te::Plugin::Ptr keep (&send);
        t.edit.getUndoManager().beginNewTransaction (pre ? "Pre-fader send" : "Post-fader send");
        send.removeFromParent();

        int index = t.pluginList.indexOf (vol);
        if (! pre)
        {
            // Straight after the fader (before the meter), like the sends ensureSends adds
            index = t.pluginList.size();
            for (int i = 0; i < t.pluginList.size(); ++i)
                if (dynamic_cast<te::LevelMeterPlugin*> (t.pluginList[i]) != nullptr)
                    index = i;
        }

        t.pluginList.insertPlugin (keep, index, nullptr);
    }

    inline te::VolumeAndPanPlugin* findVolume (te::Track& t)
    {
        if (auto at = dynamic_cast<te::AudioTrack*> (&t))
            return at->getVolumePlugin();

        if (auto ft = dynamic_cast<te::FolderTrack*> (&t))
            return ft->getVolumePlugin();

        return nullptr;
    }
}

} // namespace elsewhere
