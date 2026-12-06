// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../SongEdits.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine
{
/**
    The engine's song edits (SongEdits.h) made to an edit while Tracktion's edit holds the song.

    The edit's tree is read as the engine's (the one its history mirrors, or, with the engine
    off, a mirror of its own made for the while), and each change is made to the edit's tree
    through its UndoManager, as the app's own changes always have been: the engine's history
    keeps it (or, with the engine off, the UndoManager does), the engine's tree hears of it,
    and what Tracktion holds for the song follows it as it follows any change. A change that
    isn't a step that undoes is made without the UndoManager, so the history only moves what it
    keeps along with it.

    Make one where the change is made; it's good while the edit is.
*/
class EditSongWriter final : public song::Writer
{
public:
    explicit EditSongWriter (te::Edit&);
    ~EditSongWriter() override;

    const Node& root() const override;
    void apply (const Op&, Undo) override;

    /** The engine's node for part of the edit (a track's state, say), or nullptr. */
    const Node* nodeFor (const juce::ValueTree&) const;
    const Node* nodeFor (const te::Track& t) const          { return nodeFor (t.state); }

private:
    te::Edit& edit;
    std::unique_ptr<ValueTreeMirror> own;
    const ValueTreeMirror* mirror = nullptr;

    JUCE_DECLARE_NON_COPYABLE (EditSongWriter)
};

//==============================================================================
/** Song edits for one track of an edit, as the app makes them. Each does nothing for a track
    no longer in its edit. */
namespace edits
{
    void setMuted (te::Track&, bool);
    void setSoloed (te::Track&, bool);
    void setSoloIsolated (te::Track&, bool);

    /** A click on a track's solo button (see song::clickSolo). */
    void clickSolo (te::Track&, bool justThisOne);
}

} // namespace elsewhere::engine
