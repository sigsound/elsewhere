// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EditHistory.h"

#include <map>

namespace elsewhere::engine
{
namespace
{
    std::map<te::Edit*, EditHistory*>& histories()
    {
        static std::map<te::Edit*, EditHistory*> all;
        return all;
    }

    /** The same change: the one the history is making, heard back from the mirror. */
    bool same (const Op& a, const Op& b)
    {
        return a.kind == b.kind && a.path == b.path && a.name == b.name
                && (a.kind == Op::Kind::set || a.kind == Op::Kind::remove || a.index == b.index)
                && (a.kind != Op::Kind::move || a.to == b.to);
    }
}

juce::ValueTree toValueTree (const Node& n)
{
    juce::ValueTree v { juce::Identifier (n.type()) };

    for (auto& p : n.properties())
        v.setProperty (juce::Identifier (p.name), juce::String::fromUTF8 (p.value.data(), (int) p.value.size()), nullptr);

    for (size_t i = 0; i < n.numChildren(); ++i)
        v.appendChild (toValueTree (n.child (i)), nullptr);

    return v;
}

//==============================================================================
EditHistory::EditHistory (te::Edit& e) : edit (e), mirror (e.state)
{
    mirror.onChange = [this] (const Op& change, const Op& undo) { changed (change, undo); };
    mirror.onReset = [this] { kept.clear(); };
    edit.getUndoManager().setDelegate (this);
    histories()[&edit] = this;
}

EditHistory::~EditHistory()
{
    histories().erase (&edit);
    edit.getUndoManager().setDelegate (nullptr);
}

EditHistory* EditHistory::of (te::Edit& e)
{
    auto i = histories().find (&e);
    return i != histories().end() ? i->second : nullptr;
}

void EditHistory::changed (const Op& change, const Op& undo)
{
    // The history's own change, heard back
    if (applying != nullptr && same (*applying, change))
    {
        applying = nullptr;
        return;
    }

    if (juce::ValueTree::isNotifyingUndoableChange() && ! kept.isUndoingOrRedoing())
        kept.record (change, undo);
    else
        kept.rebase (change);
}

void EditHistory::apply (const Op& op)
{
    auto v = mirror.sourceAt (op.path);

    if (! v.isValid())
        return;

    applying = &op;

    switch (op.kind)
    {
        case Op::Kind::set:
            v.setProperty (juce::Identifier (op.name), juce::String::fromUTF8 (op.value.data(), (int) op.value.size()), nullptr);
            break;

        case Op::Kind::remove:
            v.removeProperty (juce::Identifier (op.name), nullptr);
            break;

        case Op::Kind::insert:
        {
            // The one taken out, if it's still free; otherwise one made from what was there
            juce::ValueTree child;

            if (auto* was = static_cast<const juce::ValueTree*> (op.source.get()); was != nullptr && ! was->getParent().isValid())
                child = *was;
            else if (op.node != nullptr)
                child = toValueTree (*op.node);

            if (child.isValid())
                v.addChild (child, (int) op.index, nullptr);

            break;
        }

        case Op::Kind::erase:
            v.removeChild ((int) op.index, nullptr);
            break;

        case Op::Kind::move:
            v.moveChild ((int) op.index, (int) op.to, nullptr);
            break;
    }

    // Nothing heard back (setting a property to what it already holds, say)
    applying = nullptr;
}

//==============================================================================
void EditHistory::transactionBegun (const juce::String& name)   { kept.beginNewTransaction (name.toStdString()); }
void EditHistory::transactionNamed (const juce::String& name)   { kept.setCurrentTransactionName (name.toStdString()); }
juce::String EditHistory::getCurrentTransactionName() const     { return juce::String (kept.getCurrentTransactionName()); }
int EditHistory::getNumActionsInCurrentTransaction() const      { return (int) kept.getNumStepsInCurrentTransaction(); }
bool EditHistory::canUndo() const                               { return kept.canUndo(); }
bool EditHistory::canRedo() const                               { return kept.canRedo(); }
bool EditHistory::undo()                                        { return kept.undo ([this] (const Op& op) { apply (op); }); }
bool EditHistory::redo()                                        { return kept.redo ([this] (const Op& op) { apply (op); }); }
bool EditHistory::undoCurrentTransactionOnly()                  { return kept.undoCurrentTransactionOnly ([this] (const Op& op) { apply (op); }); }
juce::String EditHistory::getUndoDescription() const            { return juce::String (kept.getUndoDescription()); }
juce::String EditHistory::getRedoDescription() const            { return juce::String (kept.getRedoDescription()); }
bool EditHistory::isPerformingUndoRedo() const                  { return kept.isUndoingOrRedoing(); }
void EditHistory::cleared()                                     { kept.clear(); }

} // namespace elsewhere::engine
