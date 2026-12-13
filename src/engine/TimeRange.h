// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>

namespace elsewhere::engine
{
//==============================================================================
/** A stretch of the song's time, in seconds: where a loop, a comment or a selection lies.
    Made with its ends either way round, it keeps them in order. */
struct TimeRange
{
    double start = 0.0, end = 0.0;

    constexpr TimeRange() = default;
    constexpr TimeRange (double a, double b) noexcept : start (std::min (a, b)), end (std::max (a, b)) {}

    constexpr double length() const noexcept                    { return end - start; }
    constexpr bool isEmpty() const noexcept                     { return end <= start; }

    /** Whether a time is in it: from its start, up to (not at) its end. */
    constexpr bool contains (double t) const noexcept           { return t >= start && t < end; }

    /** Whether it and another share any time. */
    constexpr bool overlaps (TimeRange o) const noexcept        { return start < o.end && o.start < end; }

    /** The time it shares with another (empty, at the later start, if none). */
    constexpr TimeRange intersection (TimeRange o) const noexcept
    {
        const auto s = std::max (start, o.start);
        return { s, std::max (s, std::min (end, o.end)) };
    }

    constexpr TimeRange movedBy (double seconds) const noexcept { return { start + seconds, end + seconds }; }

    constexpr bool operator== (const TimeRange&) const noexcept = default;
};
} // namespace elsewhere::engine
