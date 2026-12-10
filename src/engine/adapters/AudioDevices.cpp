// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AudioDevices.h"
#include "LivePlayback.h"
#include "../../io/adapters/DeviceLayer.h"

namespace elsewhere::engine::AudioDevices
{
double getSampleRate (te::Engine& e)                { return e.getDeviceManager().getSampleRate(); }
int getBlockSize (te::Engine& e)                    { return e.getDeviceManager().getBlockSize(); }
double getOutputLatencySeconds (te::Engine& e)      { return e.getDeviceManager().getOutputLatencySeconds(); }
int getNumLateBlocks (te::Engine& e)                { return e.getDeviceManager().deviceManager.getXRunCount(); }
double getLoad (te::Engine& e)                      { return DeviceLayer::getLoad (e.getDeviceManager().deviceManager); }

juce::String getMainOutputName (te::Engine& e)
{
    if (auto* out = e.getDeviceManager().getDefaultWaveOutDevice())
        return out->getName();

    return {};
}

std::vector<te::WaveInputDevice*> getAudioInputs (te::Engine& e)                    { return e.getDeviceManager().getWaveInputDevices(); }
std::vector<std::shared_ptr<te::MidiInputDevice>> getMidiInputs (te::Engine& e)     { return e.getDeviceManager().getMidiInDevices(); }
void rescanMidi (te::Engine& e)                                                     { e.getDeviceManager().rescanMidiDeviceList(); }

void addVirtualMidiInput (te::Engine& e, const juce::String& name)
{
    auto& dm = e.getDeviceManager();
    [[maybe_unused]] auto r = dm.createVirtualMidiDevice (name);
    dm.rescanMidiDeviceList();
    dm.dispatchPendingUpdates();
}

std::vector<te::WaveOutputDevice*> getAudioOutputs (te::Engine& e)
{
    auto& dm = e.getDeviceManager();
    std::vector<te::WaveOutputDevice*> outs;

    for (int i = 0; i < dm.getNumWaveOutDevices(); ++i)
        if (auto* out = dm.getWaveOutDevice (i))
            outs.push_back (out);

    return outs;
}

void addCallback (te::Engine& e, juce::AudioIODeviceCallback* cb)      { DeviceLayer::addAudioCallback (e.getDeviceManager().deviceManager, cb); }
void removeCallback (te::Engine& e, juce::AudioIODeviceCallback* cb)   { DeviceLayer::removeAudioCallback (e.getDeviceManager().deviceManager, cb); }

void muteWhenLate (te::Engine& e, bool mute)
{
    e.getDeviceManager().setCpuLimitBeforeMuting (mute ? 0.98 : 1000.0);   // (Tracktion's, with the engine off)
    LivePlayback::muteWhenLate (mute);                                      // (the engine's song guest, on the device layer)
}

juce::AudioDeviceManager& getSetup (te::Engine& e)  { return e.getDeviceManager().deviceManager; }
}
