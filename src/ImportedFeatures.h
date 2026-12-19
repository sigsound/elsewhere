// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere
{
//==============================================================================
/**
    A project saved by another app built on Tracktion Engine can use things Elsewhere has no
    controls for, and so can never make itself. As such a project opens, each becomes the
    nearest thing Elsewhere does have, so the project plays and everything in it can be seen
    and changed:

    | Saved with                                  | Opens with                                  |
    |---------------------------------------------|---------------------------------------------|
    | A rack that's a plain chain of devices      | Those devices, in order, in the rack's place |
    | Any other rack                              | Nothing in its place (noted)                |
    | An insert (sends to outboard gear)          | Nothing in its place (noted)                |
    | Effects on a clip                           | The clip without them (noted)               |
    | A clip of clips (container clip)            | Removed (noted)                             |
    | An audio clip following the song's key      | The same transpose, fixed                   |
    | A fade that slows a clip down               | A fade of its level (noted)                 |
    | Audio resampled another way                 | Elsewhere's resampling                      |
    | Audio stretched another way                 | Elsewhere's stretching                      |
    | Fades on the song's output                  | Removed (noted)                             |
    | Tracks frozen together into another         | Each plays live, as it sounds unfrozen      |
    | Comped tracks                               | Each track plays on its own (noted)         |

    A key-following clip only ever followed the key at its start, so the fixed transpose sounds
    exactly the same. Changes that sound the same aren't noted; the rest are, so the app can tell
    the musician what's different when the project opens. The project then saves as converted.

    Grooves and MPE clips aren't converted: grooves play wherever a MIDI clip is, and Elsewhere
    makes MPE clips itself, from MPE MIDI files.
*/
namespace ImportedFeatures
{
    struct Report
    {
        juce::StringArray notes;    ///< one sentence for each kind of thing that sounds different now

        bool isEmpty() const        { return notes.isEmpty(); }
    };

    /** Converts what a saved edit uses that Elsewhere can't make, in place, before the edit is
        created from it, through the engine. Notes are added to the report. */
    void upgrade (juce::ValueTree edit, Report&);

    /** An audio clip following the song's key becomes its fixed transpose, which sounds the
        same, in place, through the engine (engine::upgrades::fixKeyFollowingClips). Run on
        every song as it's read, before the edit's made from it. */
    void fixKeyFollowingClips (juce::ValueTree edit);

    /** The message to show when a project opened with things changed, or empty. */
    juce::String describe (const Report&);
}

} // namespace elsewhere
