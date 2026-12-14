// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "Tree.h"

namespace elsewhere::engine
{
    /**
        A groove: how late (or early) each of a run of notes plays, as a proportion of the
        distance to the next. Notes are counted `notesPerBeat` to a beat from the song's start,
        and the run repeats every `latenesses.size()` notes. A note between two of them moves
        in proportion, so a note on one lands where it moved to and the time between stretches
        or shrinks to suit.

        A groove that can be set stronger or weaker (`adjustable`) has its latenesses scaled by
        the clip's strength; any other plays as it is.
    */
    struct Groove
    {
        int notesPerBeat = 2;
        std::vector<float> latenesses;      ///< one for each note of the run
        bool adjustable = false;

        /** Where a beat of the song lands, played with this groove at a strength (0 to 1). */
        double groovy (double beat, float strength) const noexcept;

        /** How late a note of the run plays, at a strength. */
        float latenessOf (int note, float strength) const noexcept;

        /** Whether it moves nothing. */
        bool empty() const noexcept;
    };

    /**
        The groove a MIDI clip plays with, or nothing for none (or one that moves nothing).

        It's found by name among the grooves songs made elsewhere name (each plays as it is),
        or failing that taken from the clip itself, where a song can keep a groove of its own
        (a GROOVETEMPLATE under the clip's GROOVE, named as the clip names it), played as it
        is too. So none plays adjusted by the clip's strength, as none ever has.
    */
    std::optional<Groove> grooveOf (const Node& midiClip);

    /** How strongly a clip plays an adjustable groove: 0 to 1. */
    float grooveStrengthOf (const Node& midiClip) noexcept;

    /** The grooves songs can name, by name. */
    const Groove* namedGroove (std::string_view name) noexcept;
    std::vector<std::string_view> namedGrooves();
}
