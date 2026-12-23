// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../devices/DeviceHost.h"
#include <optional>

namespace elsewhere
{
class ElsewhereDevice;
class HostedSound;
namespace engine { class Processor; class Parameter; class Node; }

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
    juce::String presetFolder() const override;
    std::unique_ptr<engine::Node> preset() const override;
    bool putPreset (const juce::ValueTree&) override;
    std::function<std::shared_ptr<ElsewhereDevice>()> finder() const override;

    /** The node of the track a device's node is under (on the track or in one of its clips),
        or an invalid one for a device that's on none (the song's output, a rack). */
    static juce::ValueTree trackOf (const juce::ValueTree& device);

private:
    te::SafeSelectable<te::Edit> edit;
    juce::ValueTree state;
};

//==============================================================================
/**
    The song's devices as the engine keeps them, each for its node in the song and found
    again by its id: Elsewhere's own, made from the node (DeviceRegistry) with a host from
    the song (SongDeviceHost), and hosted plug-ins (HostedSound).

    While Tracktion keeps the song, its plug-in (DevicePlugin, HostedPlugin) asks for its
    device here and shows it; the device is kept as long as a plug-in shows it, and let go
    with the last.

    Message thread only.
*/
class SongDevices
{
public:
    using Make = std::function<std::unique_ptr<ElsewhereDevice> (const DeviceMaking&)>;

    /** A song's devices. */
    static SongDevices& of (te::Edit&);

    /** One of Elsewhere's devices for a node of the song: the one kept for it, or one made
        for it now. */
    std::shared_ptr<ElsewhereDevice> deviceFor (const juce::ValueTree& state, bool isNew, const Make&);

    /** A hosted plug-in for a node of the song: the one kept for it, or one made for it now
        (its plug-in not loaded yet). */
    std::shared_ptr<HostedSound> soundFor (const juce::ValueTree& state);

    /** The device kept for a node, found by its id (the one in the song, where a copy of the
        node has the same id); null if there's none. */
    std::shared_ptr<engine::Processor> find (const juce::ValueTree& state) const;
    std::shared_ptr<engine::Processor> find (uint64_t id) const;

    /** A control of a device kept here, by the device's id and its own (as the song keeps its
        value); null if there's none. The device is handed back too, to keep it while the
        control's used. */
    struct FoundControl
    {
        std::shared_ptr<engine::Processor> device;
        engine::Parameter* control = nullptr;
        bool hosted = false;        ///< a hosted plug-in's
    };

    FoundControl controlOf (uint64_t device, const std::string& id) const;

    /** The same, if it's one of Elsewhere's devices, or a hosted plug-in. */
    std::shared_ptr<ElsewhereDevice> findDevice (const juce::ValueTree& state) const;
    std::shared_ptr<HostedSound> findSound (const juce::ValueTree& state) const;
    std::shared_ptr<ElsewhereDevice> findDevice (uint64_t id) const;
    std::shared_ptr<HostedSound> findSound (uint64_t id) const;

    /** What a kept device is, by its id, as the views ask: its name (a hosted plug-in's own,
        or the device's kind), and whether it plays notes. Nothing for one not kept here. */
    std::optional<juce::String> nameOf (uint64_t id) const;
    std::optional<bool> isInstrument (uint64_t id) const;

    /** How many audio channels a kept device takes in and gives out: one of Elsewhere's two
        and two (and two more for its key, if it takes one), a hosted plug-in as many as it
        says (none while it isn't loaded). Nothing for one not kept here. */
    struct Channels
    {
        int ins = 0, outs = 0;
    };

    std::optional<Channels> channelsOf (uint64_t id) const;

    /** A device's controls set from its node in the song from now on, as it changes (once
        it's in the song, if it isn't yet); until then they're as its plug-in sets them. */
    void followSong (const juce::ValueTree& state);

    /** A plug-in that showed a node's device has gone: the device is let go of if none other
        shows it. */
    void shownNoLonger (const juce::ValueTree& state);

    /** The id a device's node has. */
    static uint64_t idOf (const juce::ValueTree& state);

    size_t size() const noexcept        { return kept.size(); }

    /** For tests: how many devices the songs' engines have made. */
    static int getNumMade() noexcept;

    ~SongDevices();

private:
    explicit SongDevices (te::Edit&);

    /** Sets each kept device's controls as the song has them, hearing every change to the
        song's tree (its one mirror, kept while this listens) from the first device kept. */
    struct FollowsSong;
    std::unique_ptr<FollowsSong> following;
    void setControlsFrom (const engine::Node& device);

    struct Kept
    {
        juce::ValueTree state;
        std::unique_ptr<SongDeviceHost> host;
        std::shared_ptr<engine::Processor> device;
        int shownBy = 0;
    };

    te::SafeSelectable<te::Edit> edit;
    std::vector<Kept> kept;

    std::shared_ptr<engine::Processor> keep (const juce::ValueTree&, const std::function<std::shared_ptr<engine::Processor> (DeviceHost&)>&);
    bool inSong (const juce::ValueTree&) const;
};

} // namespace elsewhere
