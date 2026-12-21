// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <string>
#include <string_view>

namespace elsewhere::engine
{
class Node;

/**
    Reading the numbers and switches a song keeps as text, the way projects have always been
    read: leading space is skipped and reading stops at the first character that can't be
    part of the value, so "4.0" is the whole number 4 and "" is 0. A song that has always
    opened with a value keeps opening with exactly that value.
*/
namespace Values
{
    /** A decimal number. "nan" and "inf" are allowed; anything unreadable is 0. Only the
        first 18 significant digits count. */
    double toDouble (std::string_view);

    /** A whole number: an optional minus sign and digits. */
    int toInt (std::string_view);

    /** True for a non-zero whole number, "true" or "yes" (in any case). */
    bool toBool (std::string_view);

    /** A node's property as a number, or `otherwise` if the node doesn't have it. */
    double getDouble (const Node&, std::string_view name, double otherwise);
    int getInt (const Node&, std::string_view name, int otherwise);
    bool getBool (const Node&, std::string_view name, bool otherwise);

    /** A node's id (or another property holding one, a track's or a device's) as the whole
        64-bit number it is: a shared project's ids are past what an int holds. 0 if the node
        doesn't have it. */
    uint64_t getId (const Node&, std::string_view name = "id");

    /** A decimal number as text, the way projects have always written them: whole numbers
        with ".0" ("3.0"), others with as many digits as it takes and no trailing zeros
        ("0.25", "1.0000000000000002"), and very large or small ones with an exponent ("1.5e7",
        "2.0e-6"). Up to 16 or 17 significant digits, so a number read back is the same or
        within a hair of it, as it always has been. */
    std::string fromDouble (double);
}

} // namespace elsewhere::engine
