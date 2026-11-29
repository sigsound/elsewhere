// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace elsewhere
{
//==============================================================================
/**
    Tells a note someone is playing from one played back. Every MIDI message a device gets
    carries the ID of what sent it, and the app lists here the IDs of the MIDI inputs (keyboards,
    the phone) as it finds them. A device can then ask, on the audio thread, whether a note came
    from a person. Haze uses it to wear in only when it's played, never from a clip or a render.
*/
namespace LiveMidi
{
    inline std::array<std::atomic<std::uint32_t>, 64>& sources()
    {
        static std::array<std::atomic<std::uint32_t>, 64> ids {};
        return ids;
    }

    /** True if `source` is a MIDI input someone plays. Any thread. */
    inline bool isLive (std::uint32_t source) noexcept
    {
        if (source == 0)
            return false;

        for (auto& id : sources())
        {
            const auto v = id.load (std::memory_order_acquire);
            if (v == source) return true;
            if (v == 0) return false;
        }

        return false;
    }

    /** Lists a MIDI input someone plays (again is fine). Message thread. */
    inline void add (std::uint32_t source) noexcept
    {
        if (source == 0 || isLive (source))
            return;

        for (auto& id : sources())
        {
            std::uint32_t empty = 0;
            if (id.compare_exchange_strong (empty, source, std::memory_order_acq_rel))
                return;
        }
    }
}

} // namespace elsewhere
