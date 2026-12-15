// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../RenderPlan.h"

#include <optional>

namespace elsewhere::engine
{
//==============================================================================
/**
    Renders asked for in the engine's terms (RenderPlan::Spec), checked and planned by the
    engine against the song, and handed to the render queue as jobs.

    The song's read into a RenderPlan::Scene here; the formats' writers are asked what they can
    do. A job is the engine's (RenderPlan::Job) with the song it renders; Tracktion's render
    parameters are made from it only where they're still needed (tracktionJobFor).
*/
namespace RenderPlanning
{
    using Format = RenderPlan::Format;
    using Spec = RenderPlan::Spec;

    /** The song as far as planning a render needs it, with any clips asked for by id that
        aren't on the timeline (in a slot, say). */
    RenderPlan::Scene sceneOf (te::Edit&, const std::vector<std::uint64_t>& clipsAskedFor = {});

    /** The writer for a format, if there is one (none for MIDI, or for MP3 without LAME). */
    juce::AudioFormat* writerFor (te::Engine&, Format);

    /** What a format's writer can do. */
    RenderPlan::Abilities abilitiesOf (te::Engine&, Format);

    /** Why a spec can't be rendered from this song, or nothing. */
    juce::String check (te::Edit&, const Spec&);

    /** A render of a song, ready for the queue. */
    struct SongRender
    {
        te::Edit* edit = nullptr;
        RenderPlan::Job job;

        juce::File destination() const      { return juce::File (juce::String (job.spec.destination)); }
    };

    /** Checks and plans one, ready for the queue; or nothing, with why in `error`. */
    std::optional<SongRender> plan (te::Edit&, const Spec&, juce::String& error);

    /** Tracktion's render parameters for one (for what still renders through them, and
        Tracktion's renderer while the engine's switched off). */
    te::PlannedRenderJob tracktionJobFor (const SongRender&);

    /** The tags turned into the keys the format's writer takes (RIFF INFO for WAV; none for
        AIFF and FLAC, which can't carry them). Anything that isn't a tag is passed on as it is. */
    juce::StringPairArray metadataFor (const std::vector<std::pair<std::string, std::string>>&, Format);

    inline std::uint64_t idOf (const te::EditItemID& id)        { return id.getRawID(); }
    inline te::EditItemID itemIdOf (std::uint64_t id)           { return te::EditItemID::fromRawID (id); }
}
}
