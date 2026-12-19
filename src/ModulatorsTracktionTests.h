// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Modulators.h"

namespace elsewhere
{
/** Modulators worked on Tracktion's modifiers, as the app did before it worked them by id:
    kept for the checks, which make the same edits both ways and compare the songs. */
namespace Modulators
{
    inline void centre (te::LFOModifier& lfo)
    {
        const SongControl depth (*lfo.depthParam), bipolar (*lfo.bipolarParam), offset (*lfo.offsetParam);
        const auto want = bipolar.value() > 0.5f ? (1.0f - depth.value()) * 0.5f : 0.0f;

        if (std::abs (offset.value() - want) > 1.0e-6f)
            offset.change (want);
    }

    inline te::LFOModifier::Ptr addLFO (te::Track& track)
    {
        if (track.getModifierList() == nullptr)
            return {};

        auto m = engine::edits::insertModulator (track, juce::ValueTree (te::IDs::LFO), -1, nullptr);
        te::LFOModifier::Ptr lfo (dynamic_cast<te::LFOModifier*> (m.get()));

        if (lfo != nullptr)
        {
            SongControl (*lfo->rateTypeParam).set ((float) te::ModifierCommon::bar);
            SongControl (*lfo->rateParam).set (1.0f);
            SongControl (*lfo->syncTypeParam).set ((float) te::ModifierCommon::transport);
            SongControl (*lfo->depthParam).set (1.0f);
            SongControl (*lfo->bipolarParam).set (1.0f);
            SongControl (*lfo->phaseParam).set (0.0f);
            centre (*lfo);
        }

        return lfo;
    }
}

} // namespace elsewhere
