// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SongEdits.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace elsewhere::engine::midi
{
//==============================================================================
/*
    Hardware controls mapped to parameters ("MIDI learn"): a knob, fader or pedal on a MIDI
    controller moves a parameter it's been mapped to.

    A control is known by a number: 0x10000 plus the controller number for a control change,
    0x20000 plus the parameter number for an NRPN, 0x30000 plus it for an RPN, and 0x40000 for
    channel pressure; and by the channel (1 to 16) it came on.
*/

/** A control moved: which, on which channel, and to where (0 to 1). */
struct ControlMove
{
    int control = 0;
    int channel = 1;
    float value = 0.0f;
};

/** Reads controls from a port's messages, one port each (it remembers the parameter numbers
    an NRPN or RPN chose). Only the data entry's coarse value is used: the fine one isn't
    always sent, so it isn't waited for. */
class ControlParser
{
public:
    /** The control a message moved, if it moved one. */
    std::optional<ControlMove> read (const std::uint8_t* data, std::size_t size) noexcept;

private:
    int rpnCoarse = 0, rpnFine = 0, nrpnCoarse = 0, nrpnFine = 0;
    bool wasNrpn = false;
};

//==============================================================================
/*
    Mappings are kept in the song: EDIT's CONTROLLERMAPPINGS, a MAP each with the control
    ("id"), its channel ("channel", 1 if it isn't there), the parameter's full name ("param"),
    the id of what the parameter belongs to ("pluginID"; a song from before it was kept has
    none, and is matched by name alone) and the parameter's own id ("controlId"; a song from
    before it was kept has none, and is matched by name and what it belongs to).
*/
struct Mapping
{
    int control = 0;
    int channel = 1;
    std::string parameter;      ///< its full name, as "Device >> Parameter"
    std::string ownerId;        ///< what it belongs to (a device), or empty
    std::string controlId;      ///< its own id on what it belongs to, or empty
};

/** A song's mappings, in order (any without a control left out). */
std::vector<Mapping> mappingsOf (const Node& edit);

/** Whether a mapping is for a parameter: by what it belongs to and its own id, where the
    mapping keeps them both; otherwise by its full name and what it belongs to. The master
    volume and pan are matched by name alone, as they always have been. */
bool isFor (const Mapping&, std::string_view parameterName, std::string_view ownerId, std::string_view controlId = {});

namespace edits
{
    /** Maps a control to a parameter: a parameter that's mapped already is moved to the new
        control, any other gets a mapping on the end (the list made, on the end of the song, if
        it isn't there). Not undone, as mappings never have been. */
    void addMapping (song::Writer&, const Node& edit, const Mapping&);

    /** Takes a parameter's mapping out (the first, as there's only ever one made). Whether
        there was one. */
    bool removeMapping (song::Writer&, const Node& edit, std::string_view parameterName, std::string_view ownerId,
                        std::string_view controlId = {});
}

} // namespace elsewhere::engine::midi
