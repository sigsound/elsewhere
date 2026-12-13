// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Transients.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace elsewhere::engine::Transients
{
namespace
{
    constexpr int chunk = 32768;
}

std::vector<double> find (AudioReader& reader, const std::function<bool()>& stop)
{
    std::vector<double> times;
    const auto total = reader.getLengthInSamples();
    const auto rate = reader.getSampleRate();
    const auto numChannels = reader.getNumChannels();

    if (total <= 0 || numChannels <= 0 || rate <= 0.0)
        return times;

    // Each sample's level: the loudest of its channels (a hit on one side is still a hit)
    std::vector<std::vector<float>> buffers ((size_t) numChannels, std::vector<float> ((size_t) chunk));
    std::vector<float*> dest;
    std::vector<int> which;

    for (int c = 0; c < numChannels; ++c)
    {
        dest.push_back (buffers[(size_t) c].data());
        which.push_back (c);
    }

    std::vector<float> level ((size_t) chunk);

    auto read = [&] (int64_t from, int num)
    {
        reader.read (which.data(), dest.data(), numChannels, from, num);

        for (int i = 0; i < num; ++i)
        {
            float v = 0.0f;

            for (int c = 0; c < numChannels; ++c)
                v = std::max (v, std::abs (buffers[(size_t) c][(size_t) i]));

            level[(size_t) i] = v;
        }
    };

    // Its loudest sample
    float peak = 0.0f;

    for (int64_t at = 0; at < total; at += chunk)
    {
        if (stop && stop())
            return times;

        const auto num = (int) std::min ((int64_t) chunk, total - at);
        read (at, num);
        peak = std::max (peak, *std::max_element (level.begin(), level.begin() + num));
    }

    if (peak <= 0.0f)
        return times;

    // A millisecond at a time, the loudest of the last 10 ms against the loudest of the 10 ms
    // before: a hit is where it's at least doubled, above -25 dB of the loudest sample.
    // However slowly a low hit rises (a kick's first quarter cycle takes a few ms), it
    // doubles inside 10 ms; a steady sound, however low, doesn't
    const auto hop = std::max (1, (int) std::lround (rate * 0.001));
    constexpr int window = 10;
    const auto threshold = peak * std::pow (10.0f, -25.0f * 0.05f);
    const auto hold = (int64_t) (rate * 0.05);
    const auto rewind = (int64_t) (rate * 0.0005);

    std::array<float, 2 * window> hopPeaks {};      // the last 20 hops' loudest samples
    int64_t numHops = 0;
    std::vector<float> recent ((size_t) (hop * window), 0.0f);  // the last 10 ms of levels
    int64_t lastHit = -hold - 1;
    float hopPeak = 0.0f;
    int inHop = 0;
    int64_t written = 0;                            // samples into `recent`, in all

    auto loudestOf = [&hopPeaks] (int64_t fromHop, int64_t toHop)  // [from, to), within the last 20
    {
        float v = 0.0f;

        for (auto h = std::max ((int64_t) 0, fromHop); h < toHop; ++h)
            v = std::max (v, hopPeaks[(size_t) (h % (int64_t) hopPeaks.size())]);

        return v;
    };

    for (int64_t at = 0; at < total; at += chunk)
    {
        if (stop && stop())
            return times;

        const auto num = (int) std::min ((int64_t) chunk, total - at);
        read (at, num);

        for (int i = 0; i < num; ++i)
        {
            const auto v = level[(size_t) i];
            recent[(size_t) (written % (int64_t) recent.size())] = v;
            ++written;
            hopPeak = std::max (hopPeak, v);

            if (++inHop < hop)
                continue;

            hopPeaks[(size_t) (numHops % (int64_t) hopPeaks.size())] = hopPeak;
            ++numHops;
            hopPeak = 0.0f;
            inHop = 0;

            const auto k = numHops;                          // hops so far, this one the last
            const auto now = loudestOf (k - window, k);
            const auto before = loudestOf (k - 2 * window, k - window);
            const auto end = at + i + 1;                     // the sample after this hop

            if (now < threshold || now < 2.0f * before || end - lastHit <= hold)
                continue;

            // Where it starts: the first of the last 10 ms over what was there before (a little
            // over: what was before only falls away, so the first louder is the new sound)
            const auto target = std::max (1.1f * before, 0.5f * threshold);
            const auto span = std::min ((int64_t) recent.size(), written);
            auto start = end - span;

            for (int64_t s = end - span; s < end; ++s)
                if (recent[(size_t) (s % (int64_t) recent.size())] > target)
                {
                    start = s;
                    break;
                }

            if (start - lastHit <= hold)
                continue;

            lastHit = start;
            times.push_back ((double) std::max ((int64_t) 0, start - rewind) / rate);
        }
    }

    // Hits too close to the next kept one go
    if (times.size() > 1)
    {
        auto trim = [&times]
        {
            const auto before = times.size();
            auto last = times.back();

            for (auto i = (int) times.size() - 1; --i >= 0;)
            {
                if (last - times[(size_t) i] < 0.1)
                    times.erase (times.begin() + i);
                else
                    last = times[(size_t) i];
            }

            return before != times.size();
        };

        for (int i = 10; --i >= 0;)
            if (! trim())
                break;
    }

    return times;
}

//==============================================================================
Finder::Finder()
    : thread ([this] { run(); })
{
}

Finder::~Finder()
{
    {
        std::lock_guard<std::mutex> l (lock);
        quitting = true;
    }

    wake.notify_all();
    thread.join();
}

std::optional<std::vector<double>> Finder::get (const std::string& key, const std::function<std::shared_ptr<AudioReader>()>& open)
{
    std::unique_lock<std::mutex> l (lock);

    if (auto it = found.find (key); it != found.end())
        return it->second;

    if (working == key || std::any_of (queue.begin(), queue.end(), [&] (auto& q) { return q.first == key; }))
        return std::nullopt;

    l.unlock();
    auto reader = open ? open() : nullptr;
    l.lock();

    if (reader == nullptr)
    {
        found[key] = {};
        return std::vector<double>();
    }

    queue.emplace_back (key, std::move (reader));
    wake.notify_all();
    return std::nullopt;
}

void Finder::waitUntilDone()
{
    std::unique_lock<std::mutex> l (lock);
    done.wait (l, [this] { return queue.empty() && working.empty(); });
}

void Finder::run()
{
    std::unique_lock<std::mutex> l (lock);

    for (;;)
    {
        wake.wait (l, [this] { return quitting || ! queue.empty(); });

        if (quitting)
            return;

        auto [key, reader] = std::move (queue.front());
        queue.pop_front();
        working = key;
        l.unlock();

        auto times = find (*reader, [this] { return quitting.load(); });
        reader.reset();

        l.lock();
        found[key] = std::move (times);
        working.clear();
        done.notify_all();
    }
}

} // namespace elsewhere::engine::Transients
