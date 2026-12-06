// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EditItemIds.h"

#include <algorithm>
#include <map>

namespace elsewhere::engine
{
namespace
{
    std::map<te::Edit*, EditItemIds*>& all()
    {
        static std::map<te::Edit*, EditItemIds*> ids;
        return ids;
    }
}

EditItemIds::EditItemIds (te::Edit& e, const Tree& s) : edit (e), song (s)
{
    edit.itemIDSource = [this] (const std::vector<te::EditItemID>& avoid) { return take (avoid); };
    all()[&edit] = this;
}

EditItemIds::~EditItemIds()
{
    all().erase (&edit);
    edit.itemIDSource = nullptr;
}

EditItemIds* EditItemIds::of (te::Edit& e)
{
    auto i = all().find (&e);
    return i != all().end() ? i->second : nullptr;
}

void EditItemIds::claim (std::string_view userId)
{
    range = Collaboration::ItemIds::rangeFor (userId);
    next = Collaboration::ItemIds::next (song.root(), *range);
}

uint64_t EditItemIds::peekNext()
{
    if (next == 0)
        next = range ? Collaboration::ItemIds::next (song.root(), *range) : Collaboration::ItemIds::next (song.root());

    return next;
}

te::EditItemID EditItemIds::take (const std::vector<te::EditItemID>& avoid)
{
    auto id = te::EditItemID::fromRawID (peekNext());
    ++next;

    while (std::find (avoid.begin(), avoid.end(), id) != avoid.end())
        id = te::EditItemID::fromRawID (next++);

    return id;
}

} // namespace elsewhere::engine
