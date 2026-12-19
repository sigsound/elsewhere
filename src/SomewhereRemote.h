// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "Theme.h"
#include "devices/SomewhereControlDevice.h"
#include "engine/adapters/SongControl.h"
#include "engine/adapters/SongDevice.h"
#include "engine/adapters/SongInputs.h"
#include "engine/adapters/SongMixer.h"

namespace elsewhere
{
//==============================================================================
/**
    What the phone's remote reads from the song and changes in it, by id: the selected track's
    state and devices, the controls its Chaos pad moves, the tracks its FX pad can play, and
    the switches, knobs and devices it works. SomewhereLink sends and receives the messages;
    this is what they mean for the song.
*/
namespace SomewhereRemote
{
    inline juce::var message (const char* type)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("type", type);
        return juce::var (o);
    }

    inline bool isAudioTrack (const engine::Node* t)        { return t != nullptr && t->hasType ("TRACK"); }

    /** A track's name as it's shown ("Track 2" for an audio track with none of its own). */
    inline juce::String nameOf (const engine::Node& t)       { return juce::String::fromUTF8 (engine::song::Track { t }.displayName().c_str()); }

    /** Any of the song's tracks by id, the marker, chord and arranger tracks included. */
    inline const engine::Node* anyTrack (engine::OpenSong& song, uint64_t id)
    {
        if (auto* t = song.track (id))
            return t;

        for (auto& t : engine::song::tracksOf (song.root()))
            if (t.id() == id)
                return &t.node;

        return nullptr;
    }

    /** Whether an audio track plays an instrument (so it takes the phone's keys and pads). */
    inline bool isInstrumentTrack (engine::OpenSong& song, uint64_t track)
    {
        auto* t = song.track (track);

        if (! isAudioTrack (t))
            return false;

        for (auto* d : engine::song::devicesOf (*t))
            if (SongDevice (song, engine::OpenSong::idOf (*d)).isInstrument())
                return true;

        return false;
    }

    /** How many knobs of a device the phone is sent at most (Poly has 128). */
    static constexpr int maxKnobsPerDevice = 160;

    //==============================================================================
    /** Which two controls the Chaos pad moves on a track (none when it has no Elsewhere synth). */
    struct ChaosTargets
    {
        juce::String synth;
        SongControl x, y;

        bool exists() const     { return x.exists() && y.exists(); }
    };

    inline ChaosTargets chaosTargetsOf (engine::OpenSong& song, uint64_t track)
    {
        auto* t = song.track (track);

        if (t == nullptr)
            return {};

        for (auto* d : engine::song::devicesOf (*t))
        {
            const auto type = std::string (d->get ("type"));
            const auto id = engine::OpenSong::idOf (*d);
            const SongDevice device (song, id);
            auto control = [&] (const char* c) { return device.control (c); };
            auto model = [&]
            {
                const auto m = control ("model");
                return m ? juce::roundToInt (m.current()) : 0;
            };
            auto make = [&] (const char* name, const char* x, const char* y) { return ChaosTargets { name, control (x), control (y) }; };

            // X is the brightness of the sound, Y its bite
            if (type == "elsewhereMono")
            {
                switch (model())
                {
                    case 1:  return make ("Mono", "accutoff", "acres");     // Acid
                    case 2:  return make ("Mono", "sycutoff", "sybpitch");  // Sync Lead
                    default: return make ("Mono", "cutoff", "emph");        // Seventy
                }
            }

            if (type == "elsewherePoly")
            {
                switch (model())
                {
                    case 1:  return make ("Poly", "qlp", "qlpres");         // Quad
                    case 2:  return make ("Poly", "vcutoff", "vres");       // Velvet
                    default: return make ("Poly", "pcutoff", "pres");       // Prism
                }
            }

            if (type == "elsewhereModular")
                return make ("Modular", "macro1", "macro2");
        }

        return {};
    }

    //==============================================================================
    /** A track's devices and their knobs: { id, type, name, on, patch?, pads?, knobs: [{ id, name, value 0..1, text,
        states?, choices? }] }. type is the device's type, so the phone can draw Elsewhere's own devices their own
        way; patch is the patch or kit the device's display shows (and the phone can step it); pads names a drum
        device's pads in note order. The fader and meter aren't devices here; the fader and pan cover them. */
    inline juce::var deviceListOf (engine::OpenSong& song, uint64_t track)
    {
        juce::Array<juce::var> devices;
        auto* t = song.track (track);

        if (t == nullptr)
            return devices;

        for (auto* n : engine::song::devicesOf (*t))
        {
            const auto type = std::string (n->get ("type"));

            if (type == "volume" || type == "level")
                continue;

            const SongDevice device (song, engine::OpenSong::idOf (*n));
            juce::Array<juce::var> knobs;

            for (auto& c : device.controls())
            {
                if (knobs.size() >= maxKnobsPerDevice)
                    break;

                auto* k = new juce::DynamicObject();
                k->setProperty ("id", juce::String (c.id()));
                k->setProperty ("name", c.tracktionName());
                k->setProperty ("value", c.normalisedValue());
                k->setProperty ("text", c.currentTextWithLabel());

                if (const auto steps = c.steps(); steps.size() >= 2)
                {
                    k->setProperty ("states", steps.size());

                    if (steps.size() <= 32)
                    {
                        juce::Array<juce::var> choices;
                        for (auto& s : steps)
                            choices.add (s);
                        k->setProperty ("choices", choices);
                    }
                }

                knobs.add (juce::var (k));
            }

            auto* d = new juce::DynamicObject();
            d->setProperty ("id", juce::String (device.getId()));
            d->setProperty ("type", juce::String::fromUTF8 (type.c_str()));
            d->setProperty ("name", device.name());
            d->setProperty ("on", device.isOn());

            if (auto own = device.elsewhereDevice())
            {
                if (auto patch = own->getPatchName(); patch.isNotEmpty())
                    d->setProperty ("patch", patch);

                if (auto names = own->getPadNames(); ! names.isEmpty())
                {
                    juce::Array<juce::var> pads;
                    for (auto& name : names)
                        pads.add (name);
                    d->setProperty ("pads", pads);
                }
            }

            d->setProperty ("knobs", knobs);
            devices.add (juce::var (d));
        }

        return devices;
    }

    /** The selected track as the phone shows it: its name and colour, fader and pan (not the
        master's), switches, devices and the controls its Chaos pad moves. */
    inline juce::var trackStateOf (engine::OpenSong& song, uint64_t track)
    {
        auto* t = anyTrack (song, track);
        auto m = message ("track");
        auto* o = m.getDynamicObject();

        if (t == nullptr || t->hasType ("MASTERTRACK"))
        {
            o->setProperty ("name", "No track selected");
            return m;
        }

        o->setProperty ("name", nameOf (*t));
        o->setProperty ("colour", "#" + Theme::ofTrack (*t).toDisplayString (false));

        // (a track's or group's fader)
        if (auto vol = SongMixer::volumeOf (song, track))
        {
            o->setProperty ("position", vol.current());
            o->setProperty ("pan", SongMixer::panOf (song, track).current());
        }

        o->setProperty ("id", juce::String (track));
        o->setProperty ("mute", engine::song::Track { *t }.muted());
        o->setProperty ("solo", engine::song::Track { *t }.soloed());

        if (isAudioTrack (t))
        {
            o->setProperty ("armed", SongInputs::isArmed (song, track));
            o->setProperty ("instrument", isInstrumentTrack (song, track));   // takes the phone's keys and pads
        }

        o->setProperty ("devices", deviceListOf (song, track));

        if (auto chaos = chaosTargetsOf (song, track); chaos.exists())
        {
            o->setProperty ("synth", chaos.synth);
            o->setProperty ("chaosX", chaos.x.tracktionName());
            o->setProperty ("chaosY", chaos.y.tracktionName());
        }

        return m;
    }

    /** The tracks the FX pad can play, in the song's order: every audio track. */
    inline juce::var trackListOf (engine::OpenSong& song)
    {
        juce::Array<juce::var> list;

        for (auto& t : engine::song::tracksOf (song.root()))
        {
            if (! isAudioTrack (&t.node))
                continue;

            bool fx = false;
            for (auto* d : engine::song::devicesOf (t.node))
                fx = fx || d->get ("type") == std::string_view (SomewhereControlDevice::xmlTypeName);

            auto* o = new juce::DynamicObject();
            o->setProperty ("id", juce::String (t.id()));
            o->setProperty ("name", nameOf (t.node));
            o->setProperty ("colour", "#" + Theme::ofTrack (t.node).toDisplayString (false));
            o->setProperty ("fx", fx);
            list.add (juce::var (o));
        }

        auto m = message ("tracks");
        m.getDynamicObject()->setProperty ("tracks", list);
        return m;
    }

    //==============================================================================
    /** A device on a track, by the id the phone sends (0 if it isn't on that track). */
    inline uint64_t deviceOn (engine::OpenSong& song, uint64_t track, const juce::var& device)
    {
        if (auto* t = song.track (track))
            for (auto* d : engine::song::devicesOf (*t))
                if (juce::String (engine::OpenSong::idOf (*d)) == device.toString())
                    return engine::OpenSong::idOf (*d);

        return 0;
    }

    /** A track's mute, solo or arm switch, a step to undo. */
    inline void setSwitch (engine::OpenSong& song, uint64_t track, const juce::String& which, bool on)
    {
        auto* t = anyTrack (song, track);

        if (t == nullptr || t->hasType ("MASTERTRACK"))
            return;

        song.newStep ("Somewhere " + which);

        if (which == "mute" || which == "solo")
        {
            const auto path = t->path();
            song.change ({}, [&] (engine::song::Writer& w)
            {
                if (which == "mute")
                    engine::song::setMuted (w, *w.root().at (path), on);
                else
                    engine::song::setSoloed (w, *w.root().at (path), on);
            });
        }
        else if (isAudioTrack (t))
        {
            SongInputs::arm (song, track, on);
        }
    }

    /** Turns one of a track's devices on or off, a step to undo. */
    inline void setDeviceOn (engine::OpenSong& song, uint64_t track, const juce::var& device, bool on)
    {
        if (const auto id = deviceOn (song, track, device))
        {
            const SongDevice d (song, id);
            song.newStep (juce::String (on ? "Turn on " : "Turn off ") + d.name());

            if (auto* n = d.node())
            {
                const auto path = n->path();
                song.change ({}, [&] (engine::song::Writer& w) { engine::song::setDeviceEnabled (w, *w.root().at (path), on); });
            }
        }
    }

    /** One of a track's devices' controls, by the ids the phone sends (none if it isn't there). */
    inline SongControl controlOn (engine::OpenSong& song, uint64_t track, const juce::var& device, const juce::String& control)
    {
        if (const auto id = deviceOn (song, track, device))
            return SongDevice (song, id).control (control.toStdString());

        return {};
    }

    /** The Somewhere Controls the FX pad plays: on every track that has one with "all",
        otherwise on the one track named (added to it, if `add`). By id. */
    inline std::vector<uint64_t> fxDevicesFor (engine::OpenSong& song, const juce::String& target, bool add)
    {
        const bool all = target == "all";
        std::vector<uint64_t> out;

        for (auto& t : engine::song::tracksOf (song.root()))
        {
            if (! isAudioTrack (&t.node) || (! all && juce::String (t.id()) != target))
                continue;

            uint64_t found = 0;
            for (auto* d : engine::song::devicesOf (t.node))
                if (found == 0 && d->get ("type") == std::string_view (SomewhereControlDevice::xmlTypeName))
                    found = engine::OpenSong::idOf (*d);

            if (found == 0 && add && ! all)
                found = SomewhereControlDevice::findOrAddTo (song, t.id());

            if (found != 0)
                out.push_back (found);
        }

        return out;
    }
}

} // namespace elsewhere
