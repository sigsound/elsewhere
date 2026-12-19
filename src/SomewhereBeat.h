// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "Mixing.h"
#include "devices/DrumsDevice.h"
#include "devices/HazeDevice.h"
#include "devices/ModularDevice.h"
#include "devices/MonoDevice.h"
#include "devices/OrganicDevice.h"
#include "devices/PolyDevice.h"
#include "drums/DrumTrack.h"
#include "engine/adapters/FileInfo.h"
#include "engine/adapters/SongTempo.h"
#include "engine/adapters/SongDevice.h"
#include "engine/adapters/SongControl.h"

namespace elsewhere
{
//==============================================================================
/**
    Beats sent from Somewhere. Its Export to Elsewhere writes one folder per beat:

        <phone's folder>/Beats/2026-10-05 21.04.10 Beat P1 120bpm/
            01 Kick.wav ... 16 Zap.wav      one stem per pad, all starting at bar 1
            17 Keys Piano.wav               the keys, played by their pad's sound (when there are notes)
            Beat.mid                        the drum steps: pad 1 = C1 (36), soft and hard velocities
            Keys.mid                        the keys as ordinary notes (when there are notes)
            Keys 03.mid ...                 with keys in more than one sound: the notes each one plays,
                                            numbered by its pad
            Sounds/01 Kick.wav ...          each sound the beat plays (a one-shot), bounced with its pad's settings
            beat.somewhere.json             tempo, swing, patterns, keysSound, keysPad (the sound most
                                            keys play), keysPads (every one, when there's more than one),
                                            keysSynth (when the keys play a synth: { pad (17-21), synth
                                            "Haze", "Poly", "Organic", "Mono" or "Modular", patch,
                                            patchName, params { id: value }, and for Haze its wear: the
                                            text HazeWear::save writes }: the one playing most),
                                            keysSynths (every synth the keys play, in that form),
                                            and "sounds":
                                            [{ pad (1-based), name, file (relative to the folder) }]

    Beats sent before Sounds/ was added have no one-shots of their own: then a pad's sound is
    found among the samples the phone sent (beside Beats, each with a .somewhere.json that
    names it), which never include its built-in kit sounds.

    Dropping or importing the folder (or the files in it) makes:
      - a drum track playing Beat.mid through Elsewhere Drums, each pad loaded with its sound,
        so the beat can be edited as MIDI;
      - a MIDI track with Keys.mid: keys played by one of its synths get that Elsewhere device,
        on the same patch with the same settings; keys in several sounds get a track per sound,
        from its own MIDI file. Keys played on a sample pad have no instrument (sampling is
        Somewhere's job), so they play from their stem and the MIDI track is there to edit;
      - an audio track per stem, exactly as exported.
    The MIDI tracks play when every sound they need was found; then the stems are muted.
    Otherwise the stems play and the MIDI track is muted, so the beat never plays twice.
*/
namespace SomewhereBeat
{
    inline constexpr const char* infoFileName = "beat.somewhere.json";
    inline constexpr int keysStemNumber = DrumsDevice::numPads + 1;

    struct Stem
    {
        juce::File file;
        int pad = -1;               // 0-15, or -1 for the keys
        juce::String sound;         // the sound's name ("NN <sound>.wav")
    };

    struct Beat
    {
        juce::File folder;
        juce::String name, keysSound;
        int keysPad = -1;           // 0-15: the pad whose sound plays the keys (most of them)
        std::vector<int> keysPads;  // 0-15: every sound the keys play, when there's more than one
        std::map<int, juce::File> keysMidiBySound;  // pad -> "Keys NN.mid", the notes in that sound
        struct Synth
        {
            int pad = -1;           // as a "pad" after the 16 (16: "Keys 17.mid")
            juce::String name, patchName;   // "Haze", "Poly", "Organic", "Mono" or "Modular"
            int patch = 0;
            std::vector<std::pair<juce::String, float>> params;     // controls moved away from the patch
            juce::String wear;      // Haze: how the phone's instrument has worn in (HazeWear::save)
        };
        std::vector<Synth> synths;  // the synths the keys play, each in a "pad" of its own

        const Synth* synthFor (int pad) const
        {
            for (auto& s : synths)
                if (s.pad == pad)
                    return &s;
            return nullptr;
        }
        std::map<int, juce::File> sounds;   // pad (0-15) -> its one-shot, from "sounds"
        double bpm = 0.0;
        int steps = 0;              // sixteenths
        std::vector<Stem> stems;    // in pad order, the keys last
        juce::File beatMidi, keysMidi;

        /** The folder Somewhere writes everything else into (its samples sit here). */
        juce::File senderFolder() const     { return folder.getParentDirectory().getParentDirectory(); }
    };

    namespace detail
    {
        // The synths Somewhere's keys can play, by the name it gives them, and what to do with each
        template <typename Fn>
        bool withSynth (const juce::String& name, Fn&& fn)
        {
            if (name == "Haze")     { fn ((HazeDevice*) nullptr); return true; }
            if (name == "Poly")     { fn ((PolyDevice*) nullptr); return true; }
            if (name == "Organic")  { fn ((OrganicDevice*) nullptr); return true; }
            if (name == "Mono")     { fn ((MonoDevice*) nullptr); return true; }
            if (name == "Modular")  { fn ((ModularDevice*) nullptr); return true; }
            return false;
        }

        inline int synthPatchCount (const juce::String& name)
        {
            int n = 0;
            withSynth (name, [&n] (auto* d) { n = (int) std::remove_pointer_t<decltype (d)>::patches().size(); });
            return n;
        }

        inline juce::String synthPatchName (const juce::String& name, int patch)
        {
            juce::String s;
            withSynth (name, [&] (auto* d)
            {
                const auto& all = std::remove_pointer_t<decltype (d)>::patches();
                if (patch >= 0 && patch < (int) all.size())
                    s = all[(size_t) patch].name;
            });
            return s;
        }

        /** Puts the synth on one of the song's tracks, on its patch, with the controls Somewhere
            moved; false if it can't. */
        inline bool addSynth (engine::OpenSong& song, uint64_t track, const Beat::Synth& synth)
        {
            bool made = false;
            withSynth (synth.name, [&] (auto* type)
            {
                using Device = std::remove_pointer_t<decltype (type)>;

                if (const auto id = engine::edits::addDevice (song, track, Device::xmlTypeName, 0))
                {
                    if (auto d = std::dynamic_pointer_cast<Device> (SongDevice (song, id).elsewhereDevice()))
                    {
                        d->loadPatch (synth.patch, false);      // part of the import

                        for (auto& [control, value] : synth.params)
                            if (const SongControl c (song.tracktionEdit(), id, control.toStdString()); c)
                                c.set (juce::jlimit (c.range().start, c.range().end, value));

                        // The phone's pad, so wear can go back and forth with it; and Haze's wear itself
                        if (auto* n = SongDevice (song, id).node())
                        {
                            const auto path = n->path();
                            song.change ({}, [&] (engine::song::Writer& w)
                            {
                                engine::song::setProperty (w, *w.root().at (path), HazeDevice::somewherePadProp.toString().toStdString(),
                                                           std::to_string (synth.pad + 1), engine::song::Writer::Undo::no);
                            });
                        }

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

    inline bool isBeatFolder (const juce::File& f)
    {
        return f.isDirectory() && f.getChildFile (infoFileName).existsAsFile();
    }

    /** The beat folder these files are, or are all inside; none otherwise. */
    inline juce::File findBeatFolder (const juce::Array<juce::File>& files)
    {
        if (files.isEmpty())
            return {};

        for (auto& f : files)
            if (isBeatFolder (f))
                return f;

        auto parent = files.getFirst().getParentDirectory();

        for (auto& f : files)
            if (f.getParentDirectory() != parent)
                return {};

        return isBeatFolder (parent) ? parent : juce::File();
    }

    inline std::optional<Beat> read (const juce::File& folder)
    {
        if (! isBeatFolder (folder))
            return std::nullopt;

        auto info = juce::JSON::parse (folder.getChildFile (infoFileName));

        if (info["app"].toString() != "Somewhere")
            return std::nullopt;

        Beat b;
        b.folder = folder;
        b.name = folder.getFileName().fromFirstOccurrenceOf (" ", false, false).fromFirstOccurrenceOf (" ", false, false).trim();
        if (b.name.isEmpty()) b.name = folder.getFileName();
        b.bpm = (double) info["bpm"];
        b.steps = (int) info["steps"];
        b.keysSound = info["keysSound"].toString();
        b.keysPad = info.hasProperty ("keysPad") ? (int) info["keysPad"] - 1 : -1;

        // keysSynths: every synth, the main one first; keysSynth: the main one (older beats have only that)
        auto readSynth = [&b] (const juce::var& v)
        {
            Beat::Synth s;
            s.name = v["synth"].toString();
            const int count = detail::synthPatchCount (s.name);
            if (! v.isObject() || count == 0)
                return;

            s.pad = juce::jlimit (DrumsDevice::numPads, 63, (int) v["pad"] - 1);
            s.patch = juce::jlimit (0, count - 1, (int) v["patch"]);
            s.patchName = v["patchName"].toString().isNotEmpty() ? v["patchName"].toString() : detail::synthPatchName (s.name, s.patch);
            if (auto* obj = v["params"].getDynamicObject())
                for (auto& prop : obj->getProperties())
                    if (prop.value.isDouble() || prop.value.isInt() || prop.value.isInt64())
                        s.params.push_back ({ prop.name.toString(), (float) (double) prop.value });
            s.wear = v["wear"].toString();

            if (b.synthFor (s.pad) == nullptr)
                b.synths.push_back (s);
        };

        if (auto* all = info["keysSynths"].getArray())
            for (auto& v : *all)
                readSynth (v);

        if (auto* list = info["keysSynth"].getArray())
            for (auto& v : *list)
                readSynth (v);
        else
            readSynth (info["keysSynth"]);

        if (auto* pads = info["keysPads"].getArray())
            for (auto& v : *pads)
                if (auto pad = (int) v - 1; pad >= 0 && (pad < DrumsDevice::numPads || b.synthFor (pad) != nullptr) && std::find (b.keysPads.begin(), b.keysPads.end(), pad) == b.keysPads.end())
                {
                    b.keysPads.push_back (pad);
                    if (auto m = folder.getChildFile ("Keys " + juce::String (pad + 1).paddedLeft ('0', 2) + ".mid"); m.existsAsFile())
                        b.keysMidiBySound[pad] = m;
                }

        if (auto* list = info["sounds"].getArray())
            for (auto& e : *list)
                if (auto pad = (int) e["pad"] - 1; pad >= 0 && pad < DrumsDevice::numPads && e["file"].toString().isNotEmpty())
                    if (auto f = folder.getChildFile (e["file"].toString()); f.existsAsFile() && f.isAChildOf (folder))
                        b.sounds[pad] = f;

        for (auto& f : folder.findChildFiles (juce::File::findFiles, false, "*.wav"))
        {
            auto base = f.getFileNameWithoutExtension();
            auto number = base.upToFirstOccurrenceOf (" ", false, false);

            if (! number.containsOnly ("0123456789") || number.isEmpty())
                continue;

            auto n = number.getIntValue();
            Stem s { f, -1, base.fromFirstOccurrenceOf (" ", false, false) };

            if (n >= 1 && n <= DrumsDevice::numPads)
                s.pad = n - 1;
            else if (n == keysStemNumber)
                s.sound = b.keysSound;     // the word before it ("Keys") is in the phone's language
            else
                continue;

            b.stems.push_back (s);
        }

        std::sort (b.stems.begin(), b.stems.end(), [] (const Stem& x, const Stem& y)
        {
            return (x.pad < 0 ? 99 : x.pad) < (y.pad < 0 ? 99 : y.pad);
        });

        if (auto m = folder.getChildFile ("Beat.mid"); m.existsAsFile()) b.beatMidi = m;
        if (auto m = folder.getChildFile ("Keys.mid"); m.existsAsFile()) b.keysMidi = m;
        return b;
    }

    /**
        A sound Somewhere sent, by name, from the sample files in its folder. When no name
        matches, the one that was on the pad (pad >= 0), if only one was.
    */
    inline juce::File findSound (const juce::File& senderFolder, const juce::String& name, int pad = -1)
    {
        juce::Array<juce::File> onPad;
        juce::File named;
        juce::String namedAt;

        for (auto& json : senderFolder.findChildFiles (juce::File::findFiles, false, "*.somewhere.json"))
        {
            if (json.getFileName() == infoFileName)
                continue;

            auto wav = json.getSiblingFile (json.getFileName().upToLastOccurrenceOf (".somewhere.json", false, true) + ".wav");

            if (! wav.existsAsFile())
                continue;

            auto info = juce::JSON::parse (json);

            // Names needn't be unique: the newest recording wins
            if (name.isNotEmpty() && info["name"].toString() == name)
            {
                if (auto at = info["recordedAt"].toString(); named == juce::File() || at > namedAt)
                    named = wav, namedAt = at;

                continue;
            }

            if (pad >= 0 && (int) info["pad"] == pad + 1)
                onPad.add (wav);
        }

        if (named != juce::File())
            return named;

        return onPad.size() == 1 ? onPad.getFirst() : juce::File();
    }

    /** A pad's sound from the beat's own Sounds folder ("NN <name>.wav"), by pad, else by name. */
    inline juce::File soundInBeat (const Beat& beat, int pad, const juce::String& name)
    {
        if (auto it = beat.sounds.find (pad); it != beat.sounds.end())
            return it->second;

        auto files = beat.folder.getChildFile ("Sounds").findChildFiles (juce::File::findFiles, false, "*.wav");
        files.sort();

        for (auto& f : files)
            if (pad >= 0 && f.getFileName().upToFirstOccurrenceOf (" ", false, false).getIntValue() == pad + 1)
                return f;

        for (auto& f : files)
            if (name.isNotEmpty() && f.getFileNameWithoutExtension().fromFirstOccurrenceOf (" ", false, false) == name)
                return f;

        return {};
    }

    /** Where a pad's sound comes from: the beat itself, else what the phone sent. */
    inline juce::File soundFor (const Beat& beat, int pad, const juce::String& name)
    {
        if (auto f = soundInBeat (beat, pad, name); f.existsAsFile())
            return f;

        return findSound (beat.senderFolder(), name, pad);
    }

    /** The beat's tracks, by id (0 for one not made). */
    struct Result
    {
        uint64_t drums = 0;
        uint64_t keys = 0;
        std::vector<uint64_t> stems;
        std::vector<uint64_t> keysBySound;  // with keys in several sounds: a track for each
        juce::StringArray missing;      // sounds that weren't found
        bool mixedKeys = false;         // keys in several sounds with no file per sound: they play from their stem
        double songBpm = 0.0;           // set when the song kept a tempo other than the beat's
        bool drumsPlay = false, keysPlay = false;
    };

    namespace detail
    {
        /** A new track after `after`, named and coloured, with a slot for each scene and its sends. */
        inline uint64_t newTrack (engine::OpenSong& song, uint64_t after, const juce::String& name)
        {
            const auto id = engine::edits::insertNewTrack (song, after);
            auto* n = song.track (id);

            if (n == nullptr)
                return 0;

            int index = 0;

            for (auto& t : engine::song::tracksOf (song.root()))
            {
                if (&t.node == n)
                    break;

                if (t.kind() == engine::song::Track::Kind::audio)
                    ++index;
            }

            const auto path = n->path();
            song.change ({}, [&] (engine::song::Writer& w)
            {
                engine::song::setName (w, *w.root().at (path), name.toStdString());
                engine::song::setColour (w, *w.root().at (path), EngineHelpers::trackColourFor (index).getARGB());
                engine::song::ensureSlots (w, *w.root().at (path), engine::song::scenesOf (w.root()).size());
                engine::song::ensureSends (w, *w.root().at (path));
            });

            return id;
        }

        /** A MIDI file on a track at `start`, lasting the whole beat (`steps` sixteenths), not
            just to its last note, so it loops as on the phone. */
        inline void addMidi (engine::OpenSong& song, uint64_t track, const juce::File& midi, double start, int steps)
        {
            const auto clip = engine::edits::insertMidiFile (song, track, midi);

            if (clip == 0 || song.clip (clip) == nullptr || ! song.clip (clip)->hasType ("MIDICLIP"))
                return;

            engine::edits::setClipStart (song, clip, start, false, true);

            if (steps <= 0)
                return;

            const auto tempo = song.tempo();
            const engine::song::Clip c { *song.clip (clip) };
            const auto end = tempo->toSeconds (tempo->toBeats (c.startSeconds()) + steps / 4.0);

            if (end > c.endSeconds())
            {
                const auto path = song.clip (clip)->path();
                song.change ({}, [&] (engine::song::Writer& w) { engine::song::setClipEnd (w, *w.root().at (path), end, true); });
            }
        }

        inline void setMuted (engine::OpenSong& song, uint64_t track, bool muted)
        {
            if (auto* n = song.track (track))
            {
                const auto path = n->path();
                song.change ({}, [&] (engine::song::Writer& w) { engine::song::setMuted (w, *w.root().at (path), muted); });
            }
        }
    }

    /**
        Makes the beat's tracks in the song after `after` (a track's id; 0 for the start).
        `stemFiles` are the stems as they'll be used (copied into the project), in the same
        order as beat.stems; `copy` copies a sound into the project. Sets the tempo too when
        the song has no clips yet.
    */
    inline Result build (engine::OpenSong& song, const Beat& beat, const juce::Array<juce::File>& stemFiles, double start,
                         uint64_t after, const std::function<juce::File (const juce::File&)>& copy)
    {
        Result r;
        bool empty = true;

        for (auto& t : engine::song::tracksOf (song.root()))
            if (t.kind() == engine::song::Track::Kind::audio && ! t.clips().empty())
                empty = false;

        if (beat.bpm > 0.0)
        {
            const auto tempo = song.tempo();
            const auto bpm = tempo->tempos().empty() ? 120.0 : tempo->tempos().front().bpm;

            if (empty)
                engine::setSongBpm (song.tracktionEdit(), juce::jlimit (20.0, 999.0, beat.bpm));
            else if (std::abs (bpm - beat.bpm) > 0.01)
                r.songBpm = bpm;
        }

        if (beat.beatMidi.existsAsFile())
        {
            if ((r.drums = detail::newTrack (song, after, "Drums (" + beat.name + ")")) != 0)
            {
                after = r.drums;
                const auto path = song.track (r.drums)->path();
                song.change ({}, [&] (engine::song::Writer& w)
                {
                    engine::song::setProperty (w, *w.root().at (path), DrumTrack::trackProp.toString().toStdString(), "1");
                });

                if (const auto id = engine::edits::addDevice (song, r.drums, DrumsDevice::xmlTypeName, 0))
                {
                    bool all = true;

                    if (auto d = std::dynamic_pointer_cast<DrumsDevice> (SongDevice (song, id).elsewhereDevice()))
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

                detail::addMidi (song, r.drums, beat.beatMidi, start, beat.steps);
            }
        }

        // A MIDI track with a file, played by the synth that played it on the phone; false when
        // a sample pad played it, as the stem then plays it instead
        auto addKeys = [&] (const juce::File& midi, int pad, const juce::String& trackName) -> std::pair<uint64_t, bool>
        {
            const auto track = detail::newTrack (song, after, trackName);
            bool plays = false;

            if (track == 0)
                return { 0, false };

            after = track;

            if (auto* synth = beat.synthFor (pad))
                plays = detail::addSynth (song, track, *synth);

            detail::addMidi (song, track, midi, start, beat.steps);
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

                    if (track != 0)
                        r.keysBySound.push_back (track);

                    r.keysPlay = r.keysPlay && plays && track != 0;
                }

                r.keys = r.keysBySound.empty() ? 0 : r.keysBySound.front();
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
            auto af = engine::FileInfo::of (song.tracktionEdit().engine, stemFiles[(int) i]);

            if (! af->valid)
                continue;

            const auto track = detail::newTrack (song, after, s.file.getFileNameWithoutExtension());

            if (track == 0)
                continue;

            after = track;
            r.stems.push_back (track);

            // Stems play exactly as exported: no warping, no fades
            if (const auto clip = engine::edits::insertWaveClip (song, track, s.file.getFileNameWithoutExtension(), stemFiles[(int) i],
                                                                 start, start + af->lengthInSeconds(), 0.0))
                if (auto* c = song.clip (clip))
                {
                    const auto path = c->path();
                    song.change ({}, [&] (engine::song::Writer& w)
                    {
                        engine::song::setAutoTempo (w, *w.root().at (path), false);
                        engine::song::setProperty (w, *w.root().at (path), "autoTempo", "0");
                        engine::song::setFadeIn (w, *w.root().at (path), 0.0);
                        engine::song::setFadeOut (w, *w.root().at (path), 0.0);
                    });
                }

            // Whichever version plays, the other is there but muted
            bool midiPlays = s.pad < 0 ? (r.keys != 0 && r.keysPlay) : (r.drums != 0 && r.drumsPlay);
            detail::setMuted (song, track, midiPlays);
        }

        if (r.drums != 0) detail::setMuted (song, r.drums, ! r.drumsPlay && ! r.stems.empty());
        if (r.keys != 0)  detail::setMuted (song, r.keys, ! r.keysPlay && ! r.stems.empty());

        for (auto t : r.keysBySound)
            detail::setMuted (song, t, ! r.keysPlay && ! r.stems.empty());

        return r;
    }
}

} // namespace elsewhere
