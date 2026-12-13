// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <string_view>

namespace elsewhere::engine
{
//==============================================================================
/**
    How long the song counts in before recording starts: off, a beat or two, or a bar or
    two. The values are the ones kept in the settings file (under "countInMode"), so a
    setting saved before is read the same.
*/
enum class CountIn
{
    none    = 0,
    oneBar  = 1,
    twoBars = 2,
    twoBeats = 3,
    oneBeat = 4
};

/** The count-ins as the menu lists them, shortest first. */
inline constexpr std::array<CountIn, 5> countIns { CountIn::none, CountIn::oneBeat, CountIn::twoBeats, CountIn::oneBar, CountIn::twoBars };

/** A setting as it's kept, as a count-in: anything not one of them is none. */
constexpr CountIn countInFromSetting (int value) noexcept
{
    return value >= 0 && value <= 4 ? static_cast<CountIn> (value) : CountIn::none;
}

/** How many beats it counts, given the beats in the song's first bar. */
constexpr int countInBeats (CountIn c, int beatsPerBar) noexcept
{
    switch (c)
    {
        case CountIn::oneBar:   return beatsPerBar;
        case CountIn::twoBars:  return beatsPerBar * 2;
        case CountIn::oneBeat:  return 1;
        case CountIn::twoBeats: return 2;
        case CountIn::none:     break;
    }

    return 0;
}

/** Its name, as the transport bar shows it. */
constexpr std::string_view countInName (CountIn c) noexcept
{
    switch (c)
    {
        case CountIn::oneBeat:  return "1 Beat";
        case CountIn::twoBeats: return "2 Beats";
        case CountIn::oneBar:   return "1 Bar";
        case CountIn::twoBars:  return "2 Bars";
        case CountIn::none:     break;
    }

    return "Off";
}
}
