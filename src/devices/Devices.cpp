// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "../engine/adapters/HostedPlugin.h"
#include "../engine/adapters/SongDevices.h"
#include "../Live.h"
#include "EqDevice.h"
#include "CompressorDevice.h"
#include "ReverbDevice.h"
#include "DrumsDevice.h"
#include "AmpDevice.h"
#include "MasterDevice.h"
#include "MonoDevice.h"
#include "PolyDevice.h"
#include "ModularDevice.h"
#include "OrganicDevice.h"
#include "HazeDevice.h"
#include "MidiEffects.h"
#include "StepsDevice.h"
#include "EchoDevice.h"
#include "ChorusDevice.h"
#include "PhaserDevice.h"
#include "FilterDevice.h"
#include "PitchDevice.h"
#include "ReferenceDevice.h"
#include "SomewhereControlDevice.h"
#include "../engine/adapters/OwnEngine.h"
#include "../engine/adapters/VolumeAndPanPlugin.h"

namespace elsewhere
{
//==============================================================================
const std::vector<DeviceRegistry::Entry>& DeviceRegistry::getAll()
{
    static const std::vector<Entry> all = {
        { DrumsDevice::xmlTypeName,      "Drums",      "16-pad drum machine with a built-in kit; drop samples on pads", true,
          makeDevice<DrumsDevice> },
        { PolyDevice::xmlTypeName,       "Poly",       "Polyphonic analog-style synth: Prism, Quad and Velvet models, unison, chords, chorus", true,
          makeDevice<PolyDevice> },
        { OrganicDevice::xmlTypeName,    "Organic",    "Recorded strings, winds, harp, mallets and textures, reshaped: grain clouds, a resonant body, deep expression", true,
          makeDevice<OrganicDevice> },
        { HazeDevice::xmlTypeName,       "Haze",       "Nostalgic tape and VHS synth: detuned voices, wow and flutter, age, tracking glitches, chroma, hiss and a slow, dark haze", true,
          makeDevice<HazeDevice> },
        { ModularDevice::xmlTypeName,    "Modular",    "Patch-cable modular synth: VCOs, filters, envelopes, sequencer, delay and more", true,
          makeDevice<ModularDevice> },
        { MonoDevice::xmlTypeName,       "Mono",       "Monophonic analog-style synth: three oscillators, ladder filter, glide (Seventy)", true,
          makeDevice<MonoDevice> },
        { ArpDevice::xmlTypeName,        "Arpeggiator", "Plays held notes as a pattern, in time with the song", false,
          makeDevice<ArpDevice>, true },
        { StepsDevice::xmlTypeName,      "Step Sequencer", "Rows of steps to draw on, one for each note or drum, with chance, repeats, slides and rows that go round at their own length", false,
          makeDevice<StepsDevice>, true },
        { EqDevice::xmlTypeName,         "EQ",         "8-band parametric EQ with a spectrum analyzer", false,
          makeDevice<EqDevice> },
        { CompressorDevice::xmlTypeName, "Compressor", "Compressor with Clean, VCA, FET, Opto, Vintage and Limiter models", false,
          makeDevice<CompressorDevice> },
        { AmpDevice::xmlTypeName,        "Amp",        "Guitar and bass amp with cabinet and mic simulation", false,
          makeDevice<AmpDevice> },
        { MasterDevice::xmlTypeName,     "Master",     "Mastering chain with an assistant: loudness, tonal balance, width, limiter", false,
          makeDevice<MasterDevice> },
        { ReverbDevice::xmlTypeName,     "Reverb",     "Algorithmic reverb with early reflections, modulation and freeze", false,
          makeDevice<ReverbDevice> },
        { EchoDevice::xmlTypeName,       "Tape Echo",  "Tape loop echo with three playback heads, wow and flutter, and wear that makes every repeat decay differently", false,
          makeDevice<EchoDevice> },
        { ChorusDevice::xmlTypeName,     "Chorus",     "One to three drifting voices of the sound, spread across the stereo field", false,
          makeDevice<ChorusDevice> },
        { PhaserDevice::xmlTypeName,     "Phaser",     "Slow, deep sweeps of moving notches, from a short delay or a chain of all-pass filters; hold the sweep to play it by hand", false,
          makeDevice<PhaserDevice> },
        { FilterDevice::xmlTypeName,     "Filter",     "Low, high or band pass filter, 12 to 48 dB an octave, with resonance and drive, made to be swept", false,
          makeDevice<FilterDevice> },
        { PitchDevice::xmlTypeName,      "Pitch",      "Moves a sound up or down by up to two octaves without changing its length", false,
          makeDevice<PitchDevice> },
        { ReferenceDevice::xmlTypeName,  "Reference",  "A finished song to compare your mix with, at matched loudness; press R to switch", false,
          makeDevice<ReferenceDevice> },
        { SomewhereControlDevice::xmlTypeName, "Somewhere Control", "Performance effects played from an XY pad, on Somewhere's FX screen or with the mouse: filter, delay, stutter, tape stop, bitcrush, wash and lo-fi", false,
          makeDevice<SomewhereControlDevice> },
    };

    return all;
}

// A new device's id, on, and remapped with the tempo (as Tracktion has always started one)
static void startNew (te::Edit& edit, juce::ValueTree& v)
{
    edit.createNewItemID().writeID (v, nullptr);
    v.setProperty (te::IDs::enabled, true, nullptr);

    if (edit.engine.getEngineBehaviour().arePluginsRemappedWhenTempoChanges())
        v.setProperty (te::IDs::remapOnTempoChange, true, nullptr);
}

juce::ValueTree DeviceRegistry::newHostedState (te::Edit& edit, const juce::PluginDescription& d)
{
    auto v = te::ExternalPlugin::create (edit.engine, d);
    startNew (edit, v);
    return v;
}

juce::ValueTree DeviceRegistry::newState (te::Edit& edit, const juce::String& type)
{
    juce::ValueTree v (te::IDs::PLUGIN);
    v.setProperty (te::IDs::type, type, nullptr);
    startNew (edit, v);

    // One of Elsewhere's made new, for the settings it starts with, then let go
    for (auto& d : getAll())
        if (d.type == type)
        {
            SongDeviceHost host (edit, v);
            d.create ({ v, host, true });
            break;
        }

    return v;
}

//==============================================================================
te::Plugin::Ptr ElsewhereEngineBehaviour::createCustomPlugin (te::PluginCreationInfo info)
{
    auto type = info.state[te::IDs::type].toString();

    if (type == Live::tapPluginType)
        return Live::createTapPlugin (info);

    if (HostedPlugin::shouldMake (info.edit.engine, info.state))
        return new HostedPlugin (info);

    for (auto& d : DeviceRegistry::getAll())
        if (d.type == type)
            return new DevicePlugin (info, d.create);

    // Tracktion's built-in types that the engine plays
    if (engine::isOwn() && type == te::VolumeAndPanPlugin::xmlTypeName)
        return new VolumeAndPanPlugin (info, false);

    return {};
}

te::Plugin::Ptr ElsewhereEngineBehaviour::createVolumeAndPanPlugin (te::Edit& edit, const juce::ValueTree& state, bool isMasterVolume)
{
    if (engine::isOwn())
        return new VolumeAndPanPlugin (te::PluginCreationInfo (edit, state, false), isMasterVolume);

    return {};
}

} // namespace elsewhere
