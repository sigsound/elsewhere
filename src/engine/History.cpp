// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "History.h"

#include <algorithm>

namespace elsewhere::engine
{
namespace
{
    bool startsWith (const std::vector<size_t>& path, const std::vector<size_t>& prefix) noexcept
    {
        return path.size() >= prefix.size() && std::equal (prefix.begin(), prefix.end(), path.begin());
    }

    /** Roughly the room a step takes, to keep the history to a size. */
    size_t unitsOf (const Op& change) noexcept
    {
        return change.kind == Op::Kind::insert || change.kind == Op::Kind::erase ? 32
             : change.kind == Op::Kind::move ? 24 : 72;
    }

    /** Where, within what an insert added, a change is made, if it's made in it. */
    std::optional<std::vector<size_t>> within (const Op& insert, const Op& change)
    {
        const auto& p = insert.path;

        if (change.path.size() <= p.size() || ! startsWith (change.path, p) || change.path[p.size()] != insert.index)
            return {};

        return std::vector<size_t> (change.path.begin() + (std::ptrdiff_t) p.size() + 1, change.path.end());
    }

    /** Where a child at `k` is once `other` (a change to its parent's children) has been made,
        or nothing if it went. */
    std::optional<size_t> moved (size_t k, const Op& other)
    {
        switch (other.kind)
        {
            case Op::Kind::insert:
                return k >= other.index ? k + 1 : k;

            case Op::Kind::erase:
                if (k == other.index)
                    return {};

                return k > other.index ? k - 1 : k;

            case Op::Kind::move:
            {
                const auto from = other.index, to = other.to;

                if (k == from)                          return to;
                if (from < to && k > from && k <= to)   return k - 1;
                if (to < from && k >= to && k < from)   return k + 1;
                return k;
            }

            case Op::Kind::set:
            case Op::Kind::remove:
                break;
        }

        return k;
    }

    bool isChildChange (const Op& op) noexcept
    {
        return op.kind == Op::Kind::insert || op.kind == Op::Kind::erase || op.kind == Op::Kind::move;
    }

    /** Where a child moved from `from` to `to` (where it ends up) should go once `other` has
        changed the same children: just after the child it would have followed, or first. */
    size_t movedTo (size_t from, size_t to, const Op& other)
    {
        const auto n = (long) std::max ({ from, to, other.index, other.to }) + 2;
        std::vector<long> children ((size_t) n);

        for (long i = 0; i < n; ++i)
            children[(size_t) i] = i;

        auto moveIn = [] (std::vector<long>& v, size_t a, size_t b)
        {
            auto c = v[a];
            v.erase (v.begin() + (std::ptrdiff_t) a);
            v.insert (v.begin() + (std::ptrdiff_t) std::min (b, v.size()), c);
        };

        // The children as the move leaves them, and as the other change leaves them
        auto afterMove = children;
        moveIn (afterMove, from, to);

        auto afterOther = children;

        if (other.kind == Op::Kind::insert)
            afterOther.insert (afterOther.begin() + (std::ptrdiff_t) std::min (other.index, afterOther.size()), -1);
        else if (other.kind == Op::Kind::erase)
            afterOther.erase (afterOther.begin() + (std::ptrdiff_t) other.index);
        else
            moveIn (afterOther, other.index, other.to);

        // (Not by a child the other change moved: what it's next to has to stay where it is)
        const long movedByOther = other.kind == Op::Kind::move ? (long) other.index : -2;
        auto present = [&] (long c) { return c != movedByOther && std::find (afterOther.begin(), afterOther.end(), c) != afterOther.end(); };
        afterOther.erase (std::find (afterOther.begin(), afterOther.end(), (long) from));

        const auto at = (size_t) (std::find (afterMove.begin(), afterMove.end(), (long) from) - afterMove.begin());

        for (size_t k = at; k-- > 0;)
            if (present (afterMove[k]))
                return (size_t) (std::find (afterOther.begin(), afterOther.end(), afterMove[k]) - afterOther.begin()) + 1;

        return 0;
    }

    /** Where a child inserted at `gap` goes once another child has been moved: next to the
        child it followed (or else the one it came before) that didn't move. */
    size_t insertedAfterMove (size_t gap, const Op& move)
    {
        const auto n = std::max ({ gap, move.index, move.to }) + 2;
        std::vector<long> children (n), after;

        for (size_t i = 0; i < n; ++i)
            children[i] = (long) i;

        after = children;
        auto c = after[move.index];
        after.erase (after.begin() + (std::ptrdiff_t) move.index);
        after.insert (after.begin() + (std::ptrdiff_t) std::min (move.to, after.size()), c);

        const auto moved = (long) move.index;
        auto at = [&] (long child) { return (size_t) (std::find (after.begin(), after.end(), child) - after.begin()); };

        for (size_t k = std::min (gap, n); k-- > 0;)
            if (children[k] != moved)
                return at (children[k]) + 1;

        for (size_t k = gap; k < n; ++k)
            if (children[k] != moved)
                return at (children[k]);

        return 0;
    }

    /** The children 0, 1, 2 ... with a change made to them; an inserted child is `added`. */
    void changeList (std::vector<long>& v, const Op& op, long added)
    {
        if (op.kind == Op::Kind::insert)
        {
            v.insert (v.begin() + (std::ptrdiff_t) std::min (op.index, v.size()), added);
        }
        else if (op.kind == Op::Kind::erase)
        {
            if (op.index < v.size())
                v.erase (v.begin() + (std::ptrdiff_t) op.index);
        }
        else if (op.kind == Op::Kind::move && op.index < v.size())
        {
            auto c = v[op.index];
            v.erase (v.begin() + (std::ptrdiff_t) op.index);
            v.insert (v.begin() + (std::ptrdiff_t) std::min (op.to, v.size()), c);
        }
    }

    /** Carries `other` (made after `step` was) back to before it: `step` is as it was, and
        `stepAfter` the same step once moved along by `other`. To the same children the two
        are worked out together, so making them in either order comes to the same; false if
        what `other` changes isn't there before the step. */
    bool carryBack (Op& other, const Op& step, const Op& stepAfter)
    {
        if (! (isChildChange (other) && isChildChange (step) && other.path == step.path))
            return rebase (other, step);

        const auto n = std::max ({ other.index, other.to, step.index, step.to, stepAfter.index, stepAfter.to }) + 3;
        std::vector<long> start (n);

        for (size_t i = 0; i < n; ++i)
            start[i] = (long) i;

        // Other then the step moved along, against the step alone
        auto both = start, stepOnly = start;
        changeList (both, other, -1);
        changeList (both, stepAfter, -2);
        changeList (stepOnly, step, -2);

        auto where = [] (const std::vector<long>& v, long c) -> std::optional<size_t>
        {
            auto i = std::find (v.begin(), v.end(), c);
            return i != v.end() ? std::optional<size_t> ((size_t) (i - v.begin())) : std::nullopt;
        };

        if (other.kind == Op::Kind::insert)
        {
            other.index = *where (both, -1);
            return true;
        }

        const auto child = start[other.index];
        auto from = where (stepOnly, child);

        if (! from)
            return false;

        if (other.kind == Op::Kind::move)
        {
            auto to = where (both, child);

            if (! to)
                return false;

            other.to = *to;
        }

        other.index = *from;
        return true;
    }

    /** The change that undoes `op`, where `op` has been moved along from where it was. */
    void undoes (Op& undo, const Op& op)
    {
        undo.path = op.path;

        switch (op.kind)
        {
            case Op::Kind::insert:  undo.kind = Op::Kind::erase;  undo.index = op.index; break;
            case Op::Kind::erase:   undo.kind = Op::Kind::insert; undo.index = op.index; break;
            case Op::Kind::move:    undo.index = op.to; undo.to = op.index; break;
            case Op::Kind::set:
            case Op::Kind::remove:  break;
        }
    }
}

bool rebase (Op& op, const Op& other)
{
    if (! isChildChange (other))
        return true;

    const auto& parent = other.path;

    // A node under the parent changed: the step down from it moves
    if (op.path.size() > parent.size() && startsWith (op.path, parent))
    {
        auto& step = op.path[parent.size()];
        auto where = moved (step, other);

        if (! where)
            return false;

        step = *where;
        return true;
    }

    // The same parent's children: which child it's for moves
    if (op.path == parent && isChildChange (op))
    {
        if (op.kind == Op::Kind::insert)
        {
            // A place among the children: one removed where it goes leaves the place as it is
            if (other.kind == Op::Kind::erase && op.index == other.index)
                return true;

            if (other.kind == Op::Kind::move)
            {
                op.index = insertedAfterMove (op.index, other);
                return true;
            }

            if (auto where = moved (op.index, other))
                op.index = *where;

            return true;
        }

        auto where = moved (op.index, other);

        if (! where)
            return false;

        if (op.kind == Op::Kind::move)
            op.to = movedTo (op.index, op.to, other);

        op.index = *where;
    }

    return true;
}

//==============================================================================
History::History (size_t units, size_t minimum) : maxUnits (std::max<size_t> (1, units)), minTransactions (std::max<size_t> (1, minimum))
{
}

void History::beginNewTransaction (std::string name)
{
    newTransaction = true;
    newName = std::move (name);
}

void History::continueLastTransaction() noexcept
{
    if (newTransaction && current() != nullptr)
        newTransaction = false;
}

void History::setCurrentTransactionName (std::string name)
{
    if (newTransaction)
        newName = std::move (name);
    else if (auto* t = current())
        t->name = std::move (name);
}

std::string History::getCurrentTransactionName() const
{
    if (auto* t = current())
        return t->name;

    return newName;
}

size_t History::getNumStepsInCurrentTransaction() const
{
    if (! newTransaction)
        if (auto* t = current())
            return t->steps.size();

    return 0;
}

void History::record (Op change, Op undo)
{
    if (busy)
        return;

    auto* t = current();

    if (t != nullptr && ! newTransaction)
    {
        // A change made in something new added earlier in the transaction (as the tree's
        // listeners fill in what's just been added, say) becomes part of what was added: taken
        // back and put back with it, as it was at the end. (Not in something put back that a
        // step took out, a track moved into a group, say: that step puts back the very one,
        // which has to be as it was. Nor something put in that a step took out, a track moved
        // into a new group: taking it back out of the group is what frees it to go back where
        // it was, as the very one.)
        // (Only something added higher up than the change can hold it: carrying a change back
        // through the steps keeps its path as long, so when nothing was, there's no need to look)
        auto o = change;
        std::optional<bool> movedIn;

        for (size_t s = o.path.size() > t->shallowestInsert ? t->steps.size() : 0; s-- > 0;)
        {
            auto& step = t->steps[s];

            if (step.gone)
                break;

            if (step.change.kind == Op::Kind::insert && step.change.node != nullptr)
            {
                auto path = within (step.change, o);

                if (path && ! movedIn)
                    movedIn = change.kind == Op::Kind::insert && takenOutBefore (change.source);

                if (path && (*movedIn || takenOutBefore (step.change.source)))
                    path.reset();

                if (path)
                {
                    Tree added (step.change.node->clone());
                    auto inside = o;
                    inside.path = std::move (*path);

                    if (added.apply (inside))
                    {
                        step.change.node = std::shared_ptr<const Node> (added.root().clone());

                        if (inside.kind == Op::Kind::set || inside.kind == Op::Kind::remove)
                        {
                            step.remade.push_back (inside);
                        }
                        else
                        {
                            // What's to be set again moves with what's added in it, or goes with what's taken out
                            std::erase_if (step.remade, [&inside] (Op& r) { return ! engine::rebase (r, inside); });
                        }
                    }

                    stashFuture();
                    return;
                }
            }

            if (! engine::rebase (o, step.undo))
                break;
        }

        // A property set again: one step, from where it was before the first
        if (! t->steps.empty())
        {
            auto& last = t->steps.back();

            if (! last.gone && change.kind == Op::Kind::set && undo.kind == Op::Kind::set
                 && last.change.kind == Op::Kind::set && last.undo.kind == Op::Kind::set
                 && last.change.path == change.path && last.change.name == change.name)
            {
                last.change = std::move (change);
                stashFuture();
                return;
            }
        }
    }
    else
    {
        transactions.insert (transactions.begin() + (std::ptrdiff_t) next, Transaction { newName, {} });
        ++next;
        t = current();
    }

    if (change.kind == Op::Kind::insert && change.node != nullptr)
        t->shallowestInsert = std::min (t->shallowestInsert, change.path.size());

    t->units += unitsOf (change);
    t->steps.push_back ({ std::move (change), std::move (undo) });
    newTransaction = false;

    stashFuture();
    dropOldest();
}

bool History::takenOutBefore (const std::shared_ptr<const void>& source) const noexcept
{
    if (source == nullptr)
        return false;

    for (auto* list : { &transactions, &stashed })
        for (auto& t : *list)
            for (auto& s : t.steps)
                if (s.undo.source == source)
                    return true;

    return false;
}

void History::rebase (const Op& other)
{
    if (! isChildChange (other))
        return;

    // Each step applies to the tree as it is once everything after it is undone (or, to redo,
    // once everything before it is redone). So the change is carried back through each step
    // it passes, as undoing (or redoing) it would, and stops once it's in something they
    // remove: further back, it was never there.
    auto adjust = [] (Step& s, Op& o, bool backwards)
    {
        auto& first = backwards ? s.undo : s.change;
        auto& then = backwards ? s.change : s.undo;

        if (s.gone)
            return true;

        const auto firstBefore = first;

        if (! engine::rebase (first, o))
        {
            s.gone = true;
            return true;
        }

        if (! carryBack (o, firstBefore, first))
            return false;

        undoes (then, first);
        return true;
    };

    // Where the tree is now: every step before this one is done and none from it on. Partway
    // through undoing or redoing a transaction (as the tree's listeners react to a step, say),
    // that's within it.
    const auto atT = busy ? atTransaction : next;
    const auto atS = busy ? atStep : 0;

    // What can be undone, newest first
    auto o = other;
    bool carrying = true;

    for (size_t t = std::min (atT + 1, transactions.size()); t-- > 0 && carrying;)
    {
        auto& steps = transactions[t].steps;

        for (size_t s = t == atT ? atS : steps.size(); s-- > 0 && carrying;)
            carrying = adjust (steps[s], o, true);
    }

    // What can be redone, oldest first: applied to the tree as it is now
    o = other;
    carrying = true;

    for (size_t t = atT; t < transactions.size() && carrying; ++t)
    {
        auto& steps = transactions[t].steps;

        for (size_t s = t == atT ? atS : 0; s < steps.size(); ++s)
            if (! (carrying = adjust (steps[s], o, false)))
                break;
    }

    // What the newest transaction had replaced, back if it's taken back: once it's undone
    o = other;
    carrying = true;

    if (auto* t = current(); t != nullptr && ! newTransaction)
        for (size_t s = next - 1 == atT ? atS : t->steps.size(); s-- > 0 && carrying;)
            if (! t->steps[s].gone)
                carrying = engine::rebase (o, t->steps[s].undo);

    for (auto& t : stashed)
        for (auto& s : t.steps)
            if (! carrying || ! (carrying = adjust (s, o, false)))
                break;
}

//==============================================================================
bool History::canUndo() const noexcept      { return next > 0; }
bool History::canRedo() const noexcept      { return next < transactions.size(); }

void History::apply (const Apply& fn, const Op& op)
{
    if (fn != nullptr)
        fn (op);
}

bool History::undo (const Apply& fn)
{
    auto* t = current();

    if (t == nullptr)
        return false;

    busy = true;
    atTransaction = next - 1;

    // (A copy of each: what's kept moves as the tree's listeners react to it)
    for (size_t s = t->steps.size(); s-- > 0;)
    {
        atStep = s;

        if (! t->steps[s].gone)
            apply (fn, Op (t->steps[s].undo));
    }

    busy = false;
    --next;
    beginNewTransaction();
    return true;
}

bool History::redo (const Apply& fn)
{
    if (! canRedo())
        return false;

    busy = true;
    atTransaction = next;

    for (size_t s = 0; s < transactions[next].steps.size(); ++s)
    {
        atStep = s + 1;

        auto& step = transactions[next].steps[s];

        if (! step.gone)
        {
            apply (fn, Op (step.change));

            for (auto& r : step.remade)
            {
                auto op = r;
                auto path = step.change.path;
                path.push_back (step.change.index);
                path.insert (path.end(), r.path.begin(), r.path.end());
                op.path = std::move (path);
                apply (fn, op);
            }
        }
    }

    busy = false;
    ++next;
    beginNewTransaction();
    return true;
}

bool History::undoCurrentTransactionOnly (const Apply& fn)
{
    if (! newTransaction && undo (fn))
    {
        restoreStashed();
        return true;
    }

    return false;
}

std::string History::getUndoDescription() const
{
    if (auto* t = current())
        return t->name;

    return {};
}

std::string History::getRedoDescription() const
{
    return canRedo() ? transactions[next].name : std::string();
}

void History::clear()
{
    transactions.clear();
    stashed.clear();
    next = 0;
}

//==============================================================================
void History::stashFuture()
{
    if (next < transactions.size())
    {
        stashed.assign (std::make_move_iterator (transactions.begin() + (std::ptrdiff_t) next),
                        std::make_move_iterator (transactions.end()));
        transactions.resize (next);
    }
}

void History::restoreStashed()
{
    transactions.resize (next);

    for (auto& t : stashed)
        transactions.push_back (std::move (t));

    stashed.clear();
}

void History::dropOldest()
{
    size_t total = 0;

    for (auto& t : transactions)
        total += t.units;

    while (next > 0 && total > maxUnits && transactions.size() > minTransactions)
    {
        total -= transactions.front().units;
        transactions.erase (transactions.begin());
        --next;
    }
}

} // namespace elsewhere::engine
