// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Summary.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine
{
namespace
{
    /** To the nearest whole number, halfway to the even one. */
    int roundToInt (double v) noexcept      { return (int) std::lrint (v); }

    constexpr int pointsPerBlock = 256;
    constexpr int readChunk = 4096;
}

//==============================================================================
Summary::Level Summary::Level::of (float lowest, float highest) noexcept
{
    Level l;
    l.low = (int8_t) std::clamp (roundToInt ((double) (lowest * 127.0f)), -128, 127);
    l.high = (int8_t) std::clamp (roundToInt ((double) (highest * 127.0f)), -128, 127);

    // Never the same, so something always shows
    if (l.low == l.high)
    {
        if (l.high == 127)
            --l.low;
        else
            ++l.high;
    }

    return l;
}

//==============================================================================
Summary::Summary (int channels, double rate, int64_t lengthInSamples)
    : numChannels (std::max (0, channels)),
      sampleRate (rate),
      length (std::max ((int64_t) 0, lengthInSamples)),
      numPoints (1 + (int) (length / samplesPerPoint)),
      points ((size_t) numChannels * (size_t) numPoints)
{
}

double Summary::getProportionDone() const noexcept
{
    return std::clamp ((double) getNumDone() / (double) std::max ((int64_t) 1, length), 0.0, 1.0);
}

void Summary::readRange (AudioReader& reader, int64_t start, int64_t num, std::vector<std::pair<float, float>>& perChannel)
{
    const auto channels = reader.getNumChannels();
    perChannel.assign ((size_t) std::max (0, channels), { 0.0f, 0.0f });

    if (num <= 0 || channels <= 0)
        return;

    const auto chunk = (int) std::min (num, (int64_t) readChunk);
    std::vector<float> buffer ((size_t) channels * (size_t) chunk);
    std::vector<float*> dest ((size_t) channels);
    std::vector<int> which ((size_t) channels);

    for (int c = 0; c < channels; ++c)
    {
        dest[(size_t) c] = buffer.data() + (size_t) c * (size_t) chunk;
        which[(size_t) c] = c;
    }

    const auto fileLength = reader.getLengthInSamples();
    bool first = true;

    while (num > 0)
    {
        const auto n = (int) std::min (num, (int64_t) chunk);
        reader.read (which.data(), dest.data(), channels, start, n);

        // Silence past the end, whatever the reader does there
        if (start + n > fileLength)
            for (int c = 0; c < channels; ++c)
                std::fill (dest[(size_t) c] + std::clamp (fileLength - start, (int64_t) 0, (int64_t) n), dest[(size_t) c] + n, 0.0f);

        for (int c = 0; c < channels; ++c)
        {
            const auto [lo, hi] = std::minmax_element (dest[(size_t) c], dest[(size_t) c] + n);
            auto& r = perChannel[(size_t) c];

            if (first)
                r = { *lo, *hi };
            else
                r = { std::min (r.first, *lo), std::max (r.second, *hi) };
        }

        first = false;
        num -= n;
        start += n;
    }
}

bool Summary::addFrom (AudioReader& reader)
{
    const auto from = getNumDone();
    const auto num = std::min ((int64_t) pointsPerBlock * samplesPerPoint, length - from);

    if (num > 0)
    {
        // Only whole points: a last part-point stays silent
        const auto first = (int) (from / samplesPerPoint);
        const auto last = (int) ((from + num) / samplesPerPoint);
        std::vector<std::pair<float, float>> levels;

        for (int i = first; i < last; ++i)
        {
            readRange (reader, (int64_t) i * samplesPerPoint, samplesPerPoint, levels);

            for (int c = 0; c < numChannels && c < (int) levels.size(); ++c)
                points[(size_t) c * (size_t) numPoints + (size_t) i] = Level::of (levels[(size_t) c].first, levels[(size_t) c].second);
        }

        done.store (from + num, std::memory_order_release);
    }

    return isDone();
}

bool Summary::makeFrom (AudioReader& reader, const std::function<bool()>& stop)
{
    while (! addFrom (reader))
        if (stop && stop())
            return false;

    return true;
}

Summary::Level Summary::point (int channel, int index, int pointsDone) const noexcept
{
    // What's not made yet is silent
    return index < pointsDone ? points[(size_t) channel * (size_t) numPoints + (size_t) index] : Level();
}

Summary::Level Summary::range (int channel, int first, int last) const noexcept
{
    if (first >= 0 && channel >= 0 && channel < numChannels)
    {
        last = std::min (last, numPoints - 1);
        const auto pointsDone = (int) (getNumDone() / samplesPerPoint);
        int8_t highest = -128, lowest = 127;

        for (int i = first; i <= last; ++i)
        {
            const auto p = point (channel, i, pointsDone);
            lowest = std::min (lowest, p.low);
            highest = std::max (highest, p.high);
        }

        if (lowest <= highest)
            return { lowest, highest };
    }

    return { 1, 0 };
}

void Summary::approximateRange (double startSeconds, double endSeconds, int channel, float& lowest, float& highest) const noexcept
{
    Level result;

    if (channel >= 0 && channel < numChannels && sampleRate > 0.0)
    {
        const auto first = (int) ((startSeconds * sampleRate) / samplesPerPoint);
        const auto last = (int) (((endSeconds * sampleRate) + samplesPerPoint - 1) / samplesPerPoint);
        result = range (channel, std::max (0, first), last);
    }

    lowest = result.low / 128.0f;
    highest = result.high / 128.0f;
}

float Summary::getApproximatePeak() const noexcept
{
    const auto pointsDone = (int) (getNumDone() / samplesPerPoint);
    int peak = 0;

    for (int c = 0; c < numChannels; ++c)
        for (int i = 0; i < numPoints; ++i)
        {
            const auto p = point (c, i, pointsDone);
            peak = std::max ({ peak, std::abs ((int) p.low), std::abs ((int) p.high) });
        }

    return (float) std::clamp (peak, 0, 127) / 127.0f;
}

//==============================================================================
bool Summary::Columns::refill (const Summary& summary, AudioReader* reader, int newWidth, double startSeconds, double endSeconds)
{
    const auto perColumn = (endSeconds - startSeconds) / newWidth;
    const auto rate = summary.getSampleRate();

    if (newWidth <= 0 || perColumn <= 0.0 || rate <= 0.0)
    {
        invalidate();
        return false;
    }

    const auto summaryDone = summary.getNumDone();

    if (valid && from == &summary && fromDone == summaryDone && width == newWidth
         && numChannels == summary.getNumChannels() && start == startSeconds && secondsPerColumn == perColumn)
        return true;

    from = &summary;
    fromDone = summaryDone;
    width = newWidth;
    numChannels = summary.getNumChannels();
    start = startSeconds;
    secondsPerColumn = perColumn;
    valid = true;
    data.assign ((size_t) width * (size_t) numChannels, Level());

    auto at = [this] (int channel, int column) -> Level& { return data[(size_t) channel * (size_t) width + (size_t) column]; };

    if (perColumn * rate <= samplesPerPoint && reader != nullptr)
    {
        // Closer in than the points: straight from the file
        auto time = startSeconds;
        auto sample = roundToInt (time * rate);
        const auto fileLength = reader->getLengthInSamples();
        std::vector<std::pair<float, float>> levels;

        for (int i = 0; i < width; ++i)
        {
            const auto next = roundToInt ((time + perColumn) * rate);

            if (sample >= 0 && sample < fileLength)
            {
                readRange (*reader, sample, std::max (1, next - sample), levels);

                for (int c = 0; c < std::min ((int) levels.size(), numChannels); ++c)
                    at (c, i) = Level::of (levels[(size_t) c].first, levels[(size_t) c].second);
            }

            time += perColumn;
            sample = next;
        }
    }
    else
    {
        const auto toPoints = rate / (double) samplesPerPoint;

        for (int c = 0; c < numChannels; ++c)
        {
            auto time = startSeconds;
            auto point = roundToInt (time * toPoints);

            for (int i = 0; i < width; ++i)
            {
                const auto next = roundToInt ((time + perColumn) * toPoints);
                at (c, i) = summary.range (c, point, next);
                time += perColumn;
                point = next;
            }
        }
    }

    return true;
}

//==============================================================================
Summaries::Summaries()
    : thread ([this] { run(); })
{
}

Summaries::~Summaries()
{
    {
        std::lock_guard<std::mutex> l (lock);
        quitting = true;
    }

    wake.notify_all();
    thread.join();
}

std::shared_ptr<const Summary> Summaries::get (const std::string& key, const std::function<std::shared_ptr<AudioReader>()>& open)
{
    {
        std::lock_guard<std::mutex> l (lock);

        if (auto it = made.find (key); it != made.end())
            return it->second;
    }

    auto reader = open ? open() : nullptr;

    if (reader == nullptr)
        return {};

    std::lock_guard<std::mutex> l (lock);

    // Asked for again while it was opened
    if (auto it = made.find (key); it != made.end())
        return it->second;

    auto summary = std::make_shared<Summary> (reader->getNumChannels(), reader->getSampleRate(), reader->getLengthInSamples());
    made[key] = summary;
    queue.push_back ({ summary, std::move (reader) });
    wake.notify_all();
    return summary;
}

void Summaries::waitUntilDone()
{
    std::unique_lock<std::mutex> l (lock);
    idle.wait (l, [this] { return queue.empty() && ! working; });
}

void Summaries::forgetUnused()
{
    std::lock_guard<std::mutex> l (lock);

    for (auto it = made.begin(); it != made.end();)
        it = it->second.use_count() == 1 ? made.erase (it) : std::next (it);
}

void Summaries::run()
{
    std::unique_lock<std::mutex> l (lock);

    for (;;)
    {
        wake.wait (l, [this] { return quitting || ! queue.empty(); });

        if (quitting)
            return;

        auto making = std::move (queue.front());
        queue.pop_front();
        working = true;
        l.unlock();

        making.summary->makeFrom (*making.reader, [this] { return quitting.load(); });
        making = {};

        l.lock();
        working = false;
        idle.notify_all();
    }
}

} // namespace elsewhere::engine
