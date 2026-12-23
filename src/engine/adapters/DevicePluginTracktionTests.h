// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DevicePlugin.h"

// For the checks, which hold Tracktion's plug-ins: the engine's device in one. The app finds a
// device by its id in the song (SongDevice.h).

namespace elsewhere
{
//==============================================================================
/** One of Elsewhere's devices (of a type, or any) in one of Tracktion's plug-ins; null for
    another plug-in or another type. */
template <typename DeviceType = ElsewhereDevice>
DeviceType* deviceOf (const te::Plugin* plugin)
{
    if (auto* d = dynamic_cast<const DevicePlugin*> (plugin))
        return dynamic_cast<DeviceType*> (&d->device());

    return nullptr;
}

template <typename DeviceType = ElsewhereDevice>
DeviceType* deviceOf (const te::Plugin::Ptr& plugin)     { return deviceOf<DeviceType> (plugin.get()); }

/** The first of Elsewhere's devices of a type in a track's list; null if there's none. */
template <typename DeviceType>
DeviceType* findDevice (const te::PluginList& list)
{
    for (auto* p : list)
        if (auto* d = deviceOf<DeviceType> (p))
            return d;

    return nullptr;
}

} // namespace elsewhere
