// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Stretch.h"
#include "Clips.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace elsewhere::engine
{
namespace
{
    /** Rounds to the nearest whole number, halves to even, as stretched clips always have. */
    int roundToInt (double value) noexcept
    {
        const double n = value + 6755399441055744.0;
        int64_t bits;
        std::memcpy (&bits, &n, sizeof (bits));
        return (int) (int32_t) (uint32_t) (bits & 0xffffffff);
    }

    int64_t toSamples (double seconds, double rate) noexcept
    {
        return (int64_t) ((seconds * rate) + (seconds >= 0.0 ? 0.5 : -0.5));
    }

    /** Reads a file from a place, round a loop or straight on. */
    struct LoopingReader
    {
        AudioReader& source;
        int64_t position = 0, loopStart = 0, loopLength = 0;

        void read (float* const* dest, int numChannels, int numSamples)
        {
            std::vector<int> channels ((size_t) numChannels);

            for (int c = 0; c < numChannels; ++c)
                channels[(size_t) c] = c;

            int offset = 0;

            if (position < 0)
            {
                const auto silence = (int) std::min (-position, (int64_t) numSamples);

                for (int c = 0; c < numChannels; ++c)
                    std::fill (dest[c], dest[c] + silence, 0.0f);

                offset += silence;
                numSamples -= silence;
                position += silence;

                if (numSamples <= 0)
                    return;
            }

            std::vector<float*> at ((size_t) numChannels);

            auto readAt = [&] (int from, int64_t start, int num)
            {
                for (int c = 0; c < numChannels; ++c)
                    at[(size_t) c] = dest[c] + from;

                source.read (channels.data(), at.data(), numChannels, start, num);
            };

            if (loopLength == 0)
            {
                readAt (offset, position, numSamples);
                position += numSamples;
            }
            else if (loopLength > 1)
            {
                while (numSamples > 0)
                {
                    const auto num = (int) std::min ((int64_t) numSamples, loopStart + loopLength - position);
                    readAt (offset, position, num);
                    position += num;

                    if (position >= loopStart + loopLength)
                        position -= loopLength;

                    offset += num;
                    numSamples -= num;
                }
            }
            else
            {
                for (int c = 0; c < numChannels; ++c)
                    std::fill (dest[c] + offset, dest[c] + offset + numSamples, 0.0f);
            }
        }
    };

    //==============================================================================
    /** One segment, stretched block by block and added into the result where it plays. */
    class Stretcher
    {
    public:
        static constexpr int maxNumChannels = 8;
        static constexpr int blockSize = 1024;

        Stretcher (AudioReader& source, const Stretch::Segment& s, const Stretch::Job& job)
            : segment (s),
              reader { source },
              sampleRate (source.getSampleRate()),
              crossfadeSamples ((int) toSamples (job.crossfadeSeconds, source.getSampleRate())),
              numChannels (std::clamp (source.getNumChannels(), 1, maxNumChannels)),
              stretch (0L)
        {
            if (segment.followedBySilence)
            {
                reader.position = segment.startSample;
            }
            else
            {
                reader.loopStart = segment.startSample;
                reader.loopLength = segment.lengthSamples;
                reader.position = reader.loopLength == 0 ? 0 : reader.loopStart;
            }

            if (job.cheaper)
                stretch.presetCheaper (numChannels, (float) sampleRate, false);
            else
                stretch.presetDefault (numChannels, (float) sampleRate, false);

            speed = (float) (1.0 / segment.ratio);
            stretch.setTransposeSemitones (segment.semitones);

            // Its output starts that late: dropped, so it lines up with the file. The input
            // side of it is in the file's samples, so it's longer in the output when slowed down.
            const auto outputLatency = stretch.outputLatency();
            const auto latency = stretch.inputLatency() + stretch.outputLatency();
            latencyToSkip = outputLatency + roundToInt ((float) (latency - outputLatency) / segment.ratio);

            for (auto& f : fifo)
                f.assign ((size_t) blockSize, 0.0f);
        }

        /** Adds what's due in one block of the clip (from t0 to t1 seconds) into `dest`.
            `destIsClear` says whether nothing has been put in it yet this block. */
        void renderNextBlock (float* const* dest, int destChannels, bool& destIsClear, double t0, double t1, int numSamples)
        {
            const auto s0 = segment.startSeconds, s1 = segment.startSeconds + segment.lengthSeconds;

            if (! (t0 < s1 && s0 < t1))
                return;

            int start = 0;

            if (s1 < t1)
                numSamples = std::max (0, (int) (numSamples * (s1 - t0) / (t1 - t0)));

            if (s0 > t0)
            {
                const auto skip = std::clamp ((int) (numSamples * (s0 - t0) / (t1 - t0)), 0, numSamples);
                start += skip;
                numSamples -= skip;
            }

            while (numSamples > 0)
            {
                const auto numReady = std::min (numSamples, readyEnd - readyStart);

                if (numReady > 0)
                {
                    for (int i = 0; i < destChannels; ++i)
                    {
                        const auto* src = fifo[(size_t) std::min (i, numChannels - 1)].data() + readyStart;
                        auto* d = dest[i] + start;

                        // The first thing put in the block is copied, the rest added
                        if (destIsClear)
                        {
                            std::copy (src, src + numReady, d);
                            destIsClear = false;
                        }
                        else
                        {
                            for (int n = 0; n < numReady; ++n)
                                d[n] += src[n];
                        }
                    }

                    readyStart += numReady;
                    start += numReady;
                    numSamples -= numReady;
                }
                else
                {
                    const auto made = fillNextBlock();
                    renderFades (made);
                    outputPosition += made;
                }
            }
        }

    private:
        const Stretch::Segment& segment;
        LoopingReader reader;
        double sampleRate;
        int crossfadeSamples, numChannels;
        signalsmith::stretch::SignalsmithStretch<float> stretch;
        float speed = 1.0f;

        std::array<std::vector<float>, maxNumChannels> fifo;
        std::vector<std::vector<float>> scratch;
        int readyStart = 0, readyEnd = 0, latencyToSkip = 0;
        int64_t outputPosition = 0;

        int fillNextBlock()
        {
            float* outs[maxNumChannels] = {};

            for (int i = 0; i < numChannels; ++i)
                outs[i] = fifo[(size_t) i].data();

            const auto needed = roundToInt (blockSize / speed);
            scratch.resize ((size_t) numChannels);
            const float* ins[maxNumChannels] = {};
            float* insW[maxNumChannels] = {};

            for (int i = 0; i < numChannels; ++i)
            {
                scratch[(size_t) i].assign ((size_t) std::max (needed, 1), 0.0f);
                ins[i] = insW[i] = scratch[(size_t) i].data();
            }

            if (needed > 0)
                reader.read (insW, numChannels, needed);

            stretch.process (ins, std::max (needed, 0), outs, blockSize);
            int numRead = blockSize;

            if (latencyToSkip > 0)
            {
                const auto skip = std::min (latencyToSkip, numRead);
                latencyToSkip -= skip;
                numRead -= skip;

                for (int i = 0; i < numChannels; ++i)
                    std::memmove (outs[i], outs[i] + skip, (size_t) numRead * sizeof (float));
            }

            readyStart = 0;
            readyEnd = numRead;
            return numRead;
        }

        void renderFades (int numSamples)
        {
            const auto renderedEnd = outputPosition + numSamples;

            if (segment.fadeIn && outputPosition < crossfadeSamples)
                renderFade (0, crossfadeSamples, false, numSamples);

            if (segment.fadeOut)
            {
                const auto fadeOutStart = (int64_t) ((double) segment.lengthSamples / segment.ratio) - crossfadeSamples;

                if (renderedEnd > fadeOutStart)
                    renderFade (fadeOutStart, fadeOutStart + crossfadeSamples + 2, true, numSamples);
            }
        }

        void renderFade (int64_t start, int64_t end, bool isFadeOut, int numSamples)
        {
            float alpha1 = 0.0f, alpha2 = 1.0f;
            const auto renderedEnd = outputPosition + numSamples;

            if (end > renderedEnd)
            {
                alpha2 = (float) (renderedEnd - start) / (float) (end - start);
                end = renderedEnd;
            }

            if (start < outputPosition)
            {
                alpha1 = alpha2 * (float) (outputPosition - start) / (float) (end - start);
                start = outputPosition;
            }

            if (end > start)
            {
                if (isFadeOut)
                {
                    alpha1 = 1.0f - alpha1;
                    alpha2 = 1.0f - alpha2;
                }

                float* channels[maxNumChannels] = {};

                for (int i = 0; i < numChannels; ++i)
                    channels[i] = fifo[(size_t) i].data();

                Clips::applyFade (channels, numChannels, (int) (start - outputPosition), (int) (end - start),
                                  Clips::Curve::convex, alpha1, alpha2);
            }
        }
    };
}

//==============================================================================
uint64_t Stretch::keyOf (const Job& job)
{
    // FNV-1a over everything the sound comes from, to the bit
    uint64_t key = 14695981039346656037ull;

    auto add = [&key] (const auto& value)
    {
        unsigned char bytes[sizeof (value)];
        std::memcpy (bytes, &value, sizeof (value));

        for (auto b : bytes)
            key = (key ^ b) * 1099511628211ull;
    };

    add (uint32_t (1));     // how jobs are rendered: up this when that changes
    add (job.crossfadeSeconds);
    add (job.lengthSeconds);
    add (job.cheaper);
    add ((uint64_t) job.segments.size());

    for (auto& s : job.segments)
    {
        add (s.startSeconds);
        add (s.lengthSeconds);
        add (s.startSample);
        add (s.lengthSamples);
        add (s.ratio);
        add (s.semitones);
        add (s.fadeIn);
        add (s.fadeOut);
        add (s.followedBySilence);
    }

    return key;
}

bool Stretch::render (AudioReader& source, const Job& job, const Writer& write,
                      const std::function<bool()>& shouldStop, std::atomic<float>* progress)
{
    if (job.segments.empty() || source.getSampleRate() <= 0.0 || source.getNumChannels() <= 0)
        return false;

    std::vector<std::unique_ptr<Stretcher>> stretchers;

    for (auto& s : job.segments)
        stretchers.push_back (std::make_unique<Stretcher> (source, s, job));

    const auto sampleRate = source.getSampleRate();
    const auto numChannels = source.getNumChannels();
    constexpr int blockSize = Stretcher::blockSize;
    std::vector<std::vector<float>> buffer ((size_t) numChannels, std::vector<float> ((size_t) blockSize));
    std::vector<float*> channels;

    for (auto& b : buffer)
        channels.push_back (b.data());

    double time = 0.0;
    const auto numBlocks = 1 + (int) (job.lengthSeconds * sampleRate / blockSize);

    for (int i = 0; i < numBlocks; ++i)
    {
        if (shouldStop && shouldStop())
            return false;

        for (auto& b : buffer)
            std::fill (b.begin(), b.end(), 0.0f);

        bool isClear = true;
        const auto endTime = time + blockSize / sampleRate;

        for (auto& s : stretchers)
            s->renderNextBlock (channels.data(), numChannels, isClear, time, endTime, blockSize);

        time = endTime;

        if (! write (channels.data(), numChannels, blockSize))
            return false;

        if (progress != nullptr)
            progress->store ((float) i / (float) numBlocks);
    }

    return true;
}

} // namespace elsewhere::engine
