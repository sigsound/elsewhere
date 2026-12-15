// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"

#include <memory>
#include <string_view>
#include <vector>

namespace elsewhere::engine
{
/**
    What each control of a modulator or a mixer part is, by its kind as the song names it
    ("LFO", "ENVELOPEFOLLOWER"; "auxsend" for a send, "volume" for a fader the engine doesn't
    play, a folder's) and the control's id: its name, range, default, units and how its value
    reads. The views and anything else that shows one of these controls ask these, so they
    describe themselves without the thing they belong to running.

    The ids, ranges and defaults are those projects have always saved. The names read as the
    app shows them ("Bipolar", not the misspelt "Bipoloar" older versions gave it).

    Threads: any; the descriptions are made once and never change.
*/
namespace ControlDescriptions
{
    /** A kind's controls, in the order they're listed (a modulator's on/off switch first);
        empty for a kind that isn't described. */
    const std::vector<std::unique_ptr<Parameter>>& of (std::string_view kind);

    /** One of them by id, or null. */
    const Parameter* find (std::string_view kind, std::string_view control);
}
}
