// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "WindowPlacement.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine::windows
{
Rect Rect::intersection (const Rect& o) const noexcept
{
    const auto l = std::max (x, o.x), t = std::max (y, o.y);
    const auto r = std::min (right(), o.right()), b = std::min (bottom(), o.bottom());
    return r > l && b > t ? Rect { l, t, r - l, b - t } : Rect {};
}

bool isReachable (const Rect& window, const Displays& displays, OnScreen need)
{
    // The strip along its top it's grabbed by
    const Rect top { window.x, window.y, window.w, std::min (window.h, need.height) };
    const auto wanted = std::min (window.w, need.width);

    for (auto& d : displays)
    {
        const auto on = top.intersection (d);

        // Its top edge on the display (not under it), and enough of it across
        if (! on.empty() && on.w >= wanted && on.h >= top.h && window.y >= d.y)
            return true;
    }

    return false;
}

Point placeWindow (int width, int height, std::optional<Point> saved, std::optional<Point> inFront,
                   const Displays& displays, OnScreen need)
{
    width = std::max (width, 1);
    height = std::max (height, 1);

    auto fits = [&] (Point p) { return displays.empty() || isReachable ({ p.x, p.y, width, height }, displays, need); };

    if (saved && fits (*saved))
        return *saved;

    // Moved back onto the nearest display, as little as it takes
    if (saved && ! displays.empty())
    {
        const Rect* nearest = nullptr;
        long best = 0;

        for (auto& d : displays)
        {
            const auto cx = std::clamp (saved->x, d.x, d.right() - 1), cy = std::clamp (saved->y, d.y, d.bottom() - 1);
            const auto dist = (long) (cx - saved->x) * (cx - saved->x) + (long) (cy - saved->y) * (cy - saved->y);

            if (nearest == nullptr || dist < best)
            {
                nearest = &d;
                best = dist;
            }
        }

        const auto& d = *nearest;
        const auto wanted = std::min (width, need.width);
        Point p { std::clamp (saved->x, d.x - (width - wanted), std::max (d.x - (width - wanted), d.right() - wanted)),
                  std::clamp (saved->y, d.y, std::max (d.y, d.bottom() - std::min (height, need.height))) };

        if (fits (p))
            return p;
    }

    if (inFront && fits ({ inFront->x + 80, inFront->y + 80 }))
        return { inFront->x + 80, inFront->y + 80 };

    if (displays.empty())
        return saved ? *saved : Point { 80, 80 };

    const auto& main = displays.front();
    return { main.x + (int) std::lround (main.w * 0.2), main.y + (int) std::lround (main.h * 0.2) };
}

//==============================================================================
namespace
{
    std::optional<int> number (const std::optional<std::string>& s)
    {
        if (! s || s->empty())
            return {};

        // As projects have them: a whole number, maybe with a sign or a fraction (rounded)
        size_t i = 0;

        while (i < s->size() && (*s)[i] == ' ')
            ++i;

        bool negative = false;

        if (i < s->size() && ((*s)[i] == '-' || (*s)[i] == '+'))
            negative = (*s)[i++] == '-';

        double v = 0.0, scale = 0.0;
        bool digits = false;

        for (; i < s->size(); ++i)
        {
            const auto ch = (*s)[i];

            if (ch >= '0' && ch <= '9')
            {
                digits = true;

                if (scale == 0.0)
                    v = v * 10.0 + (ch - '0');
                else
                    v += (ch - '0') * (scale *= 0.1);
            }
            else if (ch == '.' && scale == 0.0)
                scale = 1.0;
            else
                break;
        }

        if (! digits || v > 1.0e7)
            return {};

        if (negative)
            v = -v;

        return (int) std::lround (v);
    }
}

std::optional<Point> savedPosition (std::optional<std::string> windowX, std::optional<std::string> windowY)
{
    auto x = number (windowX), y = number (windowY);

    if (! x || ! y)
        return {};

    return Point { *x, *y };
}

std::pair<std::string, std::string> toSaved (Point p)
{
    return { std::to_string (p.x), std::to_string (p.y) };
}

} // namespace elsewhere::engine::windows
