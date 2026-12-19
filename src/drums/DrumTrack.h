// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../Theme.h"
#include "DrumPatterns.h"
#include "../engine/Values.h"
#include "../engine/adapters/EditSongWriter.h"
#include "../engine/adapters/EditHistory.h"
#include "../engine/adapters/OpenSong.h"
#include "../engine/adapters/SongDevice.h"

namespace elsewhere
{
//==============================================================================
/**
    Drum tracks (Create > New Drum Track).

    A drum track is an instrument track marked as such, whose clips are "sections":
    ordinary MIDI clips that also carry drummer settings (style, complexity, loudness,
    fills ...). A section's notes are generated from its settings whenever you change
    them or resize the section, so playback, copy/paste, undo, export and collaboration
    all work exactly as for any MIDI clip. "Convert to MIDI" drops the settings and
    leaves the notes to edit by hand.

    Notes are written for whatever instrument the track uses: Elsewhere Drums' pads, or the
    General MIDI drum map for drum plug-ins (Sitala, MT Power Drum Kit ...).
*/
namespace DrumTrack
{
    inline const juce::Identifier trackProp { "elsewhereDrumTrack" };

    /** Per-track note layout: empty = automatic, else "gm", "c1", or a custom list of 15 notes
        (one per drums::Piece, comma separated). */
    inline const juce::Identifier noteMapProp { "tdNoteMap" };

    // Section settings, stored on the MIDI clip's state
    namespace Props
    {
        inline const juce::Identifier section { "tdSection" }, style { "tdStyle" }, label { "tdLabel" },
                                      complexity { "tdComplexity" }, loudness { "tdLoudness" },
                                      part0 { "tdPart0" }, part1 { "tdPart1" }, part2 { "tdPart2" },
                                      var0 { "tdVar0" }, var1 { "tdVar1" }, var2 { "tdVar2" },
                                      fills { "tdFills" }, fillAtEnd { "tdFillEnd" }, crash { "tdCrash" },
                                      swing { "tdSwing" }, seed { "tdSeed" };

        inline bool isSettingsProperty (const juce::Identifier& id)
        {
            return id.toString().startsWith ("td");
        }
    }

    inline bool isDrumTrack (const engine::Node& t)   { return engine::Values::getBool (t, "elsewhereDrumTrack", false); }
    inline bool isSection (const juce::ValueTree& clipState) { return (bool) clipState.getProperty (Props::section, false); }
    inline bool isSection (const engine::Node& clip)   { return engine::Values::getBool (clip, "tdSection", false); }

    //==============================================================================
    inline drums::SectionSettings readSettings (const juce::ValueTree& v)
    {
        drums::SectionSettings s;
        s.style = (drums::Style) juce::jlimit (0, (int) drums::Style::count - 1, (int) v.getProperty (Props::style, 0));
        s.complexity = (double) v.getProperty (Props::complexity, 0.4);
        s.loudness = (double) v.getProperty (Props::loudness, 0.6);
        s.partOn = { (bool) v.getProperty (Props::part0, true), (bool) v.getProperty (Props::part1, true), (bool) v.getProperty (Props::part2, true) };
        s.variation = { (double) v.getProperty (Props::var0, 0.3), (double) v.getProperty (Props::var1, 0.3), (double) v.getProperty (Props::var2, 0.3) };
        s.fills = (double) v.getProperty (Props::fills, 0.35);
        s.fillAtEnd = (bool) v.getProperty (Props::fillAtEnd, true);
        s.crashAtStart = (bool) v.getProperty (Props::crash, true);
        s.swing = (double) v.getProperty (Props::swing, -1.0);
        s.seed = (uint32_t) (int) v.getProperty (Props::seed, 1);
        return s;
    }

    inline juce::String getLabel (const juce::ValueTree& v)   { return v.getProperty (Props::label, "Section").toString(); }

    /** The same, as the song has them. */
    inline drums::SectionSettings readSettings (const engine::Node& n)
    {
        namespace Values = engine::Values;
        drums::SectionSettings s;
        s.style = (drums::Style) juce::jlimit (0, (int) drums::Style::count - 1, Values::getInt (n, "tdStyle", 0));
        s.complexity = Values::getDouble (n, "tdComplexity", 0.4);
        s.loudness = Values::getDouble (n, "tdLoudness", 0.6);
        s.partOn = { Values::getBool (n, "tdPart0", true), Values::getBool (n, "tdPart1", true), Values::getBool (n, "tdPart2", true) };
        s.variation = { Values::getDouble (n, "tdVar0", 0.3), Values::getDouble (n, "tdVar1", 0.3), Values::getDouble (n, "tdVar2", 0.3) };
        s.fills = Values::getDouble (n, "tdFills", 0.35);
        s.fillAtEnd = Values::getBool (n, "tdFillEnd", true);
        s.crashAtStart = Values::getBool (n, "tdCrash", true);
        s.swing = Values::getDouble (n, "tdSwing", -1.0);
        s.seed = (uint32_t) Values::getInt (n, "tdSeed", 1);
        return s;
    }

    inline juce::String getLabel (const engine::Node& n)
    {
        return n.has ("tdLabel") ? juce::String::fromUTF8 (n.get ("tdLabel").data(), (int) n.get ("tdLabel").size()) : juce::String ("Section");
    }

    //==============================================================================
    /** Elsewhere Drums' pad for each piece (its pads play notes 36-51 in its own order). */
    inline int elsewhereDrumsNote (drums::Piece p)
    {
        using P = drums::Piece;
        switch (p)
        {
            case P::kick:        return 36;
            case P::snare:       return 37;
            case P::clap:        return 38;
            case P::closedHat:   return 39;
            case P::pedalHat:    return 39;
            case P::openHat:     return 40;
            case P::tomLow:      return 41;
            case P::tomMid:      return 42;
            case P::tomHigh:     return 43;
            case P::rim:         return 44;
            case P::cowbell:     return 45;
            case P::crash:       return 46;
            case P::ride:        return 47;
            case P::shaker:      return 48;
            case P::tambourine:  return 48;
            case P::count:       break;
        }
        return 36;
    }

    /** Pads laid out from C1 upwards in Elsewhere Drums' order (Sitala, MPC-style samplers). */
    inline int chromaticNote (drums::Piece p)     { return elsewhereDrumsNote (p); }

    inline juce::Array<int> parseCustomMap (const juce::String& s)
    {
        juce::Array<int> notes;
        for (auto t : juce::StringArray::fromTokens (s, ",", {}))
            notes.add (juce::jlimit (0, 127, t.trim().getIntValue()));
        return notes;
    }

    inline juce::String customMapFrom (const std::function<int (drums::Piece)>& map)
    {
        juce::StringArray s;
        for (int i = 0; i < (int) drums::Piece::count; ++i) s.add (juce::String (map ((drums::Piece) i)));
        return s.joinIntoString (",");
    }

    /** The same for one of the song's tracks: its chosen layout, or automatic from its first
        device that's an instrument (`isInstrument` says which of its devices are). */
    inline std::function<int (drums::Piece)> noteMapFor (const engine::Node& track, const std::function<bool (const engine::Node& device)>& isInstrument)
    {
        const auto chosen = juce::String::fromUTF8 (std::string (track.get (noteMapProp.toString().toRawUTF8())).c_str());

        if (chosen == "gm")  return drums::gmNote;
        if (chosen == "c1")  return chromaticNote;

        if (chosen.containsChar (','))
        {
            auto notes = parseCustomMap (chosen);
            if (notes.size() == (int) drums::Piece::count)
                return [notes] (drums::Piece p) { return notes[(int) p]; };
        }

        for (auto* d : engine::song::devicesOf (track))
            if (isInstrument (*d))
                return d->get ("type") == "elsewhereDrums" ? std::function<int (drums::Piece)> (elsewhereDrumsNote)
                                                           : std::function<int (drums::Piece)> (drums::gmNote);

        return drums::gmNote;
    }

    /** Which piece a note is, for drawing sections (reverse of the note map). */
    inline std::optional<drums::Piece> pieceForNote (const std::function<int (drums::Piece)>& map, int note)
    {
        for (int i = 0; i < (int) drums::Piece::count; ++i)
            if (map ((drums::Piece) i) == note)
                return (drums::Piece) i;
        return std::nullopt;
    }

    inline juce::Colour sectionColour (const juce::String& label)
    {
        auto l = label.toLowerCase();
        if (l.contains ("intro"))  return Colours::sectionIntro;
        if (l.contains ("verse"))  return Colours::sectionVerse;
        if (l.contains ("chorus")) return Colours::sectionChorus;
        if (l.contains ("bridge")) return Colours::sectionBridge;
        if (l.contains ("outro"))  return Colours::sectionOutro;
        if (l.contains ("break"))  return Colours::sectionBreak;
        return Colours::clips[1];
    }

    //==============================================================================
    // The same, on the song by id (see engine::OpenSong)

    /** Whether one of a track's devices is an instrument. */
    inline bool isInstrumentDevice (engine::OpenSong& song, const engine::Node& device)
    {
        return SongDevice (song, engine::OpenSong::idOf (device)).isInstrument();
    }

    /** Rewrites a section's notes from its settings, as part of the step being made; not as a
        step to undo when `undoable` is false (a collaborator's change, each machine making its
        own notes). A section doesn't loop or start part way in: the pattern follows its place.
        `tempo` is the song's (read from the song itself when the tempo's just changed). */
    inline void regenerate (engine::OpenSong& song, uint64_t clip, bool undoable = true, std::shared_ptr<const engine::TempoMap> tempo = {})
    {
        auto* c = song.clip (clip);
        auto* track = c != nullptr ? engine::OpenSong::trackOf (*c) : nullptr;

        if (c == nullptr || track == nullptr || ! c->hasType ("MIDICLIP") || ! isSection (*c))
            return;

        if (undoable)
        {
            if (engine::song::Clip { *c }.looping())
                engine::edits::setLooping (song, clip, false);

            if (auto* now = song.clip (clip); now != nullptr && engine::song::Clip { *now }.offsetSeconds() != 0.0)
            {
                const auto path = now->path();
                song.change ({}, [&] (engine::song::Writer& w) { engine::song::setClipOffset (w, *w.root().at (path), 0.0); });
            }
        }

        c = song.clip (clip);
        track = c != nullptr ? engine::OpenSong::trackOf (*c) : nullptr;

        if (c == nullptr || track == nullptr)
            return;

        if (tempo == nullptr)
            tempo = song.tempo();

        const int beatsPerBar = juce::jmax (1, tempo->timeSignatureAt (0.0).numerator);
        const auto start = tempo->toBeats (engine::song::Clip { *c }.startSeconds());
        const auto length = tempo->toBeats (engine::song::Clip { *c }.endSeconds()) - start;
        const auto hits = drums::generate (readSettings (*c), start, length, beatsPerBar);
        const auto map = noteMapFor (*track, [&] (const engine::Node& d) { return isInstrumentDevice (song, d); });

        std::vector<engine::song::NewNote> notes;
        notes.reserve (hits.size());

        for (auto& h : hits)
            notes.push_back ({ map (h.piece), h.beat, h.length, juce::jlimit (1, 127, juce::roundToInt (h.velocity * 127.0f)) });

        if (auto* seq = engine::song::MidiClip { *c }.sequence())
        {
            const auto path = seq->path();
            song.change ({}, [&] (engine::song::Writer& w)
            {
                if (auto* s = w.root().at (path))
                    engine::song::replaceNotes (w, *s, notes, undoable ? engine::song::Writer::Undo::yes : engine::song::Writer::Undo::no);
            });
        }
    }

    /** A new section on a drum track, between two beats, as part of the step being made (with
        its own seed for its variations, or `seed`); its id, or 0. */
    inline uint64_t createSection (engine::OpenSong& song, uint64_t track, double startBeat, double endBeat,
                                   const juce::String& label = "Verse", drums::Style style = drums::Style::rock, int seed = 0)
    {
        const auto tempo = song.tempo();
        const auto clip = engine::edits::insertMIDIClip (song, track, label, tempo->toSeconds (startBeat), tempo->toSeconds (endBeat));

        if (clip == 0)
            return 0;

        if (seed <= 0)
            seed = juce::Random::getSystemRandom().nextInt (1000000) + 1;

        const auto path = song.clip (clip)->path();

        song.change ({}, [&] (engine::song::Writer& w)
        {
            using U = engine::song::Writer::Undo;
            engine::song::setProperty (w, *w.root().at (path), "tdSection", "1", U::no);
            engine::song::setProperty (w, *w.root().at (path), "tdLabel", label.toStdString(), U::no);
            engine::song::setProperty (w, *w.root().at (path), "tdStyle", std::to_string ((int) style), U::no);
            engine::song::setProperty (w, *w.root().at (path), "tdSeed", std::to_string (seed), U::no);
        });

        regenerate (song, clip);
        return clip;
    }

    /** Turns a section into an ordinary MIDI clip that keeps its notes, as part of the step
        being made. */
    inline void convertToMidi (engine::OpenSong& song, uint64_t clip)
    {
        auto* c = song.clip (clip);

        if (c == nullptr)
            return;

        const auto path = c->path();
        std::vector<std::string> settings;

        // (last first, so an undo puts them back in the order they were)
        for (auto it = c->properties().rbegin(); it != c->properties().rend(); ++it)
            if (it->name != "tdSection" && juce::String (it->name).startsWith ("td"))
                settings.push_back (it->name);

        song.change ({}, [&] (engine::song::Writer& w)
        {
            // The section flag goes first, so taking the rest away doesn't make its notes again
            engine::song::removeProperty (w, *w.root().at (path), "tdSection");

            for (auto& name : settings)
                engine::song::removeProperty (w, *w.root().at (path), name);
        });
    }

    //==============================================================================
    /**
        Keeps sections' notes in step with their settings, their place, the tempo and the
        track's kit, from the song: for local edits (joining the step being made) and
        collaborators' alike (not steps to undo: section notes aren't shared, each machine makes
        its own). An undo puts back the notes with the settings, so it's left alone.
    */
    class SongWatcher : private engine::OpenSong::Listener
    {
    public:
        SongWatcher (engine::OpenSong& s, std::function<bool()> applyingRemote)
            : song (s), isRemote (std::move (applyingRemote))
        {
            song.addListener (this);
        }

        ~SongWatcher() override     { song.removeListener (this); }

    private:
        engine::OpenSong& song;
        std::function<bool()> isRemote;
        bool busy = false;

        bool shouldIgnore()
        {
            auto& edit = song.tracktionEdit();
            auto* history = engine::EditHistory::of (edit);
            return busy || edit.isLoading() || edit.getUndoManager().isPerformingUndoRedo()
                     || (history != nullptr && history->history().isUndoingOrRedoing());
        }

        void regenerateClip (const engine::Node& clip, std::shared_ptr<const engine::TempoMap> tempo = {})
        {
            if (shouldIgnore() || ! clip.hasType ("MIDICLIP") || ! isSection (clip))
                return;

            const juce::ScopedValueSetter<bool> svs (busy, true);
            regenerate (song, engine::OpenSong::idOf (clip), ! (isRemote && isRemote()), std::move (tempo));
        }

        void regenerateTrack (const engine::Node& track, std::shared_ptr<const engine::TempoMap> tempo = {})
        {
            if (shouldIgnore() || ! isDrumTrack (track))
                return;

            std::vector<uint64_t> sections;

            for (size_t i = 0; i < track.numChildren(); ++i)
                if (track.child (i).hasType ("MIDICLIP") && isSection (track.child (i)))
                    sections.push_back (engine::OpenSong::idOf (track.child (i)));

            for (auto id : sections)
                if (auto* c = song.clip (id))
                    regenerateClip (*c, tempo);
        }

        /** Sections are placed in seconds and filled in beats: a tempo or time signature change
            changes how many beats each one holds, and every copy of a shared song makes its own
            notes, so they follow the tempo whenever it changes. */
        void regenerateAll()
        {
            if (shouldIgnore())
                return;

            std::vector<uint64_t> tracks;

            for (auto& t : engine::song::tracksOf (song.root()))
                if (t.kind() == engine::song::Track::Kind::audio)
                    tracks.push_back (t.id());

            // The tempo as the song has it now (what's kept from Tracktion's may not have heard yet)
            const auto tempo = std::make_shared<const engine::TempoMap> (engine::TempoMap::fromSong (song.root()));

            for (auto id : tracks)
                if (auto* t = song.track (id))
                    regenerateTrack (*t, tempo);
        }

        static bool isTempoMap (const engine::Node& n)    { return n.hasType ("TEMPO") || n.hasType ("TIMESIG"); }

        void songChanged (const engine::Op& op) override
        {
            if (shouldIgnore())
                return;

            auto* at = song.root().at (op.path);

            if (at == nullptr)
                return;

            using K = engine::Op::Kind;

            if (op.kind == K::set || op.kind == K::remove)
            {
                if (isTempoMap (*at))
                    return regenerateAll();

                // A different kit note layout for the whole track
                if (op.name == noteMapProp.toString().toStdString() && at->hasType ("TRACK"))
                    return regenerateTrack (*at);

                // Settings changed, or the section was moved or resized
                if (at->hasType ("MIDICLIP") && isSection (*at)
                      && (juce::String (op.name).startsWith ("td") || op.name == "start" || op.name == "length" || op.name == "offset"))
                    return regenerateClip (*at);

                return;
            }

            if (op.kind == K::insert || op.kind == K::erase)
            {
                const bool tempo = at->hasType ("TEMPOSEQUENCE") || (op.node != nullptr && isTempoMap (*op.node));

                if (tempo)
                    return regenerateAll();

                // An instrument added to (or taken off) a drum track: its note layout may differ
                const bool device = op.kind == K::insert ? op.node != nullptr && op.node->hasType ("PLUGIN") : true;

                if (device && at->hasType ("TRACK"))
                    regenerateTrack (*at);
            }
        }
    };
}

} // namespace elsewhere
