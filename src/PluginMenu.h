// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "devices/DeviceBase.h"
#include "Modulators.h"
#include "KnownPlugins.h"

namespace elsewhere
{
//==============================================================================
/** Builds the "add device" popup: built-in instruments/effects plus every
    scanned VST3, AU and CLAP plug-in, grouped by manufacturer. */
namespace PluginMenu
{
    struct BuiltIn
    {
        juce::String name, xmlType;
        bool isInstrument;
    };

    /** The engine's own plug-ins still offered beside Elsewhere's devices. Its EQ, compressor,
        reverb, delay, chorus, phaser, low/high pass, pitch shift, 4OSC and Sampler aren't:
        projects that used them open with Elsewhere's devices in their place (see OldEffects.h). */
    inline std::vector<BuiltIn> getBuiltIns()
    {
        return {
            { "Utility (Vol/Pan)", te::VolumeAndPanPlugin::xmlTypeName, false },
        };
    }

    /** What's chosen from the menu: a device of a kind (Elsewhere's or one of Tracktion's own),
        or a hosted plug-in. */
    struct Choice
    {
        juce::String type;
        std::optional<juce::PluginDescription> hosted;
        bool instrument = false;
    };

    using Callback = std::function<void (const Choice&)>;

    inline void addExternalGroup (juce::PopupMenu& menu, te::Edit& edit, bool instruments, const Callback& cb)
    {
        auto str = [] (const std::string& t) { return juce::String::fromUTF8 (t.c_str()); };
        std::vector<std::pair<juce::String, juce::PopupMenu>> byVendor;

        for (auto& group : engine::plugins::forMenu (KnownPlugins::get(), instruments))
        {
            juce::PopupMenu sub;

            for (auto* e : group.plugins)
            {
                auto d = KnownPlugins::toJuce (*e);
                sub.addItem (d.name + "  (" + d.pluginFormatName + ")", [d, cb] { cb ({ {}, d, d.isInstrument }); });
            }

            byVendor.emplace_back (str (group.vendor), sub);
        }

        if (byVendor.empty())
            menu.addItem ("No plugins found. Use Preferences > Plugins to scan.", false, false, [] {});

        for (auto& [vendor, sub] : byVendor)
            menu.addSubMenu (vendor, sub);
    }

    inline juce::PopupMenu build (te::Edit& edit, Callback cb)
    {
        juce::PopupMenu m, instruments, midiEffects, effects, vstInstruments, vstEffects;

        // Elsewhere's own devices first, then the engine's basic ones
        for (auto& d : DeviceRegistry::getAll())
        {
            if (d.hidden)
                continue;

            juce::PopupMenu::Item item (d.name);
            item.action = [choice = Choice { d.type, std::nullopt, d.isInstrument }, cb] { cb (choice); };
            item.setColour (Colours::accent);
            (d.isMidiEffect ? midiEffects : d.isInstrument ? instruments : effects).addItem (item);
        }

        instruments.addSeparator();
        effects.addSeparator();

        for (auto& b : getBuiltIns())
        {
            auto item = [choice = Choice { b.xmlType, std::nullopt, b.isInstrument }, cb] { cb (choice); };

            (b.isInstrument ? instruments : effects).addItem (b.name, item);
        }

        addExternalGroup (vstInstruments, edit, true, cb);
        addExternalGroup (vstEffects, edit, false, cb);

        m.addSectionHeader ("Elsewhere Devices");
        m.addSubMenu ("Instruments", instruments);
        m.addSubMenu ("MIDI Effects", midiEffects);
        m.addSubMenu ("Audio Effects", effects);
       #if JUCE_MAC
        m.addSectionHeader ("Plug-ins (VST3 / AU / CLAP)");
       #else
        m.addSectionHeader ("Plug-ins (VST3 / CLAP)");
       #endif
        m.addSubMenu ("Instruments", vstInstruments);
        m.addSubMenu ("Audio Effects", vstEffects);
        return m;
    }

    /** Where in a track's chain a device goes, asked for at the given index (-1 = the end,
        before the mixer's own plugins). Instruments go first, MIDI effects just before their
        instrument. */
    inline int slotFor (te::Track& track, bool instrument, const juce::String& type, int index)
    {
        auto& list = track.pluginList;
        int insertIndex = index;

        if (insertIndex < 0)
        {
            // Insert before the track's own volume/meter plugins (and the master's meter and
            // live-session tap), so they stay at the end of the chain
            insertIndex = list.size();

            for (int i = 0; i < list.size(); ++i)
            {
                if (EngineHelpers::isMixerDeviceType (list[i]->getPluginType()))
                {
                    insertIndex = i;
                    break;
                }
            }
        }

        // Instruments go first in the chain (after a return's input, if any)
        if (instrument)
            insertIndex = 0;

        // MIDI effects go just before the instrument they feed
        if (DeviceRegistry::isMidiEffect (type))
        {
            insertIndex = 0;
            for (int i = 0; i < list.size(); ++i)
                if (list[i]->isSynth()) { insertIndex = i; break; }
        }

        if (insertIndex == 0 && list.size() > 0 && dynamic_cast<te::AuxReturnPlugin*> (list[0]) != nullptr)
            insertIndex = 1;

        return insertIndex;
    }

    /** Puts a plug-in already made into a track's chain (see slotFor). */
    inline void insertIntoTrack (te::Track& track, te::Plugin::Ptr p, int index = -1)
    {
        engine::edits::insertDevice (track.pluginList, p, slotFor (track, p->isSynth(), p->getPluginType(), index), nullptr);
    }

    /** Adds what's chosen to a track's chain (see slotFor): a device made by the engine, or a
        hosted plug-in. Returns the device playing it, or null. */
    inline te::Plugin* addToTrack (te::Track& track, const Choice& choice, int index = -1)
    {
        const auto slot = slotFor (track, choice.instrument, choice.type, index);

        if (choice.hosted)
            return engine::edits::addHostedDevice (track.pluginList, *choice.hosted, slot);

        return engine::edits::addDevice (track.pluginList, choice.type, slot);
    }

    /** The same for one of the song's tracks, by id: the device's id, or 0. */
    inline uint64_t addToTrack (engine::OpenSong& song, uint64_t track, const Choice& choice, int index = -1)
    {
        if (auto* t = song.tracktionTrack (track))
            if (auto* p = addToTrack (*t, choice, index))
                return p->itemID.getRawID();

        return 0;
    }

    /** Shows the menu and inserts the chosen plugin into the track's chain at the given index (-1 = end, before the mixer). */
    inline void showForTrack (te::Track& track, int index, juce::Component* target = nullptr, std::function<void (te::Plugin&)> onAdded = {},
                              std::function<void()> addLfo = {})
    {
        auto trackRef = te::Track::Ptr (&track);

        auto menu = build (track.edit, [trackRef, index, onAdded] (const Choice& choice)
        {
            auto* p = addToTrack (*trackRef, choice, index);

            if (p != nullptr && onAdded)
                onAdded (*p);
        });

        // Modulators live on the track rather than in the plugin chain
        if (track.getModifierList() != nullptr && addLfo != nullptr)
        {
            menu.addSectionHeader ("Modulators");
            juce::PopupMenu::Item lfo ("LFO (move any knob on this track)");
            lfo.action = addLfo;
            lfo.setColour (Colours::modulation);
            menu.addItem (lfo);
        }

        menu.showMenuAsync (target != nullptr ? juce::PopupMenu::Options().withTargetComponent (target)
                                              : juce::PopupMenu::Options());
    }

    /** The same for one of the song's tracks, by id, told the added device's id. */
    inline void showForTrack (engine::OpenSong& song, uint64_t track, int index, juce::Component* target = nullptr,
                              std::function<void (uint64_t device)> onAdded = {})
    {
        if (auto* t = song.tracktionTrack (track))
            showForTrack (*t, index, target, [onAdded] (te::Plugin& p) { if (onAdded) onAdded (p.itemID.getRawID()); },
                          [&song, track] { Modulators::addLFO (song, track); });
    }
}

} // namespace elsewhere
