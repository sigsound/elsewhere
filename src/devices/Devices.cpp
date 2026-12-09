// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "../engine/adapters/HostedPlugin.h"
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
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new DrumsDevice (i); } },
        { PolyDevice::xmlTypeName,       "Poly",       "Polyphonic analog-style synth: Prism, Quad and Velvet models, unison, chords, chorus", true,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new PolyDevice (i); } },
        { OrganicDevice::xmlTypeName,    "Organic",    "Recorded strings, winds, harp, mallets and textures, reshaped: grain clouds, a resonant body, deep expression", true,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new OrganicDevice (i); } },
        { HazeDevice::xmlTypeName,       "Haze",       "Nostalgic tape and VHS synth: detuned voices, wow and flutter, age, tracking glitches, chroma, hiss and a slow, dark haze", true,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new HazeDevice (i); } },
        { ModularDevice::xmlTypeName,    "Modular",    "Patch-cable modular synth: VCOs, filters, envelopes, sequencer, delay and more", true,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new ModularDevice (i); } },
        { MonoDevice::xmlTypeName,       "Mono",       "Monophonic analog-style synth: three oscillators, ladder filter, glide (Seventy)", true,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new MonoDevice (i); } },
        { ArpDevice::xmlTypeName,        "Arpeggiator", "Plays held notes as a pattern, in time with the song", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new ArpDevice (i); }, true },
        { StepsDevice::xmlTypeName,      "Step Sequencer", "Rows of steps to draw on, one for each note or drum, with chance, repeats, slides and rows that go round at their own length", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new StepsDevice (i); }, true },
        { EqDevice::xmlTypeName,         "EQ",         "8-band parametric EQ with a spectrum analyzer", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new EqDevice (i); } },
        { CompressorDevice::xmlTypeName, "Compressor", "Compressor with Clean, VCA, FET, Opto, Vintage and Limiter models", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new CompressorDevice (i); } },
        { AmpDevice::xmlTypeName,        "Amp",        "Guitar and bass amp with cabinet and mic simulation", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new AmpDevice (i); } },
        { MasterDevice::xmlTypeName,     "Master",     "Mastering chain with an assistant: loudness, tonal balance, width, limiter", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new MasterDevice (i); } },
        { ReverbDevice::xmlTypeName,     "Reverb",     "Algorithmic reverb with early reflections, modulation and freeze", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new ReverbDevice (i); } },
        { EchoDevice::xmlTypeName,       "Tape Echo",  "Tape loop echo with three playback heads, wow and flutter, and wear that makes every repeat decay differently", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new EchoDevice (i); } },
        { ChorusDevice::xmlTypeName,     "Chorus",     "One to three drifting voices of the sound, spread across the stereo field", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new ChorusDevice (i); } },
        { PhaserDevice::xmlTypeName,     "Phaser",     "Slow, deep sweeps of moving notches, from a short delay or a chain of all-pass filters; hold the sweep to play it by hand", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new PhaserDevice (i); } },
        { FilterDevice::xmlTypeName,     "Filter",     "Low, high or band pass filter, 12 to 48 dB an octave, with resonance and drive, made to be swept", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new FilterDevice (i); } },
        { PitchDevice::xmlTypeName,      "Pitch",      "Moves a sound up or down by up to two octaves without changing its length", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new PitchDevice (i); } },
        { ReferenceDevice::xmlTypeName,  "Reference",  "A finished song to compare your mix with, at matched loudness; press R to switch", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new ReferenceDevice (i); } },
        { SomewhereControlDevice::xmlTypeName, "Somewhere Control", "Performance effects played from an XY pad, on Somewhere's FX screen or with the mouse: filter, delay, stutter, tape stop, bitcrush, wash and lo-fi", false,
          [] (te::PluginCreationInfo i) -> te::Plugin::Ptr { return new SomewhereControlDevice (i); } },
    };

    return all;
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
            return d.create (info);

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
