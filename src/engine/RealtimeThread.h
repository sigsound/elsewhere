// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

namespace elsewhere::engine
{
/**
    Asks the system to run the calling thread as real-time audio work: woken every period (in
    seconds; a block of audio's worth) and given up to that long to do its work, ahead of
    ordinary threads. Returns whether the system agreed.

    On macOS it's a time-constraint thread, the way audio devices' own threads are; on Windows,
    time-critical priority; elsewhere, round-robin scheduling where the user is allowed it.
*/
bool makeThisThreadRealtime (double periodSeconds) noexcept;

} // namespace elsewhere::engine
