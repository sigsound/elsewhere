// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <vector>

namespace elsewhere::engine
{
class Node;

//==============================================================================
/** A change of tempo, at a beat. `curve` shapes the way to the next change: 0 is a straight
    ramp, up to ±0.5 bends it, and beyond that it holds at one end before ramping; -1 and 1
    jump at the next change. */
struct TempoChange
{
    double beat = 0.0;
    double bpm = 120.0;
    float curve = 0.0f;
};

/** A change of time signature, at a beat. */
struct TimeSigChange
{
    double beat = 0.0;
    int numerator = 4, denominator = 4;
    bool triplets = false;
};

struct TimeSignature
{
    int numerator = 4, denominator = 4;
};

/** A place in the song as bars and beats, both counted from 0. */
struct BarsAndBeats
{
    int bars = 0;
    double beats = 0.0;     ///< beats into the bar
    int numerator = 4;      ///< beats in that bar

    double totalBars() const noexcept       { return bars + beats / numerator; }
};

/** How long a beat is. */
enum class BeatLength
{
    followsTimeSignature,   ///< one beat is one of the bar's divisions: an eighth note in 6/8
    alwaysQuarterNote       ///< one beat is a quarter note whatever the time signature
};

//==============================================================================
/**
    A song's tempo and time signatures: turns seconds into beats, beats into seconds, and both
    into bars and beats.

    It works the way Elsewhere always has, so a project plays the same: the song is cut into
    sections at every tempo or time-signature change (and wherever the key changes), each with
    one steady tempo; a curved change between two tempos is stepped through in up to 100
    sections, four to a beat. Before the first change the first section carries on backwards,
    and after the last change the tempo holds.

    A TempoMap never changes once made. Make a new one when the song's tempo changes; they're
    cheap to make and safe to read from any thread.
*/
class TempoMap
{
public:
    /** 120 BPM in 4/4. */
    TempoMap();

    /** A map from its changes, as a song holds them: the first of each is taken to be at beat
        0, and each later one is moved up to be no earlier than the one before (a time
        signature to at least a beat after it). `otherChanges` are beats where something else
        about the song changes (its key), which also start sections. */
    TempoMap (std::vector<TempoChange>, std::vector<TimeSigChange>,
              std::vector<double> otherChanges = {}, BeatLength = BeatLength::followsTimeSignature);

    /** The tempo map of a song (an EDIT node): its TEMPOSEQUENCE, and the beats where its key
        changes (PITCHSEQUENCE). A song with no tempo or time signature gets 120 BPM in 4/4. */
    static TempoMap fromSong (const Node& edit, BeatLength = BeatLength::followsTimeSignature);

    //==============================================================================
    double toBeats (double seconds) const noexcept;
    double toSeconds (double beats) const noexcept;

    BarsAndBeats toBarsAndBeats (double seconds) const noexcept;
    double toSeconds (BarsAndBeats) const noexcept;
    double toBeats (BarsAndBeats b) const noexcept      { return toBeats (toSeconds (b)); }

    double bpmAt (double seconds) const noexcept;
    double beatsPerSecondAt (double seconds) const noexcept;
    TimeSignature timeSignatureAt (double seconds) const noexcept;

    /** Quarter notes from the song's start, as plug-ins count where they are (a beat in 6/8,
        an eighth note, is half of one). */
    double toQuarterNotes (double seconds) const noexcept;

    /** Where the bar playing at a time started, in quarter notes from the song's start. */
    double quarterNotesOfBarStart (double seconds) const noexcept;

    //==============================================================================
    const std::vector<TempoChange>& tempos() const noexcept         { return tempoChanges; }
    const std::vector<TimeSigChange>& timeSigs() const noexcept     { return timeSigChanges; }

    /** One steady stretch of the song. */
    struct Section
    {
        double bpm = 120.0;
        double startSeconds = 0.0, startBeat = 0.0;
        double secondsPerBeat = 0.5, beatsPerSecond = 2.0;
        double secondsOfFirstBar = 0.0;     ///< where the first bar line at or after the start falls
        double beatsUntilFirstBar = 0.0;
        int barOfFirstBar = 0;              ///< that bar's number
        double quarterNotesAtStart = 0.0;   ///< quarter notes from the song's start to this section's
        int numerator = 4, previousNumerator = 4, denominator = 4;
        bool triplets = false;
    };

    const std::vector<Section>& sections() const noexcept           { return sectionList; }

private:
    std::vector<TempoChange> tempoChanges;
    std::vector<TimeSigChange> timeSigChanges;
    std::vector<Section> sectionList;

    const Section& sectionAt (double seconds) const noexcept;
    size_t sectionIndexAt (double seconds) const noexcept;
};

//==============================================================================
/** The sample a time falls on, rounded to the nearest. */
inline int64_t toSamples (double seconds, double sampleRate) noexcept
{
    return (int64_t) (seconds * sampleRate + (seconds >= 0.0 ? 0.5 : -0.5));
}

inline double toSeconds (int64_t samples, double sampleRate) noexcept    { return (double) samples / sampleRate; }

} // namespace elsewhere::engine
