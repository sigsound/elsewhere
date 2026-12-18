// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "OpenSong.h"
#include "SongDevice.h"
#include "AudioDevices.h"

namespace elsewhere
{
/**
    The mixer's routing as it works on the song, by id: where a track plays to, what keys a
    device, and whether a send comes before or after its track's fader. Each change is a step
    to undo, named for what it did; a route that would loop back on itself (engine/SongEdits:
    dependsOn) is never made.
*/
namespace SongMixer
{
    using engine::Node;

    inline juce::String nameOf (const Node& track)  { return juce::String::fromUTF8 (std::string (engine::song::Track { track }.name()).c_str()); }
    inline juce::String arrow()                     { return juce::String::fromUTF8 ("\xe2\x86\x92 "); }

    /** Where a track's output device is set: its name, as the song keeps it. */
    inline std::string outputDeviceOf (const Node& track)
    {
        auto* devices = track.firstChild ("OUTPUTDEVICES");
        auto* device = devices != nullptr ? devices->firstChild ("DEVICE") : nullptr;
        return device != nullptr ? std::string (device->get ("name")) : std::string();
    }

    /** "Main", "→ Bus", "→ Group" (in a submix), "No Output", a hardware output's name, or for
        the master the interface's. */
    inline juce::String outputName (engine::OpenSong& song, uint64_t trackId)
    {
        auto* n = song.track (trackId);

        if (n == nullptr)
            return {};

        if (n->hasType ("MASTERTRACK"))
        {
            if (auto name = engine::AudioDevices::getMainOutputName (song.tracktionEdit().engine); name.isNotEmpty())
                return name;

            return "Output";
        }

        const engine::song::Routing routing (song.root());

        if (auto* parent = n->parent(); parent != nullptr && parent->hasType ("FOLDERTRACK") && routing.isPartOfSubmix (*n))
            return arrow() + nameOf (*parent);

        if (n->hasType ("TRACK"))
        {
            if (auto* dest = routing.destination (*n))
                return arrow() + nameOf (*dest);

            const auto device = outputDeviceOf (*n);

            if (device == "(none)")
                return "No Output";

            if (! device.empty() && device.rfind ("track ", 0) != 0
                 && juce::String (device) != te::DeviceManager::getDefaultAudioOutDeviceName (false))
            {
                // (a hardware output is kept by its id; shown by its name)
                for (auto* dev : engine::AudioDevices::getAudioOutputs (song.tracktionEdit().engine))
                    if (dev->getDeviceID() == juce::String (device) || dev->getName() == juce::String (device))
                        return dev->getName();

                return juce::String (device);
            }
        }

        return "Main";
    }

    /** Whether it plays to the main output. */
    inline bool playsToMain (engine::OpenSong& song, uint64_t trackId)     { return outputName (song, trackId) == "Main"; }

    inline bool playsTo (engine::OpenSong& song, uint64_t trackId, uint64_t destId)
    {
        auto* n = song.track (trackId);
        auto* d = song.track (destId);
        return n != nullptr && d != nullptr && n->hasType ("TRACK") && engine::song::Routing (song.root()).destination (*n) == d;
    }

    inline bool playsToNothing (engine::OpenSong& song, uint64_t trackId)
    {
        auto* n = song.track (trackId);
        return n != nullptr && outputDeviceOf (*n) == "(none)";
    }

    inline bool canOutputTo (engine::OpenSong& song, uint64_t trackId, uint64_t destId)
    {
        auto* n = song.track (trackId);
        auto* d = song.track (destId);
        return n != nullptr && d != nullptr && d->hasType ("TRACK") && engine::song::canOutputTo (song.root(), *n, *d);
    }

    /** Plays a track into another (0: the main output), a step to undo. */
    inline void setOutput (engine::OpenSong& song, uint64_t trackId, uint64_t destId)
    {
        auto* n = song.track (trackId);
        auto* d = destId != 0 ? song.track (destId) : nullptr;

        if (n == nullptr || ! n->hasType ("TRACK") || (destId != 0 && ! canOutputTo (song, trackId, destId)))
            return;

        song.change (d != nullptr ? "Output to " + nameOf (*d) : juce::String ("Output to Main"), [&] (engine::song::Writer& w)
        {
            if (d != nullptr)
                engine::song::setOutputToTrack (w, song.root(), *n, d);
            else
                engine::song::setTrackOutput (w, *n, te::DeviceManager::getDefaultAudioOutDeviceName (false).toStdString());
        });
    }

    /** Plays a track nowhere (one that only keys a device, say), a step to undo. */
    inline void setNoOutput (engine::OpenSong& song, uint64_t trackId)
    {
        if (auto* n = song.track (trackId); n != nullptr && n->hasType ("TRACK"))
            song.change ("No output", [&] (engine::song::Writer& w) { engine::song::setTrackOutput (w, *n, "(none)"); });
    }

    //==============================================================================
    /** How many audio channels a device takes in and gives out: the engine's device's (see
        SongDevices::channelsOf), or for one of Tracktion's own kinds, Tracktion's plug-in's. */
    inline SongDevices::Channels channelsOf (const SongDevice& device)
    {
        if (auto c = SongDevices::of (device.getSong().tracktionEdit()).channelsOf (device.getId()))
            return *c;

        juce::StringArray ins, outs;

        if (auto* p = device.tracktion())
            p->getChannelNames (&ins, &outs);

        return { ins.size(), outs.size() };
    }

    /** Whether a device takes a key input: one on a track (the master's play after every
        track) with more inputs than a pair, or than it has outputs. */
    inline bool canKey (const SongDevice& device)
    {
        auto* n = device.node();

        if (n == nullptr || engine::song::trackOfDevice (*n) == nullptr)
            return false;

        const auto c = channelsOf (device);
        return c.ins > 2 || c.ins > c.outs;
    }

    /** The track keying a device (0 for none), and whether it's one that's gone (undo brings it back). */
    inline uint64_t keyOf (const SongDevice& device)
    {
        auto* n = device.node();
        return n != nullptr ? (uint64_t) engine::Values::getInt (*n, "sidechainSourceID", 0) : 0;
    }

    inline bool keyIsMissing (const SongDevice& device)    { const auto k = keyOf (device); return k != 0 && device.getSong().track (k) == nullptr; }

    inline bool canKeyFrom (const SongDevice& device, uint64_t source)
    {
        auto* n = device.node();
        auto* t = device.getSong().track (source);
        return n != nullptr && t != nullptr && t->hasType ("TRACK") && engine::song::canKeyFrom (device.getSong().root(), *n, *t);
    }

    /** Keys a device from a track's output (after its fader), or from nothing (0), a step to
        undo: fresh wires each time, the track's own channels then the key's. */
    inline void setKey (const SongDevice& device, uint64_t source)
    {
        auto& song = device.getSong();
        auto* n = device.node();
        auto* t = source != 0 ? song.track (source) : nullptr;

        if (n == nullptr || (source != 0 && ! canKeyFrom (device, source)))
            return;

        const auto numInputs = channelsOf (device).ins;

        song.change (t != nullptr ? "Sidechain from " + nameOf (*t) : juce::String ("No sidechain"), [&] (engine::song::Writer& w)
        {
            const auto path = n->path();

            if (auto* wires = n->firstChild ("SIDECHAINCONNECTIONS"))
                engine::song::removeDevice (w, *wires);

            auto* now = w.root().at (path);

            if (now == nullptr)
                return;

            if (t == nullptr)
            {
                engine::song::setSidechainSource (w, *now, "0");
                return;
            }

            engine::song::setSidechainSource (w, *now, std::to_string (source));

            if (auto* again = w.root().at (path))
                engine::song::addSidechainWires (w, *again, numInputs);
        });
    }

    //==============================================================================
    /** A track's send, by its id: whether it comes before the fader, and switching it. */
    inline bool isPreFader (engine::OpenSong& song, uint64_t trackId, uint64_t sendId)
    {
        auto* t = song.track (trackId);
        auto* s = SongDevice::find (song.root(), sendId);
        return t != nullptr && s != nullptr && engine::song::isPreFader (*t, *s);
    }

    inline void setPreFader (engine::OpenSong& song, uint64_t trackId, uint64_t sendId, bool pre)
    {
        auto* t = song.track (trackId);
        auto* s = SongDevice::find (song.root(), sendId);

        if (t != nullptr && s != nullptr && s->parent() == t && engine::song::isPreFader (*t, *s) != pre)
            song.change (pre ? "Pre-fader send" : "Post-fader send", [&] (engine::song::Writer& w) { engine::song::setPreFader (w, *t, *s, pre); });
    }

    /** A track's sends, by id, in bus order. */
    inline std::vector<uint64_t> sendsOf (engine::OpenSong& song, uint64_t trackId)
    {
        std::vector<std::pair<int, uint64_t>> sends;

        if (auto* t = song.track (trackId))
            for (auto* d : engine::song::devicesOf (*t))
                if (d->get ("type") == "auxsend")
                    sends.emplace_back (engine::Values::getInt (*d, "busNum", 0), (uint64_t) engine::Values::getInt (*d, "id", 0));

        std::stable_sort (sends.begin(), sends.end(), [] (auto& a, auto& b) { return a.first < b.first; });
        std::vector<uint64_t> out;

        for (auto& [bus, id] : sends)
            out.push_back (id);

        return out;
    }

    /** A send's bus, by its id (-1 if it's gone). */
    inline int busOf (engine::OpenSong& song, uint64_t sendId)
    {
        auto* s = SongDevice::find (song.root(), sendId);
        return s != nullptr ? engine::Values::getInt (*s, "busNum", 0) : -1;
    }

    /** A track's fader device (0 if it has none). */
    inline uint64_t faderOf (engine::OpenSong& song, uint64_t trackId)
    {
        auto* t = song.track (trackId);
        auto* f = t != nullptr ? engine::song::faderOf (song.root(), *t) : nullptr;
        return f != nullptr ? (uint64_t) engine::Values::getInt (*f, "id", 0) : 0;
    }

    /** A track's level meter device, or the song's output's for the master (0 if it has none). */
    inline uint64_t meterOf (engine::OpenSong& song, uint64_t trackId)
    {
        auto* t = song.track (trackId);
        auto* m = t != nullptr ? engine::song::levelMeterOf (song.root(), *t) : nullptr;
        return m != nullptr ? (uint64_t) engine::Values::getInt (*m, "id", 0) : 0;
    }

    /** A track's volume, or pan, on its fader, by the fader's id (empty if it has no fader). */
    inline SongControl volumeOf (engine::OpenSong& song, uint64_t trackId)
    {
        auto* t = song.track (trackId);
        const bool master = t != nullptr && t->hasType ("MASTERTRACK");
        return SongControl (song.tracktionEdit(), faderOf (song, trackId), master ? "master volume" : "volume");
    }

    inline SongControl panOf (engine::OpenSong& song, uint64_t trackId)
    {
        auto* t = song.track (trackId);
        const bool master = t != nullptr && t->hasType ("MASTERTRACK");
        return SongControl (song.tracktionEdit(), faderOf (song, trackId), master ? "master pan" : "pan");
    }
}

} // namespace elsewhere
