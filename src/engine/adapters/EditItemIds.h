// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Collaboration.h"

#include <optional>

namespace elsewhere::engine
{
//==============================================================================
/**
    New item ids for an edit, handed out by the engine from its tree of the song in place of
    the edit's own count: one past the highest the song has (or 1001), or, once a collaborator
    has claimed their range, one past the highest the song has in it.

    Only made while the engine's on (see OwnEngine.h); with it off, the edit counts for itself,
    starting where Collab tells it.
*/
class EditItemIds
{
public:
    /** Hands out the edit's ids from `song`, which must outlive this (the edit's history's tree). */
    EditItemIds (te::Edit&, const Tree& song);
    ~EditItemIds();

    /** From now on, ids from this collaborator's range. */
    void claim (std::string_view userId);

    /** The id the next item will get. */
    uint64_t peekNext();

    /** The engine's ids for an edit, if it has them. */
    static EditItemIds* of (te::Edit&);

private:
    te::Edit& edit;
    const Tree& song;
    std::optional<Collaboration::ItemIds::Range> range;
    uint64_t next = 0;      ///< 0 until it's first needed (the song may still be loading)

    te::EditItemID take (const std::vector<te::EditItemID>& avoid);

    JUCE_DECLARE_NON_COPYABLE (EditItemIds)
};

} // namespace elsewhere::engine
