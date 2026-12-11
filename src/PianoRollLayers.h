// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/SongEdits.h"
#include "engine/adapters/OpenSong.h"

#include <set>

namespace elsewhere
{
//==============================================================================
/**
    The piano roll's view of more than one clip at once, from the song.

    The piano roll counts beats in the sequence of the clip it's editing (the target). Notes from
    any other clip are moved into those beats so they line up in song time: a note at beat b of
    clip c sits at b + beatShift (c, target).

    Other tracks' notes ("ghosts") are only the notes that actually play: inside the clip's span
    on the timeline, and repeated for each pass of a looping clip. Launcher (session) clips have no
    place on the timeline, so they neither show ghosts nor appear as one.
*/
namespace PianoRollLayers
{
    using engine::Node;

    /** Whether a clip's in the Arrangement (on its track), not in a Session slot or a take. */
    inline bool isOnTimeline (const Node& clip)
    {
        return clip.parent() != nullptr && engine::song::Track::isTrack (*clip.parent());
    }

    inline bool isMidi (const Node& clip)
    {
        engine::song::Clip::Kind k;
        return engine::song::Clip::kindOf (clip, k) && k == engine::song::Clip::Kind::midi;
    }

    /** Beats to add to a note in `from` to place it in the beats of `to`. */
    inline double beatShift (const Node& from, const Node& to, const engine::TempoMap& tempo)
    {
        if (! isOnTimeline (from) || ! isOnTimeline (to))
            return 0.0;

        return engine::song::beatsOf (from, tempo).contentStart - engine::song::beatsOf (to, tempo).contentStart;
    }

    struct Ghost
    {
        uint64_t clip = 0;                  ///< the clip's id
        const Node* note = nullptr;         ///< the note in the song
        double start = 0.0, length = 0.0;   // in the target's beats
        int pitch = 0;
    };

    /** The playing notes of one clip, in the target's beats, that overlap [from, to). */
    inline void addPlayedNotes (const Node& c, const engine::TempoMap& tempo, double shift, double from, double to, std::vector<Ghost>& out)
    {
        std::vector<engine::song::PlayedNote> played;
        engine::song::playedNotes (c, tempo, shift, from, to, played);
        const auto id = engine::song::Clip { c }.id();

        for (auto& p : played)
            out.push_back ({ id, p.note, p.start, p.length, p.pitch });
    }

    /** The MIDI clips on the timeline that could show behind the target, in track order. */
    inline std::vector<const Node*> getOtherClips (const engine::OpenSong& song, const Node& target, const std::vector<uint64_t>& exclude,
                                                   const std::set<uint64_t>& hiddenTracks)
    {
        std::vector<const Node*> result;

        if (! isOnTimeline (target))
            return result;

        for (auto* t : song.tracks())
        {
            if (engine::OpenSong::isFolder (*t) || hiddenTracks.count (engine::OpenSong::idOf (*t)) > 0)
                continue;

            for (auto* c : engine::song::Track { *t }.clips())
                if (c != &target && isMidi (*c)
                     && std::find (exclude.begin(), exclude.end(), engine::song::Clip { *c }.id()) == exclude.end())
                    result.push_back (c);
        }

        return result;
    }

    /** Ghost notes for the target's beats [from, to): every other timeline MIDI clip on a track that isn't hidden. */
    inline std::vector<Ghost> getGhosts (const engine::OpenSong& song, const Node& target, const std::vector<uint64_t>& exclude,
                                         const std::set<uint64_t>& hiddenTracks, double from, double to)
    {
        std::vector<Ghost> ghosts;
        const auto tempo = song.tempo();

        for (auto* c : getOtherClips (song, target, exclude, hiddenTracks))
            addPlayedNotes (*c, *tempo, beatShift (*c, target, *tempo), from, to, ghosts);

        return ghosts;
    }

    /** The tracks that have MIDI clips on the timeline, for choosing which ones show. */
    inline std::vector<const Node*> getTracksWithMidi (const engine::OpenSong& song)
    {
        std::vector<const Node*> result;

        for (auto* t : song.tracks())
            if (! engine::OpenSong::isFolder (*t))
                for (auto* c : engine::song::Track { *t }.clips())
                    if (isMidi (*c))
                    {
                        result.push_back (t);
                        break;
                    }

        return result;
    }
}
}
