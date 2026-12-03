// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostTime.h"

#if defined (__APPLE__)
 #include <mach/mach_time.h>
#elif defined (_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <time.h>
#endif

namespace elsewhere::io::HostTime
{
#if defined (__APPLE__)
static const mach_timebase_info_data_t& timebase() noexcept
{
    static const mach_timebase_info_data_t tb = [] { mach_timebase_info_data_t t {}; mach_timebase_info (&t); return t; }();
    return tb;
}

std::uint64_t ticksToNanos (std::uint64_t ticks) noexcept
{
    const auto& tb = timebase();
    if (tb.numer == tb.denom) return ticks;
    return (std::uint64_t) ((long double) ticks * tb.numer / tb.denom);
}

std::uint64_t nanosToTicks (std::uint64_t ns) noexcept
{
    const auto& tb = timebase();
    if (tb.numer == tb.denom) return ns;
    return (std::uint64_t) ((long double) ns * tb.denom / tb.numer);
}

std::uint64_t now() noexcept     { return ticksToNanos (mach_absolute_time()); }

#elif defined (_WIN32)
static std::uint64_t frequency() noexcept
{
    static const std::uint64_t f = [] { LARGE_INTEGER li {}; QueryPerformanceFrequency (&li); return (std::uint64_t) li.QuadPart; }();
    return f;
}

std::uint64_t ticksToNanos (std::uint64_t ticks) noexcept
{
    const auto f = frequency();
    return (ticks / f) * 1000000000ull + (ticks % f) * 1000000000ull / f;
}

std::uint64_t nanosToTicks (std::uint64_t ns) noexcept
{
    const auto f = frequency();
    return (ns / 1000000000ull) * f + (ns % 1000000000ull) * f / 1000000000ull;
}

std::uint64_t now() noexcept
{
    LARGE_INTEGER li {};
    QueryPerformanceCounter (&li);
    return ticksToNanos ((std::uint64_t) li.QuadPart);
}

#else
std::uint64_t ticksToNanos (std::uint64_t ticks) noexcept   { return ticks; }
std::uint64_t nanosToTicks (std::uint64_t ns) noexcept      { return ns; }

std::uint64_t now() noexcept
{
    timespec ts {};
    clock_gettime (CLOCK_MONOTONIC, &ts);
    return (std::uint64_t) ts.tv_sec * 1000000000ull + (std::uint64_t) ts.tv_nsec;
}
#endif
} // namespace elsewhere::io::HostTime
