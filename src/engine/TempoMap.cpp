// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "TempoMap.h"
#include "Bezier.h"
#include "Tree.h"
#include "Values.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine
{
namespace
{
    using bezier::Point;
    using bezier::controlPoint;
    using bezier::heldEnds;
    using bezier::bezierY;

    /** The tempo at a beat on the way from one change to the next. */
    double curvedBpm (double beat, const TempoChange& from, const TempoChange& to)
    {
        const double c = from.curve;
        const Point p1 { from.beat, from.bpm }, p2 { to.beat, to.bpm };
        const auto b = controlPoint (p1.x, p1.y, p2.x, p2.y, c);

        if (from.curve >= -0.5 && from.curve <= 0.5)
            return bezierY (beat, p1, b, p2);

        Point start, end;
        heldEnds (p1.x, p1.y, p2.x, p2.y, c, start, end);

        if (beat >= p1.x && beat <= start.x)   return start.y;
        if (beat >= end.x && beat <= p2.x)     return end.y;

        return bezierY (beat, start, b, end);
    }
}

//==============================================================================
TempoMap::TempoMap() : TempoMap ({ TempoChange() }, { TimeSigChange() }) {}

TempoMap::TempoMap (std::vector<TempoChange> tempos, std::vector<TimeSigChange> sigs,
                    std::vector<double> otherChanges, BeatLength beatLength)
    : tempoChanges (std::move (tempos)), timeSigChanges (std::move (sigs))
{
    if (tempoChanges.empty())       tempoChanges.push_back ({});
    if (timeSigChanges.empty())     timeSigChanges.push_back ({});

    // The first change is at the start; none comes before the one before it
    tempoChanges[0].beat = 0.0;
    timeSigChanges[0].beat = 0.0;

    for (size_t i = 1; i < tempoChanges.size(); ++i)
        tempoChanges[i].beat = std::max (tempoChanges[i].beat, tempoChanges[i - 1].beat);

    for (size_t i = 1; i < timeSigChanges.size(); ++i)
        timeSigChanges[i].beat = std::max (timeSigChanges[i].beat, timeSigChanges[i - 1].beat + 1.0);

    // Every beat where something changes starts a section
    std::vector<double> changes { 0.0 };

    for (auto& t : tempoChanges)      changes.push_back (t.beat);
    for (auto& t : timeSigChanges)    changes.push_back (t.beat);
    for (auto b : otherChanges)       changes.push_back (b);

    std::sort (changes.begin(), changes.end());
    changes.erase (std::unique (changes.begin(), changes.end()), changes.end());

    const bool useDenominator = beatLength == BeatLength::followsTimeSignature;
    double seconds = 0.0, beat = 0.0, quarterNotes = 0.0;
    size_t nextTempo = 1, nextSig = 1;
    auto tempo = tempoChanges[0];
    auto sig = timeSigChanges[0];

    for (size_t i = 0; i < changes.size(); ++i)
    {
        const auto changeBeat = changes[i];

        while (nextTempo < tempoChanges.size() && tempoChanges[nextTempo].beat == changeBeat)
            tempo = tempoChanges[nextTempo++];

        if (nextSig < timeSigChanges.size() && timeSigChanges[nextSig].beat == changeBeat)
            sig = timeSigChanges[nextSig++];

        const bool rampsToNext = nextTempo < tempoChanges.size();
        auto bpm = rampsToNext ? curvedBpm (tempo.beat, tempo, tempoChanges[nextTempo]) : tempo.bpm;

        // A curve is stepped through four times a beat (up to 100 steps); a jump isn't
        int steps = 1;

        if (rampsToNext && tempo.curve != -1.0f && tempo.curve != 1.0f)
            steps = (int) std::clamp (4.0 * (tempoChanges[nextTempo].beat - changeBeat), 1.0, 100.0);

        const auto beatsPerStep = i < changes.size() - 1 ? (changes[i + 1] - changeBeat) / (double) steps
                                                         : 1.0e6;

        for (int step = 0; step < steps; ++step)
        {
            Section s;
            s.bpm = bpm;
            s.numerator = sig.numerator;
            s.previousNumerator = sig.numerator;
            s.denominator = sig.denominator;
            s.triplets = sig.triplets;
            s.startSeconds = seconds;
            s.startBeat = beat;
            s.secondsPerBeat = useDenominator ? 240.0 / (bpm * s.denominator) : 60.0 / bpm;
            s.beatsPerSecond = 1.0 / s.secondsPerBeat;
            s.quarterNotesAtStart = quarterNotes;
            quarterNotes += 4 * beatsPerStep / s.denominator;

            if (! sectionList.empty())
            {
                // Bars carry on from the section before: find the first bar line at or after
                // this section's start
                const auto& prev = sectionList.back();
                const auto beatsSincePrevBar = (seconds - prev.secondsOfFirstBar) * prev.beatsPerSecond;
                const auto barsSincePrevBar = (int) std::ceil (beatsSincePrevBar / prev.numerator - 1.0e-5);

                s.barOfFirstBar = prev.barOfFirstBar + barsSincePrevBar;

                const auto beatOfThatBar = (double) ((int) std::lround (prev.startBeat + prev.beatsUntilFirstBar)
                                                     + barsSincePrevBar * prev.numerator);

                s.beatsUntilFirstBar = beatOfThatBar - s.startBeat;
                const auto untilFirstBar = s.beatsUntilFirstBar * s.secondsPerBeat;
                s.secondsOfFirstBar = seconds + untilFirstBar;

                for (auto p = sectionList.rbegin(); p != sectionList.rend(); ++p)
                {
                    if (p->barOfFirstBar < s.barOfFirstBar)
                    {
                        s.previousNumerator = p->numerator;
                        break;
                    }
                }
            }

            sectionList.push_back (s);

            const auto stepSeconds = beatsPerStep * s.secondsPerBeat;
            seconds = seconds + stepSeconds;
            beat = beat + beatsPerStep;
            bpm = rampsToNext ? curvedBpm (beat, tempo, tempoChanges[nextTempo]) : tempo.bpm;
        }
    }
}

TempoMap TempoMap::fromSong (const Node& edit, BeatLength beatLength)
{
    std::vector<TempoChange> tempos;
    std::vector<TimeSigChange> sigs;
    std::vector<double> keys;

    if (auto* seq = edit.firstChild ("TEMPOSEQUENCE"))
    {
        for (size_t i = 0; i < seq->numChildren(); ++i)
        {
            auto& c = seq->child (i);

            if (c.hasType ("TEMPO"))
                tempos.push_back ({ Values::getDouble (c, "startBeat", 0.0),
                                    Values::getDouble (c, "bpm", 120.0),
                                    (float) Values::getDouble (c, "curve", 0.0) });
            else if (c.hasType ("TIMESIG"))
                sigs.push_back ({ Values::getDouble (c, "startBeat", 0.0),
                                  Values::getInt (c, "numerator", 4),
                                  Values::getInt (c, "denominator", 4),
                                  Values::getBool (c, "triplets", false) });
        }
    }

    if (auto* pitches = edit.firstChild ("PITCHSEQUENCE"))
        for (size_t i = 0; i < pitches->numChildren(); ++i)
            if (auto& c = pitches->child (i); c.hasType ("PITCH"))
                keys.push_back (Values::getDouble (c, "startBeat", 0.0));

    return TempoMap (std::move (tempos), std::move (sigs), std::move (keys), beatLength);
}

//==============================================================================
const TempoMap::Section& TempoMap::sectionAt (double seconds) const noexcept
{
    return sectionList[sectionIndexAt (seconds)];
}

size_t TempoMap::sectionIndexAt (double seconds) const noexcept
{
    for (auto i = sectionList.size(); --i > 0;)
        if (sectionList[i].startSeconds <= seconds)
            return i;

    return 0;
}

// Where a time is worked out by adding a product to a start (here, below and when making the
// sections), the product is kept apart so the two round separately. Fused into one step on
// machines that do that, they'd land a hair from where Elsewhere has always put them.

double TempoMap::toBeats (double seconds) const noexcept
{
    auto& s = sectionAt (seconds);
    const auto beats = (seconds - s.startSeconds) * s.beatsPerSecond;
    return s.startBeat + beats;
}

double TempoMap::toSeconds (double beats) const noexcept
{
    auto in = [beats] (const Section& s)
    {
        const auto seconds = s.secondsPerBeat * (beats - s.startBeat);
        return s.startSeconds + seconds;
    };

    for (auto i = sectionList.size(); i-- > 0;)
        if (beats - sectionList[i].startBeat >= 0.0)
            return in (sectionList[i]);

    return in (sectionList[0]);
}

BarsAndBeats TempoMap::toBarsAndBeats (double seconds) const noexcept
{
    auto& s = sectionAt (seconds);
    const auto beatsSinceFirstBar = (seconds - s.secondsOfFirstBar) * s.beatsPerSecond;
    const auto bars = s.barOfFirstBar + (int) std::floor (beatsSinceFirstBar / s.numerator);

    if (beatsSinceFirstBar < 0)
        return { bars, std::fmod (std::fmod (beatsSinceFirstBar, s.numerator) + s.numerator, s.numerator), s.numerator };

    return { bars, std::fmod (beatsSinceFirstBar, s.numerator), s.numerator };
}

double TempoMap::toSeconds (BarsAndBeats b) const noexcept
{
    for (auto i = sectionList.size(); i-- > 0;)
    {
        auto& s = sectionList[i];

        // In the bar before this section's first bar line, which began in an earlier section
        if (s.barOfFirstBar == b.bars + 1 && b.beats >= s.previousNumerator - s.beatsUntilFirstBar)
        {
            const auto before = s.secondsPerBeat * ((double) s.previousNumerator - b.beats);
            return s.secondsOfFirstBar - before;
        }

        if (s.barOfFirstBar <= b.bars || i == 0)
        {
            const auto after = s.secondsPerBeat * ((double) ((b.bars - s.barOfFirstBar) * s.numerator) + b.beats);
            return s.secondsOfFirstBar + after;
        }
    }

    return 0.0;
}

double TempoMap::bpmAt (double seconds) const noexcept            { return sectionAt (seconds).bpm; }
double TempoMap::beatsPerSecondAt (double seconds) const noexcept { return sectionAt (seconds).beatsPerSecond; }

TimeSignature TempoMap::timeSignatureAt (double seconds) const noexcept
{
    auto& s = sectionAt (seconds);
    return { s.numerator, s.denominator };
}

double TempoMap::toQuarterNotes (double seconds) const noexcept
{
    auto& s = sectionAt (seconds);
    const auto beats = (seconds - s.startSeconds) * s.beatsPerSecond;
    return s.quarterNotesAtStart + 4.0 * beats / s.denominator;
}

double TempoMap::quarterNotesOfBarStart (double seconds) const noexcept
{
    // The latest section the bar could have started in: one whose first bar line (or the
    // bar running into it) is at or before the time
    for (auto i = (int) sectionIndexAt (seconds) + 1; --i >= 0;)
    {
        const auto& s = sectionList[(size_t) i];
        const auto beatsSinceFirstBar = (seconds - s.secondsOfFirstBar) * s.beatsPerSecond;

        if (beatsSinceFirstBar >= -s.beatsUntilFirstBar || i == 0)
        {
            const double lastBar = s.numerator * std::floor (beatsSinceFirstBar / s.numerator);
            return s.quarterNotesAtStart + 4.0 * (s.beatsUntilFirstBar + lastBar) / s.denominator;
        }
    }

    return 0.0;
}

} // namespace elsewhere::engine
