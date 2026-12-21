// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EditTransport.h"
#include "EditSongWriter.h"
#include "../InputRouting.h"
#include "EditSelection.h"
#include "SongState.h"
#include "FileInfo.h"
#include "EditHistory.h"
#include "OpenSong.h"
#include "HostedPlugin.h"
#include "../Values.h"
#include "../../Hosted.h"
#include "../../PluginWindows.h"
#include "../VolumeAndPan.h"
#include "../../devices/DeviceBase.h"

namespace elsewhere::engine
{
EditSongWriter::EditSongWriter (te::Edit& e) : edit (e), mirror (&mirrorOf (e))
{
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

    // A step to undo kept by the engine's history, where it has one; otherwise by the UndoManager
    auto* history = undo == Undo::yes ? EditHistory::of (edit) : nullptr;
    auto* um = undo == Undo::yes && history == nullptr ? &edit.getUndoManager() : nullptr;
    const EditHistory::EngineEdit engineEdit (history);

    switch (op.kind)
    {
        case Op::Kind::set:
            v.setProperty (juce::Identifier (op.name), juce::String::fromUTF8 (op.value.data(), (int) op.value.size()), um);
            break;

        case Op::Kind::remove:
            v.removeProperty (juce::Identifier (op.name), um);
            break;

        case Op::Kind::insert:
        {
            // The very tree a change came from (a device's, so Tracktion keeps the device made
            // for it), if it's free; otherwise one made from the node
            juce::ValueTree child;

            if (auto* from = static_cast<const juce::ValueTree*> (op.source.get()); from != nullptr && ! from->getParent().isValid())
                child = *from;
            else if (op.node != nullptr)
                child = toValueTree (*op.node);

            if (child.isValid())
                v.addChild (child, (int) op.index, um);

            break;
        }

        case Op::Kind::erase:
            v.removeChild ((int) op.index, um);
            break;

        case Op::Kind::move:
            v.moveChild ((int) op.index, (int) op.to, um);
            break;
    }

    madeAStep (history);
}

void EditSongWriter::madeAStep (EditHistory* history)
{
    // As a change through the UndoManager would: the song marked as changed, and the step
    // closed once things go quiet (Tracktion hears this from the UndoManager)
    if (history != nullptr)
        edit.getUndoManager().sendChangeMessage();
}

void EditSongWriter::moveTo (const Node& child, const Node& newParent, size_t index, Undo undo)
{
    auto v = mirror->sourceFor (child);
    auto p = mirror->sourceFor (newParent);

    if (! v.isValid() || ! p.isValid() || ! v.getParent().isValid())
        return;

    auto* history = undo == Undo::yes ? EditHistory::of (edit) : nullptr;
    auto* um = undo == Undo::yes && history == nullptr ? &edit.getUndoManager() : nullptr;

    {
        const EditHistory::EngineEdit engineEdit (history);
        v.getParent().removeChild (v, um);
    }

    {
        const EditHistory::EngineEdit engineEdit (history);
        p.addChild (v, (int) std::min (index, (size_t) std::numeric_limits<int>::max()), um);
    }

    madeAStep (history);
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

juce::ValueTree EditSongWriter::stateFor (const Node& n) const
{
    return mirror->sourceFor (n);
}

song::ClipDefaults EditSongWriter::clipDefaults() const
{
    auto& behaviour = edit.engine.getEngineBehaviour();
    song::ClipDefaults d;
    d.midiFollowsTempo = behaviour.areMidiClipsRemappedWhenTempoChanges();
    d.audioFollowsTempo = behaviour.areAudioClipsRemappedWhenTempoChanges();
    d.stretchedFollowsTempo = behaviour.areAutoTempoClipsRemappedWhenTempoChanges();
    d.crossfade = static_cast<bool> (edit.engine.getPropertyStorage().getProperty (te::SettingID::xFade, 0));
    return d;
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
            // (nothing shows the selection anywhere it could scroll out of sight)
            juce::ignoreUnused (edit);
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

            PluginWindows::close (*p);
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
        engine::EditSelection::forEach (edit, [] (engine::EditSelection& s) { s.deselectAll(); });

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
                transportOf (edit).disconnect();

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
                if (elsewhere::hosted::isHosted (*f))
                    PluginWindows::close (*f);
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

    //==============================================================================
    namespace
    {
        // What an audio clip's file says, given to the clip before it goes in (as Tracktion
        // has): its loop info, whether it's tuned and stretched to the song, and for a loop,
        // its length in the song's beats
        void fillInFromFile (te::Edit& edit, Node& clip)
        {
            if (! (clip.hasType ("AUDIOCLIP") || clip.hasType ("EDITCLIP")) || clip.firstChild ("LOOPINFO") != nullptr)
                return;

            const auto source = clip.get ("source");
            auto file = te::SourceFileReference::findFileFromString (edit, juce::String::fromUTF8 (source.data(), (int) source.size()));

            if (! file.exists())
                return;

            const auto info = FileInfo::of (edit.engine, file);
            const auto& loopInfo = info->loopInfo;

            if (loopInfo.rootNote != -1)
                clip.set ("autoPitch", toText (true));

            if (loopInfo.isLoopable())
            {
                clip.set ("autoTempo", toText (true));
                clip.set ("elastiqueMode", toText ((int) te::TimeStretcher::elastiquePro));

                auto& ts = edit.tempoSequence;
                auto startBeat = ts.toBeats (te::TimePosition::fromSeconds (Values::getDouble (clip, "start", 0.0)));
                auto endBeat = startBeat + te::BeatDuration::fromBeats (loopInfo.numBeats);
                clip.set ("length", toText ((ts.toTime (endBeat) - ts.toTime (startBeat)).inSeconds()));
            }
            else if (clip.hasType ("EDITCLIP"))
            {
                clip.set ("autoTempo", toText (true));
            }

            if (info->valid)
                clip.insert (FileInfo::loopInfoNode (*info));
        }

        // A clip still the default colour takes its track's hue
        void colourAfterTrack (te::ClipOwner& owner, te::Clip& clip)
        {
            te::Track* track = dynamic_cast<te::AudioTrack*> (owner.getClipOwnerSelectable());

            if (track == nullptr)
                if (auto* slot = dynamic_cast<te::ClipSlot*> (owner.getClipOwnerSelectable()))
                    track = &slot->track;

            if (track == nullptr || clip.getColour() != clip.getDefaultColour())
                return;

            auto colour = track->getColour();
            float hue = colour.isTransparent() ? ((track->getIndexInEditTrackList() % 18) * 1.0f / 18.0f) : colour.getHue();
            clip.setColour (clip.getDefaultColour().withHue (hue));
        }

        // What a new audio clip starts with that goes through the clip itself: edge fades, its
        // proxy and resampling (on a track), and an ARA plug-in its file names
        void startAsNewClipsDo (te::ClipOwner& owner, te::Clip& clip, const juce::ValueTree& made)
        {
            auto& edit = owner.getClipOwnerEdit();
            auto& behaviour = edit.engine.getEngineBehaviour();
            auto* acb = dynamic_cast<te::AudioClipBase*> (&clip);

            if (acb == nullptr)
                return;

            if (dynamic_cast<te::AudioTrack*> (owner.getClipOwnerSelectable()) != nullptr)
            {
                if (behaviour.autoAddClipEdgeFades())
                    if (! (made.hasProperty (te::IDs::fadeIn) && made.hasProperty (te::IDs::fadeOut)))
                        acb->applyEdgeFades();

                const auto defaults = behaviour.getClipDefaults();

                if (! made.hasProperty (te::IDs::proxyAllowed))
                    acb->setUsesProxy (defaults.useProxyFile);

                if (! made.hasProperty (te::IDs::resamplingQuality))
                    acb->setResamplingQuality (defaults.resamplingQuality);
            }

            if (acb->araPluginDescription.get().name.isEmpty())
            {
                auto ara = te::detectARAFromIXMLChunks (edit.engine, acb->getAudioFile().getFile());

                if (ara.isValid())
                {
                    acb->setTimeStretchMode (te::TimeStretcher::ara);
                    acb->araPluginDescription.setValue (ara.pluginDescription, nullptr);

                    if (ara.archiveData.getSize() > 0)
                    {
                        acb->setupARA (true);

                        if (auto proxy = acb->getARAProxy(); proxy != nullptr && proxy->isValid())
                            proxy->restoreARAArchiveForPaste (ara.archiveData, ara.persistentID, {}, ara.documentArchiveID);
                    }
                }
            }
        }

        bool isSlot (te::ClipOwner& owner)
        {
            return dynamic_cast<te::ClipSlot*> (owner.getClipOwnerSelectable()) != nullptr;
        }

        // Whether a clip going in is new (it starts as new clips do and the app is told of
        // it), a copy (it keeps what the clip it's a copy of had), or a copy from a clip slot
        // (going into one, it's left as a launcher clip already is)
        enum class Made { asNew, copy, copyFromSlot };

        // Puts a clip's state in (as song::insertClip does), then what Tracktion holds for the
        // new clip follows
        te::Clip* insertState (te::ClipOwner& owner, std::unique_ptr<Node> state, Made how = Made::asNew)
        {
            auto& edit = owner.getClipOwnerEdit();

            if (state == nullptr)
                return nullptr;

            fillInFromFile (edit, *state);

            if (owner.getClips().size() >= edit.engine.getEngineBehaviour().getEditLimits().maxClipsInTrack)
            {
                edit.engine.getUIBehaviour().showWarningMessage (TRANS("Can't add any more clips to this track!"));
                return nullptr;
            }

            // A clip slot's clip goes as clips always do, so the new one can take its place
            if (auto* slot = dynamic_cast<te::ClipSlot*> (owner.getClipOwnerSelectable()))
                if (auto* existing = slot->getClip())
                    removeClip (*existing);

            EditSongWriter w (edit);
            auto* ownerNode = w.nodeFor (owner.getClipOwnerState());

            if (ownerNode == nullptr)
                return nullptr;

            auto* n = song::insertClip (w, *ownerNode, std::move (state));

            if (n == nullptr)
                return nullptr;

            auto made = w.stateFor (*n);
            auto* clip = te::findClipForState (owner, made);

            if (clip == nullptr)
                return nullptr;

            te::Clip::Ptr hold (clip);
            colourAfterTrack (owner, *clip);

            if (how != Made::asNew)
            {
                if (isSlot (owner) && how == Made::copy)
                    te::prepareClipForLauncher (*clip);

                return clip;
            }

            startAsNewClipsDo (owner, *clip, made);

            if (! edit.getUndoManager().isPerformingUndoRedo())
            {
                auto& behaviour = edit.engine.getEngineBehaviour();
                const auto fromRecording = edit.getTransport().isRecordingStopping();

                behaviour.newClipCreated (*clip, fromRecording);

                JUCE_BEGIN_IGNORE_DEPRECATION_WARNINGS
                behaviour.newClipAdded (*clip, fromRecording);
                JUCE_END_IGNORE_DEPRECATION_WARNINGS
            }

            if (isSlot (owner))
                te::prepareClipForLauncher (*clip);

            return clip;
        }

        // A new clip, or one from a state, given its name, place and an id of its own as it goes in
        te::Clip* insertNamed (te::ClipOwner& owner, std::unique_ptr<Node> state, std::string_view type,
                               const juce::String& name, te::ClipPosition position, bool clearUnder)
        {
            auto& edit = owner.getClipOwnerEdit();
            song::ClipPlace place { position.getStart().inSeconds(), position.getEnd().inSeconds(), position.getOffset().inSeconds() };

            if (place.start >= song::longestSong)
                return nullptr;

            place.end = std::min (place.end, song::longestSong);

            if (auto* track = dynamic_cast<te::Track*> (&owner))
                track->setFrozen (false, te::Track::groupFreeze);

            if (clearUnder)
                edits::deleteRegion (owner, { position.getStart(), te::TimePosition::fromSeconds (place.end) });

            EditSongWriter w (edit);
            const auto id = w.newItemId();
            const auto text = name.toStdString();

            if (state == nullptr)
                state = song::newClip (type, text, id, place);
            else
                song::setClipState (*state, text, id, place);

            return insertState (owner, std::move (state));
        }
    }

    te::Clip* insertClipWithState (te::ClipOwner& owner, const juce::ValueTree& state, const juce::String& name,
                                   te::ClipPosition position, bool clearUnder)
    {
        if (! state.isValid())
            return nullptr;

        return insertNamed (owner, toNode (state), state.getType().toString().toStdString(), name, position, clearUnder);
    }

    te::Clip* insertClipWithState (te::ClipOwner& owner, const juce::ValueTree& state)
    {
        return state.isValid() ? insertState (owner, toNode (state)) : nullptr;
    }

    te::WaveAudioClip::Ptr insertWaveClip (te::ClipOwner& owner, const juce::String& name, const juce::File& file,
                                           te::ClipPosition position, bool clearUnder)
    {
        auto& edit = owner.getClipOwnerEdit();

        // Made as Tracktion has made them: with an id that's then passed over for another, and
        // the file's path written as it would choose (relative to the edit where it can be)
        EditSongWriter w (edit);
        const song::ClipPlace place { position.getStart().inSeconds(), position.getEnd().inSeconds(), position.getOffset().inSeconds() };
        auto state = std::make_unique<Node> ("AUDIOCLIP");
        song::setClipState (*state, name.toStdString(), w.newItemId(), place);
        state->set ("source", te::SourceFileReference::findPathFromFile (edit, file, true).toStdString());

        return dynamic_cast<te::WaveAudioClip*> (insertNamed (owner, std::move (state), "AUDIOCLIP", name, position, clearUnder));
    }

    te::MidiClip::Ptr insertMIDIClip (te::ClipOwner& owner, const juce::String& name, te::TimeRange range)
    {
        if (auto* t = dynamic_cast<te::AudioTrack*> (&owner))
            if (! t->containsAnyMIDIClips())
                t->setVerticalScaleToDefault();

        return dynamic_cast<te::MidiClip*> (insertNamed (owner, nullptr, "MIDICLIP", name, { range, {} }, false));
    }

    te::Clip* insertClipCopy (te::ClipOwner& owner, const juce::ValueTree& state, bool fromClipSlot)
    {
        return state.isValid() ? insertState (owner, toNode (state), fromClipSlot ? Made::copyFromSlot : Made::copy) : nullptr;
    }

    te::Clip::Ptr duplicateClip (const te::Clip& clip)
    {
        // Onto the clip's track, even from a clip slot (the slot's track)
        auto* track = clip.getClipTrack();
        EditSongWriter w (clip.edit);
        auto* n = w.nodeFor (clip.state);

        if (track == nullptr || n == nullptr)
            return {};

        auto copy = n->clone();
        song::giveNewIds (*copy, [&w] { return w.newItemId(); });
        return insertState (*track, std::move (copy), Made::copy);
    }

    namespace
    {
        // A name one more than another: its last number up by one, or " 2" on the end
        juce::String nextName (const juce::String& name)
        {
            int digits = 0;

            for (int i = name.length(); --i >= 0 && juce::CharacterFunctions::isDigit (name[i]);)
                ++digits;

            if (digits == 0)
                return name + " 2";

            return name.dropLastCharacters (digits) + juce::String (name.getTrailingIntValue() + 1);
        }
    }

    te::Clip* splitClip (te::Clip& clip, te::TimePosition time)
    {
        auto* parent = clip.getParent();

        if (parent == nullptr)
            return nullptr;

        te::Clip::Ptr hold (&clip);
        auto& edit = clip.edit;

        if (auto* track = dynamic_cast<te::Track*> (parent))
            track->setFrozen (false, te::Track::groupFreeze);

        // A clip slot holds one clip, so its clip isn't split (Tracktion put the second half in
        // the same slot, taking the first out)
        if (! clip.getPosition().time.reduced (0.001s).contains (time) || clip.isGrouped() || clip.getClipSlot() != nullptr)
            return nullptr;

        te::Clip* second = nullptr;

        {
            EditSongWriter w (edit);
            auto* n = w.nodeFor (clip.state);

            if (n == nullptr)
                return nullptr;

            second = insertState (*parent, song::splitCopy (*n, [&w] { return w.newItemId(); }),
                                  clip.getClipSlot() != nullptr ? Made::copyFromSlot : Made::copy);
        }

        if (second == nullptr)
            return nullptr;

        te::Clip::Ptr holdSecond (second);

        // An audio clip's fades stay at the outer ends; set before the places, so moving them
        // doesn't change the fades
        if (auto* acb = dynamic_cast<te::AudioClipBase*> (second))
            setFadeIn (*acb, {});

        if (auto* acb = dynamic_cast<te::AudioClipBase*> (&clip))
            setFadeOut (*acb, {});

        const bool isChord = dynamic_cast<te::ChordClip*> (&clip) != nullptr;
        setClipStart (*second, time, ! isChord, false);
        setClipEnd (clip, time, true);

        // A marker split in two numbers the second as the next marker
        if (auto* first = dynamic_cast<te::MarkerClip*> (&clip))
        {
            if (auto* next = dynamic_cast<te::MarkerClip*> (second))
            {
                auto id = edit.getMarkerManager().getNextUniqueID (first->getMarkerID());
                next->setMarkerID (id);

                if (first->getName() == (TRANS("Marker") + " " + juce::String (first->getMarkerID())))
                    next->setName (TRANS("Marker") + " " + juce::String (id));
                else
                    next->setName (nextName (first->getName()));
            }
        }

        // A looped clip's second half starts within its loop
        if (second->getLoopLengthBeats() > te::BeatDuration())
        {
            auto extra = juce::roundToInt (std::floor ((second->getOffsetInBeats() / second->getLoopLengthBeats()) + 0.00001));

            if (extra != 0)
            {
                auto offsetBeats = second->getOffsetInBeats() - (second->getLoopLengthBeats() * extra);
                setClipOffset (*second, te::TimeDuration::fromSeconds (offsetBeats.inBeats() / edit.tempoSequence.getBeatsPerSecondAt (second->getPosition().getStart())));
            }
        }

        return second;
    }

    juce::Array<te::Clip*> deleteRegion (te::ClipOwner& owner, te::TimeRange range, engine::EditSelection* selection)
    {
        juce::Array<te::Clip*> made;

        if (auto* track = dynamic_cast<te::Track*> (&owner))
        {
            track->setFrozen (false, te::Track::groupFreeze);
            track->setFrozen (false, te::Track::individualFreeze);
        }

        // The clips it covers, listed first (they change order as they're cut), done last first
        te::Clip::Array clips;

        for (auto c : owner.getClips())
            if (c->getPosition().time.overlaps (range))
                clips.add (c);

        const auto from = range.getStart().inSeconds(), to = range.getEnd().inSeconds();

        for (int i = clips.size(); --i >= 0;)
        {
            auto& clip = *clips.getUnchecked (i);

            if (auto* t = dynamic_cast<te::Track*> (clip.getParent()))
            {
                t->setFrozen (false, te::Track::groupFreeze);
                t->setFrozen (false, te::Track::individualFreeze);
            }

            EditSongWriter w (clip.edit);
            auto* n = w.nodeFor (clip.state);

            if (n == nullptr)
                continue;

            switch (song::covered (song::placeOf (*n), from, to))
            {
                case song::Covered::all:
                    removeClip (clip);
                    break;

                case song::Covered::middle:
                    if (auto* second = splitClip (clip, range.getStart()))
                    {
                        setClipStart (*second, range.getEnd(), true, false);
                        setClipEnd (clip, range.getStart(), true);
                        clip.deselect();
                        made.add (second);
                    }
                    break;

                case song::Covered::end:
                    song::trimAway (w, *n, from, to);
                    break;

                case song::Covered::none:
                    break;
            }
        }

        if (selection != nullptr)
            for (auto* c : made)
                selection->addToSelection (c);

        return made;
    }

    void setClipPosition (te::Clip& clip, te::ClipPosition position)
    {
        onClip (clip, [&] (EditSongWriter& w, const Node& n)
        {
            song::place (w, n, { position.getStart().inSeconds(), position.getEnd().inSeconds(), position.getOffset().inSeconds() });
        });
    }

    void setClipGain (te::Clip& clip, float db)
    {
        onClip (clip, [db] (EditSongWriter& w, const Node& n) { song::setClipGain (w, n, db); });
    }

    void setFadeIn (te::AudioClipBase& clip, te::TimeDuration d)
    {
        onClip (clip, [d] (EditSongWriter& w, const Node& n) { song::setFadeIn (w, n, d.inSeconds()); });
    }

    void setFadeOut (te::AudioClipBase& clip, te::TimeDuration d)
    {
        onClip (clip, [d] (EditSongWriter& w, const Node& n) { song::setFadeOut (w, n, d.inSeconds()); });
    }

    void setLoopRangeBeats (te::Clip& clip, te::BeatRange range)
    {
        const auto start = range.getStart().inBeats(), length = range.getLength().inBeats();

        if (auto* mc = dynamic_cast<te::MidiClip*> (&clip))
        {
            const auto clipBeats = mc->getLengthInBeats().inBeats();
            onClip (clip, [&] (EditSongWriter& w, const Node& n) { song::setMidiLoop (w, n, start, length, clipBeats); });
        }
        else if (auto* acb = dynamic_cast<te::AudioClipBase*> (&clip))
        {
            const auto loopBeats = acb->getLoopInfo().getNumBeats();
            onClip (clip, [&] (EditSongWriter& w, const Node& n) { song::setAudioLoop (w, n, start, length, loopBeats); });
        }
        else
        {
            clip.setLoopRangeBeats (range);
        }
    }

    void disableLooping (te::Clip& clip)
    {
        te::Clip::Ptr hold (&clip);

        if (auto* mc = dynamic_cast<te::MidiClip*> (&clip))
        {
            if (! mc->isLooping())
                return;

            auto pos = mc->getPosition();
            auto offsetBeats = mc->getLoopStartBeats() + mc->getOffsetInBeats();
            pos.time = pos.time.withEnd (std::min (mc->getTimeOfRelativeBeat (mc->getLoopLengthBeats()), pos.getEnd()));
            pos.offset = mc->getTimeOfRelativeBeat (toDuration (offsetBeats)) - pos.getStart();

            // No loop (a loop of no time, which is none in beats), then the place
            setLoopRangeBeats (clip, {});
            setClipPosition (clip, pos);
        }
        else if (auto* acb = dynamic_cast<te::AudioClipBase*> (&clip))
        {
            auto pos = acb->getPosition();

            // The loop as it's kept, in beats or in time (not as the clip's getters give it,
            // which go by whichever it loops by)
            auto kept = [&clip] (const juce::Identifier& name) { return static_cast<double> (clip.state.getProperty (name, 0.0)); };

            if (acb->getAutoTempo())
            {
                pos.time = pos.time.withEnd (acb->getTimeOfRelativeBeat (te::BeatDuration::fromBeats (kept (te::IDs::loopLengthBeats))));
                pos.offset = toDuration (acb->getTimeOfRelativeBeat (te::BeatDuration::fromBeats (kept (te::IDs::loopStartBeats)))) - toDuration (pos.getStart());
                setLoopRangeBeats (clip, {});
            }
            else
            {
                pos.time = pos.time.withEnd (pos.time.getStart() + te::TimeDuration::fromSeconds (kept (te::IDs::loopLength)));
                pos.offset = te::TimeDuration::fromSeconds (kept (te::IDs::loopStart));

                if (acb->getSourceLength() > 0s)
                    onClip (clip, [] (EditSongWriter& w, const Node& n) { song::setAudioLoopTime (w, n, 0.0, 0.0); });
            }

            setClipPosition (clip, pos);

            if (acb->getPosition().getLength() > acb->getMaximumLength())
                setClipLength (clip, acb->getMaximumLength(), true);
        }
        else
        {
            clip.disableLooping();
        }
    }
    void setProperty (te::Edit& edit, const juce::ValueTree& state, const juce::Identifier& name, const juce::var& value, bool undoable)
    {
        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (state))
            song::setProperty (w, *n, name.toString().toStdString(), toText (value),
                               undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
        else    // not part of the song (yet): written as it always was
            juce::ValueTree (state).setProperty (name, value, undoable ? &edit.getUndoManager() : nullptr);
    }

    void removeProperty (te::Edit& edit, const juce::ValueTree& state, const juce::Identifier& name, bool undoable)
    {
        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (state))
            song::removeProperty (w, *n, name.toString().toStdString(), undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
        else
            juce::ValueTree (state).removeProperty (name, undoable ? &edit.getUndoManager() : nullptr);
    }

    void appendChild (te::Edit& edit, const juce::ValueTree& parent, const juce::ValueTree& child, bool undoable)
    {
        insertChild (edit, parent, child, -1, undoable);
    }

    void insertChild (te::Edit& edit, const juce::ValueTree& parent, const juce::ValueTree& child, int index, bool undoable)
    {
        EditSongWriter w (edit);
        auto* n = w.nodeFor (parent);

        if (n == nullptr || child.getParent().isValid())
        {
            juce::ValueTree (parent).addChild (child, index, undoable ? &edit.getUndoManager() : nullptr);
            return;
        }

        // On the end for an index out of range, as juce::ValueTree::addChild puts it
        const auto at = index < 0 || (size_t) index > n->numChildren() ? n->numChildren() : (size_t) index;
        auto op = Op::insert (n->path(), at, toNode (child));
        op.source = std::make_shared<juce::ValueTree> (child);
        w.apply (op, undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
    }

    void removeChild (te::Edit& edit, const juce::ValueTree& child, bool undoable)
    {
        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (child); n != nullptr && n->parent() != nullptr)
            w.apply (Op::erase (n->parent()->path(), (size_t) n->parent()->indexOf (*n)), undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
        else if (auto parent = child.getParent(); parent.isValid())
            parent.removeChild (child, undoable ? &edit.getUndoManager() : nullptr);
    }

    te::MidiNote* addNote (te::MidiClip& clip, const song::NewNote& note)
    {
        auto& list = clip.getSequence();

        {
            EditSongWriter w (clip.edit);

            if (auto* n = w.nodeFor (list.state))
                song::addNote (w, *n, note);
            else
                return nullptr;
        }

        // The note's the last child of the sequence; Tracktion's list may be in another order
        for (int i = list.state.getNumChildren(); --i >= 0;)
            if (auto v = list.state.getChild (i); v.hasType (te::IDs::NOTE))
            {
                for (auto n : list.getNotes())
                    if (n->state == v)
                        return n;

                break;
            }

        return nullptr;
    }

    void setNote (te::MidiClip& clip, te::MidiNote& note, int pitch, double startBeat, double lengthBeats)
    {
        EditSongWriter w (clip.edit);

        if (auto* n = w.nodeFor (note.state))
            song::setNote (w, *n, pitch, startBeat, lengthBeats);
    }

    void removeNote (te::MidiClip& clip, te::MidiNote& note)
    {
        EditSongWriter w (clip.edit);

        if (auto* n = w.nodeFor (note.state))
            song::removeNote (w, *n);
    }

    namespace
    {
        song::Writer::Undo undoOf (bool undoable)    { return undoable ? song::Writer::Undo::yes : song::Writer::Undo::no; }
    }

    void setVelocity (te::MidiClip& clip, size_t note, int velocity, bool undoable)
    {
        EditSongWriter w (clip.edit);

        if (auto* seq = w.nodeFor (clip.getSequence().state); seq != nullptr && note < seq->numChildren())
            song::setVelocity (w, seq->child (note), velocity, undoOf (undoable));
    }

    void addController (te::MidiClip& clip, double beat, int type, int value, bool undoable)
    {
        EditSongWriter w (clip.edit);

        if (auto* seq = w.nodeFor (clip.getSequence().state))
            song::addController (w, *seq, beat, type, value, undoOf (undoable));
    }

    void setController (te::MidiClip& clip, size_t change, double beat, int value, bool undoable)
    {
        EditSongWriter w (clip.edit);

        if (auto* seq = w.nodeFor (clip.getSequence().state); seq != nullptr && change < seq->numChildren())
            song::setController (w, seq->child (change), beat, value, undoOf (undoable));
    }

    void removeController (te::MidiClip& clip, size_t change, bool undoable)
    {
        EditSongWriter w (clip.edit);

        if (auto* seq = w.nodeFor (clip.getSequence().state); seq != nullptr && change < seq->numChildren())
            song::removeController (w, seq->child (change), undoOf (undoable));
    }

    void removeControllersBetween (te::MidiClip& clip, int type, double from, double to, bool undoable)
    {
        EditSongWriter w (clip.edit);

        if (auto* seq = w.nodeFor (clip.getSequence().state))
            song::removeControllersBetween (w, *seq, type, from, to, undoOf (undoable));
    }

    void clearPoints (te::AutomationCurve& curve)
    {
        EditSongWriter w (curve.edit);

        if (auto* n = w.nodeFor (curve.state))
            song::clearPoints (w, *n);
    }

    void replaceNotes (te::MidiClip& clip, const std::vector<song::NewNote>& notes, bool undoable)
    {
        EditSongWriter w (clip.edit);

        if (auto* n = w.nodeFor (clip.getSequence().state))
            song::replaceNotes (w, *n, notes, undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
    }
    //==============================================================================
    bool insertDevice (te::PluginList& list, const te::Plugin::Ptr& device, int index, engine::EditSelection* sm)
    {
        if (device == nullptr || ! device->state.isValid())
            return false;

        auto& edit = device->edit;
        auto* owner = list.getOwnerTrack();

        // What Tracktion refuses, it still refuses (and says so)
        if (auto ft = dynamic_cast<te::FolderTrack*> (owner); ft != nullptr && ! ft->willAcceptPlugin (*device))
        {
            edit.engine.getUIBehaviour().showWarningMessage (TRANS("Can't add this kind of plugin to a folder track"));
            return false;
        }

        if ((owner == nullptr && ! device->canBeAddedToMaster()) || (owner != nullptr && ! owner->canContainPlugin (device.get())))
        {
            edit.engine.getUIBehaviour().showWarningMessage (TRANS("Can't add this kind of plugin to the master list"));
            return false;
        }

        if (! list.canInsertPlugin())
            return false;

        EditSongWriter w (edit);
        auto* listNode = w.nodeFor (list.state);
        auto parent = device->state.getParent();

        // One in a rack, or one from somewhere the engine doesn't see, goes as Tracktion puts it
        if (listNode == nullptr || parent.hasType (te::IDs::PLUGININSTANCE) || (parent.isValid() && w.nodeFor (device->state) == nullptr))
        {
            list.insertPlugin (device, index, nullptr);
            const bool placed = device->state.getParent() == list.state;

            if (placed && sm != nullptr)
                sm->selectOnly (device.get());

            return placed;
        }

        if (parent.isValid())
            song::moveDevice (w, *w.nodeFor (device->state), *listNode, index);
        else
            song::insertDevice (w, *listNode, toNode (device->state), index, std::make_shared<juce::ValueTree> (device->state));

        const bool in = device->state.getParent() == list.state;

        if (in && sm != nullptr)
            sm->selectOnly (*device);

        return in;
    }

    // A new device's node put in by the engine's edits, or (for a list the engine doesn't
    // take it in, where `tracktions` says) made as Tracktion makes one and put in its way
    static te::Plugin* addMade (te::PluginList& list, const juce::ValueTree& state, int index, engine::EditSelection* sm,
                                const std::function<bool (te::Track*)>& tracktions,
                                const std::function<te::Plugin::Ptr()>& makeAsTracktion)
    {
        auto& edit = list.getEdit();
        const auto id = te::EditItemID::fromID (state);
        EditSongWriter w (edit);
        auto* listNode = w.nodeFor (list.state);

        if (listNode == nullptr || tracktions (list.getOwnerTrack()))
        {
            auto p = makeAsTracktion();
            return p != nullptr && insertDevice (list, p, index, sm) ? p.get() : nullptr;
        }

        if (! list.canInsertPlugin())
            return nullptr;

        song::insertDevice (w, *listNode, toNode (state), index, std::make_shared<juce::ValueTree> (state));

        auto p = te::findPluginForID (edit, id);

        if (p != nullptr && sm != nullptr)
            sm->selectOnly (*p);

        return p.get();
    }

    te::Plugin* addDevice (te::PluginList& list, const juce::String& type, int index, engine::EditSelection* sm,
                           const std::function<void (juce::ValueTree&)>& setUp)
    {
        auto& edit = list.getEdit();
        auto state = DeviceRegistry::newState (edit, type);

        if (setUp)
            setUp (state);

        // A folder's list (which takes only a few of Tracktion's own), or the song's output
        // for a freeze point: as Tracktion puts one in
        return addMade (list, state, index, sm,
                        [&] (te::Track* owner) { return dynamic_cast<te::FolderTrack*> (owner) != nullptr
                                                           || (owner == nullptr && type == te::FreezePointPlugin::xmlTypeName); },
                        [&] { return edit.getPluginCache().createNewPlugin (state); });
    }

    te::Plugin* addHostedDevice (te::PluginList& list, const juce::PluginDescription& d, int index, engine::EditSelection* sm)
    {
        auto& edit = list.getEdit();
        auto state = DeviceRegistry::newHostedState (edit, d);

        // Tracktion's own hosting (or a format Elsewhere's hosts don't play), and a folder's
        // list: as Tracktion makes and puts one in
        return addMade (list, state, index, sm,
                        [&] (te::Track* owner) { return ! HostedPlugin::shouldMake (edit.engine, state)
                                                           || dynamic_cast<te::FolderTrack*> (owner) != nullptr; },
                        [&] { return edit.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, d); });
    }

    void removeDevice (te::Plugin& device)
    {
        EditSongWriter w (device.edit);

        if (auto* n = w.nodeFor (device.state); n != nullptr && ! device.state.getParent().hasType (te::IDs::PLUGININSTANCE))
            song::removeDevice (w, *n);
        else
            device.removeFromParent();
    }

    void deleteDevice (te::Plugin& device)
    {
        // The engine takes it out with what goes with it (its window and selection go as the
        // views hear of it)
        {
            EditSongWriter w (device.edit);

            if (auto* n = w.nodeFor (device.state))
                return song::deleteDevice (w, *n);
        }

        // Not in the song: what Tracktion does for a device going, then the device taken out
        if (auto mpl = device.getMacroParameterList())
            mpl->hideMacroParametersFromTracks();

        for (auto t : te::getAllTracks (device.edit))
            t->hideAutomatableParametersForSource (device.itemID);

        PluginWindows::close (device);
        device.deselect();
        removeDevice (device);
    }

    void setDeviceEnabled (te::Plugin& device, bool on)
    {
        EditSongWriter w (device.edit);

        if (auto* n = w.nodeFor (device.state))
            song::setDeviceEnabled (w, *n, on);
        else
            device.setEnabled (on || ! device.canBeDisabled());
    }
    //==============================================================================
    void setClipName (te::Clip& clip, const juce::String& name)
    {
        // Just the clip: its file keeps its name (a song keeps its files by path, and a
        // collaborator's copy goes by it too)
        setProperty (clip.edit, clip.state, te::IDs::name, name, true);
    }

    void setClipMuted (te::Clip& clip, bool muted)
    {
        EditSongWriter w (clip.edit);

        if (auto* n = w.nodeFor (clip.state))
            song::setClipMuted (w, *n, muted);
    }

    void setClipName (te::Edit& edit, uint64_t clipId, const juce::String& name)
    {
        EditSongWriter w (edit);

        if (auto* clip = song::clipWithId (w.root(), clipId))
            song::setProperty (w, *clip, "name", name.toStdString());
    }

    void setAutoTempo (te::AudioClipBase& clip, bool on)       { setProperty (clip.edit, clip.state, te::IDs::autoTempo, on, true); }

    void setRecordedBeats (te::AudioClipBase& clip, double numBeats, double bpm)
    {
        auto loopInfo = clip.state.getChildWithName (te::IDs::LOOPINFO);

        if (! loopInfo.isValid())
            return;

        setProperty (clip.edit, loopInfo, te::IDs::numBeats, numBeats, true);
        setProperty (clip.edit, loopInfo, te::IDs::bpm, bpm, true);
    }
    void setReversed (te::AudioClipBase& clip, bool on)        { setProperty (clip.edit, clip.state, te::IDs::isReversed, on, true); }

    void setPitchChange (te::AudioClipBase& clip, float semitones)
    {
        setProperty (clip.edit, clip.state, te::IDs::pitchChange, juce::jlimit (-48.0f, 48.0f, semitones), true);
    }

    void setTimeStretchMode (te::AudioClipBase& clip, te::TimeStretcher::Mode mode)
    {
        setProperty (clip.edit, clip.state, te::IDs::elastiqueMode, (int) te::TimeStretcher::checkModeIsAvailable (mode), true);

        if (clip.isLooping() && ! clip.canLoop())
            disableLooping (clip);
    }

    void setSpeedRatio (te::AudioClipBase& clip, double ratio)
    {
        if (clip.getAutoTempo())
            return;

        // The loop scaled with the speed, then set as Tracktion sets a loop in time
        const auto factor = clip.getSpeedRatio() / ratio;
        const auto loopStart = clip.getLoopStart() * factor;
        const auto loopLength = clip.getLoopLength() * factor;

        ratio = juce::jlimit (te::ClipConstants::speedRatioMin, te::ClipConstants::speedRatioMax, ratio);
        setProperty (clip.edit, clip.state, te::IDs::speed, ratio, true);

        if (auto sourceLength = clip.getSourceLength(); sourceLength > 0s)
        {
            const auto start = juce::jlimit (0_tp, te::toPosition (sourceLength) / clip.getSpeedRatio(), loopStart);
            const auto length = juce::jlimit (0_td, sourceLength * 50.0 / clip.getSpeedRatio(), loopLength);
            onClip (clip, [&] (EditSongWriter& w, const Node& n) { song::setAudioLoopTime (w, n, start.inSeconds(), length.inSeconds()); });
        }
    }

    bool moveClip (te::Clip& clip, te::ClipTrack& to)
    {
        if (clip.getClipTrack() == &to || ! clip.canBeAddedTo (to) || to.isFrozen (te::Track::anyFreeze))
            return false;

        if (to.getClips().size() >= clip.edit.engine.getEngineBehaviour().getEditLimits().maxClipsInTrack)
        {
            clip.edit.engine.getUIBehaviour().showWarningMessage (TRANS("Can't add any more clips to this track!"));
            return false;
        }

        te::Clip::Ptr holder (&clip);
        EditSongWriter w (clip.edit);
        auto* n = w.nodeFor (clip.state);
        auto* t = w.nodeFor (to.state);

        if (n == nullptr || t == nullptr)
            return clip.moveTo (to);

        song::moveClip (w, *n, *t);
        to.changed();
        return clip.state.getParent() == to.state;
    }

    //==============================================================================
    void setTempo (te::TempoSetting& tempo, double bpm, float curve)
    {
        auto& edit = tempo.getEdit();
        const auto newBpm = juce::jlimit (te::TempoSetting::minBPM, te::TempoSetting::maxBPM, bpm);
        const auto newCurve = juce::jlimit (-1.0f, 1.0f, curve);

        if (newBpm == tempo.getBpm() && newCurve == tempo.getCurve())
            return;

        te::EditTimecodeRemapperSnapshot snap;
        snap.savePreChangeState (edit);

        {
            EditSongWriter w (edit);

            if (auto* n = w.nodeFor (tempo.state))
                song::setTempo (w, *n, newBpm, (double) newCurve);
            else
                return tempo.set (tempo.getStartBeat(), newBpm, newCurve, true);
        }

        tempo.changed();
        snap.remapEdit (edit);
    }

    void setBpm (te::TempoSetting& tempo, double bpm)       { setTempo (tempo, bpm, tempo.getCurve()); }
    void setCurve (te::TempoSetting& tempo, float curve)    { setTempo (tempo, tempo.getBpm(), curve); }

    te::TempoSetting::Ptr insertTempo (te::TempoSequence& sequence, te::BeatPosition beat, double bpm, float curve)
    {
        {
            EditSongWriter w (sequence.edit);

            if (auto* n = w.nodeFor (sequence.getState()))
                song::insertTempo (w, *n, beat.inBeats(), bpm, (double) curve);
            else
                return sequence.insertTempo (beat, bpm, curve);
        }

        return sequence.getTempoAt (beat);
    }

    te::TimeSigSetting::Ptr insertTimeSig (te::TempoSequence& sequence, te::BeatPosition beat)
    {
        // (through time and back, as Tracktion has always found the beat)
        const auto onBeat = sequence.toBeats (sequence.toTime (beat));

        {
            EditSongWriter w (sequence.edit);

            if (auto* n = w.nodeFor (sequence.getState()))
                song::insertTimeSignature (w, *n, onBeat.inBeats());
            else
                return sequence.insertTimeSig (beat);
        }

        return sequence.getNumTimeSigs() > 0 ? &sequence.getTimeSigAt (te::roundToNearestBeat (onBeat)) : nullptr;
    }

    void setTimeSignature (te::TimeSigSetting& sig, const juce::String& text)
    {
        if (! text.containsChar ('/'))
            return;

        const auto numerator = text.upToFirstOccurrenceOf ("/", false, false).trim().getIntValue();
        const auto denominator = text.fromLastOccurrenceOf ("/", false, false).trim().getIntValue();
        EditSongWriter w (sig.edit);

        if (auto* n = w.nodeFor (sig.state))
            song::setTimeSignature (w, *n, numerator, denominator);
        else
            sig.setStringTimeSig (text);
    }

    //==============================================================================
    juce::CachedValue<float>* storedValueOf (te::AutomatableParameter& p)
    {
        auto* owner = &p.automatableEditElement;

        if (auto* s = dynamic_cast<StoredParameters*> (owner))
            return s->storedValueOf (p);

        if (auto* v = dynamic_cast<te::VolumeAndPanPlugin*> (owner))
            return &p == v->volParam.get() ? &v->volume : &p == v->panParam.get() ? &v->pan : nullptr;

        if (auto* send = dynamic_cast<te::AuxSendPlugin*> (owner))
            return &p == send->gain.get() ? &send->gainLevel : nullptr;

        if (auto* lfo = dynamic_cast<te::LFOModifier*> (owner))
        {
            const std::pair<te::AutomatableParameter*, juce::CachedValue<float>*> stored[] =
                { { lfo->waveParam.get(), &lfo->wave }, { lfo->syncTypeParam.get(), &lfo->syncType }, { lfo->rateParam.get(), &lfo->rate },
                  { lfo->rateTypeParam.get(), &lfo->rateType }, { lfo->depthParam.get(), &lfo->depth }, { lfo->bipolarParam.get(), &lfo->bipolar },
                  { lfo->phaseParam.get(), &lfo->phase }, { lfo->offsetParam.get(), &lfo->offset } };

            for (auto& [param, value] : stored)
                if (param == &p)
                    return value;
        }

        if (auto* m = dynamic_cast<te::Modifier*> (owner); m != nullptr && &p == m->enabledParam.get())
            return &m->enabled;

        return nullptr;
    }

    void setParameter (te::AutomatableParameter& p, float value)
    {
        // What Tracktion's parameter would keep: within its range and steps, with what modulates it
        const auto range = p.getValueRange();
        auto kept = p.snapToState (range.clipValue (value));

        if (const auto modifier = p.getCurrentModifierValue(); modifier != 0.0f)
            kept = p.snapToState (range.clipValue (kept + modifier));

        if (kept != p.getCurrentValue())
            if (auto* stored = storedValueOf (p))
                setProperty (p.getEdit(), stored->getValueTree(), stored->getPropertyID(), kept, true);

        p.setParameter (value, juce::sendNotification);
    }

    void setNormalisedParameter (te::AutomatableParameter& p, float normalised)
    {
        setParameter (p, p.valueRange.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, normalised)));
    }

    void setVolumeDb (te::VolumeAndPanPlugin& v, float db)         { setSliderPos (v, Fader::positionFromDecibels (db)); }
    void setSliderPos (te::VolumeAndPanPlugin& v, float position)  { setParameter (*v.volParam, juce::jlimit (0.0f, 1.0f, position)); }

    void setPan (te::VolumeAndPanPlugin& v, float pan)
    {
        if (pan >= -0.005f && pan <= 0.005f)
            pan = 0.0f;

        setParameter (*v.panParam, juce::jlimit (-1.0f, 1.0f, pan));
    }

    //==============================================================================
    int addPoint (te::AutomationCurve& curve, te::TimePosition time, float value, float curveValue)
    {
        auto& edit = curve.edit;

        if (curve.timeBase == te::AutomationCurve::TimeBase::time && ! curve.state.getParent().isValid()
             && EditSongWriter (edit).nodeFor (curve.parentState) != nullptr)
            appendChild (edit, curve.parentState, curve.state, true);   // in it goes, the very one, with its first point

        EditSongWriter w (edit);
        auto* n = w.nodeFor (curve.state);

        if (n == nullptr || curve.timeBase != te::AutomationCurve::TimeBase::time)
            return curve.addPoint (time, value, curveValue, &edit.getUndoManager());

        return (int) song::addPoint (w, *n, time.inSeconds(), value, curveValue);
    }

    void removePoint (te::AutomationCurve& curve, int index)
    {
        auto& edit = curve.edit;

        {
            EditSongWriter w (edit);
            auto* n = w.nodeFor (curve.state);

            if (n == nullptr)
                return curve.removePoint (index, &edit.getUndoManager());

            if (index >= 0)
                song::removePoint (w, *n, (size_t) index);
        }

        if (curve.getNumPoints() == 0 && curve.state.getParent() == curve.parentState)
            removeChild (edit, curve.state, true);      // out with its last point
    }

    int movePoint (te::AutomationCurve& curve, te::AutomatableParameter& param, int index, te::TimePosition time, float value, bool removeInterveningPoints)
    {
        auto& edit = curve.edit;
        EditSongWriter w (edit);
        auto* n = w.nodeFor (curve.state);

        if (n == nullptr || curve.timeBase != te::AutomationCurve::TimeBase::time)
            return curve.movePoint (param, index, time, value, removeInterveningPoints, &edit.getUndoManager());

        return song::movePoint (w, *n, index, time.inSeconds(), param.getValueRange().clipValue (param.snapToState (value)), removeInterveningPoints);
    }

    //==============================================================================
    namespace
    {
        void setOutput (te::AudioTrack& track, const juce::String& destination)
        {
            EditSongWriter w (track.edit);

            if (auto* n = w.nodeFor (track.state))
                song::setTrackOutput (w, *n, destination.toStdString());
            else
                track.getOutput().setOutputToDeviceID (destination);
        }
    }

    void setOutputToTrack (te::AudioTrack& track, te::AudioTrack* destination)
    {
        EditSongWriter w (track.edit);
        auto* n = w.nodeFor (track.state);
        auto* e = w.nodeFor (track.edit.state);
        auto* d = destination != nullptr ? w.nodeFor (destination->state) : nullptr;

        if (n == nullptr || e == nullptr || (destination != nullptr && d == nullptr))
            return track.getOutput().setOutputToTrack (destination);

        song::setOutputToTrack (w, *e, *n, d);
    }

    void setOutputToDeviceID (te::AudioTrack& track, const juce::String& deviceId)     { setOutput (track, deviceId); }
    void setOutputToNone (te::AudioTrack& track)                                        { setOutput (track, "(none)"); }

    void setOutputToDefaultDevice (te::AudioTrack& track, bool isMidi)
    {
        setOutput (track, isMidi ? te::DeviceManager::getDefaultMidiOutDeviceName (false)
                                 : te::DeviceManager::getDefaultAudioOutDeviceName (false));
    }

    //==============================================================================
    void setSidechainSource (te::Plugin& device, te::EditItemID source)
    {
        EditSongWriter w (device.edit);

        if (auto* n = w.nodeFor (device.state))
            song::setSidechainSource (w, *n, juce::String ((juce::int64) source.getRawID()).toStdString());
        else
            device.setSidechainSourceID (source);
    }

    void guessSidechainWires (te::Plugin& device)
    {
        juce::StringArray ins;
        device.getChannelNames (&ins, nullptr);
        EditSongWriter w (device.edit);

        if (auto* n = w.nodeFor (device.state))
            song::addSidechainWires (w, *n, ins.size());
        else
            device.guessSidechainRouting();
    }

    //==============================================================================
    uint64_t insertModulator (OpenSong& song, uint64_t track, const std::string& type, int index)
    {
        if (auto* t = song.tracktionTrack (track))
            if (auto m = insertModulator (*t, juce::ValueTree (juce::Identifier (type)), index, nullptr))
                return m->itemID.getRawID();

        return 0;
    }

    te::Modifier::Ptr insertModulator (te::Track& track, juce::ValueTree v, int index, engine::EditSelection* sm)
    {
        auto* list = track.getModifierList();

        if (list == nullptr)
            return {};

        auto& edit = track.edit;
        const auto listState = track.state.getChildWithName (te::IDs::MODIFIERS);

        {
            EditSongWriter w (edit);

            if (w.nodeFor (listState) == nullptr || ! te::ModifierList::isModifier (v.getType()))
            {
                auto m = list->insertModifier (v, index, nullptr);

                if (m != nullptr && sm != nullptr)
                    sm->selectOnly (m.get());

                return m;
            }

            if (v.getParent().isValid())
                removeChild (edit, v, true);

            if (! te::EditItemID::fromID (v).isValid())
                v.setProperty (te::IDs::id, (juce::int64) w.newItemId(), nullptr);   // (free, not in the song yet)

            if (auto* l = w.nodeFor (listState))
                song::insertModulator (w, *l, std::shared_ptr<const Node> (toNode (v)), index, std::make_shared<juce::ValueTree> (v));
        }

        for (auto m : list->getModifiers())
            if (m->state == v)
            {
                if (sm != nullptr)
                    sm->selectOnly (m);

                return m;
            }

        return {};
    }

    //==============================================================================
    void setFrozen (te::AudioTrack& track, bool frozen)
    {
        if (track.isFrozen (te::Track::individualFreeze) == frozen)
            return;

        if (frozen && track.getOutput().getDestinationTrack() != nullptr)
        {
            track.edit.engine.getUIBehaviour().showWarningMessage (TRANS("Tracks which output to another track can't themselves be frozen; "
                                                                         "instead, you should freeze the track they input into."));
            return;
        }

        setProperty (track.edit, track.state, te::IDs::frozenIndividually, frozen, false);
    }

    //==============================================================================
    tl::expected<te::InputDeviceInstance::Destination*, juce::String>
        setTarget (te::InputDeviceInstance& input, te::EditItemID target, bool only, bool undoable, std::optional<int> index)
    {
        auto& edit = input.edit;
        auto* um = undoable ? &edit.getUndoManager() : nullptr;

        if (te::findTrackForID (edit, target) == nullptr && te::findClipSlotForID (edit, target) == nullptr)
            return {};

        if (input.isRecording())
            return tl::unexpected (TRANS("Can't change tracks whilst recording is active"));

        {
            EditSongWriter w (edit);
            auto* n = w.nodeFor (input.state);

            if (n == nullptr || input.owner.isTrackDevice())
                return input.setTarget (target, only, um, index);

            song::setInputTarget (w, *n, target.toString().toStdString(), only, index,
                                  undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
        }

        if (input.destinations.isEmpty())
            return {};

        return input.destinations[input.destinations.size() - 1];
    }

    juce::Result removeTarget (te::InputDeviceInstance& input, te::EditItemID target, bool undoable)
    {
        auto& edit = input.edit;

        if (input.isRecording())
            return juce::Result::fail (TRANS("Can't change tracks whilst recording is active"));

        EditSongWriter w (edit);
        auto* n = w.nodeFor (input.state);

        if (n == nullptr || input.owner.isTrackDevice())
            return input.removeTarget (target, undoable ? &edit.getUndoManager() : nullptr);

        song::removeInputTarget (w, *n, target.toString().toStdString(), undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
        return juce::Result::ok();
    }

    void setRecordingEnabled (te::InputDeviceInstance& input, te::EditItemID target, bool armed)
    {
        EditSongWriter w (input.edit);

        if (auto* n = w.nodeFor (input.state))
            song::setInputArmed (w, *n, target.toString().toStdString(), armed);
        else
            input.setRecordingEnabled (target, armed);
    }

    //==============================================================================
    namespace
    {
        /** Where a device's settings for the song are kept: its node in the song, found from the
            device (made in the edit's inputs if it isn't there yet), or why it can't be. */
        tl::expected<const Node*, juce::String> inputNodeOf (EditSongWriter& w, te::Edit& edit, te::InputDevice& device,
                                                             bool refusedWhileRecording = true)
        {
            if (device.isTrackDevice())
                return tl::unexpected (juce::String ("a track's own input is still Tracktion's"));

            if (refusedWhileRecording && edit.getTransport().isRecording())
                return tl::unexpected (TRANS("Can't change tracks whilst recording is active"));

            const auto state = edit.getEditInputDevices().getInstanceStateForInputDevice (device);

            if (auto* n = w.nodeFor (state))
                return n;

            return tl::unexpected (juce::String ("the input isn't in the song"));
        }
    }

    juce::Result setTarget (te::Edit& edit, te::InputDevice& device, te::EditItemID target, bool only, bool undoable, std::optional<int> index)
    {
        if (te::findTrackForID (edit, target) == nullptr && te::findClipSlotForID (edit, target) == nullptr)
            return juce::Result::fail ("no such track or slot");

        EditSongWriter w (edit);
        const auto n = inputNodeOf (w, edit, device);

        if (! n)
            return juce::Result::fail (n.error());

        song::setInputTarget (w, **n, target.toString().toStdString(), only, index,
                              undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
        return juce::Result::ok();
    }

    juce::Result removeTarget (te::Edit& edit, te::InputDevice& device, te::EditItemID target, bool undoable)
    {
        EditSongWriter w (edit);
        const auto n = inputNodeOf (w, edit, device);

        if (! n)
            return juce::Result::fail (n.error());

        song::removeInputTarget (w, **n, target.toString().toStdString(), undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
        return juce::Result::ok();
    }

    juce::Result setRecordingEnabled (te::Edit& edit, te::InputDevice& device, te::EditItemID target, bool armed)
    {
        // (armed or disarmed while recording, as Tracktion's instances let it be)
        EditSongWriter w (edit);

        // A track's own input armed where the song has it going (kept by its track and kind;
        // routing one is still Tracktion's, as it switches the track's device on and off)
        if (device.isTrackDevice())
        {
            const auto source = te::EditItemID::fromString (device.getName());
            const auto kind = device.getDeviceType() == te::InputDevice::trackMidiDevice ? "MIDI" : "audio";

            for (auto v : edit.state.getChildWithName (te::IDs::INPUTDEVICES))
                if (v.hasType (te::IDs::INPUTDEVICE) && te::EditItemID::fromProperty (v, te::IDs::sourceTrack) == source
                     && v[te::IDs::type].toString() == kind)
                    if (auto* n = w.nodeFor (v))
                    {
                        song::setInputArmed (w, *n, target.toString().toStdString(), armed);
                        return juce::Result::ok();
                    }

            return juce::Result::fail ("the track's input doesn't go anywhere");
        }

        const auto n = inputNodeOf (w, edit, device, false);

        if (! n)
            return juce::Result::fail (n.error());

        song::setInputArmed (w, **n, target.toString().toStdString(), armed);
        return juce::Result::ok();
    }

    std::vector<InputRoutes> songInputRoutes (te::Edit& edit)
    {
        std::vector<InputRoutes> found;
        EditSongWriter songNow (edit);
        const auto* songInputs = songNow.nodeFor (edit.state.getChildWithName (te::IDs::INPUTDEVICES));

        if (songInputs == nullptr)
            return found;

        auto& dm = edit.engine.getDeviceManager();

        // (a track's own input kept by its track and kind, as the device manager hasn't it)
        auto deviceFor = [&] (const Node& n) -> te::InputDevice*
        {
            if (const auto source = std::string (n.get ("sourceTrack")); ! source.empty())
            {
                const auto id = te::EditItemID::fromRawID ((uint64_t) std::strtoull (source.c_str(), nullptr, 10));

                for (auto* t : te::getAudioTracks (edit))
                    if (t->itemID == id)
                        return std::string (n.get ("type")) == "MIDI" ? static_cast<te::InputDevice*> (&t->getMidiInputDevice())
                                                                      : static_cast<te::InputDevice*> (&t->getWaveInputDevice());

                return nullptr;
            }

            return dm.findInputDeviceForID (juce::String::fromUTF8 (std::string (n.get ("deviceID")).c_str()));
        };

        for (size_t i = 0; i < songInputs->numChildren(); ++i)
        {
            auto& n = songInputs->child (i);

            if (! n.hasType ("INPUTDEVICE"))
                continue;

            auto* d = deviceFor (n);

            if (d == nullptr)
                continue;

            InputRoutes routes { d, {} };

            for (size_t k = 0; k < n.numChildren(); ++k)
                if (auto& dest = n.child (k); dest.hasType ("INPUTDEVICEDESTINATION"))
                {
                    const auto t = std::string (dest.get ("targetID"));
                    const auto id = te::EditItemID::fromRawID ((uint64_t) std::strtoull (t.c_str(), nullptr, 10));

                    if (std::none_of (routes.targets.begin(), routes.targets.end(), [id] (auto& r) { return r.first == id; }))
                        routes.targets.push_back ({ id, inputs::isArmed (n, t) });
                }

            found.push_back (std::move (routes));
        }

        return found;
    }

    std::vector<InputGoing> inputsGoingTo (te::Edit& edit, te::EditItemID target)
    {
        std::vector<InputGoing> found;

        for (auto& routes : songInputRoutes (edit))
            if (routes.device->isEnabled())
                for (auto& [id, armed] : routes.targets)
                    if (id == target)
                        found.push_back ({ routes.device, armed });

        return found;
    }

    //==============================================================================
    void setLoopRange (te::Edit& edit, te::TimeRange range)
    {
        auto& transport = edit.getTransport();
        const auto latest = te::toPosition (edit.getLength() + te::Edit::getMaximumLength() * 0.75);
        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (transport.state))
            song::setLoopRange (w, *n, range.getStart().inSeconds(), range.getEnd().inSeconds(), latest.inSeconds());
        else
            transport.setLoopRange (range);
    }

    void setPutPosition (te::Edit& edit, double seconds)
    {
        auto& transport = edit.getTransport();
        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (transport.state))
            song::setPutPosition (w, *n, seconds);
        else
            transport.setPosition (te::TimePosition::fromSeconds (seconds));
    }

    void setLooping (te::Edit& edit, bool on)
    {
        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (edit.getTransport().state))
            return song::setLooping (w, *n, on);

        if (on)
            edit.recordingPunchInOut = false;

        edit.getTransport().looping = on;
    }

    void setPunching (te::Edit& edit, bool on)
    {
        EditSongWriter w (edit);

        if (auto* n = w.nodeFor (edit.getTransport().state))
            return song::setPunching (w, *n, on);

        if (on)
            edit.getTransport().looping = false;

        edit.recordingPunchInOut = on;
    }

    //==============================================================================
    namespace
    {
        te::ClipOwner* clipOwnerFor (OpenSong& song, uint64_t id)
        {
            if (auto* t = dynamic_cast<te::ClipTrack*> (song.tracktionTrack (id)))
                return t;

            return te::findClipSlotForID (song.tracktionEdit(), te::EditItemID::fromRawID (id));
        }
    }

    void removeClip (OpenSong& song, uint64_t clip)
    {
        if (auto* c = song.tracktionClip (clip))
            removeClip (*c);
    }

    bool moveClip (OpenSong& song, uint64_t clip, uint64_t track)
    {
        if (auto* c = song.tracktionClip (clip))
            if (auto* t = dynamic_cast<te::ClipTrack*> (song.tracktionTrack (track)))
                return moveClip (*c, *t);

        return false;
    }

    uint64_t insertMIDIClip (OpenSong& song, uint64_t owner, const juce::String& name, double start, double end)
    {
        if (auto* o = clipOwnerFor (song, owner))
            if (auto mc = edits::insertMIDIClip (*o, name, { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) }))
                return mc->itemID.getRawID();

        return 0;
    }

    void setLoopRangeBeats (OpenSong& song, uint64_t clip, double startBeat, double lengthBeats)
    {
        if (auto* c = song.tracktionClip (clip))
            setLoopRangeBeats (*c, { te::BeatPosition::fromBeats (startBeat), te::BeatDuration::fromBeats (lengthBeats) });
    }

    uint64_t copyClipOnto (OpenSong& song, uint64_t clip, uint64_t track, double start, bool onePass)
    {
        auto* c = song.tracktionClip (clip);
        auto* t = dynamic_cast<te::ClipTrack*> (song.tracktionTrack (track));

        if (c == nullptr || t == nullptr)
            return 0;

        auto& edit = song.tracktionEdit();
        auto state = c->state.createCopy();
        te::EditItemID::remapIDs (state, nullptr, edit);
        const auto at = te::TimePosition::fromSeconds (start);

        auto made = edits::insertClipWithState (*t, state);

        if (made == nullptr)
            return 0;

        setClipStart (*made, at, false, true);

        if (onePass && made->isLooping())
            setClipLength (*made, te::TimePosition::fromSeconds (song.tempo()->toSeconds ((made->getStartBeat() + made->getLoopLengthBeats()).inBeats())) - at, false);

        return made->itemID.getRawID();
    }

    uint64_t duplicateClip (OpenSong& song, uint64_t clip)
    {
        if (auto* c = song.tracktionClip (clip))
            if (auto copy = edits::duplicateClip (*c))
                return copy->itemID.getRawID();

        return 0;
    }

    void setClipStart (OpenSong& song, uint64_t clip, double seconds, bool preserveSync, bool keepLength)
    {
        if (auto* c = song.tracktionClip (clip))
            edits::setClipStart (*c, te::TimePosition::fromSeconds (seconds), preserveSync, keepLength);
    }

    void deleteTrack (OpenSong& song, uint64_t track)
    {
        if (auto* t = song.tracktionTrack (track))
            edits::deleteTrack (t);
    }

    uint64_t insertNewTrack (OpenSong& song, uint64_t preceding)
    {
        if (auto t = insertNewAudioTrack (song.tracktionEdit(), nullptr, song.tracktionTrack (preceding)))
            return t->itemID.getRawID();

        return 0;
    }

    uint64_t insertNewTrack (OpenSong& song, uint64_t folder, uint64_t preceding)
    {
        if (auto t = insertNewAudioTrack (song.tracktionEdit(), song.tracktionTrack (folder), song.tracktionTrack (preceding)))
            return t->itemID.getRawID();

        return 0;
    }

    void setPlaySpeed (OpenSong& song, uint64_t clip, double speed, bool stretch)
    {
        if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
        {
            setTimeStretchMode (*c, stretch ? te::TimeStretcher::defaultMode : te::TimeStretcher::disabled);
            setSpeedRatio (*c, speed);
        }
    }

    void warpToPoints (OpenSong& song, uint64_t clip, const std::vector<std::pair<double, double>>& points)
    {
        auto* c = dynamic_cast<te::WaveAudioClip*> (song.tracktionClip (clip));

        if (c == nullptr || points.size() < 2)
            return;

        // Warp time runs with the timeline, lined up with the file where the clip starts, so the
        // clip plays its warped copy from there at normal speed. The file before that point is
        // left unwarped (it isn't heard).
        const auto start = points.front().first, end = points.back().first, offset = points.front().second;
        auto& warp = c->getWarpTimeManager();
        warp.state.getChildWithName (te::IDs::WARPMARKERS).removeAllChildren (nullptr);
        warp.insertMarker ({});

        for (auto& [t, s] : points)
            if (s > 1.0e-9)
                warp.insertMarker ({ te::TimePosition::fromSeconds (s), te::TimePosition::fromSeconds (offset + t - start) });

        warp.setWarpEndMarkerTime (te::TimePosition::fromSeconds (offset + end - start));
        setTimeStretchMode (*c, te::TimeStretcher::defaultMode);
        c->setWarpTime (true);
        c->updateSourceFile();      // start rendering the warped copy it'll play
        setClipPosition (*c, { { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) },
                               te::TimeDuration::fromSeconds (offset) });
    }

    void setPitchChange (OpenSong& song, uint64_t clip, float semitones)
    {
        if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
            setPitchChange (*c, semitones);
    }

    uint64_t addDevice (OpenSong& song, uint64_t track, const juce::String& type, int index,
                        const std::function<void (juce::ValueTree&)>& setUp)
    {
        if (auto* t = song.tracktionTrack (track))
            if (auto* p = addDevice (t->pluginList, type, index, nullptr, setUp))
                return p->itemID.getRawID();

        return 0;
    }

    uint64_t addMasterDevice (OpenSong& song, const juce::String& type, int index)
    {
        if (auto* p = addDevice (song.tracktionEdit().getMasterPluginList(), type, index))
            return p->itemID.getRawID();

        return 0;
    }

    uint64_t insertNewFolder (OpenSong& song, uint64_t folder, uint64_t preceding, bool asSubmix)
    {
        if (auto f = insertNewFolderTrack (song.tracktionEdit(), song.tracktionTrack (folder), song.tracktionTrack (preceding), asSubmix))
            return f->itemID.getRawID();

        return 0;
    }

    void moveTrack (OpenSong& song, uint64_t track, uint64_t folder, uint64_t preceding)
    {
        if (auto* t = song.tracktionTrack (track))
            moveTrack (*t, song.tracktionTrack (folder), song.tracktionTrack (preceding));
    }

    void moveTracks (OpenSong& song, const std::vector<uint64_t>& ids, uint64_t target, song::Drop where,
                     const std::function<void (uint64_t, bool)>& moved)
    {
        juce::Array<te::Track*> tracks;

        for (auto id : ids)
            if (auto* t = song.tracktionTrack (id))
                tracks.add (t);

        if (auto* t = song.tracktionTrack (target); t != nullptr && ! tracks.isEmpty())
            moveTracks (song.tracktionEdit(), tracks, *t, where, [&] (te::Track& now, bool wasGrouped)
            {
                if (moved)
                    moved (now.itemID.getRawID(), wasGrouped);
            });
    }

    void ensureSends (OpenSong& song, uint64_t track)
    {
        if (auto* t = song.tracktionTrack (track))
            ensureSends (*t);
    }

    void removeSends (OpenSong& song, uint64_t track)
    {
        if (auto* t = song.tracktionTrack (track))
            removeSends (*t);
    }

    juce::File fileFromSource (OpenSong& song, std::string_view source)
    {
        return te::SourceFileReference::findFileFromString (song.tracktionEdit(), juce::String::fromUTF8 (source.data(), (int) source.size()));
    }

    std::string sourceForFile (OpenSong& song, const juce::File& file)
    {
        return te::SourceFileReference::findPathFromFile (song.tracktionEdit(), file, true).toStdString();
    }

    void deleteRegion (OpenSong& song, uint64_t track, double start, double end, EditSelection* sm)
    {
        if (auto* t = dynamic_cast<te::ClipTrack*> (song.tracktionTrack (track)))
            deleteRegion (*t, { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) }, sm);
    }

    uint64_t insertWaveClip (OpenSong& song, uint64_t track, const juce::String& name, const juce::File& file,
                             double start, double end, double offset, bool clearUnder)
    {
        if (auto* o = clipOwnerFor (song, track))
            if (auto clip = insertWaveClip (*o, name, file, { { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) },
                                                              te::TimeDuration::fromSeconds (offset) }, clearUnder))
                return clip->itemID.getRawID();

        return 0;
    }

    uint64_t insertMidiFile (OpenSong& song, uint64_t owner, const juce::File& file)
    {
        if (auto* o = clipOwnerFor (song, owner))
            if (auto clip = te::createClipFromFile (file, *o, te::MidiList::looksLikeMPEData (file)))
                return clip->itemID.getRawID();

        return 0;
    }

    void setAuxBusName (OpenSong& song, int bus, const juce::String& name)
    {
        song.tracktionEdit().setAuxBusName (bus, name);
    }

    uint64_t duplicateTrack (OpenSong& song, uint64_t track)
    {
        if (auto* t = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (track)))
            if (auto copy = edits::duplicateTrack (*t))
                return copy->itemID.getRawID();

        return 0;
    }

    uint64_t splitClip (OpenSong& song, uint64_t clip, double seconds)
    {
        if (auto* c = song.tracktionClip (clip); c != nullptr && dynamic_cast<te::ClipTrack*> (c->getTrack()) != nullptr)
            if (auto* second = splitClip (*c, te::TimePosition::fromSeconds (seconds)))
                return second->itemID.getRawID();

        return 0;
    }

    bool canLoop (OpenSong& song, uint64_t clip)
    {
        auto* c = song.tracktionClip (clip);
        return c != nullptr && c->canLoop();
    }

    bool isLooping (OpenSong& song, uint64_t clip)
    {
        auto* c = song.tracktionClip (clip);
        return c != nullptr && c->isLooping();
    }

    void setLooping (OpenSong& song, uint64_t clip, bool on)
    {
        auto* c = song.tracktionClip (clip);

        if (c == nullptr || ! c->canLoop() || c->isLooping() == on)
            return;

        if (on)
            setLoopRangeBeats (*c, { te::BeatPosition() + c->getOffsetInBeats(), c->getLengthInBeats() });
        else
            disableLooping (*c);
    }
    double fileBeats (OpenSong& song, uint64_t clip)
    {
        if (auto* acb = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
            return acb->getLoopInfo().getNumBeats();

        return 0.0;
    }
}

} // namespace elsewhere::engine
