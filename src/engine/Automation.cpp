// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Automation.h"
#include "Bezier.h"
#include "TempoMap.h"

#include <algorithm>

namespace elsewhere::engine
{
float AutomationReader::valueAt (const Automation& a, double position) noexcept
{
    const auto& points = a.points;
    const auto numPoints = (int) points.size();

    if (numPoints == 0)
        return 0.0f;

    // The point at or before the position: stepping on from where it got to, or back
    auto i = index >= 0 && index < numPoints ? index : 0;

    if (i > 0 && points[(size_t) i].time >= position)
    {
        --i;

        while (i > 0 && points[(size_t) i].time >= position)
            --i;
    }
    else
    {
        while (i < numPoints - 1 && points[(size_t) i + 1].time < position)
            ++i;
    }

    index = i;

    if (position < points[0].time)
        return points[0].value;

    if (i == numPoints - 1)
        return points[(size_t) i].value;

    const auto& p1 = points[(size_t) i];
    const auto& p2 = points[(size_t) i + 1];

    if (p2.time == p1.time)
        return p2.value;

    const auto c = p1.curve;

    if (c == 0.0f)
        return p1.value + (p2.value - p1.value) * (float) ((position - p1.time) / (p2.time - p1.time));

    const auto b = bezier::controlPoint (p1.time, p1.value, p2.time, p2.value, c);

    if (c >= -0.5 && c <= 0.5)
        return (float) bezier::bezierY (position, { p1.time, p1.value }, b, { p2.time, p2.value });

    bezier::Point start, end;
    bezier::heldEnds (p1.time, p1.value, p2.time, p2.value, c, start, end);

    if (position >= p1.time && position <= start.x)
        return p1.value;

    if (position >= end.x && position <= p2.time)
        return p2.value;

    return (float) bezier::bezierY (position, start, b, end);
}

float AutomationReader::valueAtSeconds (const Automation& a, double seconds, const TempoMap* tempo) noexcept
{
    return valueAt (a, a.inBeats && tempo != nullptr ? tempo->toBeats (seconds) : seconds);
}

//==============================================================================
LiveAutomation::LiveAutomation (std::shared_ptr<const Automation> a)
{
    set (std::move (a));
}

void LiveAutomation::set (std::shared_ptr<const Automation> a)
{
    if (a != nullptr && a->isEmpty())
        a = nullptr;

    if (current != nullptr)
        retired.push_back (std::move (current));

    current = std::move (a);
    latest.store (current.get());
    collectGarbage();
}

const Automation* LiveAutomation::use() noexcept
{
    // Says which it's reading before reading it, then checks it's still the latest, so the
    // main thread never lets go of one it's about to read
    auto* a = latest.load();

    for (;;)
    {
        reading.store (a);
        auto* now = latest.load();

        if (now == a)
            return a;

        a = now;
    }
}

void LiveAutomation::done() noexcept
{
    reading.store (nullptr);
}

void LiveAutomation::collectGarbage()
{
    const auto* inUse = reading.load();
    std::erase_if (retired, [inUse] (const std::shared_ptr<const Automation>& a) { return a.get() != inUse; });
}

} // namespace elsewhere::engine
