// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Transients.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine::Transients
{
namespace
{
    /** Follows a signal's level: jumps up at `attack` of the way, falls back at `release`. */
    struct Envelope
    {
        float envelope = 0.0f, attack = 1.0f, release = 0.002f;

        void process (float* data, int num) noexcept
        {
            for (int i = 0; i < num; ++i)
            {
                const auto in = std::abs (data[i]);

                if (envelope < in)
                    envelope += attack * (in - envelope);
                else if (envelope > in)
                    envelope -= release * (envelope - in);

                data[i] = envelope;
            }
        }
    };

    constexpr int chunk = 32768;
}

std::vector<double> find (AudioReader& reader, const std::function<bool()>& stop)
{
    std::vector<double> times;
    const auto total = reader.getLengthInSamples();
    const auto rate = reader.getSampleRate();

    if (total <= 0 || reader.getNumChannels() <= 0)
        return times;

    std::vector<float> buffer ((size_t) chunk);
    float* dest[] = { buffer.data() };
    const int first[] = { 0 };

    auto read = [&] (int64_t from, int num)
    {
        reader.read (first, dest, 1, from, num);
    };

    // Its loudest sample (from silence, so the range always takes in 0)
    float lowest = 0.0f, highest = 0.0f;

    for (int64_t at = 0; at < total; at += chunk)
    {
        if (stop && stop())
            return times;

        const auto num = (int) std::min ((int64_t) chunk, total - at);
        read (at, num);
        const auto [lo, hi] = std::minmax_element (buffer.begin(), buffer.begin() + num);
        lowest = std::min (lowest, *lo);
        highest = std::max (highest, *hi);
    }

    const auto peak = std::max (std::abs (lowest), std::abs (highest));
    const auto scale = peak > 0.0f ? 1.0f / peak : 1.0f;

    // Where its level jumps
    Envelope envelopes[3];
    float lastSample = 0.0f;
    const auto threshold = std::pow (10.0f, -25.0f * 0.05f);
    const auto hold = (int) (rate * 50 * 0.001);
    int countDown = 0;

    for (int64_t at = 0; at < total; at += chunk)
    {
        if (stop && stop())
            return times;

        const auto num = (int) std::min ((int64_t) chunk, total - at);
        read (at, num);
        auto* data = buffer.data();

        for (int i = 0; i < num; ++i)
            data[i] *= scale;

        envelopes[0].process (data, num);
        envelopes[1].process (data, num);

        for (int i = 0; i < num; ++i)
        {
            const auto current = data[i];
            data[i] = current - lastSample;
            lastSample = current;
        }

        envelopes[2].process (data, num);

        for (int i = 0; i < num; ++i)
        {
            if (countDown != 0)
                --countDown;

            if (data[i] > threshold)
            {
                if (countDown == 0)
                {
                    const auto rewound = std::max (0, (int) (i - rate * 0.0005));
                    times.push_back (rate > 0.0 ? (double) (at + rewound) / rate : 0.0);
                }

                countDown = hold;
            }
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
