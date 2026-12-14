// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

/**
    For tests: Tracktion's way of finding and choosing what an LFO moves, as the LFO panel's
    was before it picked controls by id, kept to compare the panel's with until Tracktion goes.
*/
namespace elsewhere::TracktionModulation
{
    struct Target
    {
        te::AutomatableParameter::Ptr param;
        te::AutomatableParameter::ModifierAssignment::Ptr assignment;
    };

    /** Everything on the track this LFO is moving. */
    inline std::vector<Target> getTargets (te::Track& track, te::Modifier& mod)
    {
        std::vector<Target> result;

        for (auto p : track.pluginList)
            for (auto param : p->getAutomatableParameters())
                for (auto a : param->getAssignments())
                    if (a->isForModifierSource (mod))
                        result.push_back ({ param, a });

        return result;
    }

    inline juce::String describe (te::AutomatableParameter& p)
    {
        auto plugin = p.getPlugin();
        return (plugin != nullptr ? plugin->getName().replace ("Elsewhere ", "") + ": " : juce::String()) + p.getParameterName();
    }

    /** True if the modifier is allowed to drive this parameter (same track, not itself). */
    inline bool canTarget (te::Track& track, te::Modifier& mod, te::AutomatableParameter& p)
    {
        auto plugin = p.getPlugin();
        if (plugin == nullptr || plugin->getOwnerTrack() != &track)
            return false;

        for (auto own : mod.getAutomatableParameters())
            if (own == &p)
                return false;

        return true;
    }
}
