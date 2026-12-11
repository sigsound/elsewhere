// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Selection.h"

#include <algorithm>

namespace elsewhere::engine
{
void Selection::selectOnly (const std::vector<Item>& newItems)
{
    std::vector<Item> next;

    for (auto& i : newItems)
        if (std::find (next.begin(), next.end(), i) == next.end())
            next.push_back (i);

    if (next != items)
    {
        items = std::move (next);
        changed();
    }
}

void Selection::add (Item i)
{
    if (! isSelected (i))
    {
        items.push_back (i);
        changed();
    }
}

void Selection::remove (Item i)
{
    if (auto it = std::find (items.begin(), items.end(), i); it != items.end())
    {
        items.erase (it);
        changed();
    }
}

void Selection::clear()
{
    if (! items.empty())
    {
        items.clear();
        changed();
    }
}

bool Selection::isSelected (Item i) const noexcept
{
    return std::find (items.begin(), items.end(), i) != items.end();
}

std::vector<Selection::Item> Selection::ofKind (Kind k) const
{
    std::vector<Item> found;

    for (auto& i : items)
        if (i.kind == k)
            found.push_back (i);

    return found;
}

std::optional<Selection::Item> Selection::first (Kind k) const
{
    for (auto& i : items)
        if (i.kind == k)
            return i;

    return std::nullopt;
}

void Selection::keepOnly (const std::function<bool (const Item&)>& isInSong)
{
    const auto before = items.size();
    std::erase_if (items, [&] (const Item& i) { return ! isInSong (i); });

    if (items.size() != before)
        changed();
}

void Selection::addListener (Listener* l)
{
    if (l != nullptr && std::find (listeners.begin(), listeners.end(), l) == listeners.end())
        listeners.push_back (l);
}

void Selection::removeListener (Listener* l)
{
    std::erase (listeners, l);
}

void Selection::changed()
{
    // (a listener may go while it's told)
    const auto toTell = listeners;

    for (auto* l : toTell)
        if (std::find (listeners.begin(), listeners.end(), l) != listeners.end())
            l->selectionChanged (*this);
}

} // namespace elsewhere::engine
