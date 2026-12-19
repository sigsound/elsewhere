// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SessionImport.h"
#include "DawProject.h"
#include "Aaf.h"
#include "ProTools.h"
#include "Ableton.h"
#include "Cubase.h"
#include "Mixing.h"
#include "engine/adapters/RenderQueue.h"
#include "engine/adapters/FileInfo.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/OpenSong.h"
#include "engine/adapters/SongMixer.h"
#include "engine/VolumeAndPan.h"
#include "engine/Values.h"

namespace elsewhere::SessionImport
{

juce::String Summary::describe() const
{
    juce::String s;
    s << "Imported " << tracks << (tracks == 1 ? " track" : " tracks") << " with " << audioClips
      << (audioClips == 1 ? " audio clip" : " audio clips");

    if (midiClips > 0)
        s << " and " << midiClips << (midiClips == 1 ? " MIDI clip" : " MIDI clips");

    if (applicationName.isNotEmpty())
        s << " from " << applicationName;

    s << ".\n\n";

    if (! missingFiles.isEmpty())
    {
        s << "These audio files couldn't be found, so their clips were left out:\n";

        for (int i = 0; i < std::min (missingFiles.size(), 8); ++i)
            s << "    " << missingFiles[i] << "\n";

        if (missingFiles.size() > 8)
            s << "    ...and " << (missingFiles.size() - 8) << " more\n";

        s << "\n";
    }

    if (skippedReturnTracks > 0)
        s << skippedReturnTracks << (skippedReturnTracks == 1 ? " effect (return) track was" : " effect (return) tracks were")
          << " left out.\n\n";

    if (mixedSampleRates)
        s << "The audio files have different sample rates. They'll play at the right speed, but converting them "
             "to match gives the best quality.\n\n";

    if (headroomDb > 0.05)
        s << "With every track at its imported level the mix peaked " << juce::String (headroomDb - 1.0, 1)
          << " dB over full scale, so the master was turned down " << juce::String (headroomDb, 1)
          << " dB to stop it clipping. The balance between tracks is unchanged.\n\n";

    s << notes.joinIntoString ("\n\n");
    return s.trim();
}

bool canImport (const juce::File& f)
{
    return f.hasFileExtension (DawProject::fileExtension) || f.hasFileExtension (Aaf::fileExtension)
            || f.hasFileExtension (ProTools::fileExtensions) || f.hasFileExtension (Ableton::fileExtension)
            || f.hasFileExtension (Cubase::fileExtensions);
}

std::unique_ptr<Importer> open (const juce::File& f)
{
    if (f.hasFileExtension (Aaf::fileExtension))
        return std::make_unique<Aaf::Importer> (f);

    if (f.hasFileExtension (Cubase::fileExtensions))
        return std::make_unique<Cubase::Importer> (f);

    if (f.hasFileExtension (Ableton::fileExtension))
        return std::make_unique<Ableton::Importer> (f);

    if (f.hasFileExtension (ProTools::fileExtensions))
        return std::make_unique<ProTools::Importer> (f);

    return std::make_unique<DawProject::Importer> (f);
}

//==============================================================================
namespace
{
    using engine::Node;

    // Tracktion kept a tempo it was given between 20 and 300 BPM, and its curve between -1 and 1
    constexpr double minBpm = 20.0, maxBpm = 300.0;
}

const Node* SongBuilder::tempoSequence() const
{
    return song.root().firstChild ("TEMPOSEQUENCE");
}

void SongBuilder::setFirstBpm (double bpm)
{
    auto* seq = tempoSequence();
    auto* first = seq != nullptr ? seq->firstChild ("TEMPO") : nullptr;

    if (first != nullptr)
        setFirstTempo (bpm, (float) engine::Values::getDouble (*first, "curve", 0.0));
}

void SongBuilder::setFirstTempo (double bpm, float curve)
{
    auto* seq = tempoSequence();
    auto* first = seq != nullptr ? seq->firstChild ("TEMPO") : nullptr;

    if (first == nullptr)
        return;

    const auto newBpm = juce::jlimit (minBpm, maxBpm, bpm);
    const auto newCurve = juce::jlimit (-1.0f, 1.0f, curve);

    if (newBpm == engine::Values::getDouble (*first, "bpm", 120.0) && newCurve == (float) engine::Values::getDouble (*first, "curve", 0.0))
        return;

    const auto path = first->path();
    song.change ({}, [&] (engine::song::Writer& w) { engine::song::setTempo (w, *w.root().at (path), newBpm, (double) newCurve); });
}

void SongBuilder::insertTempo (double beat, double bpm, float curve)
{
    if (auto* seq = tempoSequence())
    {
        const auto path = seq->path();
        song.change ({}, [&] (engine::song::Writer& w) { engine::song::insertTempo (w, *w.root().at (path), beat, bpm, (double) curve); });
    }
}

void SongBuilder::setFirstTimeSignature (int numerator, int denominator)
{
    auto* seq = tempoSequence();
    auto* first = seq != nullptr ? seq->firstChild ("TIMESIG") : nullptr;

    if (first != nullptr)
    {
        const auto path = first->path();
        song.change ({}, [&] (engine::song::Writer& w) { engine::song::setTimeSignature (w, *w.root().at (path), numerator, denominator); });
    }
}

void SongBuilder::insertTimeSignature (double beat, int numerator, int denominator)
{
    auto* seq = tempoSequence();

    if (seq == nullptr)
        return;

    // (through time and back, as Tracktion always found the beat)
    const auto onBeat = toBeats (toSeconds (beat));
    const auto path = seq->path();

    song.change ({}, [&] (engine::song::Writer& w)
    {
        if (auto* sig = engine::song::insertTimeSignature (w, *w.root().at (path), onBeat))
            engine::song::setTimeSignature (w, *sig, numerator, denominator);
    });
}

double SongBuilder::toSeconds (double beats) const      { return song.tempo()->toSeconds (beats); }
double SongBuilder::toBeats (double seconds) const      { return song.tempo()->toBeats (seconds); }
double SongBuilder::bpmAt (double seconds) const        { return song.tempo()->bpmAt (seconds); }
std::vector<engine::TempoChange> SongBuilder::tempos() const    { return song.tempo()->tempos(); }

void SongBuilder::removePlaceholderTracks()
{
    std::vector<uint64_t> empty;

    for (auto& t : engine::song::tracksOf (song.root()))
    {
        if (t.kind() != engine::song::Track::Kind::audio || engine::song::returnBus (t.node) >= 0)
            continue;

        bool hasClips = false;
        for (size_t i = 0; i < t.node.numChildren() && ! hasClips; ++i)
            hasClips = engine::song::Clip::isClip (t.node.child (i));

        if (! hasClips)
            empty.push_back (t.id());
    }

    for (auto id : empty)
        engine::edits::deleteTrack (song, id);
}

uint64_t SongBuilder::insertTrack (uint64_t folder, uint64_t preceding)     { return engine::edits::insertNewTrack (song, folder, preceding); }
uint64_t SongBuilder::insertGroup (uint64_t folder, uint64_t preceding)     { return engine::edits::insertNewFolder (song, folder, preceding, true); }

void SongBuilder::setName (uint64_t track, const juce::String& name)
{
    if (auto* n = song.track (track))
    {
        const auto path = n->path();
        song.change ({}, [&] (engine::song::Writer& w) { engine::song::setName (w, *w.root().at (path), name.toStdString()); });
    }
}

void SongBuilder::setColour (uint64_t track, juce::Colour colour)
{
    if (auto* n = song.track (track))
    {
        const auto path = n->path();
        song.change ({}, [&] (engine::song::Writer& w) { engine::song::setColour (w, *w.root().at (path), colour.getARGB()); });
    }
}

juce::String SongBuilder::nameOf (uint64_t track) const
{
    auto* n = song.track (track);
    return n != nullptr ? juce::String::fromUTF8 (engine::song::Track { *n }.displayName().c_str()) : juce::String();
}

int SongBuilder::indexAmongAllTracks (uint64_t track) const
{
    int i = 0;

    for (auto& t : engine::song::tracksOf (song.root()))
    {
        if (t.id() == track)
            return i;

        ++i;
    }

    return -1;
}

int SongBuilder::indexAmongAudioTracks (uint64_t track) const
{
    int i = 0;

    for (auto& t : engine::song::tracksOf (song.root()))
    {
        if (t.kind() != engine::song::Track::Kind::audio)
            continue;

        if (t.id() == track)
            return i;

        ++i;
    }

    return -1;
}

uint64_t SongBuilder::trackOrMaster (uint64_t track) const
{
    if (track != 0)
        return track;

    for (auto& t : engine::song::tracksOf (song.root()))
        if (t.kind() == engine::song::Track::Kind::master)
            return t.id();

    return 0;
}

void SongBuilder::setVolumeDb (uint64_t track, float db)
{
    if (auto v = SongMixer::volumeOf (song, trackOrMaster (track)))
        v.set (juce::jlimit (0.0f, 1.0f, engine::Fader::positionFromDecibels (db)));
}

void SongBuilder::setPan (uint64_t track, float pan)
{
    if (pan >= -0.005f && pan <= 0.005f)
        pan = 0.0f;

    if (auto p = SongMixer::panOf (song, trackOrMaster (track)))
        p.set (juce::jlimit (-1.0f, 1.0f, pan));
}

void SongBuilder::setMuted (uint64_t track, bool on)
{
    if (auto* n = song.track (track))
    {
        const auto path = n->path();
        song.change ({}, [&] (engine::song::Writer& w) { engine::song::setMuted (w, *w.root().at (path), on); });
    }
}

void SongBuilder::setSoloed (uint64_t track, bool on)
{
    if (auto* n = song.track (track))
    {
        const auto path = n->path();
        song.change ({}, [&] (engine::song::Writer& w) { engine::song::setSoloed (w, *w.root().at (path), on); });
    }
}

uint64_t SongBuilder::insertMidiClip (uint64_t track, const juce::String& name, double start, double end)
{
    return engine::edits::insertMIDIClip (song, track, name, start, end);
}

void SongBuilder::replaceNotes (uint64_t clip, const std::vector<engine::song::NewNote>& notes)
{
    auto* c = song.clip (clip);
    auto* sequence = c != nullptr ? c->firstChild ("SEQUENCE") : nullptr;

    if (sequence != nullptr)
    {
        const auto path = sequence->path();
        song.change ({}, [&] (engine::song::Writer& w) { engine::song::replaceNotes (w, *w.root().at (path), notes, engine::song::Writer::Undo::no); });
    }
}

uint64_t SongBuilder::addAudioClip (uint64_t track, const juce::String& name, const juce::File& file,
                                    double start, double end, double sourceStart, double speed, bool stretch)
{
    if (std::abs (speed - 1.0) < 1.0e-4)
        speed = 1.0;

    const auto offset = sourceStart / speed;
    const auto clip = engine::edits::insertWaveClip (song, track, name, file, start, end, offset, false);

    if (clip == 0)
        return 0;

    auto onClip = [this, clip] (auto&& fn)
    {
        if (auto* n = song.clip (clip))
        {
            const auto path = n->path();
            song.change ({}, [&] (engine::song::Writer& w) { fn (w, *w.root().at (path)); });
        }
    };

    // (written even though it's the default, as the file has always had it)
    onClip ([] (auto& w, auto& n) { engine::song::setProperty (w, n, "autoTempo", "0"); });

    if (speed != 1.0)
    {
        engine::edits::setPlaySpeed (song, clip, speed, stretch);
        onClip ([&] (auto& w, auto& n) { engine::song::place (w, n, { start, end, offset }); });     // the length may have been capped before the speed was set
    }

    onClip ([] (auto& w, auto& n) { engine::song::setFadeIn (w, n, 0.0); });
    onClip ([] (auto& w, auto& n) { engine::song::setFadeOut (w, n, 0.0); });
    return clip;
}

uint64_t SongBuilder::addWarpedAudioClip (uint64_t track, const juce::String& name, const juce::File& file,
                                          const std::vector<std::pair<double, double>>& points)
{
    if (points.size() < 2)
        return 0;

    const auto clip = addAudioClip (track, name, file, points.front().first, points.back().first, 0.0);

    if (clip != 0)
        engine::edits::warpToPoints (song, clip, points);

    return clip;
}

namespace
{
    template <typename Fn>
    void onClip (engine::OpenSong& song, uint64_t clip, Fn&& fn)
    {
        if (auto* n = song.clip (clip))
        {
            const auto path = n->path();
            song.change ({}, [&] (engine::song::Writer& w) { fn (w, *w.root().at (path)); });
        }
    }
}

void SongBuilder::setClipMuted (uint64_t clip, bool on)     { onClip (song, clip, [on] (auto& w, auto& n) { engine::song::setClipMuted (w, n, on); }); }
void SongBuilder::setClipGain (uint64_t clip, float db)     { onClip (song, clip, [db] (auto& w, auto& n) { engine::song::setClipGain (w, n, db); }); }
void SongBuilder::setFadeIn (uint64_t clip, double s)       { onClip (song, clip, [s] (auto& w, auto& n) { engine::song::setFadeIn (w, n, s); }); }
void SongBuilder::setFadeOut (uint64_t clip, double s)      { onClip (song, clip, [s] (auto& w, auto& n) { engine::song::setFadeOut (w, n, s); }); }
void SongBuilder::setPitchChange (uint64_t clip, float st)  { engine::edits::setPitchChange (song, clip, st); }

std::shared_ptr<const engine::AudioFileInfo> SongBuilder::infoOf (const juce::File& f) const
{
    return engine::FileInfo::of (song.tracktionEdit().engine, f);
}

void SongBuilder::finish (const std::set<uint64_t>& midiTracks, const juce::Array<juce::File>& audioFiles, Summary& summary)
{
    for (auto id : midiTracks)
    {
        auto* t = song.track (id);

        if (t == nullptr)
            continue;

        bool hasAudio = false;
        for (size_t i = 0; i < t->numChildren(); ++i)
            hasAudio = hasAudio || t->child (i).hasType ("AUDIOCLIP");

        // Instruments don't come across: give MIDI tracks Elsewhere's default synth so they make a sound
        if (! hasAudio)
            engine::edits::addDevice (song, id, EngineHelpers::defaultInstrumentType, 0);
    }

    const auto scenes = engine::song::scenesOf (song.root()).size();

    song.change ({}, [&] (engine::song::Writer& w)
    {
        for (auto& t : engine::song::tracksOf (w.root()))
            if (t.kind() == engine::song::Track::Kind::audio)
                engine::song::ensureSlots (w, t.node, scenes);

        engine::song::ensureSendsOnAllTracks (w);
    });

    for (auto& f : audioFiles)
    {
        auto af = engine::FileInfo::of (song.tracktionEdit().engine, f);

        if (! af->valid)
            continue;

        if (summary.firstSampleRate == 0.0)
            summary.firstSampleRate = af->sampleRate;
        else if (! juce::approximatelyEqual (summary.firstSampleRate, af->sampleRate))
            summary.mixedSampleRates = true;
    }
}

juce::File findFileNear (const juce::File& folder, const juce::String& fileName, std::map<juce::String, juce::File>& index)
{
    if (index.empty())
    {
        int budget = 50000;

        for (const auto& entry : juce::RangedDirectoryIterator (folder, true, "*", juce::File::findFiles))
        {
            index.insert ({ entry.getFile().getFileName().toLowerCase(), entry.getFile() });

            if (--budget <= 0)
                break;
        }

        index.insert ({ "", juce::File() });    // indexed, even if empty
    }

    auto it = index.find (fileName.toLowerCase());
    return it != index.end() ? it->second : juce::File();
}

std::optional<double> stereoSideFromName (const juce::String& fileName)
{
    auto ext = fileName.fromLastOccurrenceOf (".", false, false);
    auto name = ext.length() > 1 && ext.length() <= 4 && ! ext.equalsIgnoreCase ("L") && ! ext.equalsIgnoreCase ("R")
                    ? fileName.upToLastOccurrenceOf (".", false, false) : fileName;

    while (name.isNotEmpty() && (juce::CharacterFunctions::isDigit (name.getLastCharacter()) || name.endsWithChar ('_')))
        name = name.dropLastCharacters (1);

    for (auto sep : { ".", "_", "-", " " })
    {
        if (name.endsWithIgnoreCase (juce::String (sep) + "L"))  return -1.0;
        if (name.endsWithIgnoreCase (juce::String (sep) + "R"))  return 1.0;
    }

    return {};
}

double addHeadroom (te::Edit& edit)
{
    auto length = edit.getLength();

    if (length < 0.1s)
        return 0.0;

    juce::BigInteger tracks;
    auto all = te::getAllTracks (edit);

    for (int i = 0; i < all.size(); ++i)
        tracks.setBit (i);

    auto stats = elsewhere::engine::RenderQueue::measure ("Checking the mix's level", edit, { te::TimePosition(), te::toPosition (length) },
                                                          tracks, 512, 44100.0);

    if (stats.peak <= 1.0f)
        return 0.0;

    auto down = (double) juce::Decibels::gainToDecibels (stats.peak) + 1.0;

    if (auto master = edit.getMasterVolumePlugin())
        engine::edits::setVolumeDb (*master, (float) (master->getVolumeDb() - down));

    return down;
}

} // namespace elsewhere::SessionImport
