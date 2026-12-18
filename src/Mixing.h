// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/SongState.h"
#include "engine/adapters/OpenSong.h"
#include "engine/adapters/SongControl.h"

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

    inline bool isReturnTrack (const te::Track& t)      { return engine::returnBusOf (t) >= 0; }

    inline juce::String busLetter (int bus)             { return juce::String::charToString ((juce::juce_wchar) ('A' + bus)); }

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


    /** The buses that have a return track, in order. */
    inline std::vector<int> returnBuses (const engine::OpenSong& song)
    {
        std::vector<int> buses;

        for (auto* t : song.tracks())
            if (const auto bus = engine::song::returnBus (*t); bus >= 0 && std::find (buses.begin(), buses.end(), bus) == buses.end())
                buses.push_back (bus);

        std::sort (buses.begin(), buses.end());
        return buses;
    }

    /** Return track A, B, C... (the first bus free, up to eight) at the end of the tracks, with
        Elsewhere's Reverb (on A, C...) or Tape Echo (on B, D...) fully wet, and a silent send
        to it on every other track; part of the step under way. Its id, or 0. */
    inline uint64_t createReturnTrack (engine::OpenSong& song)
    {
        const auto buses = returnBuses (song);
        int bus = 0;

        while (std::find (buses.begin(), buses.end(), bus) != buses.end())
            ++bus;

        if (bus >= 8)
            return 0;

        // At the end of the track list (after the master, if there are no others)
        const auto tracks = song.tracks();
        const auto* last = tracks.empty() ? song.master() : tracks.back();
        const auto id = engine::edits::insertNewTrack (song, last != nullptr ? engine::OpenSong::idOf (*last) : 0);
        auto* made = song.track (id);

        if (made == nullptr)
            return 0;

        const bool isReverb = bus % 2 == 0;
        const auto name = busLetter (bus) + " " + (isReverb ? "Reverb" : "Delay");
        const auto path = made->path();

        song.change ({}, [&] (engine::song::Writer& w)
        {
            if (auto* n = w.root().at (path))
            {
                engine::song::setProperty (w, *n, returnBusProp.toString().toStdString(), std::to_string (bus), engine::song::Writer::Undo::no);
                engine::song::setName (w, *n, name.toStdString());
                engine::song::setColour (w, *n, 0xff8b8e94);
            }
        });

        engine::edits::setAuxBusName (song, bus, name);
        engine::edits::addDevice (song, id, "auxreturn", 0, [bus] (juce::ValueTree& v) { v.setProperty ("busNum", bus, nullptr); });

        // Fully wet, as a return should be
        if (const auto fx = engine::edits::addDevice (song, id, isReverb ? "elsewhereReverb" : "elsewhereEcho", 1))
            for (const auto* control : { "mix", "echo", "dry" })
                if (SongControl c (song.tracktionEdit(), fx, control); c.exists())
                    c.set (std::string_view (control) == "dry" ? c.valueRange().getStart() : c.valueRange().getEnd());

        song.change ({}, [] (engine::song::Writer& w) { engine::song::ensureSendsOnAllTracks (w); });
        return id;
    }

    //==============================================================================
    /** Where dragged tracks land: just before or after another track (alongside it, so in its
        group if it has one), or into a group, after the tracks already in it. */
    using TrackDrop = engine::song::Drop;

    //==============================================================================
    // The same, for the song's tracks by id (see engine::OpenSong)

    inline std::vector<const engine::Node*> nodesOf (const engine::OpenSong& song, const std::vector<uint64_t>& ids)
    {
        std::vector<const engine::Node*> nodes;

        for (auto id : ids)
            if (auto* n = song.track (id))
                nodes.push_back (n);

        return nodes;
    }

    inline std::vector<uint64_t> movableTracks (const engine::OpenSong& song, const std::vector<uint64_t>& ids)
    {
        std::vector<uint64_t> movable;

        for (auto* n : engine::song::movableTracks (song.root(), nodesOf (song, ids)))
            movable.push_back (engine::OpenSong::idOf (*n));

        return movable;
    }

    inline bool canMoveTracks (const engine::OpenSong& song, const std::vector<uint64_t>& ids, uint64_t target, TrackDrop where)
    {
        auto* t = song.track (target);
        return t != nullptr && engine::song::canMoveTracks (song.root(), nodesOf (song, ids), *t, where);
    }

    /** Moves tracks as one step that can be undone, named for the Undo menu, keeping their
        sends right: a track that joins a group sends through the group, and one that leaves a
        group gets its own sends back. */
    inline void moveTracks (engine::OpenSong& song, const std::vector<uint64_t>& ids, uint64_t target, TrackDrop where, const juce::String& undoName)
    {
        if (ids.empty() || song.track (target) == nullptr)
            return;

        song.newStep (undoName);
        engine::edits::moveTracks (song, ids, target, where, [&song] (uint64_t id, bool wasGrouped)
        {
            auto* n = song.track (id);

            if (n != nullptr && engine::song::Routing (song.root()).isPartOfSubmix (*n))
            {
                if (! wasGrouped)
                    engine::edits::removeSends (song, id);
            }
            else
            {
                engine::edits::ensureSends (song, id);
            }
        });
    }

    /** Wraps tracks (and groups; not returns or the master) in a new submix group where the
        first of them was, a step: named "Group", coloured as the first, its tracks in their
        order on screen, sending through it. Its id, or 0. */
    inline uint64_t groupTracks (engine::OpenSong& song, const std::vector<uint64_t>& ids)
    {
        // Every track in the song, in order on screen (the song's own tracks too)
        std::vector<const engine::Node*> all;
        for (auto& t : engine::song::tracksOf (song.root()))
            all.push_back (&t.node);

        auto indexOf = [&all] (const engine::Node* n) { return (int) (std::find (all.begin(), all.end(), n) - all.begin()); };

        std::vector<const engine::Node*> tracks;

        for (auto id : ids)
            if (auto* n = song.track (id); n != nullptr && (n->hasType ("TRACK") || n->hasType ("FOLDERTRACK")) && ! engine::song::isReturnTrack (*n)
                                             && std::find (tracks.begin(), tracks.end(), n) == tracks.end())
                tracks.push_back (n);

        if (tracks.empty())
            return 0;

        std::sort (tracks.begin(), tracks.end(), [&] (auto* a, auto* b) { return indexOf (a) < indexOf (b); });

        auto parentOf = [&song] (const engine::Node* n) -> const engine::Node*
        {
            auto* p = n->parent();
            return p != nullptr && p != &song.root() ? p : nullptr;
        };

        auto* first = tracks.front();
        const engine::Node* preceding = nullptr;

        for (int i = indexOf (first); --i >= 0;)
            if (parentOf (all[(size_t) i]) == parentOf (first))
            {
                preceding = all[(size_t) i];
                break;
            }

        const auto colour = engine::song::colourOf (*first);
        std::vector<uint64_t> ordered;
        for (auto* t : tracks)
            ordered.push_back (engine::OpenSong::idOf (*t));

        auto idOrNone = [] (const engine::Node* n) { return n != nullptr ? engine::OpenSong::idOf (*n) : (uint64_t) 0; };

        song.newStep ("Group tracks");
        const auto folder = engine::edits::insertNewFolder (song, idOrNone (parentOf (first)), idOrNone (preceding), true);

        if (auto* f = song.track (folder))
        {
            const auto path = f->path();

            song.change ({}, [&] (engine::song::Writer& w)
            {
                if (auto* n = w.root().at (path))
                {
                    engine::song::setName (w, *n, "Group");
                    engine::song::setColour (w, *n, colour);
                }
            });
        }
        else
        {
            return 0;
        }

        uint64_t last = 0;

        for (auto id : ordered)
        {
            engine::edits::moveTrack (song, id, folder, last);
            last = id;

            // Children send through the group now
            engine::edits::removeSends (song, id);
        }

        engine::edits::ensureSends (song, folder);
        return folder;
    }

    /** Moves a group's tracks back out after it, with their own sends, and deletes the group, a step. */
    inline void ungroup (engine::OpenSong& song, uint64_t groupId)
    {
        auto* g = song.track (groupId);

        if (g == nullptr || ! g->hasType ("FOLDERTRACK"))
            return;

        std::vector<uint64_t> children;
        for (auto& t : engine::song::tracksOf (*g))
            if (t.node.parent() == g)
                children.push_back (engine::OpenSong::idOf (t.node));

        auto* parent = g->parent();
        const auto outer = parent != nullptr && parent != &song.root() ? engine::OpenSong::idOf (*parent) : (uint64_t) 0;

        song.newStep ("Ungroup");
        auto preceding = groupId;

        for (auto id : children)
        {
            engine::edits::moveTrack (song, id, outer, preceding);
            preceding = id;
            engine::edits::ensureSends (song, id);
        }

        engine::edits::deleteTrack (song, groupId);
    }

    /** Deletes a track (and what's in it), a step. */
    inline void deleteTrack (engine::OpenSong& song, uint64_t trackId)
    {
        auto* n = song.track (trackId);

        if (n == nullptr || ! engine::song::canDelete (*n))
            return;

        if (auto* t = song.tracktionTrack (trackId))
        {
            song.newStep ("Delete track");
            engine::edits::deleteTrack (t);
        }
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
}

} // namespace elsewhere
