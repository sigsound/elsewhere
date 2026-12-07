// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiIntake.h"

#include <algorithm>

namespace elsewhere::engine
{
namespace
{
    uint8_t byte (const MidiMessage& m, size_t i)       { return i < m.bytes.size() ? m.bytes[i] : 0; }
    int status (const MidiMessage& m)                   { return byte (m, 0) & 0xf0; }

    /** 1 to 16 for a channel message, 0 for anything else. */
    int channelOf (const MidiMessage& m)
    {
        return ! m.bytes.empty() && (m.bytes[0] & 0xf0) != 0xf0 ? (m.bytes[0] & 0x0f) + 1 : 0;
    }

    bool isNoteOn (const MidiMessage& m)        { return status (m) == 0x90 && byte (m, 2) != 0; }
    bool isNoteOff (const MidiMessage& m)       { return status (m) == 0x80 || (status (m) == 0x90 && byte (m, 2) == 0); }
    int noteOf (const MidiMessage& m)           { return byte (m, 1); }

    size_t heldIndex (const MidiMessage& m)     { return (size_t) ((channelOf (m) - 1) * 128 + (noteOf (m) & 0x7f)); }
}

void MidiIntake::sort (const MidiMessage& m, double nowMs, const Settings& settings, std::vector<MidiMessage>& out)
{
    const std::lock_guard<std::mutex> sl (lock);

    if (settings.minimumLengthMs > 0)
    {
        if (lastNoteOns.empty())
            lastNoteOns.assign (128 * 16, 0.0);

        // (where each note's time is kept: by channel and note added together, so notes on
        // different channels can share one, as the input has always done)
        if (isNoteOn (m))
        {
            lastNoteOns[(size_t) ((channelOf (m) - 1) + noteOf (m))] = nowMs;

            // A note let go of and waiting, played again, isn't let go of after all
            waiting.erase (std::remove_if (waiting.begin(), waiting.end(), [&] (const Waiting& w)
            {
                return channelOf (w.message) == channelOf (m) && noteOf (w.message) == noteOf (m);
            }), waiting.end());
        }
        else if (isNoteOff (m))
        {
            const auto since = nowMs - lastNoteOns[(size_t) ((channelOf (m) - 1) + noteOf (m))];

            if (since < settings.minimumLengthMs)
            {
                waiting.push_back ({ nowMs + (settings.minimumLengthMs - since), m });
                return;
            }
        }
    }
    else
    {
        // No shortest length (any more): nothing's held on
        lastNoteOns.clear();
        waiting.clear();
    }

    if (isNoteOn (m))
    {
        if (held[heldIndex (m)])
        {
            // Played again while held: let go of it first
            MidiMessage off;
            off.bytes = { (uint8_t) (0x80 | (channelOf (m) - 1)), (uint8_t) noteOf (m), 0 };
            out.push_back (std::move (off));
        }

        held[heldIndex (m)] = true;
        out.push_back (m);
    }
    else if (isNoteOff (m))
    {
        // Only a note that was held
        if (held[heldIndex (m)])
        {
            held[heldIndex (m)] = false;
            out.push_back (m);
        }
    }
    else
    {
        out.push_back (m);
    }
}

std::vector<MidiMessage> MidiIntake::dueBy (double nowMs)
{
    const std::lock_guard<std::mutex> sl (lock);
    size_t due = 0;

    while (due < waiting.size() && waiting[due].when <= nowMs)
        ++due;

    std::vector<MidiMessage> list;

    for (size_t i = 0; i < due; ++i)
        list.push_back (std::move (waiting[i].message));

    waiting.erase (waiting.begin(), waiting.begin() + (ptrdiff_t) due);
    return list;
}

bool MidiIntake::anyWaiting() const
{
    const std::lock_guard<std::mutex> sl (lock);
    return ! waiting.empty();
}

bool MidiIntake::accept (MidiMessage& m, double nowSecs, double adjustSecs, bool useDriverTimes, const Settings& settings)
{
    if (byte (m, 0) == 0xfe)    // active sensing
        return false;

    if (const auto channel = channelOf (m); channel > 0 && settings.disallowedChannels[(size_t) (channel - 1)])
        return false;

    if (status (m) == 0x90 || status (m) == 0x80)
        if (noteOf (m) < settings.noteStart || noteOf (m) >= settings.noteEnd)
            return false;

    if (m.time == 0 || ! useDriverTimes)
        m.time = nowSecs;

    m.time += adjustSecs;

    if (settings.fullVelocity && isNoteOn (m))
        m.bytes[2] = 127;

    return true;
}

} // namespace elsewhere::engine
