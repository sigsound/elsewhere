// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiRecorder.h"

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

} // namespace elsewhere::engine
