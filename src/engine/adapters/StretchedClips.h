// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Stretch.h"

namespace elsewhere::engine
{
/**
    Clips that follow the tempo, are warped, or play at another speed or pitch with their pitch
    kept play from a file of their stretched sound. While the engine plays (see OwnEngine.h)
    that file is made by the engine's Stretch; otherwise, or for a stretching method other than
    Signalsmith's, by Tracktion. Tracktion still works out what to stretch (the segments); the
    engine names the file from exactly that (keyFor), so it's made again whenever anything
    that goes into it changes.
*/
namespace StretchedClips
{
    /** Takes over making the files. Once, at start-up; the engine must outlive every file
        being made. */
    void install (te::Engine&);

    /** The engine's job for what Tracktion has worked out, or false if it isn't one the
        engine does (a stretching method other than Signalsmith's). */
    bool jobFor (const te::AudioClipBase::ProxyRenderingInfo&, Stretch::Job&);

    /** Names a clip's stretched file from its job and the file it's made from, or nothing
        to leave it to Tracktion (the engine off, or a job the engine doesn't do). */
    std::optional<te::HashCode> keyFor (te::AudioClipBase&);

    /** Makes the file with the engine (what install() hands it). */
    bool render (te::Engine&, const te::AudioClipBase::ProxyRenderingInfo&, const te::AudioFile& source,
                 te::AudioFileWriter&, juce::ThreadPoolJob* const&, std::atomic<float>& progress);
}

} // namespace elsewhere::engine
