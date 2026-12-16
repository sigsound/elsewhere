// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine
{
/**
    A song's file, read and written by the engine (`TreeXml`) in place of Tracktion's file
    operations.

    Reading gives the tree the edit is made from. A song in today's format is brought up to
    date by the engine (engine::upgrades), one in one of Tracktion's oldest formats by Tracktion's conversion (kept at this edge until Tracktion is
    gone); one written in Tracktion's binary form is read too.

    Writing has the edit put what its devices and controls hold into the song first, then
    writes the song as the engine holds it, through a file beside it, so a failed write never
    leaves a damaged project.
*/
namespace SongFile
{
    /** The song in a file, or an invalid tree if it can't be read (with the reason in
        `error`). */
    juce::ValueTree read (const juce::File&, std::string* error = nullptr);

    /** Whether the engine brings a song as it was saved (readAsSaved) up to today's format
        just as Tracktion's conversion did, for tests; a song in one of Tracktion's oldest
        formats still goes through Tracktion's, so counts as the same (until 15h-8). */
    bool sameAsTracktions (const juce::ValueTree& song, juce::String& detail);

    /** A song's own XML as it was saved, read with nothing done to it, for tests. */
    juce::ValueTree readAsSaved (const juce::File&);

    /** For tests: every song in today's format that's read also brought up to date by
        Tracktion's conversion, and how many came out differently (and the last, as XML). */
    void compareEveryRead (bool);
    int getNumReadsCompared();
    int getNumReadsDiffering();
    std::string getLastDifference();

    /** Whether a file holds a song that can be read (without bringing it up to date). */
    bool isSong (const juce::File&);

    /** The song in some text (a version kept in a project's history), or an invalid tree. */
    juce::ValueTree read (const juce::MemoryBlock&, std::string* error = nullptr);

    /** Writes the song to a file, after the edit has put everything into it. Nothing is
        written while something has changed the edit for a moment (Edit::SaveInhibitor). */
    bool write (te::Edit&, const juce::File&, std::string* error = nullptr);

    /** Saves the edit to its file: writes it, and marks it saved. With warnOfFailure, says
        when it couldn't be. */
    bool save (te::Edit&, const juce::File&, bool warnOfFailure);
}

} // namespace elsewhere::engine
