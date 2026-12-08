// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cmath>

/** Curves from one value to the next, as tempo changes and automation are shaped. */
namespace elsewhere::engine::bezier
{
//==============================================================================
// The shape of a curve from one value to the next (a tempo change, a control's automation).
// A curve between -0.5 and 0.5 is a quadratic bezier whose control point slides from one
// corner of the box between the two values to the other; beyond that the value holds at one
// end for part of the way and the bezier covers the rest.

struct Point { double x, y; };

inline Point controlPoint (double x1, double y1, double x2, double y2, double c)
{
    const auto run = x2 - x1;
    const auto xMid = x1 + run / 2;

    if (y2 > y1)
    {
        const auto rise = y2 - y1;
        return { xMid - run / 2 * -c, (y1 + rise / 2) + rise / 2 * -c };
    }

    const auto rise = y1 - y2;
    return { xMid - run / 2 * -c, (y2 + rise / 2) - rise / 2 * -c };
}

/** Where the held part ends and the bezier begins, for a curve beyond ±0.5. The held
    values are kept to float precision, as they always have been. */
inline void heldEnds (double x1, double y1, double x2, double y2, double c, Point& start, Point& end)
{
    const auto amount = (std::abs (c) - 0.5f) * 2.0f;
    const auto run = amount * (x2 - x1);
    const auto rise = amount * (y2 > y1 ? y2 - y1 : y1 - y2);

    if (c > 0)
    {
        start = { x1 + run, (float) y1 };
        end = { x2, (float) (y1 < y2 ? y2 - rise : y2 + rise) };
    }
    else
    {
        start = { x1, (float) (y1 < y2 ? y1 + rise : y1 - rise) };
        end = { x2 - run, (float) y2 };
    }
}

/** The y of a quadratic bezier (from p1 through control point b to p2) at an x. */
inline double bezierY (double x, Point p1, Point b, Point p2)
{
    if (p1.x == p2.x || p1.y == p2.y)   return p1.y;
    if (x <= p1.x)                      return p1.y;
    if (x >= p2.x)                      return p2.y;

    // Solve x(t) = x for t in [0, 1]
    const auto qa = p1.x - 2 * b.x + p2.x;
    const auto qb = -2 * p1.x + 2 * b.x;
    const auto qc = p1.x - x;
    double t;

    if (qa == 0)
    {
        t = -qc / qb;
    }
    else
    {
        t = (-qb + std::sqrt (qb * qb - 4 * qa * qc)) / (2 * qa);

        if (t < 0.0f || t > 1.0f)
            t = (-qb - std::sqrt (qb * qb - 4 * qa * qc)) / (2 * qa);
    }

    return (std::pow (1 - t, 2) * p1.y) + 2 * t * (1 - t) * b.y + std::pow (t, 2) * p2.y;
}

} // namespace elsewhere::engine::bezier
