// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditSongWriter.h"

// For the checks, which hold Tracktion's objects: the song edits made on one of them. The app
// makes these by the song's ids (SongEdits.h, OpenSong::change).

namespace elsewhere::engine::edits
{
namespace checks
{
    template <typename Object, typename Fn>
    void on (Object& o, Fn&& fn)
    {
        EditSongWriter w (o.edit);

        if (auto* n = w.nodeFor (o.state))
            fn (w, *n);
    }

    inline std::vector<const Node*> nodesFor (const EditSongWriter& w, const juce::Array<te::Track*>& tracks)
    {
        std::vector<const Node*> nodes;

        for (auto* t : tracks)
            nodes.push_back (t != nullptr ? w.nodeFor (*t) : nullptr);

        return nodes;
    }

    inline song::Writer::Undo undoOf (bool undoable)    { return undoable ? song::Writer::Undo::yes : song::Writer::Undo::no; }

    inline void setOutput (te::AudioTrack& track, const juce::String& destination)
    {
        EditSongWriter w (track.edit);

        if (auto* n = w.nodeFor (track.state))
            song::setTrackOutput (w, *n, destination.toStdString());
        else
            track.getOutput().setOutputToDeviceID (destination);
    }
}

/** A click on a track's solo button (see song::clickSolo). */
inline void clickSolo (te::Track& t, bool justOne)    { checks::on (t, [justOne] (auto& w, auto& n) { song::clickSolo (w, n, justOne); }); }

/** See song::movableTracks and song::canMoveTracks. */
inline juce::Array<te::Track*> movableTracks (te::Edit& edit, const juce::Array<te::Track*>& tracks)
{
    EditSongWriter w (edit);
    juce::Array<te::Track*> result;

    for (auto* n : song::movableTracks (w.root(), checks::nodesFor (w, tracks)))
        if (auto* t = w.trackFor (*n))
            result.add (t);

    return result;
}

inline bool canMoveTracks (te::Edit& edit, const juce::Array<te::Track*>& tracks, te::Track& target, song::Drop where)
{
    EditSongWriter w (edit);
    auto* n = w.nodeFor (target);
    return n != nullptr && song::canMoveTracks (w.root(), checks::nodesFor (w, tracks), *n, where);
}

inline void ensureSendsOnAllTracks (te::Edit& edit)
{
    EditSongWriter w (edit);
    song::ensureSendsOnAllTracks (w);
}

inline void setPreFader (te::Track& t, te::Plugin& send, bool pre)
{
    te::Plugin::Ptr keep (&send);
    EditSongWriter w (t.edit);
    auto* n = w.nodeFor (t);
    auto* s = w.nodeFor (send.state);

    if (n != nullptr && s != nullptr && s->parent() == n)
        song::setPreFader (w, *n, *s, pre);
}

/** A clip's gain (an audio clip's, or a MIDI clip's volume), see song::setClipGain. */
inline void setClipGain (te::Clip& clip, float db)
{
    checks::on (clip, [db] (EditSongWriter& w, const Node& n) { song::setClipGain (w, n, db); });
}

/** A note added to a MIDI clip's current take, at its end (see song::addNote); the
    note as Tracktion has it, or nullptr. */
inline te::MidiNote* addNote (te::MidiClip& clip, const song::NewNote& note)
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

/** A note of a MIDI clip moved, resized or another pitch (see song::setNote). */
inline void setNote (te::MidiClip& clip, te::MidiNote& note, int pitch, double startBeat, double lengthBeats)
{
    EditSongWriter w (clip.edit);

    if (auto* n = w.nodeFor (note.state))
        song::setNote (w, *n, pitch, startBeat, lengthBeats);
}

/** A note taken out of a MIDI clip (see song::removeNote). */
inline void removeNote (te::MidiClip& clip, te::MidiNote& note)
{
    EditSongWriter w (clip.edit);

    if (auto* n = w.nodeFor (note.state))
        song::removeNote (w, *n);
}

/** What the velocity and controller lanes change, in a MIDI clip's current take, each
    child named by where it is in the take (see song::setVelocity, addController,
    setController, removeController, removeControllersBetween). Undoable unless asked. */
inline void setVelocity (te::MidiClip& clip, size_t note, int velocity, bool undoable = true)
{
    EditSongWriter w (clip.edit);

    if (auto* seq = w.nodeFor (clip.getSequence().state); seq != nullptr && note < seq->numChildren())
        song::setVelocity (w, seq->child (note), velocity, checks::undoOf (undoable));
}

inline void addController (te::MidiClip& clip, double beat, int type, int value, bool undoable = true)
{
    EditSongWriter w (clip.edit);

    if (auto* seq = w.nodeFor (clip.getSequence().state))
        song::addController (w, *seq, beat, type, value, checks::undoOf (undoable));
}

inline void setController (te::MidiClip& clip, size_t change, double beat, int value, bool undoable = true)
{
    EditSongWriter w (clip.edit);

    if (auto* seq = w.nodeFor (clip.getSequence().state); seq != nullptr && change < seq->numChildren())
        song::setController (w, seq->child (change), beat, value, checks::undoOf (undoable));
}

inline void removeController (te::MidiClip& clip, size_t change, bool undoable = true)
{
    EditSongWriter w (clip.edit);

    if (auto* seq = w.nodeFor (clip.getSequence().state); seq != nullptr && change < seq->numChildren())
        song::removeController (w, seq->child (change), checks::undoOf (undoable));
}

inline void removeControllersBetween (te::MidiClip& clip, int type, double from, double to, bool undoable = true)
{
    EditSongWriter w (clip.edit);

    if (auto* seq = w.nodeFor (clip.getSequence().state))
        song::removeControllersBetween (w, *seq, type, from, to, checks::undoOf (undoable));
}

/** A curve's points all taken out (see song::clearPoints). */
inline void clearPoints (te::AutomationCurve& curve)
{
    EditSongWriter w (curve.edit);

    if (auto* n = w.nodeFor (curve.state))
        song::clearPoints (w, *n);
}

/** A MIDI clip's notes (its current take's) replaced (see song::replaceNotes). */
inline void replaceNotes (te::MidiClip& clip, const std::vector<song::NewNote>& notes, bool undoable = true)
{
    EditSongWriter w (clip.edit);

    if (auto* n = w.nodeFor (clip.getSequence().state))
        song::replaceNotes (w, *n, notes, undoable ? song::Writer::Undo::yes : song::Writer::Undo::no);
}

/** Mutes or unmutes a clip (see song::setClipMuted). */
inline void setClipMuted (te::Clip& clip, bool muted)
{
    EditSongWriter w (clip.edit);

    if (auto* n = w.nodeFor (clip.state))
        song::setClipMuted (w, *n, muted);
}

inline void setReversed (te::AudioClipBase& clip, bool on)    { setProperty (clip.edit, clip.state, te::IDs::isReversed, on, true); }

inline void setCurve (te::TempoSetting& tempo, float curve)    { setTempo (tempo, tempo.getBpm(), curve); }

/** A new tempo on a beat (see song::insertTempo); returns the tempo in force there. */
inline te::TempoSetting::Ptr insertTempo (te::TempoSequence& sequence, te::BeatPosition beat, double bpm, float curve)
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

/** A new time signature on the nearest beat (see song::insertTimeSignature); returns the
    one in force there. */
inline te::TimeSigSetting::Ptr insertTimeSig (te::TempoSequence& sequence, te::BeatPosition beat)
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

inline void setNormalisedParameter (te::AutomatableParameter& p, float normalised)
{
    setParameter (p, p.valueRange.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, normalised)));
}

/** A track's (or the master's) pan (-1 to 1, within half a percent of the middle taken as
    the middle). */
inline void setPan (te::VolumeAndPanPlugin& v, float pan)
{
    if (pan >= -0.005f && pan <= 0.005f)
        pan = 0.0f;

    setParameter (*v.panParam, juce::jlimit (-1.0f, 1.0f, pan));
}

/** An automation point moved (see song::movePoint), its value kept within the parameter's
    range and steps. */
inline int movePoint (te::AutomationCurve& curve, te::AutomatableParameter& param, int index, te::TimePosition time, float value, bool removeInterveningPoints)
{
    auto& edit = curve.edit;
    EditSongWriter w (edit);
    auto* n = w.nodeFor (curve.state);

    if (n == nullptr || curve.timeBase != te::AutomationCurve::TimeBase::time)
        return curve.movePoint (param, index, time, value, removeInterveningPoints, &edit.getUndoManager());

    return song::movePoint (w, *n, index, time.inSeconds(), param.getValueRange().clipValue (param.snapToState (value)), removeInterveningPoints);
}

/** Where a track's sound goes (see song::setTrackOutput): another track that plays clips,
    a device by its id, or the default audio or MIDI output. */
inline void setOutputToTrack (te::AudioTrack& track, te::AudioTrack* destination)
{
    EditSongWriter w (track.edit);
    auto* n = w.nodeFor (track.state);
    auto* e = w.nodeFor (track.edit.state);
    auto* d = destination != nullptr ? w.nodeFor (destination->state) : nullptr;

    if (n == nullptr || e == nullptr || (destination != nullptr && d == nullptr))
        return track.getOutput().setOutputToTrack (destination);

    song::setOutputToTrack (w, *e, *n, d);
}

inline void setOutputToDeviceID (te::AudioTrack& track, const juce::String& deviceId)    { checks::setOutput (track, deviceId); }

inline void setOutputToDefaultDevice (te::AudioTrack& track, bool isMidi)
{
    checks::setOutput (track, isMidi ? te::DeviceManager::getDefaultMidiOutDeviceName (false)
                                     : te::DeviceManager::getDefaultAudioOutDeviceName (false));
}

inline void setOutputToNone (te::AudioTrack& track)    { checks::setOutput (track, "(none)"); }

/** The track a device's sidechain comes from (none for an invalid id), and its wires
    guessed from the device's inputs (see song::addSidechainWires). */
inline void setSidechainSource (te::Plugin& device, te::EditItemID source)
{
    EditSongWriter w (device.edit);

    if (auto* n = w.nodeFor (device.state))
        song::setSidechainSource (w, *n, juce::String ((juce::int64) source.getRawID()).toStdString());
    else
        device.setSidechainSourceID (source);
}

inline void guessSidechainWires (te::Plugin& device)
{
    juce::StringArray ins;
    device.getChannelNames (&ins, nullptr);
    EditSongWriter w (device.edit);

    if (auto* n = w.nodeFor (device.state))
        song::addSidechainWires (w, *n, ins.size());
    else
        device.guessSidechainRouting();
}

} // namespace elsewhere::engine::edits
