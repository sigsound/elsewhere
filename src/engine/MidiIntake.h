// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "MidiRecorder.h"

#include <bitset>
#include <cstdint>
#include <mutex>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    How a MIDI input takes in what's played on it, before it goes anywhere.

    An input on the computer first has its notes tidied (sort()): a note played again while
    it's held is let go of first, a note let go of that wasn't held is ignored, and a note let
    go of sooner than the input's shortest length waits until it's been held that long (it
    comes back through sort() then, from dueBy()). Every input then filters what's left and
    stamps it with when it came in (accept()).

    Threads: sort() and dueBy() on any thread (they take turns); accept() anywhere.
*/
class MidiIntake
{
public:
    /** What an input lets through, as set for it. */
    struct Settings
    {
        std::bitset<16> disallowedChannels;     ///< channel 1 is bit 0
        int noteStart = 0, noteEnd = 128;       ///< notes played outside these are dropped
        bool fullVelocity = false;              ///< every note played at full velocity
        double minimumLengthMs = 0.0;           ///< notes shorter than this are held on until it
    };

    /** Sorts a message as it came in from an input on the computer, at nowMs on the
        computer's high-resolution clock: what goes on from it now (none, one or two messages,
        in order) is added to out. */
    void sort (const MidiMessage&, double nowMs, const Settings&, std::vector<MidiMessage>& out);

    /** The notes let go of that have waited long enough by nowMs, in the order they came,
        each to go through sort() again (stamped with when it's sent). Stops at the first that
        hasn't. */
    std::vector<MidiMessage> dueBy (double nowMs);

    /** Whether any are waiting. */
    bool anyWaiting() const;

    /** Filters a message and stamps it: false if it's dropped. A message with no time, or any
        message if the driver's times aren't used, is stamped nowSecs; then moved by
        adjustSecs. */
    static bool accept (MidiMessage&, double nowSecs, double adjustSecs, bool useDriverTimes, const Settings&);

private:
    mutable std::mutex lock;
    std::bitset<16 * 128> held;
    std::vector<double> lastNoteOns;     ///< (sized when there's a shortest length)

    struct Waiting { double when; MidiMessage message; };
    std::vector<Waiting> waiting;
};

} // namespace elsewhere::engine
