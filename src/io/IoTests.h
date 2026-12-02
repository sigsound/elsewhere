// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <ostream>

namespace elsewhere::io::IoTests
{
    /** The device layer on its own (no engine): MIDI parsing, the duplex FIFO, listing devices,
        opening and closing them, callback timing, devices coming and going, and a MIDI loopback
        through virtual ports where the system has them. Prints CHECK lines; returns the number
        of failures. */
    int run (std::ostream& log);
}
