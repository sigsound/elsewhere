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

namespace elsewhere::engine::GraphTests
{
    /** The render graph on its own: summing, latency compensation, sends, sidechains, Match
        Level, worker threads and swapping plans while playing. Prints CHECK lines; returns the
        number of failures. */
    int run (std::ostream& log);
}

namespace elsewhere::engine::SongTests
{
    /** Songs on their own: MIDI clips, the delays that line up what's late, a song wired into a
        graph (tracks, folders, tracks sent to tracks, sends and returns, what's heard) and
        rendered. Prints CHECK lines; returns the number of failures. */
    int run (std::ostream& log);
}
