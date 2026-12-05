// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Launcher.h"

namespace elsewhere::engine::Launching
{
    /** Has the engine keep every clip's launch handle made while it's switched on
        (`engine::Launcher::LaunchHandle`): what's launched and stopped, and when each clip
        starts and stops playing, block by block. */
    void install();

    /** How many handles the engine has made since launch, and how many blocks it's moved them on. */
    int getNumHandlesMade();
    int64_t getNumBlocksAdvanced();

    /** The engine's own handle inside one of Tracktion's (sharing its life), or null if the
        engine doesn't keep it (it was made while the engine was switched off). */
    std::shared_ptr<Launcher::LaunchHandle> engineHandleOf (const std::shared_ptr<te::LaunchHandle>&);

    /** Conversions, for the tests. */
    Launcher::Block toEngine (const te::SyncRange&);
    te::LaunchHandle::SplitStatus fromEngine (const Launcher::LaunchHandle::Split&);
}
