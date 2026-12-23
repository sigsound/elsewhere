// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SomewhereRemote.h"
#include "EngineHelpersTracktionTests.h"
#include "engine/adapters/DevicePluginTracktionTests.h"

namespace elsewhere::SomewhereRemote::tracktionWay
{
    /** For the checks: the phone's remote as it read and changed Tracktion's edit, before it
        did so by id (SomewhereRemote.h), to compare the two. */

    /** A track's Somewhere Control, or null (by Tracktion's plug-ins). */
    inline SomewhereControlDevice* findControlOn (te::Track& t)
    {
        for (auto* p : t.pluginList)
            if (auto* d = deviceOf<SomewhereControlDevice> (p))
                return d;

        return nullptr;
    }

    /** A track's Somewhere Control, added at the end of its devices (before the fader and
        meter) if it has none (by Tracktion's plug-ins). */
    inline SomewhereControlDevice* findOrAddControlTo (te::AudioTrack& t)
    {
        if (auto* d = findControlOn (t))
            return d;

        auto& list = t.pluginList;
        int index = list.size();

        for (int i = 0; i < list.size(); ++i)
            if (EngineHelpers::isMixerDeviceType (list[i]->getPluginType()))
            {
                index = i;
                break;
            }

        return deviceOf<SomewhereControlDevice> (engine::edits::addDevice (list, SomewhereControlDevice::xmlTypeName, index));
    }

    struct ChaosTargets
    {
        juce::String synth;
        te::AutomatableParameter::Ptr x, y;
    };

    inline ChaosTargets findChaosTargets (te::Track& track)
    {
        for (auto p : track.pluginList)
        {
            auto type = p->getPluginType();
            auto model = [&p]
            {
                auto m = p->getAutomatableParameterByID ("model");
                return m != nullptr ? juce::roundToInt (m->getCurrentValue()) : 0;
            };
            auto make = [&p] (const char* name, const char* x, const char* y)
            {
                return ChaosTargets { name, p->getAutomatableParameterByID (x), p->getAutomatableParameterByID (y) };
            };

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

    static constexpr int maxKnobsPerDevice = 160;

    inline juce::var deviceList (te::Track& t)
    {
        juce::Array<juce::var> devices;

        for (auto* p : t.pluginList)
        {
            if (dynamic_cast<te::VolumeAndPanPlugin*> (p) != nullptr || dynamic_cast<te::LevelMeterPlugin*> (p) != nullptr)
                continue;

            juce::Array<juce::var> knobs;
            for (auto* ap : p->getAutomatableParameters())
            {
                if (knobs.size() >= maxKnobsPerDevice)
                    break;

                auto* k = new juce::DynamicObject();
                k->setProperty ("id", ap->paramID);
                k->setProperty ("name", ap->getParameterName());
                k->setProperty ("value", ap->getCurrentNormalisedValue());
                k->setProperty ("text", ap->getCurrentValueAsStringWithLabel());
                // Elsewhere's own devices step their choices by 1 rather than calling themselves discrete
                int states = ap->isDiscrete() ? ap->getNumberOfStates() : 0;
                if (states == 0 && ap->valueRange.interval >= 1.0f)
                    if (auto n = juce::roundToInt ((ap->valueRange.end - ap->valueRange.start) / ap->valueRange.interval) + 1; n >= 2 && n <= 32)
                        states = n;

                if (states >= 2)
                {
                    k->setProperty ("states", states);

                    if (states >= 2 && states <= 32)
                    {
                        auto labels = ap->getAllLabels();
                        if (labels.size() != states)
                        {
                            labels.clear();
                            for (int i = 0; i < states; ++i)
                                labels.add (ap->valueToString (ap->valueRange.convertFrom0to1 ((float) i / (float) (states - 1))));
                        }

                        juce::Array<juce::var> choices;
                        for (auto& l : labels)
                            choices.add (l);
                        k->setProperty ("choices", choices);
                    }
                }
                knobs.add (juce::var (k));
            }

            auto* d = new juce::DynamicObject();
            d->setProperty ("id", p->itemID.toString());
            d->setProperty ("type", p->getPluginType());
            d->setProperty ("name", p->getName());
            d->setProperty ("on", p->isEnabled());

            if (auto* own = deviceOf<ElsewhereDevice> (p))
            {
                if (auto patch = own->getPatchName(); patch.isNotEmpty())
                    d->setProperty ("patch", patch);

                if (auto names = own->getPadNames(); ! names.isEmpty())
                {
                    juce::Array<juce::var> pads;
                    for (auto& n : names)
                        pads.add (n);
                    d->setProperty ("pads", pads);
                }
            }

            d->setProperty ("knobs", knobs);
            devices.add (juce::var (d));
        }

        return devices;
    }

    inline juce::var trackState (engine::OpenSong& song, te::Track* t)
    {
        if (t == nullptr || t->isMasterTrack())
        {
            auto m = message ("track");
            m.getDynamicObject()->setProperty ("name", "No track selected");
            return m;
        }

        auto m = message ("track");
        auto* o = m.getDynamicObject();
        o->setProperty ("name", t->getName());

        auto colour = Theme::ofTrack (*t);
        o->setProperty ("colour", "#" + colour.toDisplayString (false));

        if (auto vol = SongMixer::volumeOf (song, t->itemID.getRawID()); vol && ! t->isMasterTrack())
        {
            o->setProperty ("position", vol.current());
            o->setProperty ("pan", SongMixer::panOf (song, t->itemID.getRawID()).current());
        }

        o->setProperty ("id", t->itemID.toString());
        o->setProperty ("mute", engine::isMuted (*t, false));
        o->setProperty ("solo", engine::isSoloed (*t, false));
        if (auto* at = dynamic_cast<te::AudioTrack*> (t))
        {
            o->setProperty ("armed", EngineHelpers::isTrackArmed (*at));
            o->setProperty ("instrument", EngineHelpers::isInstrumentTrack (*at));
        }
        o->setProperty ("devices", deviceList (*t));

        auto chaos = findChaosTargets (*t);
        if (chaos.x != nullptr && chaos.y != nullptr)
        {
            o->setProperty ("synth", chaos.synth);
            o->setProperty ("chaosX", chaos.x->getParameterName());
            o->setProperty ("chaosY", chaos.y->getParameterName());
        }

        return m;
    }

    inline juce::var trackList (te::Edit& edit)
    {
        juce::Array<juce::var> list;

        for (auto* t : te::getAudioTracks (edit))
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", t->itemID.toString());
            o->setProperty ("name", t->getName());
            o->setProperty ("colour", "#" + Theme::ofTrack (*t).toDisplayString (false));
            o->setProperty ("fx", findControlOn (*t) != nullptr);
            list.add (juce::var (o));
        }

        auto m = message ("tracks");
        m.getDynamicObject()->setProperty ("tracks", list);
        return m;
    }

    inline void setSwitch (te::Track& t, const juce::String& which, bool on)
    {
        t.edit.getUndoManager().beginNewTransaction ("Somewhere " + which);

        if (which == "mute")        engine::edits::setMuted (t, on);
        else if (which == "solo")   engine::edits::setSoloed (t, on);
        else if (auto* at = dynamic_cast<te::AudioTrack*> (&t))
            EngineHelpers::armTrack (*at, on);
    }

    inline void setDeviceOn (te::Track& t, const juce::var& id, bool on)
    {
        for (auto* p : t.pluginList)
            if (p->itemID == te::EditItemID::fromVar (id))
            {
                p->edit.getUndoManager().beginNewTransaction (juce::String (on ? "Turn on " : "Turn off ") + p->getName());
                engine::edits::setDeviceEnabled (*p, on);
                return;
            }
    }

    /** A knob turned and let go (one gesture). */
    inline void turnKnob (te::Track& t, const juce::var& device, const juce::String& id, float value)
    {
        te::AutomatableParameter::Ptr param;
        for (auto* p : t.pluginList)
            if (p->itemID == te::EditItemID::fromVar (device))
                param = p->getAutomatableParameterByID (id);

        if (param == nullptr)
            return;

        t.edit.getUndoManager().beginNewTransaction ("Somewhere " + param->getParameterName());
        SongControl (*param).begin();
        SongControl (*param).setNormalised (juce::jlimit (0.0f, 1.0f, value));
        SongControl (*param).end();
    }

    /** The Chaos pad touched, moved to (x, y) and held there. */
    inline void moveChaos (te::Track& t, float x, float y)
    {
        auto chaos = findChaosTargets (t);
        if (chaos.x == nullptr || chaos.y == nullptr)
            return;

        t.edit.getUndoManager().beginNewTransaction ("Somewhere chaos");
        SongControl (*chaos.x).begin();
        SongControl (*chaos.y).begin();
        SongControl (*chaos.x).setNormalised (x);
        SongControl (*chaos.y).setNormalised (y);
        SongControl (*chaos.x).end();
        SongControl (*chaos.y).end();
    }

    /** The FX pads' Somewhere Controls: every track's that has one with "all", otherwise the
        named track's (added to it, if `add`), by their ids. */
    inline std::vector<uint64_t> fxDevicesFor (te::Edit& edit, const juce::String& target, bool add)
    {
        const bool all = target == "all";
        std::vector<uint64_t> out;

        for (auto* t : te::getAudioTracks (edit))
        {
            if (! (all ? findControlOn (*t) != nullptr : t->itemID == te::EditItemID::fromVar (target)))
                continue;

            auto* d = findControlOn (*t);
            if (d == nullptr && add && ! all)
                d = findOrAddControlTo (*t);
            if (d != nullptr)
                out.push_back (d->plugin().itemID.getRawID());
        }

        return out;
    }
}
