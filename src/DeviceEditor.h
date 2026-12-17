// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace elsewhere
{
/** What a device's window shows: an Elsewhere device's panel, a hosted plug-in's own editor,
    or a grid of knobs for a device with neither. The window takes its size from it, and
    lets the user resize it where it says so. */
struct DeviceEditor : public juce::Component
{
    /** Whether the window can be resized by the user (a hosted plug-in that sizes itself says no). */
    virtual bool allowWindowResizing()                              { return true; }

    /** Limits on the window's size while it's resized, if the editor has any. */
    virtual juce::ComponentBoundsConstrainer* getBoundsConstrainer() { return nullptr; }
};

} // namespace elsewhere
