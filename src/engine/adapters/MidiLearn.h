// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../MidiControl.h"
#include "SongControl.h"

/**
    MIDI learn through the engine: a knob or fader on any MIDI input moves the parameters mapped
    to it in the song in front, and MIDI Map mode maps it to the parameter picked last (a click
    on a control in the app, or a turn of one in a plug-in's own window).

    Controls are read from every MIDI input that isn't driving a control surface, as each
    message comes in, and acted on on the message thread. The mappings are the song's own
    (engine/MidiControl.h); Tracktion's list is kept in step with them for as long as it saves
    the song.

    With Tracktion's engine (--tracktion-engine), all of this is left to it, as before.
*/
namespace elsewhere::engine::midiLearn
{
    /** Starts listening to the engine's MIDI inputs. Once, at launch. */
    void start (te::Engine&);

    /** Stops, before the engine goes. */
    void stop (te::Engine&);

    /** Whether MIDI Map mode is on. */
    bool isActive (te::Engine&);
    void setActive (te::Engine&, bool);

    /** In MIDI Map mode: picks one of the song's controls as the one the next MIDI control
        moved maps to. */
    void pick (const SongControl&);

    /** Whether a MIDI control is mapped to one of the song's. */
    bool isMapped (const SongControl&);

    /** Takes the control's mapping out. */
    void removeMapping (const SongControl&);

    /** Before the song's saved: Tracktion's list written out (while it keeps the song), and
        each mapping given the id of the control it's for. */
    void saveMappings (te::Edit&);

    /** A control moved: maps it in MIDI Map mode, moves what's mapped to it otherwise, in the
        song in front. Message thread; for tests, as a MIDI input would. */
    void controlMoved (te::Engine&, const midi::ControlMove&);
}
