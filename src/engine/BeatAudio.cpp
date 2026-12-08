// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "BeatAudio.h"
#include "Lagrange.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace elsewhere::engine
{
namespace
{
    void clear (float* const* channels, int numChannels, int from, int num)
    {
        for (int c = 0; c < numChannels; ++c)
            std::fill (channels[c] + from, channels[c] + from + num, 0.0f);
    }

    /** A set of channels, each its own vector, with pointers to them (offset as asked). */
    struct Buffer
    {
        std::vector<std::vector<float>> data;
        std::vector<float*> pointers;

        void setSize (int numChannels, int numSamples)
        {
            data.resize ((size_t) numChannels);

            for (auto& d : data)
                if (d.size() < (size_t) numSamples)
                    d.resize ((size_t) numSamples);

            pointers.resize ((size_t) numChannels);
        }

        float* const* at (int offset = 0)
        {
            for (size_t c = 0; c < data.size(); ++c)
                pointers[c] = data[c].data() + offset;

            return pointers.data();
        }
    };

    //==============================================================================
    /** The file, read from where it's got to. */
    struct FileStage
    {
        std::shared_ptr<AudioReader> reader;
        std::vector<int> channels;
        double rate = 0.0;
        int64_t position = 0;
        std::vector<float*> dest;

        int getNumChannels() const noexcept     { return (int) channels.size(); }

        void setPosition (int64_t p) noexcept       { position = p; }
        void setPositionSeconds (double s) noexcept { position = toSamples (s, rate); }

        bool read (float* const* out, int num)
        {
            const auto numChannels = getNumChannels();
            int offset = 0;

            if (position < 0)
            {
                const auto silence = (int) std::min (-position, (int64_t) num);
                clear (out, numChannels, 0, silence);
                offset += silence;
                num -= silence;
                position += silence;

                if (num <= 0)
                    return true;
            }

            dest.resize ((size_t) numChannels);

            for (int c = 0; c < numChannels; ++c)
                dest[(size_t) c] = out[c] + offset;

            const auto ok = reader->read (channels.data(), dest.data(), numChannels, position, num);
            position += num;
            return ok;
        }
    };

    //==============================================================================
    /** The file resampled to the song's rate (and given the clip's level), a little behind
        where it's read from as the curve needs a few samples either side. */
    struct Resampler
    {
        FileStage source;
        double destRate = 48000.0, sourceRate = 48000.0, sampleRatio = 1.0;
        double speed = 1.0;     // how fast it plays the file (1 for its own speed)
        std::vector<Lagrange> resamplers;
        float gains[2] = { 1.0f, 1.0f };
        double latencySeconds = 0.0;
        bool hasBeenReset = true;
        Buffer fileData, scratch;

        void prepare (double rate, int maxBlockSize)
        {
            destRate = rate;
            sourceRate = source.rate;
            sampleRatio = sourceRate / destRate;
            resamplers.assign ((size_t) source.getNumChannels(), {});

            // Room enough for most stretches without growing as it plays
            const auto most = std::max (maxBlockSize, 4096);
            fileData.setSize (source.getNumChannels(), (int) (most * std::max (1.0, sampleRatio * speed)) + 64);
            scratch.setSize (source.getNumChannels(), most + 64);
            source.dest.reserve ((size_t) source.getNumChannels());
        }

        int getNumChannels() const noexcept     { return source.getNumChannels(); }

        void reset() noexcept
        {
            for (auto& r : resamplers)
                r.reset();

            hasBeenReset = true;
            latencySeconds = 0.0;
        }

        int64_t getPosition() const noexcept
        {
            const auto sourceSeconds = (double) source.position / sourceRate;
            return toSamples (sourceSeconds - latencySeconds, destRate);
        }

        void setPosition (int64_t t) noexcept     { setPositionSeconds ((double) t / destRate); }

        void setPositionSeconds (double t) noexcept
        {
            // Jumped: started afresh, so nothing from where it was is blended in
            if (std::abs (toSamples (t, destRate) - getPosition()) > 1)
                reset();

            source.setPositionSeconds (t + latencySeconds);
        }

        /** Adds `num` samples into `dest` (as many channels as it has). */
        bool read (float* const* dest, int num)
        {
            const auto numChannels = getNumChannels();
            const auto ratio = sampleRatio * speed;
            const int numSourceFrames = (int) ((num * ratio) + 0.5);

            if (std::exchange (hasBeenReset, false))
            {
                constexpr int baseLatency = Lagrange::latency;
                latencySeconds = (double) baseLatency / destRate;
                const auto modifiedSourceFrames = numSourceFrames + baseLatency;
                const auto numToDrop = (int) std::lround (baseLatency / ratio);
                const auto modifiedDestFrames = num + numToDrop;

                scratch.setSize (numChannels, modifiedDestFrames);
                auto* s = scratch.at();
                clear (s, numChannels, 0, modifiedDestFrames);

                if (! readResampling (s, modifiedDestFrames, modifiedSourceFrames))
                    return false;

                for (int c = 0; c < numChannels; ++c)
                    std::copy (s[c] + numToDrop, s[c] + numToDrop + num, dest[c]);

                return true;
            }

            return readResampling (dest, num, numSourceFrames);
        }

        bool readResampling (float* const* dest, int numDest, int numSource)
        {
            const auto numChannels = getNumChannels();

            // A little more than it's asked for, silent, should the curve look one past it
            fileData.setSize (numChannels, numSource + 8);
            auto* file = fileData.at();

            for (int c = 0; c < numChannels; ++c)
                std::fill (file[c] + numSource, file[c] + numSource + 8, 0.0f);

            const auto ok = source.read (file, numSource);
            const auto resamplerRatio = (double) numSource / (double) numDest;

            for (int c = 0; c < numChannels; ++c)
                resamplers[(size_t) c].processAdding (resamplerRatio, file[c], dest[c], numDest, gains[c & 1]);

            return ok;
        }
    };

    //==============================================================================
    /** The resampled sound stretched with Signalsmith Stretch, made 256 samples at a time and
        handed out as asked for. `readPosition` is where in what it reads the next sample it
        hands out comes from; it's fed exactly as far ahead of that as the stretcher needs at
        the speed it's going (its input latency, and its output latency at that speed), so
        what comes out lines up with where it's read from at any speed. */
    struct Stretcher
    {
        static constexpr int chunkSize = 256;

        Resampler source;
        int numChannels = 0;
        signalsmith::stretch::SignalsmithStretch<float> stretch;
        int latencySamples = 0;
        double playbackSpeedRatio = 1.0, semitonesShift = 0.0, readPosition = 0.0;
        double fedPosition = 0.0;           // where what it's been fed has got to

        Buffer in, out, fifo;
        int fifoReady = 0;

        void prepare (double rate, int maxBlockSize, bool cheaper)
        {
            source.prepare (rate, maxBlockSize);
            numChannels = source.getNumChannels();

            if (cheaper)
                stretch.presetCheaper (numChannels, (float) rate, true);
            else
                stretch.presetDefault (numChannels, (float) rate, true);

            latencySamples = stretch.inputLatency() + stretch.outputLatency();
            in.setSize (numChannels, 4 * (latencySamples + chunkSize) + 1);
            out.setSize (numChannels, chunkSize);
            fifo.setSize (numChannels, std::max (maxBlockSize, latencySamples) + chunkSize + 1);

            setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
            prime();
        }

        int64_t getReadPosition() const noexcept    { return (int64_t) (readPosition + 0.5); }

        void setPosition (int64_t t)
        {
            if (std::abs (t - getReadPosition()) <= 10)
                return;

            readPosition = (double) t;
            prime();
        }

        void setSpeed (double speedRatio)
        {
            if (playbackSpeedRatio == speedRatio)
                return;

            setSpeedAndPitch (speedRatio, semitonesShift);
        }

        void setPitch (double semitones)
        {
            if (semitonesShift == semitones)
                return;

            setSpeedAndPitch (playbackSpeedRatio, semitones);
        }

        void setSpeedAndPitch (double speedRatio, double semitones)
        {
            playbackSpeedRatio = speedRatio;
            semitonesShift = semitones;
            stretch.setTransposeSemitones ((float) semitonesShift);
        }

        /** How far ahead of where it's read from it has to have been fed, at its speed. */
        double lead() const noexcept
        {
            return stretch.inputLatency() + playbackSpeedRatio * stretch.outputLatency();
        }

        /** Reads, stretches, and puts what it made in the FIFO: fed up to the lead past where
            what it's about to make comes from. */
        bool feedAndProcess()
        {
            const auto madeUpTo = readPosition + (fifoReady + chunkSize) * playbackSpeedRatio;
            const auto numIn = std::clamp ((int) std::llround (madeUpTo + lead() - fedPosition), 0, in.data.empty() ? 0 : (int) in.data[0].size());
            auto* input = in.at();

            if (numIn > 0)
            {
                clear (input, numChannels, 0, numIn);

                if (! source.read (input, numIn))
                    return false;

                fedPosition += numIn;
            }

            auto* output = out.at();
            stretch.process (input, numIn, output, chunkSize);

            auto* f = fifo.at();

            for (int c = 0; c < numChannels; ++c)
                std::copy (output[c], output[c] + chunkSize, f[c] + fifoReady);

            fifoReady += chunkSize;
            return true;
        }

        void takeFromFifo (float* const* dest, int num)
        {
            auto* f = fifo.at();

            for (int c = 0; c < numChannels; ++c)
            {
                if (dest != nullptr)
                    std::copy (f[c], f[c] + num, dest[c]);

                std::copy (f[c] + num, f[c] + fifoReady, f[c]);
            }

            fifoReady -= num;
        }

        bool read (float* const* dest, int num)
        {
            for (;;)
            {
                if (fifoReady >= num)
                {
                    takeFromFifo (dest, num);
                    break;
                }

                if (! feedAndProcess())
                    return false;
            }

            readPosition += num * playbackSpeedRatio;
            return true;
        }

        // Starts afresh from where it reads: fed the stretcher's lead at its speed from there,
        // which it takes as a seek, so the next sample it makes is from exactly there
        void prime()
        {
            fifoReady = 0;
            const auto position = getReadPosition();
            source.setPosition (position);
            fedPosition = (double) position;

            const auto seekLength = std::min ((int) std::llround (lead()), in.data.empty() ? 0 : (int) in.data[0].size());
            auto* input = in.at();
            clear (input, numChannels, 0, seekLength);

            if (seekLength > 0 && source.read (input, seekLength))
            {
                stretch.outputSeek (input, seekLength);
                fedPosition += seekLength;
            }
            else
            {
                stretch.reset();
            }
        }
    };

    bool sameWithinRounding (double a, double b) noexcept
    {
        const auto difference = std::abs (a - b);
        return difference <= std::numeric_limits<double>::min()
                || difference <= std::numeric_limits<double>::epsilon() * std::max (std::abs (a), std::abs (b));
    }

    /** Silences the parts of a section outside where the clip sits. */
    void silenceOutside (float* const* channels, int numChannels, int numFrames, BeatAudio::Beats section, BeatAudio::Beats clip)
    {
        if (section.isEmpty())
            return;

        const auto atStart = clip.start - section.start;
        const auto atEnd = section.end - clip.end;
        const auto length = section.length();

        if (atStart > 0.0)
        {
            const auto n = std::min (numFrames, (int) (uint32_t) (numFrames * (atStart / length) + 0.5));

            if (n > 0)
                clear (channels, numChannels, 0, n);
        }

        if (atEnd > 0.0)
        {
            const auto n = std::min (numFrames, (int) (uint32_t) (numFrames * (atEnd / length) + 0.5));

            if (n > 0)
                clear (channels, numChannels, numFrames - n, n);
        }
    }
}

//==============================================================================
struct BeatAudio::State
{
    Stretcher stretcher;
    double rate = 48000.0;
    float semitones = 0.0f;     // the clip's transposition, set just before each read (as it always has been)
    std::vector<float*> part, warpPart;

    /** A stretch of the file's seconds, stretched to fill `num` samples (as long in the song
        as `songSeconds`). */
    bool readTime (double start, double end, float* const* dest, int numChannels, int num, double songSeconds)
    {
        const auto numSourceSamples = toSamples (end - start, rate);

        if (numSourceSamples == 0)
        {
            clear (dest, numChannels, 0, num);
            return true;
        }

        const auto blockSpeedRatio = ((end - start) / songSeconds) * 1.0;
        stretcher.setSpeed (blockSpeedRatio);
        stretcher.setPosition (toSamples (start, rate));

        if (semitones != 0.0f)
            stretcher.setPitch ((double) semitones);

        return stretcher.read (dest, num);
    }

    /** Where in the file a warped place is. */
    static double sourceOf (const std::vector<Clip::WarpMarker>& warp, double warped) noexcept
    {
        const auto& first = warp.front();
        const auto& last = warp.back();

        if (warped <= first.warped)     return first.source + (warped - first.warped);
        if (warped >= last.warped)      return last.source + (warped - last.warped);

        size_t i = 1;

        while (warp[i].warped < warped)
            ++i;

        const auto& a = warp[i - 1];
        const auto& b = warp[i];
        const auto length = b.warped - a.warped;

        return length > 0.0 ? a.source + (b.source - a.source) * ((warped - a.warped) / length) : a.source;
    }

    /** A stretch of the file's warped seconds: split where it crosses a marker, each piece the
        file's own seconds stretched to fit its share of the samples, so the stretch changes
        on the very sample the marker lands. */
    bool readWarped (const Clip& played, double start, double end, float* const* dest, int numChannels, int num, double songSeconds)
    {
        const auto& warp = played.warp;

        if (warp.size() < 2 || end <= start)
            return readTime (start, end, dest, numChannels, num, songSeconds);

        warpPart.resize ((size_t) numChannels);
        double from = start;
        int done = 0;
        bool ok = true;
        size_t next = 0;

        while (next < warp.size() && warp[next].warped <= start)
            ++next;

        while (done < num && ok)
        {
            const auto to = next < warp.size() && warp[next].warped < end ? warp[next].warped : end;
            const auto upTo = to >= end ? num : std::min (num, (int) std::llround (num * ((to - start) / (end - start))));

            if (upTo > done)
            {
                for (int c = 0; c < numChannels; ++c)
                    warpPart[(size_t) c] = dest[c] + done;

                ok = readTime (sourceOf (warp, from), sourceOf (warp, to), warpPart.data(), numChannels, upTo - done,
                               songSeconds * (to - from) / (end - start));
                done = upTo;
            }

            from = to;
            ++next;
        }

        return ok;
    }

    /** A stretch of the file's seconds at the clip's own speed, resampled (its pitch going
        with its speed), not stretched. */
    bool readPlain (double start, float* const* dest, int num)
    {
        auto& resampler = stretcher.source;
        resampler.setPositionSeconds (start);
        return resampler.read (dest, num);
    }

    bool readBeats (const Clip& played, Beats b, float* const* dest, int numChannels, int num, double songSeconds)
    {
        const auto start = played.fileTempo.toSeconds (b.start);
        const auto end = played.fileTempo.toSeconds (b.end);

        if (! played.followsTempo && ! (played.keepsPitch && played.speed != 1.0))
            return readPlain (start, dest, num);

        return readWarped (played, start, end, dest, numChannels, num, songSeconds);
    }

    /** A stretch of the clip's own beats, round its loop. */
    bool readLooped (const Clip& played, Beats b, float* const* dest, int numChannels, int num, double songSeconds)
    {
        const auto& loop = played.loop;

        if (loop.isEmpty())
            return readBeats (played, b, dest, numChannels, num, songSeconds);

        auto inLoop = [&] (double beat) { return loop.start + std::fmod (beat, loop.length()); };
        const auto s = inLoop (b.start);
        const auto e = inLoop (b.end);

        if (s > e)
        {
            if (s >= loop.end)
                return readBeats (played, { loop.start, e }, dest, numChannels, num, songSeconds);

            if (e <= loop.start)
                return readBeats (played, { s, loop.end }, dest, numChannels, num, songSeconds);

            // Round the loop's end: the first part up to there, the rest from its start
            const Beats b1 { s, loop.end }, b2 { loop.start, e };
            const auto prop1 = b1.length() / b.length();
            const auto prop2 = 1.0 - prop1;
            const auto num1 = (int) (uint32_t) std::llround (num * prop1);

            part.resize ((size_t) numChannels);

            for (int c = 0; c < numChannels; ++c)
                part[(size_t) c] = dest[c] + num1;

            const auto ok1 = readBeats (played, b1, dest, numChannels, num1, songSeconds * prop1);
            return ok1 && readBeats (played, b2, part.data(), numChannels, num - num1, songSeconds * prop2);
        }

        return readBeats (played, { s, e }, dest, numChannels, num, songSeconds);
    }
};

//==============================================================================
BeatAudio::BeatAudio (Clip c, std::shared_ptr<Kept> k)
    : clip (std::move (c)), kept (std::move (k))
{
    if (kept == nullptr)
        kept = std::make_shared<Kept>();

    const auto channels = (size_t) getNumChannels();

    if (kept->lastSamples == nullptr || kept->lastSamples->size() < channels)
        kept->lastSamples = std::make_shared<std::vector<float>> (channels, 0.0f);

    lastSamples = kept->lastSamples;

    // What it was playing carries on while it's the same clip
    if (kept->state != nullptr && kept->hash == clip.hash && kept->dynamicOffset != nullptr)
    {
        state = kept->state;
        dynamicOffset = kept->dynamicOffset;
    }
    else
    {
        dynamicOffset = std::make_shared<double> (0.0);
        kept->dynamicOffset = dynamicOffset;
        kept->state = nullptr;
        kept->hash = clip.hash;
    }
}

BeatAudio::~BeatAudio() = default;

void BeatAudio::prepare (double sampleRate, int maxBlockSize)
{
    if (state != nullptr || clip.reader == nullptr || clip.channels.empty())
        return;

    state = std::make_shared<State>();
    state->rate = sampleRate;
    state->semitones = clip.semitones;

    auto& file = state->stretcher.source.source;
    file.reader = clip.reader;
    file.channels = clip.channels;
    file.rate = clip.reader->getSampleRate();
    // Played plainly (at its own speed, its pitch going with it), the resampler goes at its speed
    const bool plain = ! clip.followsTempo && ! (clip.keepsPitch && clip.speed != 1.0);
    state->stretcher.source.speed = plain ? clip.speed : 1.0;

    state->part.reserve (clip.channels.size());
    state->warpPart.reserve (clip.channels.size());
    state->stretcher.prepare (sampleRate, std::max (1, maxBlockSize), clip.cheaper);
    kept->state = state;

    // A new reader starts with a fade in, unless it starts where the clip does (or it's
    // rendering)
    isFirstBlock = true;
    justPrepared = true;
}

void BeatAudio::setDynamicOffset (double beats) noexcept
{
    if (sameWithinRounding (*dynamicOffset, beats))
        return;

    *dynamicOffset = beats;
    isFirstBlock = true;
}

void BeatAudio::process (const Section& s)
{
    if (state == nullptr)
        return;

    const auto offset = *dynamicOffset;
    const auto numChannels = getNumChannels();
    const auto numFrames = s.numSamples;

    if (s.beats.end <= clip.range.start + offset || s.beats.start >= clip.range.end + offset)
        return;

    const auto clipStart = clip.range.start + offset;
    const bool sectionContainsStart = s.beats.contains (clipStart);

    // Its level, given as the file's read
    const auto level = clip.level ? clip.level() : Level {};
    auto& resampler = state->stretcher.source;

    if (numChannels == 2)
    {
        const auto pv = level.pan * level.gain;
        resampler.gains[0] = level.gain - pv;
        resampler.gains[1] = level.gain + pv;
    }
    else
    {
        resampler.gains[0] = resampler.gains[1] = level.gain;
    }

    if (std::exchange (justPrepared, false) && s.rendering)
        isFirstBlock = false;

    auto fadeLength = (isFirstBlock && ! sectionContainsStart) ? std::min (numFrames, 10) : 0;
    isFirstBlock = false;

    // The song's beats to the clip's, then the file's (for one that doesn't follow the tempo,
    // the song's seconds since it started, at its speed, which are the file's seconds)
    const Beats clipBeats { s.beats.start - clip.range.start, s.beats.end - clip.range.start };
    Beats toRead { (clipBeats.start + clip.offset) - offset, (clipBeats.end + clip.offset) - offset };

    if (! clip.followsTempo)
    {
        const auto startedAt = clip.songTempo.toSeconds (clipStart);
        toRead = { clip.offset + (clip.songTempo.toSeconds (s.beats.start) - startedAt) * clip.speed,
                   clip.offset + (clip.songTempo.toSeconds (s.beats.end) - startedAt) * clip.speed };
    }

    const auto songSeconds = s.endSeconds - s.startSeconds;

    const auto ok = state->readLooped (clip, toRead, s.channels, numChannels, numFrames, songSeconds);
    silenceOutside (s.channels, numChannels, numFrames, s.beats, { clip.range.start + offset, clip.range.end + offset });

    if (ok)
    {
        if (! s.contiguous && ! s.firstOfLoop && ! sectionContainsStart)
            fadeLength = std::min (numFrames, 40);
    }
    else
    {
        fadeLength = std::min (numFrames, 40);
        isFirstBlock = true;
    }

    // From each channel's last sample, so a jump doesn't click
    auto& last = *lastSamples;

    for (int c = 0; c < numChannels; ++c)
    {
        auto* dest = s.channels[c];

        if (c < (int) last.size())
        {
            for (int i = 0; i < fadeLength; ++i)
            {
                const auto alpha = (float) i / (float) fadeLength;
                dest[i] = alpha * dest[i] + last[(size_t) c] * (1.0f - alpha);
            }

            if (numFrames > 0)
                last[(size_t) c] = dest[numFrames - 1];
        }
        else
        {
            std::fill (dest, dest + numFrames, 0.0f);
        }
    }
}

} // namespace elsewhere::engine
