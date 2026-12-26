// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../engine/adapters/EditSongWriterTracktionTests.h"
#include "DrumTrack.h"

namespace elsewhere
{
//==============================================================================
/**
    Drum sections on Tracktion's tracks and clips, and their watcher on Tracktion's tree, as
    the app had them before it worked on the song by id: kept for the checks that compare
    against them, and that build songs with them.
*/
namespace DrumTrack
{
    inline bool isSection (const te::Clip& c)          { return isSection (c.state); }
    inline bool isDrumTrack (const te::Track& t)      { return (bool) t.state.getProperty (trackProp, false); }
    /** The note map for the track: its chosen layout, or automatic from its instrument. */
    inline std::function<int (drums::Piece)> noteMapFor (te::Track& track)
    {
        const auto chosen = track.state.getProperty (noteMapProp).toString();

        if (chosen == "gm")  return drums::gmNote;
        if (chosen == "c1")  return chromaticNote;

        if (chosen.containsChar (','))
        {
            auto notes = parseCustomMap (chosen);
            if (notes.size() == (int) drums::Piece::count)
                return [notes] (drums::Piece p) { return notes[(int) p]; };
        }

        for (auto p : track.pluginList)
            if (p->isSynth())
                return p->getPluginType() == "elsewhereDrums" ? std::function<int (drums::Piece)> (elsewhereDrumsNote)
                                                            : std::function<int (drums::Piece)> (drums::gmNote);

        return drums::gmNote;
    }

    //==============================================================================
    /** Rewrites a section's notes from its settings. By default this joins the current undo
        transaction; pass nullptr for changes that shouldn't be undoable (a collaborator's). */
    inline void regenerate (te::MidiClip& clip, std::optional<juce::UndoManager*> undo = std::nullopt)
    {
        if (! isSection (clip) || clip.getTrack() == nullptr)
            return;

        auto& edit = clip.edit;
        auto* um = undo ? *undo : &edit.getUndoManager();
        const int beatsPerBar = juce::jmax (1, edit.tempoSequence.getTimeSig (0)->numerator.get());

        // Sections don't loop or offset: the pattern follows the section's own position
        if (um != nullptr)
        {
            if (clip.isLooping())
                engine::edits::disableLooping (clip);
            if (clip.getPosition().getOffset() != te::TimeDuration())
                engine::edits::setClipOffset (clip, {});
        }

        const auto start = clip.getStartBeat().inBeats();
        const auto length = (clip.getEndBeat() - clip.getStartBeat()).inBeats();
        const auto hits = drums::generate (readSettings (clip.state), start, length, beatsPerBar);
        const auto map = noteMapFor (*clip.getTrack());

        std::vector<engine::song::NewNote> notes;
        notes.reserve (hits.size());

        for (auto& h : hits)
            notes.push_back ({ map (h.piece), h.beat, h.length, juce::jlimit (1, 127, juce::roundToInt (h.velocity * 127.0f)) });

        engine::edits::replaceNotes (clip, notes, um != nullptr);
    }

    /** Creates a section on a drum track. */
    inline te::MidiClip* createSection (te::AudioTrack& track, double startBeat, double endBeat,
                                        const juce::String& label = "Verse", drums::Style style = drums::Style::rock, int seed = 0)
    {
        auto& ts = track.edit.tempoSequence;
        auto clip = engine::edits::insertMIDIClip (track, label, { ts.toTime (te::BeatPosition::fromBeats (startBeat)),
                                                           ts.toTime (te::BeatPosition::fromBeats (endBeat)) });
        if (clip == nullptr)
            return nullptr;

        auto& edit = track.edit;
        const auto& v = clip->state;
        engine::edits::setProperty (edit, v, Props::section, true, false);
        engine::edits::setProperty (edit, v, Props::label, label, false);
        engine::edits::setProperty (edit, v, Props::style, (int) style, false);
        engine::edits::setProperty (edit, v, Props::seed, seed > 0 ? seed : juce::Random::getSystemRandom().nextInt (1000000) + 1, false);
        regenerate (*clip);
        return clip.get();
    }

    /** Turns a section into an ordinary MIDI clip (keeps its notes). */
    inline void convertToMidi (te::MidiClip& clip)
    {
        // The section flag goes first, so removing the rest doesn't regenerate anything
        engine::edits::removeProperty (clip.edit, clip.state, Props::section, true);

        for (int i = clip.state.getNumProperties(); --i >= 0;)
        {
            auto name = clip.state.getPropertyName (i);
            if (Props::isSettingsProperty (name))
                engine::edits::removeProperty (clip.edit, clip.state, name, true);
        }
    }

    //==============================================================================
    /**
        Keeps sections' notes in step with their settings and position, for local edits and
        collaborators' alike (section notes aren't synced: each machine generates them). Local
        regeneration joins the edit's undo transaction; undo/redo restores notes with settings.
    */
    class Watcher : private juce::ValueTree::Listener
    {
    public:
        Watcher (te::Edit& e, std::function<bool()> applyingRemote)
            : edit (e), isRemote (std::move (applyingRemote))
        {
            edit.state.addListener (this);
        }

        ~Watcher() override     { edit.state.removeListener (this); }

    private:
        te::Edit& edit;
        std::function<bool()> isRemote;
        bool busy = false;

        bool shouldIgnore() const
        {
            return busy || edit.isLoading() || edit.getUndoManager().isPerformingUndoRedo();
        }

        void regenerateState (const juce::ValueTree& clipState)
        {
            if (shouldIgnore() || ! isSection (clipState))
                return;

            if (auto clip = dynamic_cast<te::MidiClip*> (te::findClipForID (edit, te::EditItemID::fromID (clipState))))
            {
                const juce::ScopedValueSetter<bool> svs (busy, true);
                const bool remote = isRemote && isRemote();
                regenerate (*clip, remote ? std::optional<juce::UndoManager*> (nullptr) : std::nullopt);
            }
        }

        void regenerateTrack (const juce::ValueTree& trackState)
        {
            if (shouldIgnore() || ! (bool) trackState.getProperty (trackProp, false))
                return;

            for (auto c : trackState)
                if (c.hasType (te::IDs::MIDICLIP) && isSection (c))
                    regenerateState (c);
        }

        /** Sections are placed in seconds and filled in beats: a tempo or time signature change
            changes how many beats each one holds. Every copy of a shared project regenerates its
            own notes, so they must follow the tempo whenever it changes, or two copies end up
            with notes made at different tempos. */
        void regenerateAll()
        {
            if (shouldIgnore())
                return;

            for (auto t : te::getAudioTracks (edit))
                regenerateTrack (t->state);
        }

        static bool isTempoMap (const juce::ValueTree& v)
        {
            return v.hasType (te::IDs::TEMPO) || v.hasType (te::IDs::TIMESIG);
        }

        void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& prop) override
        {
            if (isTempoMap (v))
                return regenerateAll();

            // A different kit note layout for the whole track
            if (prop == noteMapProp && v.hasType (te::IDs::TRACK))
                return regenerateTrack (v);

            if (! v.hasType (te::IDs::MIDICLIP) || ! isSection (v))
                return;

            // Settings changed, or the section was moved/resized
            if (Props::isSettingsProperty (prop) || prop == te::IDs::start || prop == te::IDs::length || prop == te::IDs::offset)
                regenerateState (v);
        }

        void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child) override
        {
            if (isTempoMap (child))
                return regenerateAll();

            // A new instrument on a drum track: its note layout may differ
            if (child.hasType (te::IDs::PLUGIN) && parent.hasType (te::IDs::TRACK))
                regenerateTrack (parent);
        }

        void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int) override
        {
            if (isTempoMap (child))
                return regenerateAll();

            if (child.hasType (te::IDs::PLUGIN) && parent.hasType (te::IDs::TRACK))
                regenerateTrack (parent);
        }
    };
}

} // namespace elsewhere
