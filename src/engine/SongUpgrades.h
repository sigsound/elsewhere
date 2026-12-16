// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <memory>
#include <string>

namespace elsewhere::engine::upgrades
{
/**
    What's done to a song (or a preset, or part of a song) as it's read, so one saved by an
    older Elsewhere opens as today's would have saved it. Plain C++, on the engine's tree.
*/

/** The new spelling of a name from before Elsewhere was renamed (it was Tandem until 0.17),
    or an empty string if it isn't one: "tandem…" becomes "elsewhere…", "TANDEM_…"
    becomes "ELSEWHERE_…". */
std::string renamedFromTandem (std::string_view name);

/** Renames every Tandem-era name in a tree: node types ("TANDEM_COMMENTS"), properties'
    names ("tandemSavedBy") and devices' types ("tandemDrums"), keeping each property's
    place and value. Returns the tree, a new node in place of its root if the root's own type
    changed. Returns how many names changed in `renamed`, if given. */
std::unique_ptr<Node> renameTandemNames (std::unique_ptr<Node>, int* renamed = nullptr);

} // namespace elsewhere::engine::upgrades
