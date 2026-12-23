// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../Common.h"

namespace elsewhere
{
class ElsewhereDevice;
namespace engine { class Node; }

//==============================================================================
/**
    Whether a change to a device's settings can be undone: `Undo::yes`, or `Undo::no` (or
    nullptr) for one that can't, as when a device puts its own new state in order.
*/
class Undo
{
public:
    constexpr Undo (std::nullptr_t = nullptr) noexcept {}
    static constexpr Undo yes() noexcept    { Undo u; u.on = true; return u; }
    static constexpr Undo no() noexcept     { return {}; }

    constexpr bool undoable() const noexcept                { return on; }
    constexpr bool operator== (const Undo& o) const noexcept    { return on == o.on; }

private:
    bool on = false;
};

//==============================================================================
/**
    What one of Elsewhere's devices needs from the song it's in: its settings and parts changed
    (and undone), files it uses found, and where it is. A device is given one, in place of
    reaching into Tracktion's edit; until the song is the engine's (15f) it changes the edit
    through the engine's song (engine::edits).
*/
class DeviceHost
{
public:
    virtual ~DeviceHost() = default;

    /** Starts a new step for Undo, named as the Edit menu shows it. */
    virtual void beginUndoStep (const juce::String& name) = 0;

    /** A setting on the device's state or a tree inside it, set or taken away. */
    virtual void setSetting (const juce::ValueTree&, const juce::Identifier&, const juce::var&, Undo) = 0;
    virtual void removeSetting (const juce::ValueTree&, const juce::Identifier&, Undo) = 0;

    /** A part (a tree) put in as child `index` of `parent` (-1 for the end), or taken out. */
    virtual void addPart (const juce::ValueTree& parent, const juce::ValueTree& child, int index, Undo) = 0;
    virtual void removePart (const juce::ValueTree& child, Undo) = 0;

    /** A file the device keeps by its path, found where the project has it. */
    virtual juce::File resolveFile (const juce::String& path) const = 0;

    /** The project's own file (paths kept relative to it); none when it isn't saved. */
    virtual juce::File projectFile() const = 0;

    /** Whether the device is on a drum track. */
    virtual bool onDrumTrack() const = 0;

    /** Whether a track keys the device (feeds its key input). */
    virtual bool keyed() const = 0;

    /** The device's presets, as Library keeps them in files (engine/adapters/DevicePresets.h):
        the folder they're in, one made of it as it is now (null if it's not in the song), and
        one put on it as one step to undo (false if it's another kind of device's). */
    virtual juce::String presetFolder() const = 0;
    virtual std::unique_ptr<engine::Node> preset() const = 0;
    virtual bool putPreset (const juce::ValueTree&) = 0;

    /** Finds the device again later (once a dialog's answered, say), by its id in the song:
        null if it's gone by then, or its song has. */
    virtual std::function<std::shared_ptr<ElsewhereDevice>()> finder() const = 0;
};

//==============================================================================
/**
    What one of Elsewhere's devices is made from: the settings it keeps (its node in the song's
    tree), the host it changes them through, and whether it's new (just put in, not one from a
    project, a copy or undone back). Nothing of Tracktion's: whatever keeps the device makes it
    from these.
*/
struct DeviceMaking
{
    juce::ValueTree state;
    DeviceHost& host;
    bool isNew = false;
};

} // namespace elsewhere
