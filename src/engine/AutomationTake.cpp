// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AutomationTake.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace elsewhere::engine
{
void AutomationRecorder::touch (double seconds, float value)
{
    if (current)
        finish (current->end);

    current = AutomationTake { seconds, seconds, { { seconds, value, 0.0f } } };
}

void AutomationRecorder::move (double seconds, float value)
{
    if (! current)
        return touch (seconds, value);

    // The song looped back: this time round is a pass of its own
    if (seconds < current->end)
    {
        finish (current->end);
        return touch (seconds, value);
    }

    current->end = seconds;
    current->points.push_back ({ seconds, value, 0.0f });
}

void AutomationRecorder::release (double seconds)
{
    if (current)
        finish (std::max (seconds, current->end));
}

void AutomationRecorder::finish (double seconds)
{
    current->end = seconds;
    finished.push_back (std::move (*current));
    current.reset();
}

std::vector<AutomationTake> AutomationRecorder::takeFinished()
{
    return std::exchange (finished, {});
}

//==============================================================================
namespace
{
    // How far a point is from the straight line between two others, in value
    float offLine (const AutomationPoint& a, const AutomationPoint& b, const AutomationPoint& p)
    {
        if (b.time <= a.time)
            return std::abs (p.value - a.value);

        const auto f = (p.time - a.time) / (b.time - a.time);
        return std::abs (p.value - (a.value + (float) f * (b.value - a.value)));
    }

    void thin (const std::vector<AutomationPoint>& in, size_t from, size_t to, float tolerance, std::vector<bool>& keep)
    {
        if (to <= from + 1)
            return;

        size_t furthest = from;
        float distance = -1.0f;

        for (auto i = from + 1; i < to; ++i)
            if (const auto d = offLine (in[from], in[to], in[i]); d > distance)
            {
                distance = d;
                furthest = i;
            }

        if (distance <= tolerance)
            return;

        keep[furthest] = true;
        thin (in, from, furthest, tolerance, keep);
        thin (in, furthest, to, tolerance, keep);
    }
}

std::vector<AutomationPoint> thinned (const std::vector<AutomationPoint>& points, float tolerance)
{
    if (points.size() <= 2)
        return points;

    std::vector<bool> keep (points.size(), false);
    keep.front() = keep.back() = true;
    thin (points, 0, points.size() - 1, tolerance, keep);

    std::vector<AutomationPoint> out;

    for (size_t i = 0; i < points.size(); ++i)
        if (keep[i])
            out.push_back (points[i]);

    return out;
}

std::vector<AutomationPoint> withTake (const Automation& existing, const AutomationTake& take, float before,
                                       double glide, float tolerance, bool stepped)
{
    if (take.points.empty())
        return existing.points;

    AutomationReader reader;
    const bool empty = existing.points.empty();
    const auto valueAt = [&] (double t) { return empty ? before : reader.valueAt (existing, t); };
    const auto shape = stepped ? 1.0f : 0.0f;
    const auto glideEnd = take.end + std::max (0.0, glide);

    const auto atStart = valueAt (take.start);
    const auto atGlideEnd = valueAt (glideEnd);
    std::vector<AutomationPoint> out;

    for (auto& p : existing.points)
        if (p.time < take.start)
            out.push_back (p);

    out.push_back ({ take.start, atStart, shape });

    // A stepped control's values aren't thinned: each step is where it was set
    const auto pass = stepped ? take.points : thinned (take.points, tolerance);

    for (auto& p : pass)
        if (out.back().time != p.time || out.back().value != p.value)     // (the start, again)
            out.push_back ({ p.time, p.value, shape });

    const auto last = pass.back().value;

    if (take.end > pass.back().time)
        out.push_back ({ take.end, last, shape });

    if (glideEnd > take.end)
        out.push_back ({ glideEnd, atGlideEnd, shape });

    for (auto& p : existing.points)
        if (p.time > glideEnd)
            out.push_back (p);

    return out;
}

} // namespace elsewhere::engine
