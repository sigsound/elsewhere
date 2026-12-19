// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "EditViewState.h"
#include "NewTrack.h"
#include "Project.h"
#include "engine/adapters/FileInfo.h"
#include "engine/adapters/OpenSong.h"

namespace elsewhere
{
//==============================================================================
/**
    Audio and MIDI files brought into the song, by id: onto a track at a time, as new tracks
    (stems), into a Session slot, and a take recorded on a paired phone.
*/
namespace Imports
{
    inline bool playsClips (const engine::OpenSong& song, uint64_t track)
    {
        auto* n = song.track (track);
        return n != nullptr && engine::song::Track { *n }.kind() == engine::song::Track::Kind::audio;
    }

    /** A file onto a track at a time (seconds), as a step: audio copied into the project first.
        The new clip's id, or 0. */
    inline uint64_t importFile (engine::OpenSong& song, Project& project, const juce::File& f, uint64_t track, double time)
    {
        if (! playsClips (song, track) || ! f.existsAsFile())
            return 0;

        song.newStep ("Import " + f.getFileName());

        if (f.hasFileExtension (FileTypes::audio))
        {
            auto local = project.importAudioFile (f);
            auto af = engine::FileInfo::of (song.tracktionEdit().engine, local);

            if (! af->valid)
                return 0;

            return engine::edits::insertWaveClip (song, track, f.getFileNameWithoutExtension(), local, time, time + af->lengthInSeconds(), 0.0);
        }

        if (f.hasFileExtension (FileTypes::midi))
            if (const auto clip = engine::edits::insertMidiFile (song, track, f))
            {
                engine::edits::setClipStart (song, clip, time, false, true);
                return clip;
            }

        return 0;
    }

    /** A file into a Session slot, as a step, in place of what was there: audio loops follow
        the song's tempo. */
    inline void importFileToSlot (engine::OpenSong& song, Project& project, const juce::File& f, uint64_t slot)
    {
        song.newStep ("Import " + f.getFileName());

        if (auto* s = engine::song::slotWithId (song.root(), slot))
            if (auto* c = engine::song::clipInSlot (*s))
                engine::edits::removeClip (song, engine::OpenSong::idOf (*c));

        if (f.hasFileExtension (FileTypes::audio))
        {
            auto local = project.importAudioFile (f);
            auto af = engine::FileInfo::of (song.tracktionEdit().engine, local);

            if (! af->valid)
                return;

            if (const auto clip = engine::edits::insertWaveClip (song, slot, f.getFileNameWithoutExtension(), local, 0.0, af->lengthInSeconds(), 0.0, true))
            {
                if (auto* c = song.clip (clip))
                {
                    const auto path = c->path();
                    song.change ({}, [&] (engine::song::Writer& w)
                    {
                        if (auto* n = w.root().at (path))
                            engine::song::setAutoTempo (w, *n, true);
                    });
                }

                if (auto* c = song.clip (clip))
                {
                    const auto beats = engine::song::beatsOf (*c, *song.tempo());
                    engine::edits::setLoopRangeBeats (song, clip, 0.0, beats.end - beats.start);
                }
            }
        }
        else if (f.hasFileExtension (FileTypes::midi))
        {
            if (const auto clip = engine::edits::insertMidiFile (song, slot, f))
                if (auto* c = song.clip (clip))
                {
                    const auto beats = engine::song::beatsOf (*c, *song.tempo());
                    engine::edits::setLoopRangeBeats (song, clip, beats.start, beats.end - beats.start);
                }
        }
    }

    /** What making tracks from files found. */
    struct Made
    {
        juce::StringArray failed;       // couldn't be read
        double firstRate = 0.0;
        bool mixedRates = false;
        uint64_t lastTrack = 0;
    };

    /** A track for each file (stems), after `preceding`, as a step: named after the file
        (`originals`, before they were copied into the project as `local`), coloured by where it
        is, its clip at `start`; MIDI with the built-in instrument. No inputs, so twenty stems
        don't take twenty. */
    inline Made makeTracks (engine::OpenSong& song, const juce::Array<juce::File>& originals, const juce::Array<juce::File>& local,
                            double start, uint64_t preceding)
    {
        song.newStep ("Import " + juce::String (local.size()) + " files");
        Made made;

        for (int i = 0; i < local.size(); ++i)
        {
            auto f = local[i];
            const bool isMidi = f.hasFileExtension (FileTypes::midi);
            const auto id = engine::edits::insertNewTrack (song, made.lastTrack != 0 ? made.lastTrack : preceding);
            auto* n = song.track (id);

            if (n == nullptr)
                continue;

            int index = 0;

            for (auto& t : engine::song::tracksOf (song.root()))
            {
                if (&t.node == n)
                    break;

                if (t.kind() == engine::song::Track::Kind::audio)
                    ++index;
            }

            const auto path = n->path();
            const auto name = originals[i].getFileNameWithoutExtension().toStdString();

            song.change ({}, [&] (engine::song::Writer& w)
            {
                if (auto* t = w.root().at (path))
                {
                    engine::song::setName (w, *t, name);
                    engine::song::setColour (w, *w.root().at (path), EngineHelpers::trackColourFor (index).getARGB());
                    engine::song::ensureSlots (w, *w.root().at (path), engine::song::scenesOf (w.root()).size());
                    engine::song::ensureSends (w, *w.root().at (path));
                }
            });

            made.lastTrack = id;

            if (isMidi)
            {
                engine::edits::addDevice (song, id, EngineHelpers::defaultInstrumentType, 0);

                if (const auto clip = engine::edits::insertMidiFile (song, id, f))
                    engine::edits::setClipStart (song, clip, start, false, true);

                continue;
            }

            auto af = engine::FileInfo::of (song.tracktionEdit().engine, f);

            if (! af->valid)
            {
                made.failed.add (originals[i].getFileName());
                engine::edits::deleteTrack (song, id);
                made.lastTrack = 0;
                continue;
            }

            const auto rate = af->sampleRate;
            if (made.firstRate == 0.0) made.firstRate = rate;
            else if (! juce::approximatelyEqual (rate, made.firstRate)) made.mixedRates = true;

            // Stems play exactly as exported: no warping, no fades
            if (const auto clip = engine::edits::insertWaveClip (song, id, originals[i].getFileNameWithoutExtension(), f, start, start + af->lengthInSeconds(), 0.0))
                if (auto* c = song.clip (clip))
                {
                    const auto clipPath = c->path();
                    song.change ({}, [&] (engine::song::Writer& w)
                    {
                        if (auto* cn = w.root().at (clipPath))
                        {
                            engine::song::setAutoTempo (w, *cn, false);
                            engine::song::setProperty (w, *w.root().at (clipPath), "autoTempo", "0");
                            engine::song::setFadeIn (w, *w.root().at (clipPath), 0.0);
                            engine::song::setFadeOut (w, *w.root().at (clipPath), 0.0);
                        }
                    });
                }
        }

        return made;
    }

    /** A take recorded on a paired phone, onto that phone's own track (made the first time), at
        the beat it started, as a step; the track's name, or nothing. */
    inline juce::String addPhoneTake (EditViewState& view, const juce::File& f, double beat, const juce::String& phoneName)
    {
        auto& song = view.song();
        const auto name = "Somewhere (" + phoneName + ")";
        uint64_t track = 0;

        for (auto& t : engine::song::tracksOf (song.root()))
            if (t.kind() == engine::song::Track::Kind::audio && juce::String (std::string (t.name())) == name)
                track = t.id();

        if (track == 0)
            if ((track = NewTrack::add (view, false)) != 0)
                if (auto* n = song.track (track))
                {
                    const auto path = n->path();
                    song.change ({}, [&] (engine::song::Writer& w) { engine::song::setName (w, *w.root().at (path), name.toStdString()); });
                }

        if (track == 0)
            return {};

        song.newStep ("Somewhere take");
        auto af = engine::FileInfo::of (song.tracktionEdit().engine, f);
        const auto start = song.tempo()->toSeconds (beat);

        if (const auto clip = engine::edits::insertWaveClip (song, track, f.getFileNameWithoutExtension(), f, start, start + af->lengthInSeconds(), 0.0))
            if (auto* c = song.clip (clip))
            {
                const auto path = c->path();
                song.change ({}, [&] (engine::song::Writer& w)
                {
                    engine::song::setAutoTempo (w, *w.root().at (path), false);   // it was played at this tempo: no warping
                    engine::song::setProperty (w, *w.root().at (path), "autoTempo", "0");
                });
            }

        return name;
    }
}

} // namespace elsewhere
