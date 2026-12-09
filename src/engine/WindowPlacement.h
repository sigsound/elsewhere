// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <vector>

namespace elsewhere::engine::windows
{
//==============================================================================
/**
    Where a device's window opens, in plain C++.

    A window opens where it was last left (a project keeps that as the device's `windowX` and
    `windowY`), else a little below and right of the window in front, else a fifth of the way
    into the main display. Wherever that is, enough of it is kept on a display to grab and move
    it: a window left on a display that's since gone, or partly off the edge, comes back.
*/
struct Point
{
    int x = 0, y = 0;
    bool operator== (const Point&) const = default;
};

struct Rect
{
    int x = 0, y = 0, w = 0, h = 0;

    bool operator== (const Rect&) const = default;
    int right() const noexcept      { return x + w; }
    int bottom() const noexcept     { return y + h; }
    bool empty() const noexcept     { return w <= 0 || h <= 0; }
    Rect intersection (const Rect&) const noexcept;
};

/** How much of a window must stay on a display: enough of its top edge to grab it by. */
struct OnScreen
{
    int width = 100;    // of its top edge, across
    int height = 30;    // and down from it (where its title is)
};

/** A display's usable area (without the menu bar and dock). The first is the main one. */
using Displays = std::vector<Rect>;

/** Where a window of this size opens. `saved` is where it was left; `inFront` is the top-left
    of the window in front (Elsewhere's, or another device's), if there is one. */
Point placeWindow (int width, int height, std::optional<Point> saved, std::optional<Point> inFront,
                   const Displays&, OnScreen = {});

/** Whether enough of a window is on one of the displays to grab it. */
bool isReachable (const Rect& window, const Displays&, OnScreen = {});

//==============================================================================
/** Where a device's window was left, as a project keeps it: its `windowX` and `windowY`
    (whole numbers); nothing unless both are there and read as numbers. */
std::optional<Point> savedPosition (std::optional<std::string> windowX, std::optional<std::string> windowY);

/** And as it's written back. */
std::pair<std::string, std::string> toSaved (Point);

} // namespace elsewhere::engine::windows
