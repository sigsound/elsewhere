// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Processor.h"

#include <algorithm>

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

void MidiBuffer::sortByTime()
{
    std::stable_sort (events.begin(), events.end(), [this] (const Event& a, const Event& b)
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
