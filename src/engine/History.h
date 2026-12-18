// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

#include "Tree.h"

#include <functional>
#include <string>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Adjusts an operation made against a tree so it still applies after `other` has been made
    to that tree: paths and child indices move with children inserted, removed or moved before
    them. Returns false if what the operation changes went with `other` (a node removed, or
    the child an erase or move was for).
*/
bool rebase (Op& op, const Op& other);

//==============================================================================
/**
    Undo and redo, as operations on a song's tree.

    Changes are kept in transactions: everything recorded between one beginNewTransaction()
    and the next is undone and redone together. Each step is the change and the change that
    takes it back, both as tree operations, so undoing applies the second of each step, last
    first, and redoing applies the first in order.

    Changes the history doesn't keep (made by something else, or made by a listener as it hears
    of another) still move things around: tell it of each with rebase(), so what it keeps
    still points at the right nodes. A kept change whose node has since gone is skipped.

    How transactions open and close, merge a property set again and again, keep what can be
    redone when only the newest transaction is taken back, and drop the oldest when there are
    too many, follows the undo the app has always had, so it behaves the same.
*/
class History
{
public:
    /** Keeps at least `minTransactions`, and drops older ones while its steps come to more
        than `maxUnits` in all. Steps are weighed as the app's undo has always weighed them, by
        the size of what it kept for each: a setting set or removed 72, something added or
        taken out 32, something moved 24 (so it goes back as far as that did). */
    explicit History (size_t maxUnits = 30000, size_t minTransactions = 30);

    //==============================================================================
    /** What's recorded next starts a transaction of its own, called `name`. */
    void beginNewTransaction (std::string name = {});

    /** Names the open transaction (or the next, if none is open). */
    void setCurrentTransactionName (std::string name);

    /** Takes back a new transaction begun with nothing in it yet: what's recorded next goes
        on in the newest one (if there's one that can be undone). */
    void continueLastTransaction() noexcept;
    std::string getCurrentTransactionName() const;

    /** How many steps the open transaction has (0 if none is open). */
    size_t getNumStepsInCurrentTransaction() const;

    /** Keeps a change, with the change that undoes it. */
    void record (Op change, Op undo);

    /** A change the history doesn't keep has been made: what it keeps moves with it. */
    void rebase (const Op& other);

    //==============================================================================
    /** Makes one change to the song (applying it to the tree, and whatever mirrors it). */
    using Apply = std::function<void (const Op&)>;

    bool canUndo() const noexcept;
    bool canRedo() const noexcept;

    bool undo (const Apply&);
    bool redo (const Apply&);

    /** Undoes the open transaction if there is one, leaving what could be redone before it
        began as it was. */
    bool undoCurrentTransactionOnly (const Apply&);

    std::string getUndoDescription() const;
    std::string getRedoDescription() const;

    /** True while undo() or redo() is applying changes. */
    bool isUndoingOrRedoing() const noexcept     { return busy; }

    void clear();

    size_t getNumUndoable() const noexcept      { return next; }
    size_t getNumRedoable() const noexcept      { return transactions.size() - next; }

private:
    struct Step
    {
        Op change, undo;
        bool gone = false;      ///< what it changes has since been removed by something else

        /** For something added: properties set (or removed) in it later in the same
            transaction, which are part of `change` and are made again, in it, each time it's
            redone (paths from what's added). Put back as the very one, it may hold something
            else by then (what the tree's listeners set as it went back, say), and redoing
            leaves these as the transaction did. */
        std::vector<Op> remade;
    };

    struct Transaction
    {
        std::string name;
        std::vector<Step> steps;

        // Kept as steps are added, so a change needn't look through them all: the shortest
        // path of anything added (only a change deeper than that can be in it), and the room
        // the steps take
        size_t shallowestInsert = SIZE_MAX, units = 0;
    };

    std::vector<Transaction> transactions, stashed;
    size_t next = 0, maxUnits, minTransactions;
    std::string newName;
    bool newTransaction = true, busy = false;
    size_t atTransaction = 0, atStep = 0;     ///< while undoing or redoing, where the tree is now

    Transaction* current() noexcept             { return next > 0 ? &transactions[next - 1] : nullptr; }
    const Transaction* current() const noexcept { return next > 0 ? &transactions[next - 1] : nullptr; }

    bool takenOutBefore (const std::shared_ptr<const void>& source) const noexcept;
    void stashFuture();
    void restoreStashed();
    void dropOldest();
    void apply (const Apply&, const Op&);
};

} // namespace elsewhere::engine
