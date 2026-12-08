// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../VolumeAndPan.h"

namespace elsewhere
{
//==============================================================================
/**
    The volume and pan on every track, on the song's output and in clips' volume effects, played
    by the engine's VolumeAndPan while Tracktion still holds the song.

    It is a te::VolumeAndPanPlugin, so its settings, saved state, parameters, automation and
    everything in the app that looks for a track's fader stay exactly as they are; only the sound
    comes from the engine. A folder's volume (a folder working as a VCA) still comes from
    Tracktion's folder track.

    Made in place of Tracktion's (ElsewhereEngineBehaviour) unless the engine is switched back to
    Tracktion (engine::isOwn()).
*/
class VolumeAndPanPlugin : public te::VolumeAndPanPlugin
{
public:
    VolumeAndPanPlugin (te::PluginCreationInfo, bool isSongOutput);
    ~VolumeAndPanPlugin() override;

    void initialise (const te::PluginInitialisationInfo&) override;
    void initialiseWithoutStopping (const te::PluginInitialisationInfo&) override;
    void deinitialise() override;
    void applyToBuffer (const te::PluginRenderContext&) override;

    engine::VolumeAndPan& getProcessor() noexcept       { return processor; }

    /** The fader as the engine plays it directly, its volume and pan moved by the engine:
        switched on and off and set as Tracktion's plug-in interface would have it. */
    engine::Processor& getPlayedByEngine() noexcept     { return played; }

private:
    struct Played : engine::Processor
    {
        explicit Played (VolumeAndPanPlugin& o) : owner (o) {}
        void prepare (const engine::ProcessSpec&) override;
        void process (engine::ProcessContext&) override;
        VolumeAndPanPlugin& owner;
    };

    engine::VolumeAndPan processor;
    engine::MidiBuffer midi;
    std::vector<float*> channels;
    float* noChannels = nullptr;

    juce::SpinLock folderLock;
    juce::ReferenceCountedObjectPtr<te::AudioTrack> folderSource;   // the track whose folders ride on its fader
    te::AudioTrack* playedSource = nullptr;     // the same, as the engine plays it, kept by the engine's device (never by this, or the track would keep itself)

    void findFolderSource();
    float folderOffset (double seconds);
    void takeSettings();

    Played played { *this };
};

} // namespace elsewhere
