// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Stretch.h"
#include "../ClipFiles.h"

namespace elsewhere::engine
{
/**
    Clips that follow the tempo, are warped, or play at another speed or pitch with their pitch
    kept play from a file of their stretched sound. While the engine plays (see OwnEngine.h)
    the engine works out what to stretch (StretchPlan.h), stretches it with its Stretch and
    writes the file with its own writer; otherwise, or for a stretching method other than
    Signalsmith's, Tracktion does. The engine names the file from exactly what goes into it
    (keyFor), so it's made again whenever anything that does changes.
*/
namespace StretchedClips
{
    /** Takes over making the files. Once, at start-up; the engine must outlive every file
        being made. */
    void install (te::Engine&);

    /** The engine's job for a clip: what to stretch, worked out by the engine from the clip's
        node in the song's tree (StretchPlan::jobFor). Nothing if it isn't one the engine does
        (a stretching method other than its own, or following the song's chords). */
    std::optional<Stretch::Job> planFor (te::AudioClipBase&);

    /** The engine's job for a clip's rendering info: the engine's plan, if it made one when
        the info was made, or else what Tracktion worked out. False if it isn't one the engine
        does. */
    bool jobFor (const te::AudioClipBase::ProxyRenderingInfo&, Stretch::Job&);

    /** The segments Tracktion worked out for the info, as the engine's (for checking). */
    std::vector<Stretch::Segment> tracktionSegmentsOf (const te::AudioClipBase::ProxyRenderingInfo&);

    /** How many clips the engine's planned, and of those, how many Tracktion planned
        differently (with the first difference, for tests). */
    int getNumPlanned();
    int getNumPlannedDifferently();
    juce::String getFirstDifference();

    /** What the engine needs to know to name a clip's files (ClipFiles.h): its file and the
        song's folder for copies, and the name of its stretched copy, if it plays one. */
    ClipFiles::Context contextOf (te::AudioClipBase&, const Node&);

    /** The same, without the stretched copy's name (for working out what's stretched). */
    ClipFiles::Context filesContextOf (te::AudioClipBase&, const Node&);

    /** The file a clip plays, as the engine names it from its node. */
    ClipFiles::Played playedFileOf (te::AudioClipBase&, const Node&);

    /** How many clips' files the engine's written. */
    int getNumFilesWritten();

    /** Names a clip's stretched file from its job and the file it's made from, or nothing
        to leave it to Tracktion (the engine off, or a job the engine doesn't do). */
    std::optional<te::HashCode> keyFor (te::AudioClipBase&);

    /** Writes a clip's file with the engine: stretched, or (with no info) copied at its own
        speed. Nothing to leave it to Tracktion. */
    std::optional<bool> write (te::Engine&, const te::AudioClipBase::ProxyRenderingInfo*, const te::AudioFile& source,
                               const juce::File& destination, juce::ThreadPoolJob*, std::atomic<float>& progress);

    /** Makes the file with the engine into Tracktion's writer (for a warp render, which
        Tracktion still writes). */
    bool render (te::Engine&, const te::AudioClipBase::ProxyRenderingInfo&, const te::AudioFile& source,
                 te::AudioFileWriter&, juce::ThreadPoolJob* const&, std::atomic<float>& progress);
}

} // namespace elsewhere::engine
