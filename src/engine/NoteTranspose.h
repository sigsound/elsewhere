// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"

#include <array>

namespace elsewhere::engine
{
/**
    Moves notes up or down by a number of semitones, as a device that transposes what it's
    played does.

    Each note remembers where it was sent, so its note-off (and its key pressure) go to the same
    place even if the amount changes while it's held; a note that would go off the keyboard
    (below 0 or above 127) is left out, with its note-off and pressure. Everything else passes
    as it is.

    Better than Tracktion's, which moved each message by the amount at the time: a note-off
    after the amount changed went to another note and left the first sounding, and notes past
    the ends came back round at the other end of the keyboard.
*/
class NoteTranspose
{
public:
    /** Transposes a block's notes by `semitones`, in place. */
    void process (MidiBuffer& midi, int semitones)
    {
        if (semitones == 0 && ! anyHeld)
            return;

        scratch.clear();
        bool changed = false;

        for (auto m : midi)
        {
            const auto status = m.size >= 3 ? (m.data[0] & 0xf0) : 0;

            if (status != 0x80 && status != 0x90 && status != 0xa0)
            {
                scratch.add (m);
                continue;
            }

            const auto channel = m.data[0] & 0x0f;
            const auto note = m.data[1] & 0x7f;
            auto& sentTo = held[(size_t) (channel * 128 + note)];
            int to;

            if (m.isNoteOn())
            {
                to = note + semitones;
                sentTo = (to >= 0 && to <= 127) ? (int16_t) to : outOfRange;
                anyHeld = true;
            }
            else
            {
                // A note-off or pressure goes where its note went; one for a note not held
                // goes where a note-on now would
                to = sentTo != notHeld ? sentTo : note + semitones;

                if (m.isNoteOff())
                    sentTo = notHeld;
            }

            if (to == outOfRange || to < 0 || to > 127)
            {
                changed = true;
                continue;
            }

            uint8_t bytes[3] = { m.data[0], (uint8_t) to, m.data[2] };
            changed = changed || to != note;
            scratch.add (bytes, 3, m.time, m.source);
        }

        if (changed)
        {
            const auto notesOff = midi.allNotesOff;
            midi.swapWith (scratch);
            midi.allNotesOff = notesOff;
        }
    }

    /** Forgets the notes held (after all notes off, or a jump). */
    void reset()
    {
        held.fill (notHeld);
        anyHeld = false;
    }

    /** Makes room so process() doesn't allocate for blocks up to this size. */
    void reserve (size_t numEvents)     { scratch.reserve (numEvents, numEvents * 3); }

private:
    static constexpr int16_t notHeld = -1, outOfRange = -2;
    std::array<int16_t, 16 * 128> held = makeEmpty();
    bool anyHeld = false;
    MidiBuffer scratch;

    static std::array<int16_t, 16 * 128> makeEmpty()
    {
        std::array<int16_t, 16 * 128> a;
        a.fill (notHeld);
        return a;
    }
};

} // namespace elsewhere::engine
