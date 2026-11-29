// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <JuceHeader.h>

namespace elsewhere::HiddenFiles
{
    /** Hides a file or folder from Finder and File Explorer. A project's bookkeeping (the
        change logs, locks, version history) has to sit in the project folder so it syncs, but
        it isn't something to look through. Names starting with a dot are hidden on a Mac
        already; Windows needs telling. Sync services don't carry the flag, so each computer
        sets it on its own copy. */
    void hide (const juce::File&);
}
