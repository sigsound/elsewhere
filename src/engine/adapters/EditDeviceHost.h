// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../devices/DeviceHost.h"
#include "EditSongWriter.h"

namespace elsewhere
{
/**
    A device's host while its song is still Tracktion's edit: changes made through the engine's
    song (engine::edits), files found as the edit finds them, and its place from the plug-in
    Tracktion knows it as.
*/
class EditDeviceHost final : public DeviceHost
{
public:
    explicit EditDeviceHost (te::Plugin& p) : plugin (p) {}

    void beginUndoStep (const juce::String& name) override
    {
        plugin.edit.getUndoManager().beginNewTransaction (name);
    }

    void setSetting (const juce::ValueTree& tree, const juce::Identifier& id, const juce::var& v, Undo undo) override
    {
        engine::edits::setProperty (plugin.edit, tree, id, v, undo.undoable());
    }

    void removeSetting (const juce::ValueTree& tree, const juce::Identifier& id, Undo undo) override
    {
        engine::edits::removeProperty (plugin.edit, tree, id, undo.undoable());
    }

    void addPart (const juce::ValueTree& parent, const juce::ValueTree& child, int index, Undo undo) override
    {
        engine::edits::insertChild (plugin.edit, parent, child, index, undo.undoable());
    }

    void removePart (const juce::ValueTree& child, Undo undo) override
    {
        engine::edits::removeChild (plugin.edit, child, undo.undoable());
    }

    juce::File resolveFile (const juce::String& path) const override
    {
        return plugin.edit.filePathResolver ? plugin.edit.filePathResolver (path) : juce::File (path);
    }

    juce::File projectFile() const override
    {
        return plugin.edit.editFileRetriever ? plugin.edit.editFileRetriever() : juce::File();
    }

    bool onDrumTrack() const override
    {
        auto t = plugin.getOwnerTrack();
        return t != nullptr && (bool) t->state.getProperty ("elsewhereDrumTrack", false);
    }

    bool keyed() const override
    {
        return plugin.getSidechainSourceID().isValid();
    }

private:
    te::Plugin& plugin;
};

} // namespace elsewhere
