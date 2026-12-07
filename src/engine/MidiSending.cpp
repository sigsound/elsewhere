// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiSending.h"

namespace elsewhere::engine
{
//==============================================================================
void MidiSentNotes::sent (const uint8_t* data, size_t size)
{
    if (size < 3)
        return;

    const auto kind = data[0] & 0xf0;
    const auto channel = (data[0] & 0x0f) + 1;
    const auto number = data[1] & 0x7f;

    if (kind == 0x90 || kind == 0x80)
    {
        if (kind == 0x90 && data[2] > 0)
            notesOn.set ((size_t) number);
        else
            notesOn.reset ((size_t) number);

        channelsUsed.set ((size_t) channel);
    }
    else if (kind == 0xb0 && number == 64)
    {
        sustain = data[2];
    }
}

std::vector<std::vector<uint8_t>> MidiSentNotes::letGo (bool allControllersOff)
{
    std::vector<std::vector<uint8_t>> out;

    auto controller = [] (int channel, int number, int value)
    {
        return std::vector<uint8_t> { (uint8_t) (0xb0 | (channel - 1)), (uint8_t) number, (uint8_t) value };
    };

    for (int channel = 16; channel >= 1; --channel)
    {
        if (! channelsUsed.test ((size_t) channel))
            continue;

        for (int note = 127; note >= 0; --note)
            if (notesOn.test ((size_t) note))
                out.push_back ({ (uint8_t) (0x80 | (channel - 1)), (uint8_t) note, 0 });

        if (sustain > 0)
        {
            out.push_back (controller (channel, 64, 0));
            out.push_back (controller (channel, 64, sustain));
        }

        out.push_back (controller (channel, 123, 0));

        if (allControllersOff)
            out.push_back (controller (channel, 121, 0));
    }

    channelsUsed.reset();
    notesOn.reset();
    return out;
}

//==============================================================================
void MidiSendQueue::add (const std::vector<MidiMessage>& messages, bool letGoOfEverything)
{
    letGo = letGo || letGoOfEverything;

    // (what's gone out is cleared away now and then, not each time)
    if (next > 0 && next * 2 >= waiting.size())
    {
        waiting.erase (waiting.begin(), waiting.begin() + (std::ptrdiff_t) next);
        next = 0;
    }

    waiting.insert (waiting.end(), messages.begin(), messages.end());
}

void MidiSendQueue::takeDue (double now, Due& due)
{
    due.letGo = letGo;
    due.messages.clear();
    letGo = false;

    while (next < waiting.size())
    {
        auto& m = waiting[next];

        if (m.time > now + 0.25)
        {
            ++next;     // left from before the song jumped
        }
        else if (m.time <= now)
        {
            due.messages.push_back (std::move (m));
            ++next;
        }
        else
        {
            break;
        }
    }

    if (next == waiting.size())
    {
        waiting.clear();
        next = 0;
    }
}

//==============================================================================
void SongClock::update (double songSeconds, double nowMs)
{
    while (busy.test_and_set (std::memory_order_acquire)) {}
    songTime = songSeconds;
    clockMs = nowMs;
    busy.clear (std::memory_order_release);
}

double SongClock::at (double nowMs) const
{
    while (busy.test_and_set (std::memory_order_acquire)) {}
    const auto t = songTime + (nowMs - clockMs) * 0.001;
    busy.clear (std::memory_order_release);
    return t;
}

} // namespace elsewhere::engine
