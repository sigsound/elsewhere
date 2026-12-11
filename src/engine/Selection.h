// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace elsewhere::engine
{
/**
    What's selected in a song: tracks, clips, devices and modulators, named by their ids in the
    song, in the order they were selected.

    Held by id, a selection outlives the objects that show a song: an undo, a redo or a
    collaborator's change that rebuilds them keeps what's selected. Something that leaves the
    song leaves the selection (see keepOnly), so undoing its removal doesn't select it again.

    Listeners hear of each change as it's made.
*/
class Selection
{
public:
    enum class Kind { track, clip, device, modulator };

    struct Item
    {
        Kind kind = Kind::track;
        uint64_t id = 0;

        bool operator== (const Item&) const = default;
    };

    /** Selects only these (in this order, each once); nothing if it's empty. */
    void selectOnly (const std::vector<Item>&);
    void selectOnly (Item i)                    { selectOnly (std::vector<Item> { i }); }

    /** Adds to what's selected (at the end), if it isn't already. */
    void add (Item);

    /** Takes something out of what's selected. */
    void remove (Item);

    void clear();

    bool isSelected (Item) const noexcept;
    bool empty() const noexcept                 { return items.empty(); }
    size_t size() const noexcept                { return items.size(); }

    /** What's selected, in the order it was. */
    const std::vector<Item>& all() const noexcept   { return items; }

    /** What's selected of one kind, in order, and the first of it. */
    std::vector<Item> ofKind (Kind) const;
    std::optional<Item> first (Kind) const;

    /** Keeps only what's still in the song (by a test of each item): for after it's changed. */
    void keepOnly (const std::function<bool (const Item&)>& isInSong);

    //==============================================================================
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void selectionChanged (const Selection&) = 0;
    };

    void addListener (Listener* l);
    void removeListener (Listener* l);

private:
    std::vector<Item> items;
    std::vector<Listener*> listeners;

    void changed();
};

} // namespace elsewhere::engine
