// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Song.h"
#include "../SongEdits.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine
{
/**
    The song as the engine holds it, for the app's views to read: its tree (one mirror of the
    edit's for the song's life, made once and kept current, which the engine's history keeps
    its undo on too), a track's node in it, and how its tracks are heard (song::Routing), made
    again only after the song changes.

    Read on the message thread. What's handed out is good until the song next changes: read
    it at once, don't keep it.
*/
const ValueTreeMirror& mirrorOf (te::Edit&);

/** The song's one mirror, made the first time it's asked for and kept for the song's life,
    whoever asks (the views, the engine's edits, its history), so all of them see one tree. */
std::shared_ptr<ValueTreeMirror> songMirrorOf (te::Edit&);
const Node& songOf (te::Edit&);

/** The brace on the ruler (the loop, or where recording punches in and out), from the song.
    Each read's compared with Tracktion's transport, which still keeps it in step. */
song::LoopBrace loopBraceOf (te::Edit&);

/** For tests: how many times it's been read, and how many of those Tracktion had otherwise. */
std::pair<int64_t, int64_t> getLoopBraceReads() noexcept;
juce::String& lastBraceDifference();    ///< the last read that differed (message thread)

/** Where the play head was put, from the song. Each read's compared with Tracktion's
    transport, which still keeps it in step. */
double putPositionOf (te::Edit&);

/** For tests: how many times it's been read, and how many of those Tracktion had otherwise. */
std::pair<int64_t, int64_t> getPutPositionReads() noexcept;

/** The tree the song's held in, for listening to it (OpenSong). */
Tree& songTreeOf (te::Edit&);
const Node* nodeOf (const te::Track&);
const Node* nodeOf (const te::Clip&);
const Node* nodeOf (te::Edit&, const juce::ValueTree&);

std::shared_ptr<const song::Routing> routingOf (te::Edit&);

/** For tests: how many kept mirrors and routings have been made. */
int getNumSongMirrorsMade() noexcept;
int getNumRoutingsMade() noexcept;

//==============================================================================
/** A track's own mute and solo switches, and those it's under (see song::Routing). */
bool isMuted (const te::Track&, bool includingWhatItGoesTo);
bool isSoloed (const te::Track&, bool includingIndirect);
bool isSoloIsolated (const te::Track&, bool includingIndirect);

/** Whether a track is in a folder that's a submix. */
bool isPartOfSubmix (const te::Track&);

/** Which of the song's return buses a track carries, or -1. */
int returnBusOf (const te::Track&);

} // namespace elsewhere::engine
