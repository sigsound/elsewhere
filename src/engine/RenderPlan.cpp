// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RenderPlan.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine::RenderPlan
{
namespace
{
    template <typename T>
    bool contains (const std::vector<T>& v, const T& x)
    {
        return std::find (v.begin(), v.end(), x) != v.end();
    }

    template <typename T>
    void addOnce (std::vector<T>& v, const T& x)
    {
        if (! contains (v, x))
            v.push_back (x);
    }

    std::string numberText (double n)
    {
        if (n == std::floor (n) && std::abs (n) < 1.0e15)
            return std::to_string ((long long) n);

        auto s = std::to_string (std::round (n * 100.0) / 100.0);

        while (! s.empty() && s.back() == '0')
            s.pop_back();

        if (! s.empty() && s.back() == '.')
            s.pop_back();

        return s;
    }

    std::string listOf (const std::vector<int>& values)
    {
        std::string s;

        for (size_t i = 0; i < values.size(); ++i)
            s += (i > 0 ? (i + 1 == values.size() ? " or " : ", ") : "") + std::to_string (values[i]);

        return s;
    }

    bool knownLayout (const std::string& l)
    {
        return l.empty() || l == "mono" || l == "stereo" || l == "5.1" || l == "7.1";
    }

    /** The audio tracks a render plays clips from: the whole song's, or the tracks', with
        what's in any folder among them. */
    std::vector<std::uint64_t> playingTracks (const Scene& scene, const Spec& spec)
    {
        std::vector<std::uint64_t> result;

        if (spec.tracks.empty())
        {
            for (auto& t : scene.tracks)
                if (t.audio)
                    result.push_back (t.id);

            return result;
        }

        for (auto id : spec.tracks)
            if (auto* t = scene.findTrack (id))
            {
                if (t->audio)
                    addOnce (result, t->id);
                else
                    for (auto sub : t->subTracks)
                        if (auto* s = scene.findTrack (sub); s != nullptr && s->audio)
                            addOnce (result, sub);
            }

        return result;
    }
}

//==============================================================================
std::string_view nameOf (Format f)
{
    switch (f)
    {
        case Format::wav:   return "wav";
        case Format::aiff:  return "aiff";
        case Format::flac:  return "flac";
        case Format::ogg:   return "ogg";
        case Format::mp3:   return "mp3";
        case Format::midi:  return "midi";
    }

    return {};
}

std::optional<Format> formatNamed (std::string_view name)
{
    for (auto f : allFormats)
        if (nameOf (f) == name)
            return f;

    return {};
}

std::string_view displayNameOf (Format f)
{
    switch (f)
    {
        case Format::wav:   return "WAV";
        case Format::aiff:  return "AIFF";
        case Format::flac:  return "FLAC";
        case Format::ogg:   return "Ogg Vorbis";
        case Format::mp3:   return "MP3";
        case Format::midi:  return "MIDI";
    }

    return {};
}

std::string_view extensionOf (Format f)
{
    switch (f)
    {
        case Format::wav:   return ".wav";
        case Format::aiff:  return ".aif";
        case Format::flac:  return ".flac";
        case Format::ogg:   return ".ogg";
        case Format::mp3:   return ".mp3";
        case Format::midi:  return ".mid";
    }

    return {};
}

bool carriesTags (Format f)
{
    return f == Format::wav || f == Format::ogg || f == Format::mp3;
}

//==============================================================================
const Scene::Track* Scene::findTrack (std::uint64_t id) const
{
    for (auto& t : tracks)
        if (t.id == id)
            return &t;

    return nullptr;
}

int Scene::indexOf (std::uint64_t id) const
{
    for (size_t i = 0; i < tracks.size(); ++i)
        if (tracks[i].id == id)
            return (int) i;

    return -1;
}

const Scene::Clip* Scene::findClip (std::uint64_t id) const
{
    for (auto& c : clips)
        if (c.id == id)
            return &c;

    return nullptr;
}

//==============================================================================
std::string check (const Scene& scene, const Spec& spec, const Abilities& abilities)
{
    if (spec.destination.empty())
        return "There's nowhere to write it";

    const auto name = std::string (displayNameOf (spec.format));

    if (! isMidi (spec.format) && ! abilities.available)
        return spec.format == Format::mp3 ? "MP3 can't be written without LAME installed"
                                          : name + " can't be written here";

    if (! (spec.sampleRate >= 8000.0 && spec.sampleRate <= 384000.0))
        return "A sample rate of " + numberText (spec.sampleRate) + " Hz is out of range (8000 to 384000 Hz)";

    if (! isMidi (spec.format))
    {
        if (! abilities.sampleRates.empty() && ! contains (abilities.sampleRates, (int) std::lround (spec.sampleRate)))
            return name + " can't be written at " + numberText (spec.sampleRate) + " Hz, only at "
                    + listOf (abilities.sampleRates) + " Hz";

        // A format with one depth writes that whatever's asked for, so there's nothing to check
        if (abilities.bitDepths.size() > 1 && ! contains (abilities.bitDepths, spec.bitDepth))
            return name + " can't be written in " + std::to_string (spec.bitDepth) + "-bit, only in "
                    + listOf (abilities.bitDepths) + "-bit";

        if (! knownLayout (spec.channelLayout))
            return "There's no channel layout called \"" + spec.channelLayout + "\"";
    }

    for (auto* ids : { &spec.tracks, &spec.mutedTracks })
        for (auto id : *ids)
            if (scene.findTrack (id) == nullptr)
                return "A track it asks for isn't in the song";

    for (auto id : spec.clips)
        if (scene.findClip (id) == nullptr)
            return "A clip it asks for isn't in the song";

    if (spec.time.has_value() ? ! (spec.time->second > spec.time->first) : ! (scene.length > 0.0))
        return "There's nothing to render in that time";

    return {};
}

//==============================================================================
std::vector<std::uint64_t> stemSources (const Scene& scene, const std::vector<std::uint64_t>& stemTracks)
{
    // The stem's own: the tracks and everything in any folder among them
    std::vector<std::uint64_t> stem;

    for (auto id : stemTracks)
        if (auto* t = scene.findTrack (id))
        {
            addOnce (stem, id);

            for (auto sub : t->subTracks)
                addOnce (stem, sub);
        }

    std::vector<std::uint64_t> sources, visited, toVisit = stem;

    auto addSource = [&] (std::uint64_t id)
    {
        if (scene.findTrack (id) != nullptr && ! contains (stem, id) && ! contains (sources, id))
        {
            sources.push_back (id);
            toVisit.push_back (id);
        }
    };

    // Until nothing new turns up: a source's own sources count too, and what's been visited
    // stops a loop of tracks feeding each other going round for ever
    while (! toVisit.empty())
    {
        auto id = toVisit.back();
        toVisit.pop_back();

        if (contains (visited, id))
            continue;

        visited.push_back (id);
        auto* t = scene.findTrack (id);

        // What's in a folder plays with it, so what it needs counts as well
        for (auto sub : t->subTracks)
            toVisit.push_back (sub);

        for (auto source : t->sidechainSources)
            addSource (source);

        // A return takes in every send to its bus
        for (auto bus : t->returnBuses)
            for (auto& other : scene.tracks)
                if (contains (other.sendBuses, bus))
                    addSource (other.id);

        // A rack plays once, fed by all its instances
        for (auto other : t->sharesRackWith)
            addSource (other);
    }

    return sources;
}

double tailAllowance (const Scene& scene, const Spec& spec, double end)
{
    auto limit = end + tailAllowanceSeconds;

    auto consider = [&] (const Scene::Clip& c)
    {
        if (c.start < end && c.end > end)
            return false;

        if (c.start >= end)
            limit = std::min (limit, c.start);

        return true;
    };

    if (! spec.clips.empty())
    {
        for (auto id : spec.clips)
            if (auto* c = scene.findClip (id); c != nullptr && ! consider (*c))
                return 0.0;
    }
    else
    {
        const auto tracks = playingTracks (scene, spec);

        for (auto& c : scene.clips)
            if (contains (tracks, c.track) && ! consider (c))
                return 0.0;
    }

    return limit - end;
}

double wrappedTail (const Scene& scene, const Spec& spec)
{
    double tail = 0.0;

    auto take = [&] (const std::vector<double>& tails)
    {
        for (auto t : tails)
            tail = std::max (tail, std::min (t, wrappedTailSeconds));
    };

    for (auto& t : scene.tracks)
    {
        bool rendered = spec.tracks.empty() || contains (spec.tracks, t.id);

        // A folder's devices play what's in it, and theirs come out through its own
        for (auto id : spec.tracks)
            if (auto* f = scene.findTrack (id); f != nullptr && contains (f->subTracks, t.id))
                rendered = true;

        if (rendered)
            take (t.deviceTails);
    }

    if (spec.useMasterPlugins)
        take (scene.masterDeviceTails);

    return tail;
}

int widestOutput (const Scene& scene)
{
    int widest = 0;

    for (auto& t : scene.tracks)
        if (! t.partOfSubmix)
            widest = std::max (widest, t.outputChannels);

    return widest;
}

//==============================================================================
Plan plan (const Scene& scene, const Spec& spec)
{
    Plan p;
    p.midi = isMidi (spec.format);
    p.start = spec.time.has_value() ? spec.time->first : 0.0;
    p.end = spec.time.has_value() ? spec.time->second : scene.length;
    p.clips = spec.clips;

    if (! p.midi)
    {
        p.trimSilence = spec.trimSilence && ! spec.wrapRemainder;

        if (spec.channelLayout == "mono")           p.mono = true;
        else if (spec.channelLayout == "stereo")    p.numChannels = 2;
        else if (spec.channelLayout == "5.1")       p.numChannels = 6;
        else if (spec.channelLayout == "7.1")       p.numChannels = 8;
        else                                        p.numChannels = std::max (2, widestOutput (scene));

        if (spec.wrapRemainder)
        {
            p.wrapRemainder = true;
            p.endAllowance = wrappedTail (scene, spec);
        }
        else if (spec.includeTails)
        {
            // An upper bound: the render stops once it's gone quiet
            p.endAllowance = tailAllowance (scene, spec, p.end);
        }
    }

    for (auto id : spec.tracks)
        if (auto i = scene.indexOf (id); i >= 0)
            addOnce (p.tracksToDo, i);

    p.tracksToMute = spec.mutedTracks;

    if (spec.includeSourceTracks && ! spec.tracks.empty())
    {
        auto seed = spec.tracks;
        seed.insert (seed.end(), spec.mutedTracks.begin(), spec.mutedTracks.end());

        for (auto id : stemSources (scene, seed))
            addOnce (p.tracksToMute, id);
    }

    // What's muted is still played, to feed what's rendered (only when it isn't the whole song,
    // where everything plays anyway)
    if (! p.tracksToMute.empty() && ! p.tracksToDo.empty())
        for (auto id : p.tracksToMute)
            if (auto i = scene.indexOf (id); i >= 0)
                addOnce (p.tracksToDo, i);

    std::vector<const Scene::Track*> named;

    for (auto id : spec.tracks)
        if (auto* t = scene.findTrack (id))
            named.push_back (t);

    if (named.size() == 1)
        p.name = named.front()->name;
    else
    {
        auto file = spec.destination.substr (spec.destination.find_last_of ("/\\") + 1);
        p.name = file.substr (0, file.find_last_of ('.'));
    }

    return p;
}
}
