// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EditSelection.h"

namespace elsewhere::engine
{
namespace
{
    std::vector<EditSelection*>& made()
    {
        static std::vector<EditSelection*> all;
        return all;
    }
}

EditSelection::EditSelection (te::Edit& e) : edit (e)
{
    selection.addListener (this);
    edit.state.addListener (this);
    made().push_back (this);
}

EditSelection::~EditSelection()
{
    std::erase (made(), this);
    edit.state.removeListener (this);
    selection.removeListener (this);
}

std::optional<Selection::Item> EditSelection::itemOf (const te::Selectable* s)
{
    using K = Selection::Kind;

    if (auto* t = dynamic_cast<const te::Track*> (s))
        return Selection::Item { K::track, t->itemID.getRawID() };

    if (auto* c = dynamic_cast<const te::Clip*> (s))
        return Selection::Item { K::clip, c->itemID.getRawID() };

    if (auto* p = dynamic_cast<const te::Plugin*> (s))
        return Selection::Item { K::device, p->itemID.getRawID() };

    if (auto* m = dynamic_cast<const te::Modifier*> (s))
        return Selection::Item { K::modulator, m->itemID.getRawID() };

    return std::nullopt;
}

te::Selectable* EditSelection::find (Selection::Item i) const
{
    using K = Selection::Kind;
    const auto id = te::EditItemID::fromRawID (i.id);

    switch (i.kind)
    {
        case K::track:      return te::findTrackForID (edit, id);
        case K::clip:       return te::findClipForID (edit, id);
        case K::device:     return te::findPluginForID (edit, id).get();
        case K::modulator:  return dynamic_cast<te::Modifier*> (te::findEditItemForID (edit, id));
    }

    return nullptr;
}

void EditSelection::selectOnly (te::Selectable* s)
{
    if (auto i = itemOf (s))
        selection.selectOnly (*i);
    else
        selection.clear();
}

void EditSelection::select (const te::SelectableList& list)
{
    std::vector<Selection::Item> items;

    for (auto* s : list)
        if (auto i = itemOf (s))
            items.push_back (*i);

    selection.selectOnly (items);
}

void EditSelection::addToSelection (te::Selectable* s)
{
    if (auto i = itemOf (s))
        selection.add (*i);
}

void EditSelection::deselect (te::Selectable* s)
{
    if (auto i = itemOf (s))
        selection.remove (*i);
}

bool EditSelection::isSelected (const te::Selectable* s) const
{
    auto i = itemOf (s);
    return i.has_value() && selection.isSelected (*i);
}

te::SelectableList EditSelection::getSelectedObjects() const
{
    te::SelectableList list;

    for (auto& i : selection.all())
        if (auto* s = find (i))
            list.add (s);

    return list;
}

void EditSelection::forEach (te::Edit& e, const std::function<void (EditSelection&)>& f)
{
    for (auto* s : std::vector<EditSelection*> (made()))
        if (&s->edit == &e)
            f (*s);
}

//==============================================================================
void EditSelection::valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int)
{
    // (once the edit has let go of what it showed it)
    if (! selection.empty())
        triggerAsyncUpdate();
}

void EditSelection::handleAsyncUpdate()
{
    selection.keepOnly ([this] (const Selection::Item& i) { return find (i) != nullptr; });
}

} // namespace elsewhere::engine
