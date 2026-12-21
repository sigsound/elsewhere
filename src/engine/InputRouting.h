// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Where the song's inputs go and whether they're heard there, read from the song: each
    input's INPUTDEVICE (in the song's INPUTDEVICES) holds its targets, an INPUTDEVICEDESTINATION
    each, with the target's id ("targetID") and whether it's armed to record there ("armed").
    What isn't the song's (how an input is monitored, its gain, how far its recordings are
    moved to line up, whether it's switched on) is the input's settings.
*/
namespace inputs
{
    /** When an input is heard on the tracks it goes to: always, while it's armed to record
        there, or never. */
    enum class Monitor
    {
        off,
        automatic,
        on
    };

    /** An input's settings, which go with the input rather than the song. */
    struct Settings
    {
        Monitor monitor = Monitor::automatic;
        float gainDb = 0.0f;
        double adjustSeconds = 0.0;     ///< how far what it records is moved to line up
        bool enabled = true;
        float triggerDb = -50.0f;       ///< an audio input's recording starts once it's this loud
        int mergeMode = 0;              ///< an audio input's: 0 records takes, 1 replaces what's there, 2 records nothing
        bool midiRecords = true;        ///< a MIDI input's: it makes recordings

        bool operator== (const Settings&) const = default;
    };

    //==============================================================================
    /**
        Every input's settings, by input: what the app reads and changes them through, and
        what plays and records the inputs reads them from (the gain on the audio thread, as
        the input plays). Tells its watchers which input's settings changed. Main thread,
        apart from an entry's gain.
    */
    class Store
    {
    public:
        struct Entry
        {
            Settings settings;
            std::atomic<float> gainDb { 0.0f };    ///< the settings' gain, for the audio thread
        };

        /** An input's entry, made from `initial` the first time it's asked for. */
        std::shared_ptr<Entry> entry (const std::string& key, const std::function<Settings()>& initial = {})
        {
            auto& e = entries[key];

            if (e == nullptr)
            {
                e = std::make_shared<Entry>();
                e->settings = initial ? initial() : Settings();
                e->gainDb.store (e->settings.gainDb, std::memory_order_relaxed);
            }

            return e;
        }

        bool has (const std::string& key) const     { return entries.count (key) > 0; }

        Settings get (const std::string& key, const std::function<Settings()>& initial = {})
        {
            return entry (key, initial)->settings;
        }

        /** Changes an input's settings; its watchers hear, if they changed. */
        void set (const std::string& key, const Settings& s)
        {
            auto e = entry (key, [&s] { return s; });

            if (e->settings == s && e->gainDb.load (std::memory_order_relaxed) == s.gainDb)
                return;

            e->settings = s;
            e->gainDb.store (s.gainDb, std::memory_order_relaxed);
            changed (key);
        }

        int watch (std::function<void (const std::string&)> f)
        {
            watchers[++lastKey] = std::move (f);
            return lastKey;
        }

        void unwatch (int k)                        { watchers.erase (k); }

    private:
        std::map<std::string, std::shared_ptr<Entry>> entries;
        std::map<int, std::function<void (const std::string&)>> watchers;
        int lastKey = 0;

        void changed (const std::string& key)
        {
            auto copy = watchers;

            for (auto& [_, f] : copy)
                if (f)
                    f (key);
        }
    };

    /** The song's INPUTDEVICE for an input, found by the input's id, or failing that by its name
        (as songs saved before inputs had ids name them); null if the song has none for it. */
    inline const Node* find (const Node& inputDevices, std::string_view id, std::string_view name) noexcept
    {
        for (size_t i = 0; i < inputDevices.numChildren(); ++i)
            if (auto& n = inputDevices.child (i); n.hasType ("INPUTDEVICE") && ! id.empty() && n.get ("deviceID") == id)
                return &n;

        for (size_t i = 0; i < inputDevices.numChildren(); ++i)
            if (auto& n = inputDevices.child (i); n.hasType ("INPUTDEVICE") && ! name.empty() && n.get ("name") == name)
                return &n;

        return nullptr;
    }

    /** The song's INPUTDEVICE for a track's own input (its sound, or its MIDI, played into
        other tracks), found by the track it comes from; null if the song has none for it. */
    inline const Node* findTrackInput (const Node& inputDevices, std::string_view sourceTrackId, bool midi) noexcept
    {
        for (size_t i = 0; i < inputDevices.numChildren(); ++i)
            if (auto& n = inputDevices.child (i); n.hasType ("INPUTDEVICE") && n.get ("sourceTrack") == sourceTrackId)
                if (const auto type = n.get ("type"); midi ? type == "MIDI" : type == "audio")
                    return &n;

        return nullptr;
    }

    /** Whether an input is armed to record anywhere (whatever its settings). */
    inline bool isArmedAnywhere (const Node& input) noexcept
    {
        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION"))
                if (const auto armed = d.get ("armed"); armed == "1" || armed == "true")
                    return true;

        return false;
    }

    /** Whether an input goes to a target. */
    inline bool goesTo (const Node& input, std::string_view targetId) noexcept
    {
        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") == targetId)
                return true;

        return false;
    }

    /** Whether an input is armed to record onto a target: any of its destinations there (an
        input can have more than one for a target, and arming arms them all, but undo can leave
        them apart). */
    inline bool isArmed (const Node& input, std::string_view targetId) noexcept
    {
        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") == targetId)
                if (const auto armed = d.get ("armed"); armed == "1" || armed == "true")
                    return true;

        return false;
    }

    /** Whether an input makes recordings at all, by its settings: an audio input unless it's
        set to record nothing, a MIDI input while it's switched to. */
    inline bool makesRecordings (const Settings& settings, bool midi) noexcept
    {
        return midi ? settings.midiRecords : settings.mergeMode != 2;
    }

    /** Whether an input records onto a target as recording starts: it's armed there and it
        makes recordings. */
    inline bool recordsOnto (const Node& input, std::string_view targetId, const Settings& settings, bool midi) noexcept
    {
        return makesRecordings (settings, midi) && isArmed (input, targetId);
    }

    /** Whether an input records anywhere as recording starts: armed somewhere, and it makes
        recordings. */
    inline bool recordsAnywhere (const Node& input, const Settings& settings, bool midi) noexcept
    {
        if (! makesRecordings (settings, midi))
            return false;

        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION"))
                if (const auto armed = d.get ("armed"); armed == "1" || armed == "true")
                    return true;

        return false;
    }

    /** The targets an input records onto as recording starts, in the song's order, each once:
        where it's armed, if it makes recordings. */
    inline std::vector<std::string> targetsRecordedOnto (const Node& input, const Settings& settings, bool midi)
    {
        std::vector<std::string> targets;

        if (! makesRecordings (settings, midi))
            return targets;

        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION"))
                if (const auto armed = d.get ("armed"); armed == "1" || armed == "true")
                    if (const auto id = std::string (d.get ("targetID")); std::find (targets.begin(), targets.end(), id) == targets.end())
                        targets.push_back (id);

        return targets;
    }

    /** Whether a track hears an input: the track takes input, the input's switched on and goes
        to it, and it's monitored there (always, or while it's armed to record there). */
    inline bool heardOn (const Node& input, std::string_view trackId, const Settings& settings, bool trackTakesInput) noexcept
    {
        if (! trackTakesInput || ! settings.enabled || ! goesTo (input, trackId))
            return false;

        switch (settings.monitor)
        {
            case Monitor::on:           return true;
            case Monitor::automatic:    return isArmed (input, trackId);
            case Monitor::off:          return false;
        }

        return false;
    }
}

} // namespace elsewhere::engine
