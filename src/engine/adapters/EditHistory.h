// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../History.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine
{
//==============================================================================
/**
    An edit's undo and redo kept by the engine (History.h), as operations on the engine's tree
    of the song, in place of the edit's own UndoManager.

    The edit's tree is mirrored into the engine's (ValueTreeMirror). Each change the app makes
    through the UndoManager (everything it does after beginNewTransaction) is kept as it's
    mirrored; anything else (Tracktion's own bookkeeping, a collaborator's changes) only moves
    what's kept along with it. Undo and redo go to the engine's history whoever asks (the app,
    Tracktion, a control surface), which makes its changes to the edit's tree without the
    UndoManager, as undoing always has: the UndoManager says it's undoing while it does, and a
    child put back is the very one taken out, so what Tracktion holds for it is found again.

    Only made while the engine's on (see OwnEngine.h); with it off, the UndoManager keeps
    the history as it always has.
*/
class EditHistory : private juce::UndoManager::Delegate
{
public:
    explicit EditHistory (te::Edit&);
    ~EditHistory() override;

    const History& history() const noexcept     { return kept; }
    const Tree& tree() const noexcept           { return mirror->tree(); }
    const ValueTreeMirror& getMirror() const noexcept   { return *mirror; }

    /** The engine's history for an edit, if it has one. */
    static EditHistory* of (te::Edit&);

    /** Told of each transaction begun on an edit's history, with its name: for the checks to
        follow where one begins (nothing in the app sets it). */
    static inline std::function<void (te::Edit&, const juce::String& name)> onTransactionBegun;

    /** Told of each change the history hears, whether it kept it and why (the same). */
    static inline std::function<void (te::Edit&, const Op& change, bool kept, bool engineEdit, bool undoable)> onChange;

    /** While one is held, the next change the song hears is the engine's own edit, kept as a
        step to undo (as part of whatever step is under way), with no UndoManager. Changes
        made in answer to it keep their own way of being kept. One made in answer to another
        before the history has heard that one (by something listening to the song itself, which
        hears a change before the history does) leaves the other still to be heard. */
    struct EngineEdit
    {
        explicit EngineEdit (EditHistory* h) noexcept : history (h), previous (h != nullptr && h->engineEditPending)
        {
            if (history != nullptr)
                history->engineEditPending = true;
        }

        ~EngineEdit() noexcept      { if (history != nullptr) history->engineEditPending = previous; }

        EditHistory* history;
        bool previous;
    };

private:
    te::Edit& edit;
    std::shared_ptr<ValueTreeMirror> mirror;    // the song's one (songMirrorOf)
    History kept;
    const Op* applying = nullptr;
    bool engineEditPending = false;
    bool unnamedStepBegun = false;     // a step begun with no name (Tracktion's timer), nothing kept in it yet

    void changed (const Op& change, const Op& undo);
    void apply (const Op&);
    void controlsFollow (const juce::ValueTree&, const std::string& property);

    void transactionBegun (const juce::String& name) override;
    void transactionNamed (const juce::String& name) override;
    juce::String getCurrentTransactionName() const override;
    int getNumActionsInCurrentTransaction() const override;
    bool canUndo() const override;
    bool canRedo() const override;
    bool undo() override;
    bool redo() override;
    bool undoCurrentTransactionOnly() override;
    juce::String getUndoDescription() const override;
    juce::String getRedoDescription() const override;
    bool isPerformingUndoRedo() const override;
    void cleared() override;

    JUCE_DECLARE_NON_COPYABLE (EditHistory)
};

/** A juce::ValueTree made from one of the engine's nodes (properties as their text). */
juce::ValueTree toValueTree (const Node&);

} // namespace elsewhere::engine
