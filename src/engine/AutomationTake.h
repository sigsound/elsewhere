// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Automation.h"

#include <optional>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    One pass of a control moved while automation is being written: from where it was first
    moved to where it was let go, in the song's seconds, and the values it was set to on the
    way.
*/
struct AutomationTake
{
    double start = 0.0, end = 0.0;
    std::vector<AutomationPoint> points;    // in order of time, each within [start, end]
};

//==============================================================================
/**
    Records one control as it's moved while the song plays and automation is being written.

    touch() starts a pass where the control is first moved, move() adds each change, and
    release() ends the pass where it's let go. The song looping back (a change earlier than
    the last) ends the pass at the last change and starts another where the song is now, so
    each time round is a pass of its own and the later one writes over the earlier. Finished
    passes are handed out by takeFinished(), in the order they were made.

    Threads: one, the one the control is moved on.
*/
class AutomationRecorder
{
public:
    /** The control is taken hold of at `seconds`, set to `value`. */
    void touch (double seconds, float value);

    /** The control set to `value` at `seconds`. One that isn't held (no touch() first) is
        taken hold of there. */
    void move (double seconds, float value);

    /** The control let go of at `seconds` (no later than the song's gone on to: it's where
        the pass ends). */
    void release (double seconds);

    bool isHeld() const noexcept                    { return current.has_value(); }

    /** The passes finished since last asked. */
    std::vector<AutomationTake> takeFinished();

private:
    std::optional<AutomationTake> current;
    std::vector<AutomationTake> finished;

    void finish (double seconds);
};

//==============================================================================
/**
    How a pass is written into a control's automation (in seconds).

    What was there from where the pass starts to a glide's length after it ends is replaced:
    at its start a point at the value the automation had there (so what's before it plays as
    it did, and the control jumps from there to where it was taken), then the pass's values,
    thinned to those that change its shape by more than `tolerance`, its last value held to
    its end, and a straight glide from there back to the automation's own value `glide`
    seconds later. An automation with no points yet takes `before` (the control's value
    before it was moved) as its value everywhere outside the pass. A control that only steps
    (`stepped`) holds each value to the next point rather than moving straight to it.

    This differs on purpose from how Tracktion wrote it: a control with no automation yet
    returns to where it was set, rather than staying wherever it was let go for the rest of
    the song, and a pass is thinned within the pass alone, so automation outside it is left
    exactly as it was.
*/
std::vector<AutomationPoint> withTake (const Automation& existing, const AutomationTake& take, float before,
                                       double glide, float tolerance, bool stepped);

/** A run of points thinned: those whose leaving out moves the line drawn through the rest by
    no more than `tolerance` at any of them are left out. The first and last are kept. */
std::vector<AutomationPoint> thinned (const std::vector<AutomationPoint>& points, float tolerance);

} // namespace elsewhere::engine
