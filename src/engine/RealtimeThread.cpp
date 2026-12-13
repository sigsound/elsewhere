// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RealtimeThread.h"

#include <algorithm>
#include <cstdint>
#include <thread>

#if defined (__APPLE__)
 #include <mach/mach.h>
 #include <mach/mach_time.h>
 #include <mach/thread_policy.h>
 #include <pthread.h>
 #include <sys/sysctl.h>
#elif defined (_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <pthread.h>
 #include <sched.h>
#endif

namespace elsewhere::engine
{
bool makeThisThreadRealtime (double periodSeconds) noexcept
{
    if (! (periodSeconds > 0.0))
        return false;

   #if defined (__APPLE__)
    mach_timebase_info_data_t timebase;
    mach_timebase_info (&timebase);

    auto ticks = [&timebase] (double seconds)
    {
        return (uint32_t) (seconds * 1.0e9 * (double) timebase.denom / (double) timebase.numer);
    };

    // The whole period to do the work in, as an audio device's own thread gets; the system
    // won't take more than 50 ms of work at a time
    thread_time_constraint_policy_data_t policy;
    policy.period = ticks (periodSeconds);
    policy.computation = ticks (std::min (periodSeconds, 0.05));
    policy.constraint = ticks (periodSeconds);
    policy.preemptible = true;

    return thread_policy_set (pthread_mach_thread_np (pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                              (thread_policy_t) &policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS;
   #elif defined (_WIN32)
    return SetThreadPriority (GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL) != 0;
   #else
    sched_param param {};
    param.sched_priority = sched_get_priority_max (SCHED_RR);
    return pthread_setschedparam (pthread_self(), SCHED_RR, &param) == 0;
   #endif
}

int numFastThreads() noexcept
{
    const auto all = (int) std::max (1u, std::thread::hardware_concurrency());

   #if defined (__APPLE__)
    int fast = 0;
    size_t size = sizeof (fast);

    if (sysctlbyname ("hw.perflevel0.logicalcpu", &fast, &size, nullptr, 0) == 0 && fast > 0)
        return std::min (fast, all);
   #endif

    return all;
}

} // namespace elsewhere::engine
