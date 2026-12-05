// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Click.h"
#include "TempoMap.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine
{
namespace
{
    /** A place in the song that steps along a beat at a time, section by section, the way the
        click always has (so it lands on the same samples). */
    struct Position
    {
        const std::vector<TempoMap::Section>& sections;
        size_t index = 0;
        double time = 0.0;

        void set (double t) noexcept
        {
            index = 0;

            while (index + 1 < sections.size() && sections[index + 1].startSeconds <= t)
                ++index;

            time = t;
        }

        void addBeat() noexcept
        {
            double beats = 1.0;

            for (;;)
            {
                const auto& s = sections[index];
                const auto beatTime = s.secondsPerBeat * beats;

                if (index + 1 >= sections.size() || sections[index + 1].startSeconds > time + beatTime)
                {
                    time = time + beatTime;
                    break;
                }

                ++index;
                const auto nextStart = sections[index].startSeconds;
                beats = beats - (nextStart - time) * s.beatsPerSecond;
                time = nextStart;
            }
        }

        double beats() const noexcept
        {
            const auto& s = sections[index];
            return s.startBeat + (time - s.startSeconds) * s.beatsPerSecond;
        }

        bool isFirstBeatOfBar() const noexcept
        {
            const auto& s = sections[index];
            const auto beatsSinceFirstBar = (time - s.secondsOfFirstBar) * s.beatsPerSecond;
            const auto beatsIntoBar = beatsSinceFirstBar < 0
                                        ? std::fmod (std::fmod (beatsSinceFirstBar, s.numerator) + s.numerator, s.numerator)
                                        : std::fmod (beatsSinceFirstBar, s.numerator);

            return (int) std::floor (beatsIntoBar) == 0;
        }
    };

    struct Beat
    {
        double seconds = 0.0;
        bool firstOfBar = false;
    };

    Beat beatAt (const Position& p, const TempoMap& tempo) noexcept
    {
        const auto beat = (int) std::floor (p.beats());
        return { tempo.toSeconds ((double) beat), p.isFirstBeatOfBar() };
    }

    int64_t toSampleCount (double seconds, double sampleRate) noexcept
    {
        return (int64_t) (seconds * sampleRate + (seconds >= 0.0 ? 0.5 : -0.5));
    }
}

//==============================================================================
void Click::setSounds (Sounds s)
{
    sounds = std::move (s);
    reset();
}

void Click::reset() noexcept
{
    current = nullptr;
    position = -1;
}

bool Click::isMutedAt (double seconds, const Settings& s) const noexcept
{
    const bool hasRange = s.rangeEnd - s.rangeStart != 0.0;

    if (hasRange && seconds < s.rangeStart)
        return true;

    if (s.on && s.recordingOnly)
        return ! s.recording;

    if (! s.on)
        return ! (hasRange && seconds >= s.rangeStart && seconds < s.rangeEnd);

    return false;
}

int Click::samplesRemaining() const noexcept
{
    return (current != nullptr && ! current->empty() ? (int) current->front().size() : 0) - position;
}

void Click::render (float* const* channels, int numChannels, int offset, int num, float gain) noexcept
{
    const auto& sound = *current;
    const auto soundChannels = (int) sound.size();

    for (int c = 0; c < numChannels; ++c)
    {
        // A mono sound plays in every channel; otherwise as many as there are, the rest silent
        const auto* src = soundChannels == 1 ? &sound[0] : (c < soundChannels ? &sound[(size_t) c] : nullptr);
        auto* dest = channels[c] + offset;

        if (src == nullptr)
        {
            std::fill (dest, dest + num, 0.0f);
            continue;
        }

        for (int i = 0; i < num; ++i)
            dest[i] = (*src)[(size_t) (position + i)];

        for (int i = 0; i < num; ++i)
            dest[i] *= gain;
    }

    position += num;

    if (position >= (int) sound.front().size())
        reset();
}

void Click::process (float* const* channels, int numChannels, int numSamples, double sampleRate,
                     double startSeconds, double endSeconds, const TempoMap& tempo, const Settings& s) noexcept
{
    // The end of the block, so the end of one doesn't play the start of a beat
    if (isMutedAt (endSeconds, s) || tempo.sections().empty())
        return;

    Position p { tempo.sections() };
    p.set (startSeconds);
    auto beat = beatAt (p, tempo);

    if (current != nullptr && position >= 0)
        render (channels, numChannels, 0, std::min (samplesRemaining(), numSamples), s.gain);

    for (auto t = beat.seconds; t < endSeconds;)
    {
        const auto* sound = s.emphasiseBars && beat.firstOfBar ? &sounds.big : &sounds.little;

        if (! sound->empty() && ! sound->front().empty() && t >= startSeconds && ! isMutedAt (t, s))
        {
            const auto offset = (int) toSampleCount (t - startSeconds, sampleRate);
            current = sound;
            position = 0;
            render (channels, numChannels, offset, std::min (samplesRemaining(), numSamples - offset), s.gain);
        }

        p.addBeat();
        beat = beatAt (p, tempo);
        t = beat.seconds;
    }
}

} // namespace elsewhere::engine
