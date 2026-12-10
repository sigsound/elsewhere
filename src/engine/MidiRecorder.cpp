// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiRecorder.h"
#include "TempoMap.h"

#include <algorithm>
#include <cmath>

#include <iterator>
#include <utility>

namespace elsewhere::engine
{
MidiTake::MidiTake()
{
    messages.reserve (4096);
}

void MidiTake::add (MidiMessage m)
{
    const std::scoped_lock sl (lock);
    messages.push_back (std::move (m));
}

std::vector<MidiMessage> MidiTake::take()
{
    const std::scoped_lock sl (lock);
    return std::exchange (messages, {});
}

size_t MidiTake::size() const
{
    const std::scoped_lock sl (lock);
    return messages.size();
}

//==============================================================================
void MidiHistory::add (MidiMessage m, double cutoff)
{
    const std::unique_lock sl (lock, std::try_to_lock);

    if (! sl.owns_lock())
        return;

    if (m.time > cutoff)
        messages.push_back (std::move (m));

    while (! messages.empty() && messages.front().time < cutoff)
        messages.pop_front();
}

std::vector<MidiMessage> MidiHistory::take()
{
    const std::scoped_lock sl (lock);
    std::vector<MidiMessage> all (std::make_move_iterator (messages.begin()), std::make_move_iterator (messages.end()));
    messages.clear();
    return all;
}

size_t MidiHistory::size() const
{
    const std::scoped_lock sl (lock);
    return messages.size();
}

//==============================================================================
namespace
{
    bool isNoteOn (const MidiMessage& m) noexcept
    {
        return m.bytes.size() >= 3 && (m.bytes[0] & 0xf0) == 0x90 && m.bytes[2] > 0;
    }

    bool isNoteOff (const MidiMessage& m) noexcept
    {
        return m.bytes.size() >= 3 && ((m.bytes[0] & 0xf0) == 0x80 || ((m.bytes[0] & 0xf0) == 0x90 && m.bytes[2] == 0));
    }

    bool sameNote (const MidiMessage& a, const MidiMessage& b) noexcept
    {
        return (a.bytes[0] & 0x0f) == (b.bytes[0] & 0x0f) && a.bytes[1] == b.bytes[1];
    }
}

void quantiseRecorded (std::vector<MidiMessage>& events, const TempoMap& tempo, double startSeconds, const RecordQuantise& q)
{
    if (! (q.fraction > 0.0) || ! (q.proportion > 0.0f))
        return;

    std::stable_sort (events.begin(), events.end(), [] (auto& a, auto& b) { return a.time < b.time; });

    auto toward = [&q] (double beat, double grid) { return q.proportion >= 1.0f ? grid : beat + q.proportion * (grid - beat); };
    auto nearest = [&] (double beat) { return toward (beat, q.fraction * std::floor (beat / q.fraction + 0.5)); };
    auto up = [&] (double beat) { return toward (beat, q.fraction * std::ceil (beat / q.fraction - 1.0e-9)); };
    auto beatOf = [&] (double t) { return tempo.toBeats (startSeconds + t); };
    auto timeOf = [&] (double beat) { return tempo.toSeconds (beat) - startSeconds; };

    std::vector<double> times;
    std::vector<bool> ended (events.size(), false);
    times.reserve (events.size());

    for (auto& e : events)
        times.push_back (e.time);

    for (size_t i = 0; i < events.size(); ++i)
    {
        if (! isNoteOn (events[i]))
            continue;

        const auto onBeat = nearest (beatOf (events[i].time));
        times[i] = timeOf (onBeat);

        for (size_t j = i + 1; j < events.size(); ++j)
        {
            if (ended[j] || ! isNoteOff (events[j]) || ! sameNote (events[i], events[j]))
                continue;

            ended[j] = true;

            if (q.noteEnds)
            {
                auto offBeat = up (beatOf (events[j].time));

                if (offBeat <= onBeat)
                    offBeat = up (onBeat + q.fraction * 1.0e-3);

                times[j] = timeOf (offBeat);
            }
            else
            {
                times[j] = times[i] + (events[j].time - events[i].time);
            }

            break;
        }
    }

    for (size_t i = 0; i < events.size(); ++i)
        if (q.noteEnds && ! ended[i] && isNoteOff (events[i]))
            times[i] = timeOf (up (beatOf (events[i].time)));

    for (size_t i = 0; i < events.size(); ++i)
        events[i].time = times[i];

    std::stable_sort (events.begin(), events.end(), [] (auto& a, auto& b) { return a.time < b.time; });
}

} // namespace elsewhere::engine
