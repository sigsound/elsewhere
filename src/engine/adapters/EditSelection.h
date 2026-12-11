// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Selection.h"

namespace elsewhere::engine
{
/**
    What's selected in an edit, held by the engine (Selection) by the song's ids, for the views
    that still hand around Tracktion's tracks, clips, devices and modulators: it names them by
    their ids, and finds them again when asked.

    Tells its change listeners after each change (on the message thread, once for several),
    and drops what leaves the song.
*/
class EditSelection  : public juce::ChangeBroadcaster,
                       private Selection::Listener,
                       private juce::ValueTree::Listener,
                       private juce::AsyncUpdater
{
public:
    explicit EditSelection (te::Edit&);
    ~EditSelection() override;

    te::Edit& getEdit() const noexcept                  { return edit; }
    Selection& getSelection() noexcept                  { return selection; }
    const Selection& getSelection() const noexcept      { return selection; }

    /** The item a track, clip, device or modulator is in a selection; nothing for anything else. */
    static std::optional<Selection::Item> itemOf (const te::Selectable*);

    /** What's selected that's still in the song, found again. */
    te::Selectable* find (Selection::Item) const;

    //==============================================================================
    void selectOnly (te::Selectable*);
    void selectOnly (te::Selectable& s)                 { selectOnly (&s); }
    void select (const te::SelectableList&);
    void addToSelection (te::Selectable*);

    /** Adds to what's selected, or selects only this. */
    void select (te::Selectable* s, bool addToSelection)   { if (addToSelection) this->addToSelection (s); else selectOnly (s); }
    void deselect (te::Selectable*);
    void deselectAll()                                  { selection.clear(); }

    bool isSelected (const te::Selectable*) const;
    bool isSelected (const te::Selectable& s) const     { return isSelected (&s); }
    int getNumObjectsSelected() const                   { return (int) getSelectedObjects().size(); }

    /** What's selected, found again, in the order it was selected. */
    te::SelectableList getSelectedObjects() const;

    template <typename Type>
    juce::Array<Type*> getItemsOfType() const
    {
        juce::Array<Type*> found;

        for (auto& i : selection.all())
            if (auto* t = dynamic_cast<Type*> (find (i)))
                found.add (t);

        return found;
    }

    template <typename Type>
    Type* getFirstItemOfType() const
    {
        for (auto& i : selection.all())
            if (auto* t = dynamic_cast<Type*> (find (i)))
                return t;

        return nullptr;
    }

    /** Each selection made for an edit (to clear them all when what they hold goes). */
    static void forEach (te::Edit&, const std::function<void (EditSelection&)>&);

private:
    te::Edit& edit;
    Selection selection;

    void selectionChanged (const Selection&) override   { sendChangeMessage(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void handleAsyncUpdate() override;

    JUCE_DECLARE_WEAK_REFERENCEABLE (EditSelection)
    JUCE_DECLARE_NON_COPYABLE (EditSelection)
};

} // namespace elsewhere::engine
