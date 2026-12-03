// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <ostream>

namespace elsewhere::engine::CoreTests
{
    /** The engine on its own (no JUCE or Tracktion): the song tree, its operations and their
        undoing, listeners, reading and writing XML, reading values, and the tempo map. Prints
        CHECK lines; returns the number of failures. */
    int run (std::ostream& log);
}
