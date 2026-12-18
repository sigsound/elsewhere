// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Mixing.h"
#include "engine/adapters/SongState.h"

namespace elsewhere
{
//==============================================================================
/**
    Where audio goes beyond the plain track-to-main path: tracks playing into a bus, tracks
    with no output (a kick that only keys a compressor) and sidechains, where a device hears
    another track to decide what to do.

    The engine builds one audio graph, so a route that would loop back on itself (a track
    keying a compressor on a track it plays into, say) is never offered. dependsOn() is the
    check, following every way one track's audio reaches another: outputs, groups, sends to
    returns and sidechains.
*/
namespace Routing
{
    inline const juce::Identifier busProp { "elsewhereBus" };

    /** Whether any track plays straight into this one (its output set to it): a bus. */
    inline bool isFed (const engine::Node& root, const engine::Node& track)
    {
        const engine::song::Routing routing (root);

        for (auto& t : engine::song::tracksOf (root))
            if (&t.node != &track && t.node.hasType ("TRACK") && routing.destination (t.node) == &track)
                return true;

        return false;
    }

    /** A new, empty track to gather others, part of the step under way: "Bus", "Bus 2"...
        after the last top-level track that isn't a return, grey, marked a bus, with a send
        for each return. Its id, or 0. */
    inline uint64_t createBus (engine::OpenSong& song)
    {
        juce::StringArray names;
        const engine::Node* preceding = nullptr;

        for (auto& t : engine::song::tracksOf (song.root()))
        {
            names.add (juce::String::fromUTF8 (std::string (t.name()).c_str()));

            if ((t.node.hasType ("TRACK") || t.node.hasType ("FOLDERTRACK")) && t.node.parent() == &song.root()
                 && ! engine::song::isReturnTrack (t.node))
                preceding = &t.node;
        }

        auto name = juce::String ("Bus");
        for (int i = 2; names.contains (name); ++i)
            name = "Bus " + juce::String (i);

        const auto id = engine::edits::insertNewTrack (song, preceding != nullptr ? engine::OpenSong::idOf (*preceding) : 0);
        auto* made = song.track (id);

        if (made == nullptr)
            return 0;

        const auto path = made->path();

        song.change ({}, [&] (engine::song::Writer& w)
        {
            if (auto* n = w.root().at (path))
            {
                engine::song::setName (w, *n, name.toStdString());
                engine::song::setColour (w, *n, 0xff9a9da3);
                engine::song::setProperty (w, *n, busProp.toString().toStdString(), "1", engine::song::Writer::Undo::no);
            }
        });

        engine::edits::ensureSends (song, id);
        return id;
    }
}

} // namespace elsewhere
