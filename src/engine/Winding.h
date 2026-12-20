// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <functional>
#include <optional>

namespace elsewhere::engine
{
//==============================================================================
/**
    Winding the play head: rewind or fast forward held down, and a jog wheel's turns.

    Held down, the play head moves as fast as time passes, a tenth faster each step (every
    twentieth of a second or so) up to six times as fast. Rewind does nothing while fast forward
    is held too. With snapping on, a press first jumps to the next line of the grid that way, and
    only winds once it's been held half a second; each step then lands on the grid.

    A jog wheel's turn moves it a tenth of a second for each step turned (onto the grid that way,
    with snapping on).

    Plain: the caller says when (in seconds, on any clock that only goes forwards) and where the
    play head is, and puts it where this says. Nowhere before the start of the song.
*/
class Winder
{
public:
    /** The next line of the grid from a time, forwards or back (the time itself if it's on
        one); empty for no snapping. */
    using Snap = std::function<double (double seconds, bool forwards)>;

    /** A button pressed or let go: where the play head goes now, if anywhere. */
    std::optional<double> press (bool forwards, bool down, double now, double position, const Snap& snap)
    {
        auto& b = button (forwards);
        b.accel = 1.0;
        b.last = now;

        if (b.down == down)
            return std::nullopt;

        b.down = down;

        if (! down)
            return std::nullopt;

        b.firstPress = true;
        b.downAt = now;
        return step (forwards, now, position, snap);
    }

    /** Every twentieth of a second or so while held: where the play head goes now, if anywhere
        (fast forward first, when both are held). */
    std::optional<double> tick (double now, double position, const Snap& snap)
    {
        std::optional<double> to;

        if (forward.down)
            to = step (true, now, position, snap);

        if (rewind.down)
            if (auto r = step (false, now, to.value_or (position), snap))
                to = r;

        return to;
    }

    bool isHeld() const noexcept                { return forward.down || rewind.down; }

    /** Where a jog wheel's turn puts the play head (turns forwards positive). */
    static double jog (double position, double turns, const Snap& snap)
    {
        const double move = 0.1 * turns;
        double to = position + move;

        if (snap)
            to = snap (to, move > 0.0);

        return std::max (0.0, to);
    }

private:
    struct Button
    {
        bool down = false, firstPress = false;
        double accel = 1.0, last = 0.0, downAt = 0.0;
    };

    Button forward, rewind;

    Button& button (bool forwards) noexcept     { return forwards ? forward : rewind; }

    std::optional<double> step (bool forwards, double now, double position, const Snap& snap)
    {
        auto& b = button (forwards);
        double secs = now - b.last;
        b.last = now;

        // Not both at once
        if (! forwards && forward.down)
            return std::nullopt;

        if (! forwards)
            secs = -secs;

        if (snap && now - b.downAt < 0.5)
        {
            if (! b.firstPress)
                return std::nullopt;

            b.firstPress = false;
            return std::max (0.0, snap (position + (forwards ? 1.0e-5 : -1.0e-5), forwards));
        }

        secs *= b.accel;
        b.accel = std::min (b.accel + 0.1, 6.0);
        return jog (position, secs * 10.0, snap);
    }
};

} // namespace elsewhere::engine
