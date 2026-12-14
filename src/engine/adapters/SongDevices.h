// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../devices/DeviceHost.h"

namespace elsewhere
{
class ElsewhereDevice;

//==============================================================================
/**
    A device's host from the song alone: its settings changed through the engine's song
    (engine::edits), files found as the song finds them, and its place read from its node
    (the track it's under, whether a track keys it). It holds nothing of Tracktion's plug-in,
    and once its song has gone it does nothing.
*/
class SongDeviceHost final : public DeviceHost
{
public:
    SongDeviceHost (te::Edit&, juce::ValueTree state);

    void beginUndoStep (const juce::String& name) override;
    void setSetting (const juce::ValueTree&, const juce::Identifier&, const juce::var&, Undo) override;
    void removeSetting (const juce::ValueTree&, const juce::Identifier&, Undo) override;
    void addPart (const juce::ValueTree& parent, const juce::ValueTree& child, int index, Undo) override;
    void removePart (const juce::ValueTree& child, Undo) override;
    juce::File resolveFile (const juce::String& path) const override;
    juce::File projectFile() const override;
    bool onDrumTrack() const override;
    bool keyed() const override;

    /** The node of the track a device's node is under (on the track or in one of its clips),
        or an invalid one for a device that's on none (the song's output, a rack). */
    static juce::ValueTree trackOf (const juce::ValueTree& device);

private:
    te::SafeSelectable<te::Edit> edit;
    juce::ValueTree state;
};

//==============================================================================
/**
    The song's own devices as the engine keeps them: each made from its node in the song
    (DeviceRegistry), with a host from the song (SongDeviceHost), and found again by its id.

    While Tracktion keeps the song, its plug-in (DevicePlugin) asks for its device here and
    shows it; the device is kept as long as a plug-in shows it, and let go with the last.

    Message thread only.
*/
class SongDevices
{
public:
    using Make = std::function<std::unique_ptr<ElsewhereDevice> (const DeviceMaking&)>;

    /** A song's devices. */
    static SongDevices& of (te::Edit&);

    /** The device for a node of the song: the one kept for it, or one made for it now. */
    std::shared_ptr<ElsewhereDevice> deviceFor (const juce::ValueTree& state, bool isNew, const Make&);

    /** The device kept for a node, found by its id (the one in the song, where a copy of the
        node has the same id); null if there's none. */
    std::shared_ptr<ElsewhereDevice> find (const juce::ValueTree& state) const;
    std::shared_ptr<ElsewhereDevice> find (uint64_t id) const;

    /** A plug-in that showed a node's device has gone: the device is let go of if none other
        shows it. */
    void shownNoLonger (const juce::ValueTree& state);

    size_t size() const noexcept        { return kept.size(); }

    /** For tests: how many devices the songs' engines have made. */
    static int getNumMade() noexcept;

private:
    explicit SongDevices (te::Edit& e) : edit (&e) {}

    struct Kept
    {
        juce::ValueTree state;
        std::unique_ptr<SongDeviceHost> host;
        std::shared_ptr<ElsewhereDevice> device;
        int shownBy = 0;
    };

    te::SafeSelectable<te::Edit> edit;
    std::vector<Kept> kept;

    static uint64_t idOf (const juce::ValueTree&);
    bool inSong (const juce::ValueTree&) const;
};

} // namespace elsewhere
