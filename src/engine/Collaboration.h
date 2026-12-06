// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace elsewhere::engine::Collaboration
{
//==============================================================================
/*
    How people working on the same song name its parts to each other, and keep the items they
    make from clashing.

    A node is named by a path of steps from the root, each the same on every copy of the song
    however its children have since moved: an item (anything with an "id", or Elsewhere's own
    "cid") by that, anything else by its place among its parent's children of the same type.
    A property is named by its node's path and its own name, which is what last-writer-wins
    compares.

    These are the names collaboration has always used, so copies of the app from before the
    engine and after understand each other.
*/

/** One step of a path: a child of a type, found by its id, its cid or its place among the
    children of that type. */
struct Step
{
    enum class By { id, cid, place };

    std::string type;
    By by = By::place;
    std::string key;        ///< the id or cid, as text
    size_t place = 0;       ///< among the parent's children of the same type

    bool operator== (const Step&) const = default;
};

using Path = std::vector<Step>;

/** The step that names a node among its parent's children. */
Step stepFor (const Node&);

/** The step that named a child just taken out of `parent`, from where it was. */
Step stepForRemoved (const Node& parent, const Node& removed, size_t index);

/** The path from `root` to a node, or nothing if it isn't in that tree. */
std::optional<Path> pathTo (const Node& node, const Node& root);

/** The child of `parent` a step names, or nullptr. */
const Node* findChild (const Node& parent, const Step&);

/** The node a path leads to from `root`, or nullptr. */
const Node* resolve (const Node& root, const Path&);

/** Names a property the same way on every copy: its node's path, then its name. */
std::string keyFor (const Path&, std::string_view property);

/** Names an item (anything with an id or a cid) on every copy, or empty for anything else. */
std::string itemKey (const Node&);

//==============================================================================
/** What isn't shared: what's per machine (the inputs, the transport, a live tap) or worked
    out on each machine from what is shared (a drum section's notes). */
bool isExcludedTree (const Node&);

/** Properties that aren't shared: when and by whom it was saved, windows' places, and what
    each performer plays from. */
bool isExcludedProperty (std::string_view);

/** The loop is shared, though the rest of the transport is each machine's own. */
bool isSharedTransportProperty (const Node&, std::string_view property);

/** Child types that only ever appear once under their parent. */
bool isSingletonType (std::string_view);

/** A property's text taken as true or false, as it's always been read. */
bool isTrue (std::string_view) noexcept;

//==============================================================================
/** Item ids. Each collaborator makes new items with ids from their own range, so things made
    at the same time on two machines can never get the same id. */
namespace ItemIds
{
    struct Range
    {
        uint64_t first = 0, end = 0;    ///< [first, end)

        bool contains (uint64_t id) const noexcept   { return id >= first && id < end; }
    };

    /** A collaborator's range, from their user id. */
    Range rangeFor (std::string_view userId) noexcept;

    /** An id as a property holds it, or 0 if it isn't one. */
    uint64_t parse (std::string_view) noexcept;

    /** Calls `fn` with every id declared in a tree (in "id" and "groupID" properties). */
    void visit (const Node&, const std::function<void (uint64_t)>& fn);

    /** The id the next item gets: one past the highest in the tree, or 1001 if it has none. */
    uint64_t next (const Node& root);

    /** The id the next item gets in a range: one past the highest the tree has in it (and
        never the range's first). */
    uint64_t next (const Node& root, Range);

    /** The 64-bit hash of some text the way it's always been worked out (each character's
        code point, from the first, times 101 each time), which places each range. */
    uint64_t hash (std::string_view utf8) noexcept;
}

} // namespace elsewhere::engine::Collaboration
