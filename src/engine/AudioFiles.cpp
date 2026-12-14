// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AudioFiles.h"
#include "TreeXml.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <sstream>

namespace elsewhere::engine
{
namespace
{
    const std::string* find (const std::map<std::string, std::string>& m, const char* key)
    {
        auto i = m.find (key);
        return i != m.end() ? &i->second : nullptr;
    }

    std::string value (const std::map<std::string, std::string>& m, const char* key)
    {
        auto* v = find (m, key);
        return v != nullptr ? *v : std::string();
    }

    /** Leading number of a string, as the formats' readers write them: 0 if there's none. */
    double number (std::string_view s)
    {
        while (! s.empty() && std::isspace ((unsigned char) s.front()))
            s.remove_prefix (1);

        try { return s.empty() ? 0.0 : std::stod (std::string (s)); }
        catch (...) { return 0.0; }
    }

    int whole (std::string_view s)      { return (int) number (s); }

    /** A note's name ("C", "F#", "Bb") as its MIDI note in the octave from middle C, or -1. */
    int pitchOf (std::string_view name)
    {
        static constexpr int steps[] = { 9, 11, 0, 2, 4, 5, 7 };   // A to G

        if (name.empty())
            return -1;

        const auto letter = (char) std::toupper ((unsigned char) name[0]);

        if (letter < 'A' || letter > 'G')
            return -1;

        int pc = steps[letter - 'A'];

        if (name.size() > 1 && name[1] == '#')  ++pc;
        if (name.size() > 1 && name[1] == 'b')  --pc;

        return 60 + (pc + 12) % 12;
    }

    std::vector<std::string> tokens (std::string_view s, char by)
    {
        std::vector<std::string> out;
        std::string t;

        for (auto ch : s)
        {
            if (ch == by)
            {
                out.push_back (t);
                t.clear();
            }
            else
            {
                t += ch;
            }
        }

        out.push_back (t);
        return out;
    }

    void addTags (LoopInfo& info, std::string_view list)
    {
        for (auto& t : tokens (list, ';'))
            if (! t.empty())
                info.tags.push_back (t);
    }

    double secondsOf (double sampleRate, int64_t length)     { return sampleRate > 0.0 ? (double) length / sampleRate : 0.0; }

    double bpmOf (double beats, double sampleRate, int64_t length)
    {
        const auto seconds = secondsOf (sampleRate, length);
        return seconds > 0.0 ? beats * 60.0 / seconds : 0.0;
    }

    /** The loop info a WAV file saved by an earlier version of the app carries, as XML. */
    bool fromSavedXml (LoopInfo& info, const std::string& xml)
    {
        auto node = Xml::read (xml);

        if (node == nullptr)
            return false;

        info.numBeats = number (node->get ("numBeats"));
        info.numerator = whole (node->get ("numerator"));
        info.denominator = whole (node->get ("denominator"));
        info.rootNote = node->has ("rootNote") ? whole (node->get ("rootNote")) : -1;
        info.oneShot = whole (node->get ("oneShot")) != 0;
        info.bpm = number (node->get ("bpm"));
        info.inMarker = (int64_t) number (node->get ("inMarker"));
        info.outMarker = node->has ("outMarker") ? (int64_t) number (node->get ("outMarker")) : -1;

        if (auto* points = node->firstChild ("LOOPPOINTS"))
            for (size_t i = 0; i < points->numChildren(); ++i)
                info.loopPoints.push_back ({ (int64_t) number (points->child (i).get ("value")), whole (points->child (i).get ("type")) });

        if (auto* tags = node->firstChild ("TAGS"))
            for (size_t i = 0; i < tags->numChildren(); ++i)
                info.tags.emplace_back (tags->child (i).get ("name"));

        return true;
    }

    /** A loop's tempo from its file name ("Drums 120bpm", "pad_92_Am"), or 0. */
    double tempoFromName (const std::string& rawName)
    {
        auto name = rawName;
        std::replace (name.begin(), name.end(), ' ', '_');
        std::replace (name.begin(), name.end(), '-', '_');
        auto parts = tokens (name, '_');
        std::reverse (parts.begin(), parts.end());

        auto asTempo = [] (std::string t) -> double
        {
            while (! t.empty() && t.front() == '0')
                t.erase (0, 1);

            // (a tempo has at most three digits: a longer run, such as a date or a take number,
            // isn't one, and could be too big to read)
            if (t.empty() || t.size() > 3 || ! std::all_of (t.begin(), t.end(), [] (char ch) { return std::isdigit ((unsigned char) ch); }))
                return 0.0;

            const auto v = std::stoi (t);
            return v > 50 && v < 250 ? (double) v : 0.0;
        };

        for (auto t : parts)
        {
            std::string lower;
            for (auto ch : t) lower += (char) std::tolower ((unsigned char) ch);

            if (auto at = lower.find ("bpm"); at != std::string::npos)
                if (auto v = asTempo (lower.erase (at, 3)); v > 0.0)
                    return v;
        }

        for (auto& t : parts)
            if (auto v = asTempo (t); v > 0.0)
                return v;

        return 0.0;
    }

    /** A loop's key from its file name ("Am", "f#min", "Cmaj"), as a root note, or -1. */
    int rootFromName (const std::string& rawName)
    {
        std::string name;
        for (auto ch : rawName) name += ch == ' ' ? '_' : (char) std::tolower ((unsigned char) ch);
        auto parts = tokens (name, '_');
        std::reverse (parts.begin(), parts.end());

        for (auto t : parts)
        {
            auto endsWith = [&t] (std::string_view e) { return t.size() >= e.size() && t.compare (t.size() - e.size(), e.size(), e) == 0; };

            if (endsWith ("min") || endsWith ("maj"))   t.resize (t.size() - 3);
            else if (endsWith ("m"))                    t.resize (t.size() - 1);

            // A to G#, around middle C
            static const char* const names[] = { "a", "a#", "bb", "b", "c", "c#", "db", "d", "d#", "eb", "e", "f", "f#", "gb", "g", "g#", "ab" };

            if (std::find (std::begin (names), std::end (names), t) != std::end (names))
            {
                const auto p = pitchOf (t);
                return p >= 69 ? p - 12 : p;
            }
        }

        return -1;
    }
}

//==============================================================================
double LoopInfo::beatsPerSecond (double sampleRate, int64_t lengthInSamples) const noexcept
{
    if (sampleRate <= 0.0)
        return 2.0;

    auto out = outMarker;

    if (out == -1 || out > lengthInSamples)
        out = lengthInSamples;

    const auto seconds = (double) (out - inMarker) / sampleRate;
    return out <= 0 || seconds <= 0.0 ? 2.0 : numBeats / seconds;
}

LoopInfo loopInfoFrom (FileKind kind, const std::map<std::string, std::string>& m, double sampleRate, int64_t length,
                       const std::string& fileName)
{
    LoopInfo info;

    if (kind == FileKind::aiff)
    {
        info.rootNote = value (m, "apple root set") == "1" ? whole (value (m, "apple root note")) : -1;
        info.oneShot = value (m, "apple one shot") == "1";
        info.denominator = whole (value (m, "apple denominator"));
        info.numerator = whole (value (m, "apple numerator"));
        info.numBeats = number (value (m, "apple beats"));
        info.bpm = bpmOf (info.numBeats, sampleRate, length);
        addTags (info, value (m, "apple tag"));
        addTags (info, value (m, "apple key"));
    }
    else if (auto* saved = (kind == FileKind::wav || kind == FileKind::native) ? find (m, "tracktion loop info") : nullptr;
             saved != nullptr && ! saved->empty() && fromSavedXml (info, *saved))
    {
    }
    else if (kind == FileKind::native)
    {
        // The tags the system's decoder gives
        const auto tempo = value (m, "tempo");
        info.bpm = number (tempo);

        if (! tempo.empty())
            info.numBeats = secondsOf (sampleRate, length) / 60.0 * info.bpm;

        if (auto beats = value (m, "beat count"); ! beats.empty() && info.bpm == 0.0)
        {
            // Fixed: Tracktion's tempo from a beat count was divided by 60 rather than times it
            info.numBeats = whole (beats);
            info.bpm = bpmOf (info.numBeats, sampleRate, length);
        }

        if (auto sig = value (m, "time signature"); ! sig.empty())
        {
            // Fixed: "3/4" is three beats of a quarter; Tracktion read them the other way round
            auto parts = tokens (sig, '/');
            info.numerator = whole (parts[0]);
            info.denominator = parts.size() > 1 ? whole (parts[1]) : 0;
        }

        if (auto key = value (m, "key signature"); ! key.empty())
        {
            info.rootNote = pitchOf (key);
            info.tags.push_back (key.back() == 'm' ? "minor" : "major");
        }
    }
    else if (kind == FileKind::wav || find (m, "acid beats") != nullptr || find (m, "acid numerator") != nullptr)
    {
        // A WAV's sampler chunk isn't taken as its key: writers put a unity note of middle C in
        // it whether or not the sound's pitched, and a drum hit taken to be in C would be
        // transposed with the song
        info.rootNote = value (m, "acid root set") == "1" ? whole (value (m, "acid root note")) : -1;
        info.oneShot = value (m, "acid one shot") == "1";
        info.denominator = whole (value (m, "acid denominator"));
        info.numerator = whole (value (m, "acid numerator"));
        info.numBeats = number (value (m, "acid beats"));
        info.bpm = bpmOf (info.numBeats, sampleRate, length);
    }
    else if (auto note = whole (value (m, "MidiUnityNote")); note > 0)
    {
        info.rootNote = note;
    }

    // A loop that says nothing of its tempo: from a cue that names it, or its file name, if
    // that makes it a whole number of bars of 4/4
    if (! fileName.empty() && info.bpm < 0.001)
    {
        const auto seconds = secondsOf (sampleRate, length);

        if (seconds > 1.0 && seconds <= 60.0)
        {
            double tempo = 0.0;

            if (auto cue = value (m, "CueLabel0Text"); cue.find ("Tempo:") != std::string::npos)
                if (auto v = (float) number (cue.substr (cue.find ("Tempo: ") != std::string::npos ? cue.find ("Tempo: ") + 7 : cue.size())); v >= 50 && v <= 250)
                    tempo = v;

            if (tempo == 0.0)
                tempo = tempoFromName (fileName);

            if (tempo > 0.0)
            {
                const auto beats = (double) ((float) tempo / 60.0f) * seconds;
                const auto rem = std::fmod (beats, 4.0);

                if (! (rem < 0.0 || (rem > 0.1f && rem < 3.9f) || rem > 4.0))
                {
                    info.numBeats = beats;
                    info.oneShot = false;
                    info.numerator = info.denominator = 4;
                    info.bpm = bpmOf (info.numBeats, sampleRate, length);

                    if (auto root = rootFromName (fileName); root >= 0)
                        info.rootNote = root;
                }
            }
        }
    }

    return info;
}

//==============================================================================
AudioFiles::AudioFiles (Prober p) : prober (std::move (p)) {}

std::pair<int64_t, int64_t> AudioFiles::stampOf (const std::string& path)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size (path, ec);

    if (ec)
        return { -1, 0 };

    const auto time = std::filesystem::last_write_time (path, ec);
    return { (int64_t) size, ec ? 0 : (int64_t) std::chrono::duration_cast<std::chrono::nanoseconds> (time.time_since_epoch()).count() };
}

std::shared_ptr<const AudioFileInfo> AudioFiles::get (const std::string& path)
{
    const auto [size, modified] = stampOf (path);

    {
        std::lock_guard l (lock);

        if (auto i = known.find (path); i != known.end() && i->second->fileSize == size && i->second->modified == modified)
            return i->second;
    }

    auto info = std::make_shared<AudioFileInfo>();
    info->fileSize = size;
    info->modified = modified;

    if (size >= 0)
    {
        if (auto probe = prober (path))
        {
            info->valid = probe->sampleRate > 0.0;
            info->kind = probe->kind;
            info->sampleRate = probe->sampleRate;
            info->lengthInSamples = probe->lengthInSamples;
            info->numChannels = probe->numChannels;
            info->bitsPerSample = probe->bitsPerSample;
            info->floatingPoint = probe->floatingPoint;
            info->metadata = std::move (probe->metadata);
            info->speakers = std::move (probe->speakers);
            info->loopInfo = loopInfoFrom (info->kind, info->metadata, info->sampleRate, info->lengthInSamples,
                                           std::filesystem::path (path).stem().string());
        }
    }

    std::lock_guard l (lock);
    ++reads;
    known[path] = info;
    return info;
}

void AudioFiles::changed (const std::string& path)
{
    std::map<int, Listener> toTell;

    {
        std::lock_guard l (lock);
        known.erase (path);
        toTell = listeners;
    }

    for (auto& [n, listener] : toTell)
        listener (path);
}

void AudioFiles::clear()
{
    std::lock_guard l (lock);
    known.clear();
}

int AudioFiles::addListener (Listener l)
{
    std::lock_guard g (lock);
    listeners[nextListener] = std::move (l);
    return nextListener++;
}

void AudioFiles::removeListener (int n)
{
    std::lock_guard g (lock);
    listeners.erase (n);
}

int AudioFiles::getNumReads() const noexcept
{
    std::lock_guard l (lock);
    return reads;
}
}
