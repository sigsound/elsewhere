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

void EditSongWriter::moveTo (const Node& child, const Node& newParent, size_t index, Undo undo)
{
    auto v = mirror->sourceFor (child);
    auto p = mirror->sourceFor (newParent);

    if (! v.isValid() || ! p.isValid() || ! v.getParent().isValid())
        return;

    auto* um = undo == Undo::yes ? &edit.getUndoManager() : nullptr;
    v.getParent().removeChild (v, um);
    p.addChild (v, (int) std::min (index, (size_t) std::numeric_limits<int>::max()), um);
}

uint64_t EditSongWriter::newItemId()
{
    return edit.createNewItemID().getRawID();
}

bool EditSongWriter::devicesFollowTempoChanges() const
{
    return edit.engine.getEngineBehaviour().arePluginsRemappedWhenTempoChanges();
}

te::Track* EditSongWriter::trackFor (const Node& n) const
{
    return te::findTrackForState (edit, mirror->sourceFor (n));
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

    namespace
    {
        // Tracks leaving one list of tracks for another live on only while something holds them
        juce::ReferenceCountedArray<te::Track> held (const juce::Array<te::Track*>& tracks)
        {
            juce::ReferenceCountedArray<te::Track> keep;

            for (auto* t : tracks)
                keep.add (t);

            return keep;
        }

        std::vector<const Node*> nodesFor (const EditSongWriter& w, const juce::Array<te::Track*>& tracks)
        {
            std::vector<const Node*> nodes;

            for (auto* t : tracks)
                nodes.push_back (t != nullptr ? w.nodeFor (*t) : nullptr);

            return nodes;
        }

        void keepSelectionOnScreen (te::Edit& edit)
        {
            for (te::SelectionManager::Iterator sm; sm.next();)
                if (sm->getEdit() == &edit)
                    sm->keepSelectedObjectsOnScreen();
        }
    }

    void moveTrack (te::Track& t, te::Track* folder, te::Track* preceding)
    {
        te::Track::Ptr keep (&t);
        EditSongWriter w (t.edit);
        auto* n = w.nodeFor (t);
        auto* f = folder != nullptr ? w.nodeFor (*folder) : nullptr;
        auto* p = preceding != nullptr ? w.nodeFor (*preceding) : nullptr;

        // A folder or track that isn't in the song is as good as none, as it always has been
        if (n != nullptr)
            song::moveTrack (w, *n, f, p);

        keepSelectionOnScreen (t.edit);
    }

    juce::Array<te::Track*> movableTracks (te::Edit& edit, const juce::Array<te::Track*>& tracks)
    {
        EditSongWriter w (edit);
        juce::Array<te::Track*> result;

        for (auto* n : song::movableTracks (w.root(), nodesFor (w, tracks)))
            if (auto* t = w.trackFor (*n))
                result.add (t);

        return result;
    }

    bool canMoveTracks (te::Edit& edit, const juce::Array<te::Track*>& tracks, te::Track& target, song::Drop where)
    {
        EditSongWriter w (edit);
        auto* n = w.nodeFor (target);
        return n != nullptr && song::canMoveTracks (w.root(), nodesFor (w, tracks), *n, where);
    }

    void moveTracks (te::Edit& edit, const juce::Array<te::Track*>& tracks, te::Track& target, song::Drop where,
                     const std::function<void (te::Track&, bool)>& moved)
    {
        const auto keep = held (tracks);
        EditSongWriter w (edit);
        auto* n = w.nodeFor (target);

        if (n == nullptr)
            return;

        song::moveTracks (w, nodesFor (w, tracks), *n, where, [&] (const Node& now, bool wasPartOfSubmix)
        {
            keepSelectionOnScreen (edit);

            if (moved)
                if (auto* t = w.trackFor (now))
                    moved (*t, wasPartOfSubmix);
        });
    }

    void ensureSends (te::Track& t)         { onTrack (t, [] (auto& w, auto& n) { song::ensureSends (w, n); }); }
    void removeSends (te::Track& t)
    {
        for (auto* p : t.pluginList.getPlugins())
        {
            if (dynamic_cast<te::AuxSendPlugin*> (p) == nullptr)
                continue;

            // What Tracktion still holds for a device (its window, lanes showing its
            // controls) goes as it always has, then the engine takes it out
            te::Plugin::Ptr keep (p);

            if (auto mpl = p->getMacroParameterList())
                mpl->hideMacroParametersFromTracks();

            for (auto track : te::getAllTracks (t.edit))
                track->hideAutomatableParametersForSource (p->itemID);

            p->hideWindowForShutdown();
            p->deselect();

            EditSongWriter w (t.edit);

            if (auto* n = w.nodeFor (p->state))
                song::removeDevice (w, *n);
        }
    }

    void ensureSendsOnAllTracks (te::Edit& edit)
    {
        EditSongWriter w (edit);
        song::ensureSendsOnAllTracks (w);
    }

    void setPreFader (te::Track& t, te::Plugin& send, bool pre)
    {
        te::Plugin::Ptr keep (&send);
        EditSongWriter w (t.edit);
        auto* n = w.nodeFor (t);
        auto* s = w.nodeFor (send.state);

        if (n != nullptr && s != nullptr && s->parent() == n)
            song::setPreFader (w, *n, *s, pre);
    }

    namespace
    {
        template <typename TrackType>
        juce::ReferenceCountedObjectPtr<TrackType> insertNew (te::Edit& edit, te::Track* folder, te::Track* preceding,
                                                              const char* type, const std::function<void (EditSongWriter&, const Node&)>& devices)
        {
            if (te::getAllTracks (edit).size() >= edit.engine.getEngineBehaviour().getEditLimits().maxNumTracks)
                return {};

            EditSongWriter w (edit);
            auto* f = folder != nullptr ? w.nodeFor (*folder) : nullptr;
            auto* p = preceding != nullptr ? w.nodeFor (*preceding) : nullptr;

            // A folder that isn't in the song is as good as none, as it always has been
            auto* n = song::insertTrack (w, type, f, p);

            if (n == nullptr)
                return {};

            juce::ReferenceCountedObjectPtr<TrackType> track (dynamic_cast<TrackType*> (w.trackFor (*n)));

            if (track == nullptr)
                return {};

            edit.engine.getUIBehaviour().newTrackCreated (*track);

            if (auto* now = w.nodeFor (*track))
                devices (w, *now);

            return track;
        }
    }

    te::AudioTrack::Ptr insertNewAudioTrack (te::Edit& edit, te::Track* folder, te::Track* preceding, bool withDevices)
    {
        return insertNew<te::AudioTrack> (edit, folder, preceding, "TRACK", [withDevices] (EditSongWriter& w, const Node& n)
        {
            if (withDevices)
                song::addDefaultDevices (w, n, false);
        });
    }

    te::FolderTrack::Ptr insertNewFolderTrack (te::Edit& edit, te::Track* folder, te::Track* preceding, bool asSubmix)
    {
        return insertNew<te::FolderTrack> (edit, folder, preceding, "FOLDERTRACK", [asSubmix] (EditSongWriter& w, const Node& n)
        {
            song::addDefaultDevices (w, n, ! asSubmix);
        });
    }

    te::AudioTrack::Ptr duplicateTrack (te::AudioTrack& track)
    {
        auto& edit = track.edit;
        EditSongWriter w (edit);
        auto* n = w.nodeFor (track);

        if (n == nullptr)
            return {};

        auto* copy = song::duplicateTrack (w, *n);

        if (copy == nullptr)
            return {};

        te::AudioTrack::Ptr made (dynamic_cast<te::AudioTrack*> (w.trackFor (*copy)));

        if (made != nullptr)
            edit.engine.getUIBehaviour().newTrackCreated (*made);

        return made;
    }

    void deleteTrack (te::Track* t)
    {
        if (t == nullptr)
            return;

        te::Track::Ptr hold (t);
        auto& edit = t->edit;

        if (! te::containsTrack (edit, *t))
            return;

        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (*t); n == nullptr || ! song::canDelete (*n))
            return;

        // What Tracktion holds for the track lets go of it first, as it always has
        t->deselect();
        t->setFrozen (false, te::Track::groupFreeze);

        if (auto modifiers = t->getModifierList())
            for (auto mod : modifiers->getModifiers())
                mod->remove();

        // In case things in the track (notes, say) are selected
        for (te::SelectionManager::Iterator sm; sm.next();)
            if (sm->getEdit() == &edit)
                sm->deselectAll();

        auto audioTracks = te::getAudioTracks (edit);
        auto& inputs = edit.getEditInputDevices();

        auto letGoOfInputs = [&] (te::AudioTrack& at)
        {
            // A track's own input device recording into nothing now: switched off
            for (auto* idi : inputs.getDevicesForTargetTrack (at))
                if (idi->owner.isTrackDevice())
                    idi->owner.setEnabled (false);

            auto& wave = at.getWaveInputDevice();
            auto& midi = at.getMidiInputDevice();
            const bool clearWave = wave.isEnabled();
            const bool clearMidi = midi.isEnabled();

            if (clearWave || clearMidi)
            {
                edit.getTransport().freePlaybackContext();

                for (auto other : audioTracks)
                {
                    if (clearWave)  inputs.clearInputsOfDevice (*other, wave, &edit.getUndoManager());
                    if (clearMidi)  inputs.clearInputsOfDevice (*other, midi, &edit.getUndoManager());
                }
            }
        };

        auto closeWindows = [] (te::Track& track)
        {
            for (auto f : track.pluginList)
                if (auto ep = dynamic_cast<te::ExternalPlugin*> (f))
                    ep->hideWindowForShutdown();
        };

        if (auto ft = dynamic_cast<te::FolderTrack*> (t))
        {
            for (auto at : ft->getAllAudioSubTracks (true))
            {
                closeWindows (*at);
                letGoOfInputs (*at);
                inputs.clearAllInputs (*at, &edit.getUndoManager());
            }
        }
        else
        {
            closeWindows (*t);

            if (auto at = dynamic_cast<te::AudioTrack*> (t))
            {
                letGoOfInputs (*at);
                inputs.clearAllInputs (*at, &edit.getUndoManager());
            }
        }

        // Then the engine takes it out
        if (auto* n = w.nodeFor (*t))
            song::deleteTrack (w, *n);
    }

    void setName (te::Track& track, const juce::String& name)
    {
        EditSongWriter w (track.edit);

        if (auto* n = w.nodeFor (track))
            song::setName (w, *n, name.toStdString());
    }

    void setColour (te::Track& track, juce::Colour colour)
    {
        EditSongWriter w (track.edit);

        if (auto* n = w.nodeFor (track))
            song::setColour (w, *n, colour.getARGB());
    }

    namespace
    {
        template <typename Fn>
        void onClip (te::Clip& clip, Fn&& fn)
        {
            EditSongWriter w (clip.edit);

            if (auto* n = w.nodeFor (clip.state))
                fn (w, *n);
        }
    }

    void setClipStart (te::Clip& clip, te::TimePosition t, bool preserveSync, bool keepLength)
    {
        onClip (clip, [&] (EditSongWriter& w, const Node& n) { song::setClipStart (w, n, t.inSeconds(), preserveSync, keepLength); });
    }

    void setClipEnd (te::Clip& clip, te::TimePosition t, bool preserveSync)
    {
        onClip (clip, [&] (EditSongWriter& w, const Node& n) { song::setClipEnd (w, n, t.inSeconds(), preserveSync); });
    }

    void setClipLength (te::Clip& clip, te::TimeDuration d, bool preserveSync)
    {
        onClip (clip, [&] (EditSongWriter& w, const Node& n) { song::setClipLength (w, n, d.inSeconds(), preserveSync); });
    }

    void setClipOffset (te::Clip& clip, te::TimeDuration d)
    {
        onClip (clip, [&] (EditSongWriter& w, const Node& n) { song::setClipOffset (w, n, d.inSeconds()); });
    }

    void removeClip (te::Clip& clip)
    {
        te::Clip::Ptr hold (&clip);

        if (! clip.state.getParent().isValid())
            return;

        if (auto automation = clip.getAutomationCurveList (false))
            for (auto curve : automation->getItems())
                curve->remove();

        onClip (clip, [] (EditSongWriter& w, const Node& n) { song::removeClip (w, n); });
    }
}

} // namespace elsewhere::engine
