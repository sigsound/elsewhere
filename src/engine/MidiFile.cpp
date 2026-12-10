// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiFile.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace elsewhere::engine::MidiFile
{
namespace
{
    void varLength (std::vector<uint8_t>& out, uint32_t v)
    {
        uint8_t bytes[5];
        int n = 0;

        do
        {
            bytes[n++] = (uint8_t) (v & 0x7f);
            v >>= 7;
        }
        while (v != 0 && n < 5);

        while (--n >= 0)
            out.push_back ((uint8_t) (bytes[n] | (n > 0 ? 0x80 : 0)));
    }

    void bigEndian (std::vector<uint8_t>& out, uint32_t v, int numBytes)
    {
        for (int i = numBytes; --i >= 0;)
            out.push_back ((uint8_t) ((v >> (8 * i)) & 0xff));
    }

    struct TimedBytes
    {
        int64_t tick = 0;
        std::vector<uint8_t> bytes;         ///< as written after the delta time
    };

    /** A track chunk from events in tick order. */
    std::vector<uint8_t> chunk (const std::vector<TimedBytes>& events)
    {
        std::vector<uint8_t> body;
        int64_t last = 0;

        for (auto& e : events)
        {
            varLength (body, (uint32_t) std::max ((int64_t) 0, e.tick - last));
            body.insert (body.end(), e.bytes.begin(), e.bytes.end());
            last = std::max (last, e.tick);
        }

        body.insert (body.end(), { 0x00, 0xff, 0x2f, 0x00 });

        std::vector<uint8_t> out { 'M', 'T', 'r', 'k' };
        bigEndian (out, (uint32_t) body.size(), 4);
        out.insert (out.end(), body.begin(), body.end());
        return out;
    }

    TimedBytes meta (int64_t tick, uint8_t type, const std::vector<uint8_t>& data)
    {
        TimedBytes t { tick, { 0xff, type } };
        varLength (t.bytes, (uint32_t) data.size());
        t.bytes.insert (t.bytes.end(), data.begin(), data.end());
        return t;
    }

    TimedBytes text (int64_t tick, uint8_t type, const std::string& s)
    {
        return meta (tick, type, std::vector<uint8_t> (s.begin(), s.end()));
    }

    /** How many bytes a channel message of this status takes, or 0 for none. */
    size_t channelMessageSize (uint8_t status)
    {
        switch (status & 0xf0)
        {
            case 0x80: case 0x90: case 0xa0: case 0xb0: case 0xe0:  return 3;
            case 0xc0: case 0xd0:                                    return 2;
            default:                                                 return 0;
        }
    }

    bool inTime (double t, double start, double end)    { return t >= start && t < end; }
}

int countNotes (const std::vector<Part>& parts, double start, double end)
{
    int n = 0;

    for (auto& p : parts)
        for (auto& e : p.events)
            n += inTime (e.seconds, start, end) && e.bytes.size() >= 3 && (e.bytes[0] & 0xf0) == 0x90 && e.bytes[2] > 0 ? 1 : 0;

    return n;
}

std::vector<uint8_t> write (const std::vector<Part>& parts, const TempoMap& tempo, double start, double end, const std::string& title)
{
    const auto qnAtStart = tempo.toQuarterNotes (start);
    const auto endTick = (int64_t) std::llround ((tempo.toQuarterNotes (end) - qnAtStart) * ticksPerQuarterNote);

    auto tickOf = [&] (double seconds)
    {
        return std::clamp ((int64_t) std::llround ((tempo.toQuarterNotes (seconds) - qnAtStart) * ticksPerQuarterNote), (int64_t) 0, endTick);
    };

    std::vector<std::vector<uint8_t>> chunks;

    // The song: its title, time signatures and tempos
    {
        std::vector<TimedBytes> events;
        events.push_back (text (0, 0x03, title));

        auto timeSig = [&] (int64_t tick, int numerator, int denominator)
        {
            uint8_t power = 0;

            while ((1 << power) < denominator && power < 7)
                ++power;

            events.push_back (meta (tick, 0x58, { (uint8_t) numerator, power, 24, 8 }));
        };

        const auto atStart = tempo.timeSignatureAt (start);
        timeSig (0, atStart.numerator, atStart.denominator);

        for (auto& change : tempo.timeSigs())
            if (auto seconds = tempo.toSeconds (change.beat); seconds > start && seconds < end)
                timeSig (tickOf (seconds), change.numerator, change.denominator);

        // Each stretch of steady tempo: microseconds a quarter note
        uint32_t lastTempo = 0;

        auto tempoAt = [&] (int64_t tick, double seconds)
        {
            const auto& all = tempo.sections();

            if (all.empty())
                return;

            size_t i = 0;

            while (i + 1 < all.size() && all[i + 1].startSeconds <= seconds)
                ++i;

            const auto& s = all[i];
            const auto quarterNotesPerSecond = 4.0 * s.beatsPerSecond / s.denominator;
            const auto micros = (uint32_t) std::clamp (std::llround (1.0e6 / quarterNotesPerSecond), 1LL, 0xffffffLL);

            if (micros != lastTempo)
                events.push_back (meta (tick, 0x51, { (uint8_t) (micros >> 16), (uint8_t) (micros >> 8), (uint8_t) micros }));

            lastTempo = micros;
        };

        tempoAt (0, start);

        for (auto& s : tempo.sections())
            if (s.startSeconds > start && s.startSeconds < end)
                tempoAt (tickOf (s.startSeconds), s.startSeconds);

        std::stable_sort (events.begin(), events.end(), [] (auto& a, auto& b) { return a.tick < b.tick; });
        chunks.push_back (chunk (events));
    }

    for (auto& part : parts)
    {
        std::vector<TimedBytes> events;
        std::set<std::pair<int, int>> held;     // channel, note

        for (auto& e : part.events)
        {
            if (e.bytes.empty() || ! inTime (e.seconds, start, end))
                continue;

            const auto status = e.bytes[0];
            const auto tick = tickOf (e.seconds);

            if (status == 0xf0)
            {
                TimedBytes t { tick, { 0xf0 } };
                varLength (t.bytes, (uint32_t) e.bytes.size() - 1);
                t.bytes.insert (t.bytes.end(), e.bytes.begin() + 1, e.bytes.end());
                events.push_back (std::move (t));
                continue;
            }

            const auto size = channelMessageSize (status);

            if (size == 0 || e.bytes.size() < size)
                continue;

            const int channel = status & 0x0f, type = status & 0xf0;

            if (type == 0x90 && e.bytes[2] > 0)
                held.insert ({ channel, e.bytes[1] });
            else if (type == 0x80 || type == 0x90)
                held.erase ({ channel, e.bytes[1] });

            events.push_back ({ tick, std::vector<uint8_t> (e.bytes.begin(), e.bytes.begin() + (long) size) });
        }

        if (events.empty())
            continue;

        for (auto [channel, note] : held)
            events.push_back ({ endTick, { (uint8_t) (0x80 | channel), (uint8_t) note, 0 } });

        std::stable_sort (events.begin(), events.end(), [] (auto& a, auto& b) { return a.tick < b.tick; });
        events.insert (events.begin(), text (0, 0x03, part.name));
        chunks.push_back (chunk (events));
    }

    std::vector<uint8_t> out { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1 };
    bigEndian (out, (uint32_t) chunks.size(), 2);
    bigEndian (out, (uint32_t) ticksPerQuarterNote, 2);

    for (auto& c : chunks)
        out.insert (out.end(), c.begin(), c.end());

    return out;
}
}
