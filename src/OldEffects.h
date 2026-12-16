// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere
{
//==============================================================================
/**
    Projects made before Elsewhere had its own effects used Tracktion Engine's. As a project or
    preset is read, each of those becomes the Elsewhere device that does the same job, with its
    settings, automation and modulation carried across as closely as the device's controls allow:

    | Saved as                          | Opens as  |
    |-----------------------------------|-----------|
    | Simple EQ (4 band) (`4bandEq`)    | EQ        |
    | Simple Compressor (`compressor`)  | Compressor|
    | Simple Reverb (`reverb`)          | Reverb    |
    | Delay (`delay`)                   | Tape Echo |
    | 4OSC (`4osc`)                     | Poly      |
    | Chorus (`chorus`)                 | Chorus    |
    | Phaser (`phaser`)                 | Phaser    |
    | Low/High Pass (`lowpass`)         | Filter    |
    | Pitch Shift (`pitchShifter`)      | Pitch     |

    The Sampler (`sampler`) is removed: sampling is Somewhere's job. Its track keeps its notes
    and goes quiet, and the report names the track so the app can say so.

    The device keeps the effect's place, id, on/off state, window and anything else on it, so
    routing and racks that point at it still do. The project then saves with the new devices.
    It will sound a little different from before; that's intended.
*/
namespace OldEffects
{
    struct Report
    {
        int translated = 0;                 ///< effects that became devices
        juce::StringArray quietTracks;      ///< tracks whose Sampler was removed

        bool changedAnything() const        { return translated > 0 || ! quietTracks.isEmpty(); }
    };

    /** Translates every old effect in a saved edit, rack or preset (any tree holding PLUGIN
        nodes, or a PLUGIN node itself) in place, through the engine
        (engine::upgrades::upgradeOldEffects). */
    Report upgrade (juce::ValueTree);

    /** Whether the engine's upgrade does just what the app's did on Tracktion's tree, which
        it replaces, for tests (until the comparisons become reference tests, 15h-7). */
    bool sameAsBefore (const juce::ValueTree&, juce::String& detail);

    /** The device type an old effect's type becomes, or empty if it isn't one. */
    juce::String deviceTypeFor (const juce::String& oldType);

    /** The message to show when a project's Samplers were removed. */
    juce::String describeQuietTracks (const juce::StringArray& tracks);
}

} // namespace elsewhere
