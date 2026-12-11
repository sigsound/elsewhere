// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Song.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine
{
/**
    The song as the engine holds it, for the app's views to read: its tree (the one the
    engine's history mirrors, or, with the engine off, one kept for the song, made once and
    kept current), a track's node in it, and how its tracks are heard (song::Routing), made
    again only after the song changes.

    Read on the message thread. What's handed out is good until the song next changes: read
    it at once, don't keep it.
*/
const ValueTreeMirror& mirrorOf (te::Edit&);
const Node& songOf (te::Edit&);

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
