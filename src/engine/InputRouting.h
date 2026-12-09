// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <string_view>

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

    /** Whether an input goes to a target. */
    inline bool goesTo (const Node& input, std::string_view targetId) noexcept
    {
        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") == targetId)
                return true;

        return false;
    }

    /** Whether an input is armed to record onto a target (its first destination there). */
    inline bool isArmed (const Node& input, std::string_view targetId) noexcept
    {
        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") == targetId)
            {
                const auto armed = d.get ("armed");
                return armed == "1" || armed == "true";
            }

        return false;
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
