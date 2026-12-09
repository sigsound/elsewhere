// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../host/HostFormat.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace elsewhere::engine::hosted
{
//==============================================================================
/**
    A hosted plug-in as a project keeps it, in plain C++: which plug-in it is, how it's found
    again in the plug-in list, its controls' ids and names, and its saved state and changed
    values, all in the form Elsewhere's projects have always had them (written by Tracktion until
    now), so every project opens with the same plug-ins, the same settings and its automation
    on the same controls.

    The project's PLUGIN element (type "vst") has these attributes:
    - `name`, `manufacturer`, `filename` (the plug-in's file, or an Audio Unit's id), and
      `uniqueId` and `uid` (hex: the plug-in's id and its older id);
    - `state`: what the plug-in saved, encoded by `toBase64`;
    - `parameters`: the values set on controls that automation or modulators are moving away
      from (`encodeChanged`), also encoded by `toBase64`;
    - `programNum`, `layout`, `dry` and `wet`, and the controls' automation keyed by `Control::id`.
*/

//==============================================================================
// The encodings project files use

/** Bytes as text the way projects keep them: the byte count, a dot, then six bits a character
    from ".A–Za–z0–9+", lowest bits first. Not RFC 4648 base64. */
std::string toBase64 (const void* data, size_t size);
inline std::string toBase64 (const std::vector<uint8_t>& b)     { return toBase64 (b.data(), b.size()); }

/** Reads `toBase64`'s text back. False if there's no dot (no byte count) to go by; characters
    that aren't part of the encoding are passed over. */
bool fromBase64 (std::string_view text, std::vector<uint8_t>& bytes);

/** The hash projects use for a plug-in's file in its identifier: 31 × the hash so far plus each
    character (as a Unicode code point), in 32 bits. */
int32_t stringHash (std::string_view utf8);

/** A 32-bit value in lower-case hex without leading zeros ("0" for 0), as ids are written. */
std::string toHex (int32_t);

/** Reads hex as ids are read back: every hex digit counts, anything else is passed over, and the
    lowest 32 bits are kept. */
int32_t fromHex (std::string_view);

//==============================================================================
/** Which plug-in a project's device is: what its PLUGIN element names. */
struct SavedPlugin
{
    std::string name, manufacturer;
    std::string identifier;             ///< the `filename` attribute: the plug-in's file, or an Audio Unit's id
    int32_t uniqueId = 0, deprecatedUid = 0;

    /** What a new device's PLUGIN element names, for a plug-in in the list. */
    static SavedPlugin of (const host::Description&);
};

/** Finds the plug-in a project's device names among those in the plug-in list, trying in turn:
    its file and either id (as the identifier string projects use); its id and file; its older id;
    its file; its name in the format its file says (also with " (64 bit)" or " (64-bit)" after
    it); its name in any format; and last, a file named after it. The first found in the list's
    order is the one, as projects have always found them. Returns its index, or nothing if none
    is a match (the plug-in is missing). */
std::optional<size_t> findMatching (const SavedPlugin&, const std::vector<host::Description>& known);

//==============================================================================
/** One of a hosted plug-in's controls that automation and modulators can move, after the dry
    and wet levels (ids "dry level" and "wet level"), which every hosted device has first. */
struct Control
{
    size_t index = 0;           ///< the plug-in's parameter it moves
    std::string id;             ///< what automation and the changed values are keyed by: the index, as text
    std::string name;           ///< as shown: the plug-in's name for it, numbered if the name is used already
};

/** A plug-in's controls, in its parameters' order: those it lets automation move, each named by
    the plug-in, with " (2)", " (3)"… after the second and later uses of a name, and "Unnamed 7"
    (the parameter's number) for one with no name. */
std::vector<Control> controlsOf (const std::vector<host::Param>&);

/** The controls whose values were set while automation or modulators move them away, as the
    `parameters` attribute keeps them: each id (UTF-8, then a zero byte) and value (a 32-bit
    little-endian float). */
std::vector<uint8_t> encodeChanged (const std::vector<std::pair<std::string, float>>&);

/** Reads `encodeChanged`'s bytes back. A value cut short at the end reads as 0. */
std::vector<std::pair<std::string, float>> decodeChanged (const uint8_t*, size_t);
inline std::vector<std::pair<std::string, float>> decodeChanged (const std::vector<uint8_t>& b)    { return decodeChanged (b.data(), b.size()); }

} // namespace elsewhere::engine::hosted
