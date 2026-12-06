// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EditSongWriter.h"
#include "EditHistory.h"

namespace elsewhere::engine
{
EditSongWriter::EditSongWriter (te::Edit& e) : edit (e)
{
    if (auto* history = EditHistory::of (edit))
    {
        mirror = &history->getMirror();
    }
    else
    {
        own = std::make_unique<ValueTreeMirror> (edit.state);
        mirror = own.get();
    }
}

EditSongWriter::~EditSongWriter() = default;

const Node& EditSongWriter::root() const    { return mirror->tree().root(); }

const Node* EditSongWriter::nodeFor (const juce::ValueTree& v) const
{
    return mirror->nodeFor (v);
}

void EditSongWriter::apply (const Op& op, Undo undo)
{
    auto v = mirror->sourceAt (op.path);

    if (! v.isValid())
        return;

    auto* um = undo == Undo::yes ? &edit.getUndoManager() : nullptr;

    switch (op.kind)
    {
        case Op::Kind::set:
            v.setProperty (juce::Identifier (op.name), juce::String::fromUTF8 (op.value.data(), (int) op.value.size()), um);
            break;

        case Op::Kind::remove:
            v.removeProperty (juce::Identifier (op.name), um);
            break;

        case Op::Kind::insert:
            if (op.node != nullptr)
                v.addChild (toValueTree (*op.node), (int) op.index, um);
            break;

        case Op::Kind::erase:
            v.removeChild ((int) op.index, um);
            break;

        case Op::Kind::move:
            v.moveChild ((int) op.index, (int) op.to, um);
            break;
    }
}

//==============================================================================
namespace edits
{
    namespace
    {
        template <typename Fn>
        void onTrack (te::Track& t, Fn&& fn)
        {
            EditSongWriter w (t.edit);

            if (auto* n = w.nodeFor (t))
                fn (w, *n);
        }
    }

    void setMuted (te::Track& t, bool on)           { onTrack (t, [on] (auto& w, auto& n) { song::setMuted (w, n, on); }); }
    void setSoloed (te::Track& t, bool on)          { onTrack (t, [on] (auto& w, auto& n) { song::setSoloed (w, n, on); }); }
    void setSoloIsolated (te::Track& t, bool on)    { onTrack (t, [on] (auto& w, auto& n) { song::setSoloIsolated (w, n, on); }); }
    void clickSolo (te::Track& t, bool justOne)     { onTrack (t, [justOne] (auto& w, auto& n) { song::clickSolo (w, n, justOne); }); }
}

} // namespace elsewhere::engine
