// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Processor.h"
#include "StableSort.h"

#include <algorithm>
#include <cstring>

namespace elsewhere::engine
{
//==============================================================================
MidiBuffer::MidiBuffer()
{
    events.reserve (1024);
    bytes.reserve (16384);
}

MidiBuffer::Message MidiBuffer::operator[] (size_t i) const noexcept
{
    auto& e = events[i];
    return { bytes.data() + e.offset, e.size, e.time, e.source };
}

void MidiBuffer::add (const uint8_t* data, size_t size, double time, uint32_t source)
{
    const auto offset = bytes.size();
    bytes.insert (bytes.end(), data, data + size);
    events.push_back ({ time, source, (uint32_t) offset, (uint32_t) size });
    ++changeCount;
}

void MidiBuffer::clear() noexcept
{
    events.clear();
    bytes.clear();
    allNotesOff = false;
    ++changeCount;
}

void MidiBuffer::swapWith (MidiBuffer& other) noexcept
{
    events.swap (other.events);
    bytes.swap (other.bytes);
    std::swap (allNotesOff, other.allNotesOff);
    ++changeCount;
    ++other.changeCount;
}

void MidiBuffer::multiplyVelocities (float factor) noexcept
{
    for (auto& e : events)
    {
        auto* data = bytes.data() + e.offset;
        const auto status = e.size > 0 ? (data[0] & 0xf0) : 0;

        if ((status == 0x90 || status == 0x80) && e.size > 2)
        {
            // Rounded the way JUCE has always rounded velocities: to nearest, halves to even
            double rounded = (double) (factor * (float) data[2]) + 6755399441055744.0;
            int64_t bits;
            std::memcpy (&bits, &rounded, sizeof (bits));
            data[2] = (uint8_t) std::clamp ((int) (int32_t) bits, 0, 127);
        }
    }

    ++changeCount;
}

static bool goesBefore (const MidiBuffer::Message& a, const MidiBuffer::Message& b) noexcept
{
    if (a.time == b.time)
        return a.isNoteOff() && b.isNoteOn();

    return a.time < b.time;
}

void MidiBuffer::mergeFrom (const MidiBuffer& other, double timeOffset)
{
    if (other.events.empty())
        return;

    const auto firstNew = events.size();

    for (auto& e : other.events)
    {
        const auto offset = bytes.size();
        bytes.insert (bytes.end(), other.bytes.begin() + e.offset, other.bytes.begin() + e.offset + e.size);
        events.push_back ({ e.time + timeOffset, e.source, (uint32_t) offset, e.size });
    }

    // Insertion of each new message into its place (in place, and stable)
    for (auto i = firstNew; i < events.size(); ++i)
    {
        const auto e = events[i];
        const Message m { bytes.data() + e.offset, e.size, e.time, e.source };
        auto j = i;

        while (j > 0)
        {
            const auto& p = events[j - 1];

            if (! goesBefore (m, { bytes.data() + p.offset, p.size, p.time, p.source }))
                break;

            events[j] = events[j - 1];
            --j;
        }

        events[j] = e;
    }

    ++changeCount;
}

void MidiBuffer::sortForMixing()
{
    std::sort (events.begin(), events.end(), [this] (const Event& a, const Event& b)
    {
        if (a.time < b.time) return true;
        if (b.time < a.time) return false;

        const Message ma { bytes.data() + a.offset, a.size, a.time, a.source };
        const Message mb { bytes.data() + b.offset, b.size, b.time, b.source };
        return ma.isNoteOff() && ! mb.isNoteOff();
    });

    ++changeCount;
}

void MidiBuffer::append (const MidiBuffer& other, double timeOffset)
{
    allNotesOff = allNotesOff || other.allNotesOff;

    if (other.events.empty())
        return;

    for (auto& e : other.events)
    {
        const auto offset = bytes.size();
        bytes.insert (bytes.end(), other.bytes.begin() + e.offset, other.bytes.begin() + e.offset + e.size);
        events.push_back ({ timeOffset != 0.0 ? e.time + timeOffset : e.time, e.source, (uint32_t) offset, e.size });
    }

    ++changeCount;
}

void MidiBuffer::reserve (size_t numEvents, size_t numBytes)
{
    events.reserve (numEvents);
    bytes.reserve (numBytes);
}

void MidiBuffer::sortByTime()
{
    sorting::stable_sort (events.begin(), events.end(), [this] (const Event& a, const Event& b)
    {
        if (a.time == b.time)
        {
            const Message ma { bytes.data() + a.offset, a.size, a.time, a.source };
            const Message mb { bytes.data() + b.offset, b.size, b.time, b.source };

            if (ma.isNoteOff() && mb.isNoteOn()) return true;
            if (ma.isNoteOn() && mb.isNoteOff()) return false;
        }

        return a.time < b.time;
    });

    ++changeCount;
}

//==============================================================================
Parameter::Parameter (std::string i, std::string n, float d, Range r, std::function<std::string (float)> t)
    : id (std::move (i)), name (std::move (n)), defaultValue (d), range (r), textFunction (std::move (t)), value (d)
{
}

std::string Parameter::toText (float v) const
{
    return textFunction ? textFunction (v) : std::to_string (v);
}

} // namespace elsewhere::engine
