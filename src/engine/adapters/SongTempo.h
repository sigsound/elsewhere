// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../TempoMap.h"

namespace elsewhere::engine
{
/**
    The song's tempo as the engine reads it (TempoMap::fromSong, from its tempo and key
    sequences), kept for each song and made again only when one of those changes, so the views
    can turn times into beats and bars as often as they paint.

    What's handed out never changes: hold it as long as you like, and ask again for the tempo
    after a change. Read it on the message thread.
*/
std::shared_ptr<const TempoMap> tempoOf (const te::Edit&);

/** How many tempo maps have been made (for tests: one per change of tempo, not per read). */
int getNumTempoMapsMade() noexcept;

/** The song's first tempo (where a ramp starts), and its first time signature. */
inline double songBpm (const te::Edit& e)
{
    const auto t = tempoOf (e);
    return t->tempos().empty() ? 120.0 : t->tempos().front().bpm;
}

inline TimeSignature songTimeSignature (const te::Edit& e)
{
    const auto t = tempoOf (e);
    return t->timeSigs().empty() ? TimeSignature() : TimeSignature { t->timeSigs().front().numerator, t->timeSigs().front().denominator };
}

/** Quarter notes in a bar of the song's first time signature (3 in 6/8). */
inline double quarterNotesPerBar (const te::Edit& e)
{
    const auto t = songTimeSignature (e);
    return t.numerator * 4.0 / t.denominator;
}

/** Time to beats and back. */
inline double toBeats (const te::Edit& e, te::TimePosition t)             { return tempoOf (e)->toBeats (t.inSeconds()); }
inline te::TimePosition toTime (const te::Edit& e, double beats)          { return te::TimePosition::fromSeconds (tempoOf (e)->toSeconds (beats)); }
inline BarsAndBeats toBarsAndBeats (const te::Edit& e, te::TimePosition t) { return tempoOf (e)->toBarsAndBeats (t.inSeconds()); }
inline te::TimePosition toTime (const te::Edit& e, BarsAndBeats b)        { return te::TimePosition::fromSeconds (tempoOf (e)->toSeconds (b)); }

/** The same, in seconds. */
inline double toBeats (const te::Edit& e, double seconds)                 { return tempoOf (e)->toBeats (seconds); }
inline double secondsAt (const te::Edit& e, double beats)                 { return tempoOf (e)->toSeconds (beats); }
inline double secondsAt (const te::Edit& e, BarsAndBeats b)               { return tempoOf (e)->toSeconds (b); }
inline BarsAndBeats toBarsAndBeats (const te::Edit& e, double seconds)    { return tempoOf (e)->toBarsAndBeats (seconds); }

/** "bar.beat.sixteenth", counted from 1, by a tempo map. */
juce::String barsBeatsText (const TempoMap&, double seconds);

/** The song's first tempo, and its first time signature ("3/4"), set as steps that undo. */
void setSongBpm (te::Edit&, double bpm);
void setSongTimeSignature (te::Edit&, int numerator, int denominator);

} // namespace elsewhere::engine
