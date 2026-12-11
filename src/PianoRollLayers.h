// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/SongEdits.h"
#include "engine/adapters/SongState.h"
#include "engine/adapters/SongTempo.h"

namespace elsewhere
{
//==============================================================================
/**
    The piano roll's view of more than one clip at once.

    The piano roll counts beats in the sequence of the clip it's editing (the target). Notes from
    any other clip are moved into those beats so they line up in song time: a note at beat b of
    clip c sits at b + beatShift (c, target).

    Other tracks' notes ("ghosts") are only the notes that actually play: inside the clip's span
    on the timeline, and repeated for each pass of a looping clip. Launcher (session) clips have no
    place on the timeline, so they neither show ghosts nor appear as one.
*/
namespace PianoRollLayers
{
    inline bool isOnTimeline (te::Clip& c)    { return c.getClipSlot() == nullptr; }

    /** Beats to add to a note in `from` to place it in the beats of `to`. */
    inline double beatShift (te::Clip& from, te::Clip& to)
    {
        if (! isOnTimeline (from) || ! isOnTimeline (to))
            return 0.0;

        auto* f = engine::nodeOf (from);
        auto* t = engine::nodeOf (to);

        if (f == nullptr || t == nullptr)
            return 0.0;

        const auto tempo = engine::tempoOf (from.edit);
        return engine::song::beatsOf (*f, *tempo).contentStart - engine::song::beatsOf (*t, *tempo).contentStart;
    }

    struct Ghost
    {
        te::MidiClip* clip = nullptr;
        const engine::Node* note = nullptr;    ///< the note in the song
        double start = 0.0, length = 0.0;   // in the target's beats
        int pitch = 0;
    };

    /** The playing notes of one clip, in the target's beats, that overlap [from, to), as the
        song has them. */
    inline void addPlayedNotes (te::MidiClip& c, double shift, double from, double to, std::vector<Ghost>& out)
    {
        if (auto* node = engine::nodeOf (c))
        {
            std::vector<engine::song::PlayedNote> played;
            engine::song::playedNotes (*node, *engine::tempoOf (c.edit), shift, from, to, played);

            for (auto& p : played)
                out.push_back ({ &c, p.note, p.start, p.length, p.pitch });
        }
    }

    /** The MIDI clips on the timeline that could show behind the target, in track order. */
    inline juce::Array<te::MidiClip*> getOtherClips (te::MidiClip& target, const juce::Array<te::MidiClip*>& exclude,
                                                    const std::set<te::EditItemID>& hiddenTracks)
    {
        juce::Array<te::MidiClip*> result;

        if (! isOnTimeline (target))
            return result;

        for (auto t : te::getAudioTracks (target.edit))
        {
            if (hiddenTracks.count (t->itemID) > 0)
                continue;

            for (auto c : t->getClips())
                if (auto mc = dynamic_cast<te::MidiClip*> (c))
                    if (mc != &target && ! exclude.contains (mc))
                        result.add (mc);
        }

        return result;
    }

    /** Ghost notes for the target's beats [from, to): every other timeline MIDI clip on a track that isn't hidden. */
    inline std::vector<Ghost> getGhosts (te::MidiClip& target, const juce::Array<te::MidiClip*>& exclude,
                                         const std::set<te::EditItemID>& hiddenTracks, double from, double to)
    {
        std::vector<Ghost> ghosts;

        for (auto c : getOtherClips (target, exclude, hiddenTracks))
            addPlayedNotes (*c, beatShift (*c, target), from, to, ghosts);

        return ghosts;
    }

    /** The audio tracks that have MIDI clips on the timeline, for choosing which ones show. */
    inline juce::Array<te::AudioTrack*> getTracksWithMidi (te::Edit& edit)
    {
        juce::Array<te::AudioTrack*> result;

        for (auto t : te::getAudioTracks (edit))
            for (auto c : t->getClips())
                if (dynamic_cast<te::MidiClip*> (c) != nullptr)
                {
                    result.add (t);
                    break;
                }

        return result;
    }
}
}
