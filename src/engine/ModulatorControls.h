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
    What each of a modulator's controls is, by the modulator's kind as the song names it
    ("LFO", "ENVELOPEFOLLOWER") and the control's id: its name, range, default, units and how
    its value reads. The views and anything else that shows a modulator's control ask these,
    so a modulator's controls describe themselves without the modulator running.

    The ids, ranges and defaults are those projects have always saved. The names read as the
    app shows them ("Bipolar", not the misspelt "Bipoloar" older versions gave it).

    Threads: any; the descriptions are made once and never change.
*/
namespace ModulatorControls
{
    /** A kind of modulator's controls, in the order they're listed (its on/off switch first);
        empty for a kind that isn't described. */
    const std::vector<std::unique_ptr<Parameter>>& of (std::string_view kind);

    /** One of them by id, or null. */
    const Parameter* find (std::string_view kind, std::string_view control);
}
}
