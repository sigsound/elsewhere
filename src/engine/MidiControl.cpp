// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiControl.h"
#include "Values.h"

namespace elsewhere::engine::midi
{
//==============================================================================
std::optional<ControlMove> ControlParser::read (const std::uint8_t* data, std::size_t size) noexcept
{
    if (size < 2)
        return {};

    const int status = data[0] & 0xf0, channel = (data[0] & 0x0f) + 1;

    if (status == 0xd0)     // channel pressure
        return ControlMove { 0x40000, channel, (float) (data[1] & 0x7f) / 127.0f };

    if (status != 0xb0 || size < 3)
        return {};

    const int number = data[1] & 0x7f, value = data[2] & 0x7f;

    switch (number)
    {
        case 98:  nrpnFine = value;   wasNrpn = true;  return {};
        case 99:  nrpnCoarse = value; wasNrpn = true;  return {};
        case 100: rpnFine = value;    wasNrpn = false; return {};
        case 101: rpnCoarse = value;  wasNrpn = false; return {};
        case 0x26: return {};       // data entry's fine value: not always sent, so not waited for

        case 6:     // data entry's coarse value
        {
            const int control = wasNrpn ? 0x20000 + (nrpnCoarse << 7) + nrpnFine
                                        : 0x30000 + (rpnCoarse << 7) + rpnFine;
            return ControlMove { control, channel, (float) value / 127.0f };
        }

        default:
            return ControlMove { 0x10000 + number, channel, (float) value / 127.0f };
    }
}

//==============================================================================
std::vector<Mapping> mappingsOf (const Node& edit)
{
    std::vector<Mapping> list;

    if (auto* maps = edit.firstChild ("CONTROLLERMAPPINGS"))
    {
        for (size_t i = 0; i < maps->numChildren(); ++i)
        {
            auto& m = maps->child (i);
            Mapping mapping { Values::getInt (m, "id", 0), Values::getInt (m, "channel", 1),
                              std::string (m.get ("param")), std::string (m.get ("pluginID")), std::string (m.get ("controlId")) };

            if (mapping.control != 0)
                list.push_back (std::move (mapping));
        }
    }

    return list;
}

bool isFor (const Mapping& m, std::string_view parameterName, std::string_view ownerId, std::string_view controlId)
{
    const bool hasOwner = ! m.ownerId.empty() && m.ownerId != "0";
    const bool master = parameterName == "Master volume" || parameterName == "Master pan";

    // By what it belongs to and its own id, where both sides know them: a device or control
    // renamed since is still found
    if (hasOwner && ! master && ! m.controlId.empty() && ! controlId.empty())
        return m.ownerId == ownerId && m.controlId == controlId;

    if (m.parameter != parameterName)
        return false;

    return ! hasOwner || parameterName == "Master volume" || parameterName == "Master pan" || m.ownerId == ownerId;
}

namespace edits
{
    namespace
    {
        Mapping read (const Node& m)
        {
            return { Values::getInt (m, "id", 0), Values::getInt (m, "channel", 1),
                     std::string (m.get ("param")), std::string (m.get ("pluginID")), std::string (m.get ("controlId")) };
        }

        // The list's first mapping for a parameter (one with no control counts), or -1
        int rowFor (const Node& maps, std::string_view parameterName, std::string_view ownerId, std::string_view controlId)
        {
            for (size_t i = 0; i < maps.numChildren(); ++i)
                if (auto m = read (maps.child (i)); m.control != 0 && isFor (m, parameterName, ownerId, controlId))
                    return (int) i;

            return -1;
        }
    }

    void addMapping (song::Writer& w, const Node& edit, const Mapping& m)
    {
        const auto path = edit.path();
        auto* maps = edit.firstChild ("CONTROLLERMAPPINGS");

        if (maps != nullptr)
        {
            if (auto row = rowFor (*maps, m.parameter, m.ownerId, m.controlId); row >= 0)
            {
                auto mapPath = maps->child ((size_t) row).path();
                auto was = read (maps->child ((size_t) row));

                if (was.control != m.control)
                    w.apply (Op::set (mapPath, "id", std::to_string (m.control)), song::Writer::Undo::no);

                if (was.channel != m.channel || ! maps->child ((size_t) row).has ("channel"))
                    w.apply (Op::set (mapPath, "channel", std::to_string (m.channel)), song::Writer::Undo::no);

                if (! m.controlId.empty() && was.controlId != m.controlId)
                    w.apply (Op::set (mapPath, "controlId", m.controlId), song::Writer::Undo::no);

                return;
            }
        }
        else
        {
            w.apply (Op::insert (path, edit.numChildren(), std::make_shared<Node> ("CONTROLLERMAPPINGS")), song::Writer::Undo::no);
            auto* e = w.root().at (path);
            maps = e != nullptr ? e->firstChild ("CONTROLLERMAPPINGS") : nullptr;

            if (maps == nullptr)
                return;
        }

        auto map = std::make_shared<Node> ("MAP");
        map->set ("id", std::to_string (m.control));
        map->set ("channel", std::to_string (m.channel));
        map->set ("param", m.parameter);
        map->set ("pluginID", m.ownerId.empty() ? std::string ("0") : m.ownerId);

        if (! m.controlId.empty())
            map->set ("controlId", m.controlId);
        w.apply (Op::insert (maps->path(), maps->numChildren(), std::move (map)), song::Writer::Undo::no);
    }

    bool removeMapping (song::Writer& w, const Node& edit, std::string_view parameterName, std::string_view ownerId,
                        std::string_view controlId)
    {
        if (auto* maps = edit.firstChild ("CONTROLLERMAPPINGS"))
        {
            if (auto row = rowFor (*maps, parameterName, ownerId, controlId); row >= 0)
            {
                // An empty list goes, as it always has when the song was saved
                if (maps->numChildren() == 1)
                    w.apply (Op::erase (edit.path(), (size_t) edit.indexOf (*maps)), song::Writer::Undo::no);
                else
                    w.apply (Op::erase (maps->path(), (size_t) row), song::Writer::Undo::no);

                return true;
            }
        }

        return false;
    }
}

} // namespace elsewhere::engine::midi
