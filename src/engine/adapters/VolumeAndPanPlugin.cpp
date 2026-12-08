// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "VolumeAndPanPlugin.h"
#include "ProcessorPlugin.h"

namespace elsewhere
{
using engine::Fader::positionFromDecibels;

VolumeAndPanPlugin::VolumeAndPanPlugin (te::PluginCreationInfo info, bool isSongOutput)
    : te::VolumeAndPanPlugin (info, isSongOutput), processor (isSongOutput)
{
    processor.volume.follow (&currentValueOf (*volParam));
    processor.pan.follow (&currentValueOf (*panParam));
    processor.faderOffset = [this] (double seconds) { return folderOffset (seconds); };
    channels.reserve (32);
}

VolumeAndPanPlugin::~VolumeAndPanPlugin()
{
    processor.volume.follow (nullptr);
    processor.pan.follow (nullptr);
}

//==============================================================================
void VolumeAndPanPlugin::findFolderSource()
{
    juce::ReferenceCountedObjectPtr<te::AudioTrack> track (ignoreVca ? nullptr : dynamic_cast<te::AudioTrack*> (getOwnerTrack()));

    const juce::SpinLock::ScopedLockType guard (folderLock);
    std::swap (folderSource, track);
}

float VolumeAndPanPlugin::folderOffset (double seconds)
{
    const juce::SpinLock::ScopedLockType guard (folderLock);

    auto* source = folderSource != nullptr ? folderSource.get() : playedSource;

    if (source == nullptr)
        return {};

    // Each folder above the track adds its own fader travel; a folder all the way down silences it
    const auto time = te::TimePosition::fromSeconds (seconds);
    float offset = 0.0f, db = 0.0f;

    for (te::FolderTrack::Ptr f = source->getParentFolderTrack(); f != nullptr; f = f->getParentFolderTrack())
    {
        const float folderDb = f->getVcaDb (time);

        if (folderDb < -96.0f)
            return positionFromDecibels (-100.0f) - positionFromDecibels (0.0f);

        offset += positionFromDecibels (folderDb) - positionFromDecibels (0.0f);
    }

    db = engine::Fader::decibelsFromPosition (positionFromDecibels (0.0f) + offset);
    return positionFromDecibels (db) - positionFromDecibels (0.0f);
}

void VolumeAndPanPlugin::takeSettings()
{
    processor.invertPolarity = polarity.get();
    processor.scaleVelocities = applyToMidi.get();
    processor.panLaw = (int) getPanLaw();
}

//==============================================================================
void VolumeAndPanPlugin::initialise (const te::PluginInitialisationInfo& info)
{
    findFolderSource();
    takeSettings();
    processor.prepare ({ info.sampleRate, info.blockSizeSamples, info.startTime.inSeconds() });
}

void VolumeAndPanPlugin::initialiseWithoutStopping (const te::PluginInitialisationInfo&)
{
    findFolderSource();
}

void VolumeAndPanPlugin::deinitialise()
{
    juce::ReferenceCountedObjectPtr<te::AudioTrack> released;
    const juce::SpinLock::ScopedLockType guard (folderLock);
    std::swap (folderSource, released);
}

//==============================================================================
void VolumeAndPanPlugin::Played::prepare (const engine::ProcessSpec& spec)
{
    {
        auto* track = owner.ignoreVca ? nullptr : dynamic_cast<te::AudioTrack*> (owner.getOwnerTrack());
        const juce::SpinLock::ScopedLockType guard (owner.folderLock);
        owner.playedSource = track;
    }

    owner.takeSettings();
    owner.processor.prepare (spec);
}

void VolumeAndPanPlugin::Played::process (engine::ProcessContext& context)
{
    if (! owner.isEnabled())
        return;

    owner.takeSettings();
    owner.processor.process (context);
}

void VolumeAndPanPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (! isEnabled())
        return;

    takeSettings();

    engine::ProcessContext context;
    context.numSamples = fc.bufferNumSamples;
    context.startSeconds = fc.editTime.getStart().inSeconds();
    context.endSeconds = fc.editTime.getEnd().inSeconds();
    context.playing = fc.isPlaying;
    context.rendering = fc.isRendering;

    if (auto* buffer = fc.destBuffer)
    {
        channels.clear();

        for (int c = 0; c < buffer->getNumChannels(); ++c)
            channels.push_back (buffer->getWritePointer (c, fc.bufferStartSample));

        context.audio = { channels.empty() ? &noChannels : channels.data(), (int) channels.size(), fc.bufferNumSamples };
    }

    // Only the velocities can change, so the MIDI goes back message for message
    auto* midiIn = processor.scaleVelocities ? fc.bufferForMidiMessages : nullptr;

    if (midiIn != nullptr)
    {
        midi.clear();

        for (auto& m : *midiIn)
            midi.add (m.getRawData(), (size_t) m.getRawDataSize(), m.getTimeStamp(), m.mpeSourceID);

        context.midi = &midi;
    }

    const auto midiBefore = midi.changes();
    processor.process (context);

    if (midiIn != nullptr && midi.changes() != midiBefore)
    {
        size_t i = 0;

        for (auto& m : *midiIn)
        {
            auto e = midi[i++];

            if (m.getRawDataSize() > 2 && m.getRawData()[2] != e.byte (2))
                static_cast<juce::MidiMessage&> (m) = juce::MidiMessage (e.data, (int) e.size, m.getTimeStamp());
        }
    }
}

} // namespace elsewhere
