// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

namespace elsewhere::io
{
//==============================================================================
/**
    The clock audio and MIDI times are measured on: nanoseconds on the system's monotonic
    high-resolution clock (mach_absolute_time on a Mac, the performance counter on Windows).
    It's the clock the operating system stamps MIDI and audio buffers with, so times from the
    two can be compared directly. Its zero is arbitrary (usually boot): compare times, don't
    read them as dates.
*/
namespace HostTime
{
    /** Now, in nanoseconds. Any thread, real-time safe. */
    std::uint64_t now() noexcept;

    /** The platform's native host ticks (MIDITimeStamp and AudioTimeStamp::mHostTime on a Mac,
        performance-counter ticks on Windows) to nanoseconds, and back. */
    std::uint64_t ticksToNanos (std::uint64_t ticks) noexcept;
    std::uint64_t nanosToTicks (std::uint64_t nanos) noexcept;
}

} // namespace elsewhere::io
