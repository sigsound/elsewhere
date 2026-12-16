// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "StretchPlan.h"
#include "Song.h"
#include "Values.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine::StretchPlan
{
namespace
{
    using Segment = Stretch::Segment;

    double endOf (const Segment& s)            { return s.startSeconds + s.lengthSeconds; }

    /** A time as a sample, to the nearest. */
    int64_t toSamples (double seconds, double rate)
    {
        return (int64_t) (seconds * rate + (seconds >= 0.0 ? 0.5 : -0.5));
    }

    /** How much longer a segment plays than it is. */
    float ratioOf (const Segment& s, double rate)
    {
        const auto fileSamples = rate * s.lengthSeconds;
        return fileSamples > 0 ? (float) ((double) s.lengthSamples / fileSamples) : 1.0f;
    }

    /** Whether a time's inside a segment, more than `edge` from either end. */
    bool within (const Segment& s, double t, double edge)
    {
        edge = std::min (edge, s.lengthSeconds / 2.0);
        return t >= s.startSeconds + edge && t < endOf (s) - edge;
    }

    struct Planner
    {
        const Clip& clip;
        const TempoMap& tempo;
        const Keys& keys;
        std::vector<Segment> segments;

        double startOfAll() const   { return segments.empty() ? 0.0 : segments.front().startSeconds; }
        double endOfAll() const     { return segments.empty() ? 0.0 : endOf (segments.back()); }

        /** How far it's transposed at a time: from its own key to the song's, the nearest way. */
        float pitchAt (double t) const
        {
            if (! clip.followsKey)
                return clip.pitchChange;

            return (float) followingKey (StretchPlan::keyAt (keys, t), clip.rootNote, clip.transpose);
        }

        double beatsPerSecond() const
        {
            const auto out = clip.outMarker == -1 || clip.outMarker > clip.fileLength ? clip.fileLength : clip.outMarker;
            const auto seconds = clip.sampleRate > 0.0 ? (double) (out - clip.inMarker) / clip.sampleRate : 0.0;
            return clip.sampleRate <= 0.0 || out <= 0 || seconds <= 0.0 ? 2.0 : clip.numBeats / seconds;
        }

        /** Cuts a segment in two at a time, the second crossfading in. */
        void cut (Segment& s, double at, size_t insertAt)
        {
            Segment second;
            second.startSeconds = at;
            second.lengthSeconds = endOf (s) - at;
            second.semitones = pitchAt (at + 0.0001);
            second.ratio = (float) clip.speedRatio;
            second.fadeIn = true;
            second.fadeOut = s.fadeOut;
            second.lengthSamples = (int64_t) std::nearbyint ((double) s.lengthSamples * second.lengthSeconds / s.lengthSeconds);
            second.startSample = s.startSample + s.lengthSamples - second.lengthSamples;

            s.lengthSeconds -= second.lengthSeconds;
            s.lengthSamples = second.startSample - s.startSample;
            s.fadeOut = true;
            s.followedBySilence = false;

            segments.insert (segments.begin() + (std::ptrdiff_t) insertAt, second);
        }

        void crossfade()
        {
            for (size_t i = 0; i < segments.size(); ++i)
            {
                auto& s = segments[i];

                if (i + 1 < segments.size() && std::abs (endOf (s) - segments[i + 1].startSeconds) < 0.0001)
                {
                    const auto oldLength = s.lengthSeconds;
                    s.fadeOut = true;
                    s.lengthSeconds += clip.crossfadeSeconds;
                    s.lengthSamples = (int64_t) ((double) s.lengthSamples / (oldLength / s.lengthSeconds) + 0.5);
                    s.followedBySilence = false;
                }
                else
                {
                    s.followedBySilence = true;
                }

                if (i > 0 && segments[i - 1].fadeOut)
                    s.fadeIn = true;
            }
        }

        //==============================================================================
        void atItsSpeed()
        {
            if (clip.sampleRate == 0.0)
                return;

            const auto rate = clip.speedRatio * clip.sampleRate;
            const auto clipEnd = clip.start + clip.length;

            if (clip.looping)
            {
                if (clip.loopLength <= 0.0)
                    return;

                const auto startSample = std::max ((int64_t) 0, (int64_t) (rate * clip.loopStart));
                const auto lengthSamples = std::max ((int64_t) 0, (int64_t) (rate * clip.loopLength));

                for (int i = 0; ; ++i)
                {
                    auto from = clip.start + clip.loopLength * i - clip.offset;

                    if (from >= clipEnd)
                        break;

                    auto to = from + clip.loopLength;

                    if (to < clip.start)
                        continue;

                    Segment s;
                    s.startSample = startSample;
                    s.lengthSamples = lengthSamples;

                    if (from < clip.start)
                    {
                        const auto cutOff = (int64_t) ((clip.start - from) * rate);
                        s.startSample += cutOff;
                        s.lengthSamples -= cutOff;
                        from = clip.start;
                    }

                    if (to > clipEnd)
                    {
                        s.lengthSamples -= (int64_t) ((to - clipEnd) * rate);
                        to = clipEnd;
                    }

                    if (s.lengthSamples <= 0)
                        continue;

                    s.startSeconds = from;
                    s.lengthSeconds = to - from;
                    s.semitones = pitchAt (from + 0.0001);
                    s.ratio = (float) clip.speedRatio;
                    s.fadeIn = s.fadeOut = s.followedBySilence = true;

                    if (! segments.empty() && std::abs (endOf (segments.back()) - s.startSeconds) < 0.01)
                        segments.back().followedBySilence = false;

                    segments.push_back (s);
                }

                if (! segments.empty())
                {
                    segments.front().fadeIn = false;
                    segments.back().fadeOut = false;
                }
            }
            else
            {
                Segment s;
                s.startSeconds = clip.start;
                s.lengthSeconds = clip.length;
                s.startSample = std::clamp ((int64_t) (clip.offset * rate), (int64_t) 0, clip.fileLength);
                s.lengthSamples = std::clamp ((int64_t) (clip.length * rate), (int64_t) 0, clip.fileLength);
                s.semitones = pitchAt (clip.start + 0.0001);
                s.ratio = (float) clip.speedRatio;
                s.followedBySilence = true;

                if (s.lengthSeconds > 0.0)
                    segments.push_back (s);
            }

            // Cut where the song's key changes it
            if (clip.followsKey)
            {
                for (auto& [at, key] : keys)
                {
                    if (! (at > startOfAll() + 0.01 && at < endOfAll() - 0.01))
                        continue;

                    for (size_t j = 0; j < segments.size(); ++j)
                    {
                        auto& s = segments[j];

                        if (within (s, at, 0.01) && std::abs (pitchAt (at) - pitchAt (s.startSeconds)) > 0.0001)
                        {
                            cut (s, at, j + 1);
                            break;
                        }
                    }
                }
            }

            crossfade();
        }

        //==============================================================================
        /** Where its beats are in the file, from the start of what it plays. */
        std::vector<int64_t> beatSamples (int64_t from, int64_t to) const
        {
            std::vector<int64_t> beats;

            if (clip.beatPoints.empty())
            {
                const auto numBeats = (int) std::ceil (clip.numBeats);

                for (int i = 0; i < numBeats; ++i)
                    beats.push_back ((int64_t) (double (to - from) / double (numBeats) * double (i) + double (from) + 0.5));
            }
            else
            {
                for (auto p : clip.beatPoints)
                    if (p >= from && p < to)
                        beats.push_back (p);
            }

            if (std::find (beats.begin(), beats.end(), from) == beats.end())
                beats.push_back (from);

            std::sort (beats.begin(), beats.end());
            return beats;
        }

        static std::vector<int64_t> startingAt (const std::vector<int64_t>& beats, int64_t start)
        {
            std::vector<int64_t> result { start };

            for (auto b : beats)
                if (b > start)
                    result.push_back (b);

            return result;
        }

        Segment beatSegment (int64_t startSample, int64_t lengthSamples, double startBeat, double endBeat) const
        {
            Segment s;
            s.startSample = startSample;
            s.lengthSamples = lengthSamples;
            s.startSeconds = tempo.toSeconds (startBeat);
            s.lengthSeconds = tempo.toSeconds (endBeat) - s.startSeconds;
            s.ratio = ratioOf (s, clip.sampleRate);
            s.semitones = pitchAt (s.startSeconds + 0.0001);
            return s;
        }

        /** One pass of its loop, beat by beat from `beats`, from `beat` (of the clip) up to
            `loopEnd`. Returns where it got to. */
        double loopPass (const std::vector<int64_t>& beats, int64_t end, double beat, double loopEnd, double bps)
        {
            for (size_t i = 0; i < beats.size(); ++i)
            {
                const auto length = (i == beats.size() - 1 ? end : beats[i + 1]) - beats[i];
                const auto startBeat = beat;
                beat += (double) length / clip.sampleRate * bps;
                const auto endBeat = beat;

                auto s = beatSegment (beats[i], length, clip.startBeat + startBeat, clip.startBeat + endBeat);

                if (startBeat >= loopEnd)
                    break;

                if (endBeat > loopEnd)
                {
                    // Cut off at the loop's end
                    s.lengthSeconds = tempo.toSeconds (clip.startBeat + loopEnd) - s.startSeconds;
                    s.lengthSamples = (int64_t) ((double) s.lengthSamples * ((loopEnd - startBeat) / (endBeat - startBeat)) + 0.5);
                    segments.push_back (s);
                    break;
                }

                segments.push_back (s);
            }

            return beat;
        }

        void followingTempo()
        {
            const auto from = clip.inMarker;
            const auto to = clip.outMarker == -1 ? clip.fileLength : clip.outMarker;

            if (to <= from || clip.sampleRate <= 0.0)
                return;

            const auto beats = beatSamples (from, to);
            const auto bps = beatsPerSecond();

            if (clip.looping)
            {
                if (clip.loopLengthBeats == 0.0)
                    return;

                auto offset = clip.offsetBeats;

                while (offset > clip.loopLengthBeats)
                    offset -= clip.loopLengthBeats;

                if (std::abs (offset) < 0.00001)
                    offset = 0.0;

                // The first pass, from where the clip's offset into its loop
                const auto firstSample = toSamples ((clip.loopStartBeats + offset) / bps, clip.sampleRate) + from;
                double loopEnd = clip.loopLengthBeats - offset;
                double beat = loopPass (startingAt (beats, firstSample), to, 0.0, loopEnd, bps);

                // Then whole passes to the clip's end. Fixed: from the loop's start in what it
                // plays, which Tracktion measured from the file's start (wrong for a file whose
                // in marker isn't at its start)
                const auto passBeats = startingAt (beats, toSamples (clip.loopStartBeats / bps, clip.sampleRate) + from);
                beat = loopEnd;
                loopEnd = beat + clip.loopLengthBeats;

                while (beat < clip.lengthBeats)
                {
                    loopPass (passBeats, to, beat, loopEnd, bps);
                    beat = loopEnd;
                    loopEnd = beat + clip.loopLengthBeats;
                }
            }
            else
            {
                const auto firstSample = toSamples (clip.offsetBeats / bps, clip.sampleRate) + from;
                const auto played = startingAt (beats, firstSample);
                double beat = 0.0;

                for (size_t i = 0; i < played.size(); ++i)
                {
                    const auto length = (i == played.size() - 1 ? to : played[i + 1]) - played[i];
                    const auto startBeat = beat;
                    beat += (double) length / clip.sampleRate * bps;
                    segments.push_back (beatSegment (played[i], length, clip.startBeat + startBeat, clip.startBeat + beat));
                }
            }

            // Those wholly outside the clip go (one partly outside plays on, and is cut off
            // as the clip plays)
            const auto clipEnd = clip.start + clip.length;
            segments.erase (std::remove_if (segments.begin(), segments.end(), [&] (const Segment& s)
                                            { return ! (s.startSeconds < clipEnd && clip.start < endOf (s)); }),
                            segments.end());

            // Neighbours that are one stretch of the file at one ratio and pitch are one
            for (size_t i = segments.size(); i-- > 1;)
            {
                auto& a = segments[i - 1];
                auto& b = segments[i];

                if (std::abs (a.ratio - b.ratio) < 0.0001 && std::abs (a.semitones - b.semitones) < 0.0001
                     && std::abs (endOf (a) - b.startSeconds) < 0.0001 && a.startSample + a.lengthSamples == b.startSample)
                {
                    a.lengthSeconds += b.lengthSeconds;
                    a.lengthSamples += b.lengthSamples;
                    a.ratio = ratioOf (a, clip.sampleRate);
                    segments.erase (segments.begin() + (std::ptrdiff_t) i);
                }
            }

            crossfade();
        }
    };
}

std::vector<Stretch::Segment> segmentsFor (const Clip& clip, const TempoMap& tempo, const Keys& keys)
{
    Planner p { clip, tempo, keys, {} };

    if (clip.followsTempo)
        p.followingTempo();
    else
        p.atItsSpeed();

    // From the first one's start
    const auto start = p.startOfAll();

    for (auto& s : p.segments)
        s.startSeconds -= start;

    return std::move (p.segments);
}

//==============================================================================
namespace
{
    constexpr int ownMethod = 15, cheaperMethod = 16, editedInPlugin = 5;
}

Method methodOf (const Node& clip) noexcept
{
    const auto m = Values::getInt (clip, "elastiqueMode", 0);

    if (m == 0 || m == editedInPlugin || m == ownMethod)
        return Method::own;

    return m == cheaperMethod ? Method::cheaper : Method::other;
}

Clip clipOf (const Node& node, const AudioFileInfo& file, const TempoMap& tempo)
{
    const song::AudioClip a { { node } };
    Clip c;
    c.sampleRate = file.sampleRate;
    c.fileLength = file.lengthInSamples;

    // What it says of itself, kept with the clip
    if (auto* li = node.firstChild ("LOOPINFO"))
    {
        c.inMarker = (int64_t) Values::getDouble (*li, "inMarker", 0.0);
        c.outMarker = (int64_t) Values::getDouble (*li, "outMarker", -1.0);
        c.numBeats = Values::getDouble (*li, "numBeats", 0.0);
        c.rootNote = Values::getInt (*li, "rootNote", -1);

        if (auto* points = li->firstChild ("LOOPPOINTS"))
            for (size_t i = 0; i < points->numChildren(); ++i)
                if (auto& p = points->child (i); p.hasType ("LOOPPOINT"))
                    c.beatPoints.push_back ((int64_t) Values::getDouble (p, "value", 0.0));
    }

    c.start = a.startSeconds();
    c.length = a.lengthSeconds();
    c.offset = a.offsetSeconds();
    c.speedRatio = a.speed();
    c.followsTempo = a.autoTempo();

    // Its loop: in beats if it follows the tempo, otherwise in seconds; each the other way at
    // the tempo where it starts
    const auto beatsPerSecond = tempo.beatsPerSecondAt (c.start);
    const auto loopStartSeconds = Values::getDouble (node, "loopStart", 0.0), loopLengthSeconds = Values::getDouble (node, "loopLength", 0.0);
    const auto loopStartBeats = a.loopStartBeats(), loopLengthBeats = a.loopLengthBeats();
    c.looping = c.followsTempo ? loopLengthBeats > 0.0 : loopLengthSeconds > 0.0;
    const bool inBeats = c.looping && c.followsTempo;
    c.loopStart = inBeats ? loopStartBeats / beatsPerSecond : loopStartSeconds;
    c.loopLength = inBeats ? loopLengthBeats / beatsPerSecond : loopLengthSeconds;
    c.loopStartBeats = inBeats ? loopStartBeats : loopStartSeconds * beatsPerSecond;
    c.loopLengthBeats = inBeats ? loopLengthBeats : loopLengthSeconds * beatsPerSecond;

    c.startBeat = tempo.toBeats (c.start);
    c.lengthBeats = tempo.toBeats (c.start + c.length) - c.startBeat;
    c.offsetBeats = c.offset * beatsPerSecond;

    c.followsKey = a.autoPitch();
    c.transpose = Values::getInt (node, "transpose", 0);
    c.pitchChange = (float) a.pitchChange();
    return c;
}

int keyAt (const Keys& keys, double t)
{
    for (size_t i = keys.size(); i-- > 1;)
        if (keys[i].first <= t)
            return keys[i].second;

    return keys.empty() ? 60 : keys.front().second;
}

int followingKey (int songKey, int rootNote, int transpose)
{
    int base = songKey - rootNote;

    while (base > 6)   base -= 12;
    while (base < -6)  base += 12;

    return base + transpose;
}

Keys keysOf (const Node& song, const TempoMap& tempo)
{
    Keys keys;

    if (auto* pitches = song.firstChild ("PITCHSEQUENCE"))
        for (size_t i = 0; i < pitches->numChildren(); ++i)
            if (auto& p = pitches->child (i); p.hasType ("PITCH"))
                keys.push_back ({ tempo.toSeconds (Values::getDouble (p, "startBeat", 0.0)), Values::getInt (p, "pitch", 60) });

    return keys;
}

std::optional<Stretch::Job> jobFor (const Node& node, const Node& song, const TempoMap& tempo,
                                    const AudioFileInfo* file, double crossfadeSeconds)
{
    const auto method = methodOf (node);
    constexpr int chordTrackMono = 1;

    if (method == Method::other || method == Method::none
         || (song::AudioClip { { node } }.autoPitch() && Values::getInt (node, "autoPitchMode", 0) == chordTrackMono))
        return {};

    Stretch::Job job;
    job.cheaper = method == Method::cheaper;
    job.crossfadeSeconds = crossfadeSeconds;
    job.lengthSeconds = song::AudioClip { { node } }.lengthSeconds();

    // Nothing to stretch without a file
    if (file == nullptr || ! file->valid)
        return job;

    auto c = clipOf (node, *file, tempo);
    c.crossfadeSeconds = crossfadeSeconds;
    job.segments = segmentsFor (c, tempo, keysOf (song, tempo));
    return job;
}

} // namespace elsewhere::engine::StretchPlan

