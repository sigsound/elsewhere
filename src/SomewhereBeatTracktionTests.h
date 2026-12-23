// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SomewhereBeat.h"
#include "EngineHelpersTracktionTests.h"
#include "engine/adapters/DevicePluginTracktionTests.h"

namespace elsewhere
{
/** A beat from Somewhere built on Tracktion's tracks, as the app did before it built beats by
    id: kept for the checks, which build the same beat both ways and compare the songs. */
namespace SomewhereBeat
{
    namespace tracktionWay
    {
        using namespace SomewhereBeat;

        namespace detail
        {
            using namespace SomewhereBeat::detail;

        /** Puts the synth on the track, on its patch, with the controls Somewhere moved; false if it can't. */
        inline bool addSynth (te::Edit& edit, te::AudioTrack& track, const Beat::Synth& synth)
        {
            bool made = false;
            withSynth (synth.name, [&] (auto* type)
            {
                using Device = std::remove_pointer_t<decltype (type)>;
                if (auto* p = engine::edits::addDevice (track.pluginList, Device::xmlTypeName, 0))
                {
                    if (auto* d = deviceOf<Device> (p))
                    {
                        d->loadPatch (synth.patch, false);      // part of the import
                        for (auto& [id, value] : synth.params)
                            if (auto ap = d->plugin().getAutomatableParameterByID (id))
                                SongControl (*ap).set (ap->getValueRange().clipValue (value));

                        // The phone's pad, so wear can go back and forth with it; and Haze's wear itself
                        engine::edits::setProperty (d->plugin().edit, d->state, HazeDevice::somewherePadProp, synth.pad + 1, false);
                        if constexpr (std::is_same_v<Device, HazeDevice>)
                            if (synth.wear.isNotEmpty())
                                d->takeWear (synth.wear);
                        made = true;
                    }
                }
            });
            return made;
        }
        }

    struct Result
    {
        te::AudioTrack* drums = nullptr;
        te::AudioTrack* keys = nullptr;
        juce::Array<te::AudioTrack*> stems;
        juce::Array<te::AudioTrack*> keysBySound;   // with keys in several sounds: a track for each
        juce::StringArray missing;      // sounds that weren't found
        bool mixedKeys = false;         // keys in several sounds with no file per sound: they play from their stem
        double songBpm = 0.0;           // set when the song kept a tempo other than the beat's
        bool drumsPlay = false, keysPlay = false;
    };

        namespace detail
        {
            using namespace SomewhereBeat::detail;
        inline te::AudioTrack* newTrack (te::Edit& edit, te::Track* after, const juce::String& name)
        {
            auto track = engine::edits::insertNewAudioTrack (edit, nullptr, after);

            if (track == nullptr)
                return nullptr;

            engine::edits::setName (*track, name);
            engine::edits::setColour (*track, EngineHelpers::trackColourFor (te::getAudioTracks (edit).indexOf (track.get())));
            track->getClipSlotList().ensureNumberOfSlots (edit.getSceneList().getScenes().size());
            engine::edits::ensureSends (*track);
            return track.get();
        }

        inline te::MidiClip* addMidi (te::AudioTrack& track, const juce::File& midi, double start)
        {
            auto clip = te::createClipFromFile (midi, track, false);
            auto* mc = dynamic_cast<te::MidiClip*> (clip.get());

            if (mc != nullptr)
                engine::edits::setClipStart (*mc, te::TimePosition::fromSeconds (start), false, true);

            return mc;
        }

        /** A clip lasts the whole beat, not just to its last note, so it loops as on the phone. */
        inline void lastWholeBeat (te::Clip& clip, int steps)
        {
            if (steps <= 0)
                return;

            auto end = engine::toTime (clip.edit, engine::toBeats (clip.edit, clip.getPosition().getStart()) + steps / 4.0);

            if (end > clip.getPosition().getEnd())
                engine::edits::setClipEnd (clip, end, true);
        }

        /** A path the edit can find again when the project moves (relative inside the project). */
        inline juce::String pathFor (te::Edit& edit, const juce::File& f)
        {
            if (auto editFile = edit.editFileRetriever ? edit.editFileRetriever() : juce::File(); editFile != juce::File())
                if (f.isAChildOf (editFile.getParentDirectory()))
                    return f.getRelativePathFrom (editFile.getParentDirectory());

            return f.getFullPathName();
        }
    }

    /**
        Makes the beat's tracks after `after`. `stemFiles` are the stems as they'll be used
        (copied into the project), in the same order as beat.stems; `copy` copies a sound into
        the project. Sets the tempo too when the edit has no clips yet.
    */
    inline Result build (te::Edit& edit, const Beat& beat, const juce::Array<juce::File>& stemFiles, double start,
                         te::Track* after, const std::function<juce::File (const juce::File&)>& copy)
    {
        Result r;
        auto& um = edit.getUndoManager();
        auto sender = beat.senderFolder();
        bool empty = true;

        for (auto t : te::getAudioTracks (edit))
            if (! t->getClips().isEmpty())
                empty = false;

        if (beat.bpm > 0.0)
        {
            if (empty)
                engine::setSongBpm (edit, juce::jlimit (20.0, 999.0, beat.bpm));
            else if (std::abs (engine::songBpm (edit) - beat.bpm) > 0.01)
                r.songBpm = engine::songBpm (edit);
        }

        if (beat.beatMidi.existsAsFile())
        {
            if ((r.drums = detail::newTrack (edit, after, "Drums (" + beat.name + ")")) != nullptr)
            {
                after = r.drums;
                engine::edits::setProperty (r.drums->edit, r.drums->state, DrumTrack::trackProp, true, true);

                if (auto* p = engine::edits::addDevice (r.drums->pluginList, DrumsDevice::xmlTypeName, 0))
                {
                    bool all = true;



                    if (auto* d = deviceOf<DrumsDevice> (p))
                    {
                        d->setPlainVelocity (true);     // soft and hard steps as loud as on the phone

                        for (auto& s : beat.stems)
                        {
                            if (s.pad < 0)
                                continue;

                            if (auto f = soundFor (beat, s.pad, s.sound); f.existsAsFile())
                                d->setPadSample (s.pad, copy ? copy (f) : f);
                            else
                                r.missing.add (s.sound), all = false;
                        }
                    }

                    r.drumsPlay = all;
                }

                if (auto* mc = detail::addMidi (*r.drums, beat.beatMidi, start))
                    detail::lastWholeBeat (*mc, beat.steps);
            }
        }

        // A MIDI track with a file, played by the synth that played it on the phone; false when
        // a sample pad played it, as the stem then plays it instead
        auto addKeys = [&] (const juce::File& midi, int pad, const juce::String& trackName) -> std::pair<te::AudioTrack*, bool>
        {
            auto* track = detail::newTrack (edit, after, trackName);
            bool plays = false;

            if (track == nullptr)
                return { nullptr, false };

            after = track;

            if (auto* synth = beat.synthFor (pad))
                plays = detail::addSynth (edit, *track, *synth);

            if (auto* mc = detail::addMidi (*track, midi, start))
                detail::lastWholeBeat (*mc, beat.steps);

            return { track, plays };
        };

        // A sound's name, from its one-shot ("03 Marimba.wav")
        auto soundName = [&beat] (int pad)
        {
            if (auto* synth = beat.synthFor (pad))
                return synth->name + " " + synth->patchName;

            if (pad == beat.keysPad && beat.keysSound.isNotEmpty())
                return beat.keysSound;

            if (auto f = soundInBeat (beat, pad, {}); f.existsAsFile())
                return f.getFileNameWithoutExtension().fromFirstOccurrenceOf (" ", false, false);

            return "Sound " + juce::String (pad + 1);
        };

        if (beat.keysMidi.existsAsFile())
        {
            const bool split = beat.keysPads.size() > 1 && beat.keysMidiBySound.size() == beat.keysPads.size();

            if (split)
            {
                r.keysPlay = true;

                for (auto pad : beat.keysPads)
                {
                    auto name = soundName (pad);
                    auto [track, plays] = addKeys (beat.keysMidiBySound.at (pad), pad, "Keys " + name + " (" + beat.name + ")");

                    if (track != nullptr)
                        r.keysBySound.add (track);

                    r.keysPlay = r.keysPlay && plays && track != nullptr;
                }

                r.keys = r.keysBySound.getFirst();
            }
            else
            {
                auto [track, plays] = addKeys (beat.keysMidi, beat.keysPad, "Keys (" + beat.name + ")");
                r.keys = track;

                // One synth can't play notes in several sounds: the stem has them right
                r.mixedKeys = beat.keysPads.size() > 1;
                r.keysPlay = plays && ! r.mixedKeys;
            }
        }

        for (size_t i = 0; i < beat.stems.size() && (int) i < stemFiles.size(); ++i)
        {
            auto& s = beat.stems[i];
            auto af = engine::FileInfo::of (edit.engine, stemFiles[(int) i]);

            if (! af->valid)
                continue;

            auto* track = detail::newTrack (edit, after, s.file.getFileNameWithoutExtension());

            if (track == nullptr)
                continue;

            after = track;
            r.stems.add (track);

            if (auto clip = engine::edits::insertWaveClip (*track, s.file.getFileNameWithoutExtension(), stemFiles[(int) i],
                                                           { { te::TimePosition::fromSeconds (start), te::TimeDuration::fromSeconds (af->lengthInSeconds()) }, {} }))
            {
                engine::edits::setAutoTempo (*clip, false);
                engine::edits::setFadeIn (*clip, {});
                engine::edits::setFadeOut (*clip, {});
            }

            // Whichever version plays, the other is there but muted
            bool midiPlays = s.pad < 0 ? (r.keys != nullptr && r.keysPlay) : (r.drums != nullptr && r.drumsPlay);
            engine::edits::setMuted (*track, midiPlays);
        }

        if (r.drums != nullptr) engine::edits::setMuted (*r.drums, ! r.drumsPlay && ! r.stems.isEmpty());
        if (r.keys != nullptr)  engine::edits::setMuted (*r.keys, ! r.keysPlay && ! r.stems.isEmpty());

        for (auto* t : r.keysBySound)
            engine::edits::setMuted (*t, ! r.keysPlay && ! r.stems.isEmpty());
        for (auto* t : r.keysBySound)  engine::edits::setMuted (*t, ! r.keysPlay && ! r.stems.isEmpty());
        return r;
    }
    }
}

} // namespace elsewhere
