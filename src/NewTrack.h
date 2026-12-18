// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/SongInputs.h"

namespace elsewhere
{

/** A new track from the New Track commands, by the open song's ids. */
namespace NewTrack
{
    /** The last top-level track or group that isn't a return, or 0. */
    inline uint64_t lastTopLevel (engine::OpenSong& song)
    {
        uint64_t last = 0;

        for (auto* t : song.tracks())
            if (t->parent() == &song.root() && ! engine::song::isReturnTrack (*t))
                last = engine::OpenSong::idOf (*t);

        return last;
    }

    /** A new MIDI track (with the built-in instrument) or audio track (with the next free
        mono input), as a step: after the focused track (or the last, if that's the master
        or a return), named and coloured by where it is among the tracks that play clips,
        with a slot for each scene and a send for each return. Focused and selected; its id,
        or 0. */
    inline uint64_t add (EditViewState& view, bool withInstrument)
    {
        auto& song = view.song();
        song.newStep (withInstrument ? "New MIDI Track" : "New Audio Track");

        auto preceding = view.focusedTrackId();

        if (auto* p = song.track (preceding); p == nullptr || engine::OpenSong::isMaster (*p) || engine::song::isReturnTrack (*p))
            preceding = lastTopLevel (song);

        const auto id = engine::edits::insertNewTrack (song, preceding);
        auto* made = song.track (id);

        if (made == nullptr)
            return 0;

        int index = 0;

        for (auto* t : song.tracks())
        {
            if (t == made)
                break;

            if (t->hasType ("TRACK"))
                ++index;
        }

        const auto name = (withInstrument ? "MIDI " : "Audio ") + juce::String (index + 1);
        const auto path = made->path();

        song.change ({}, [&] (engine::song::Writer& w)
        {
            if (auto* n = w.root().at (path))
            {
                engine::song::setColour (w, *n, EngineHelpers::trackColourFor (index).getARGB());
                engine::song::setName (w, *n, name.toStdString());
            }
        });

        if (withInstrument)
            engine::edits::addDevice (song, id, EngineHelpers::defaultInstrumentType, 0);
        else
            SongInputs::giveFreeMonoInput (song, id);

        if (auto* n = song.track (id))
        {
            const auto now = n->path();

            song.change ({}, [&] (engine::song::Writer& w)
            {
                if (auto* t = w.root().at (now))
                {
                    engine::song::ensureSlots (w, *t, engine::song::scenesOf (w.root()).size());
                    engine::song::ensureSends (w, *t);
                }
            });
        }

        view.focusTrack (id);
        song.selection().getSelection().selectOnly ({ engine::Selection::Kind::track, id });
        return id;
    }
}

} // namespace elsewhere
