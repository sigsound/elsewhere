// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "InputSettings.h"

namespace elsewhere::engine
{
inputs::Store& inputSettingsFor (te::Engine& engine)
{
    // (one for each engine, made on the main thread, kept for the run: what plays inputs
    // holds on to their entries)
    static std::map<te::Engine*, std::unique_ptr<inputs::Store>> stores;
    auto& s = stores[&engine];

    if (s == nullptr)
        s = std::make_unique<inputs::Store>();

    return *s;
}

std::string inputSettingsKey (te::InputDevice& device)
{
    return device.getDeviceID().toStdString();
}

inputs::Monitor monitorOf (te::InputDevice::MonitorMode m) noexcept
{
    switch (m)
    {
        case te::InputDevice::MonitorMode::on:          return inputs::Monitor::on;
        case te::InputDevice::MonitorMode::off:         return inputs::Monitor::off;
        case te::InputDevice::MonitorMode::automatic:   break;
    }

    return inputs::Monitor::automatic;
}

te::InputDevice::MonitorMode tracktionMonitorOf (inputs::Monitor m) noexcept
{
    switch (m)
    {
        case inputs::Monitor::on:          return te::InputDevice::MonitorMode::on;
        case inputs::Monitor::off:         return te::InputDevice::MonitorMode::off;
        case inputs::Monitor::automatic:   break;
    }

    return te::InputDevice::MonitorMode::automatic;
}

namespace
{
    /** What Tracktion saved for an input. */
    inputs::Settings readFromTracktion (te::InputDevice& device)
    {
        inputs::Settings s;
        s.enabled = device.isEnabled();
        s.monitor = monitorOf (device.getMonitorMode());

        if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&device))
        {
            s.gainDb = wave->getInputGainDb();
            s.adjustSeconds = wave->getRecordAdjustmentMs() / 1000.0;
            s.triggerDb = wave->getRecordTriggerDb();
            s.mergeMode = wave->getMergeModes().indexOf (wave->getMergeMode());
        }
        else if (auto* midi = dynamic_cast<te::MidiInputDevice*> (&device))
        {
            s.adjustSeconds = midi->getManualAdjustmentMs() / 1000.0;
            s.midiRecords = midi->recordingEnabled;
        }

        return s;
    }

    /** Writes the settings on to Tracktion's input, which saves them and records with them. */
    void writeToTracktion (te::InputDevice& device, const inputs::Settings& s)
    {
        if (device.isEnabled() != s.enabled)
            device.setEnabled (s.enabled);

        if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&device))
        {
            if (wave->getInputGainDb() != s.gainDb)
                wave->setInputGainDb (s.gainDb);

            if (wave->getRecordAdjustmentMs() != s.adjustSeconds * 1000.0)
                wave->setRecordAdjustmentMs (s.adjustSeconds * 1000.0);

            if (wave->getRecordTriggerDb() != s.triggerDb)
                wave->setRecordTriggerDb (s.triggerDb);

            const auto modes = wave->getMergeModes();

            if (s.mergeMode >= 0 && s.mergeMode < modes.size() && wave->getMergeMode() != modes[s.mergeMode])
                wave->setMergeMode (modes[s.mergeMode]);
        }
        else if (auto* midi = dynamic_cast<te::MidiInputDevice*> (&device))
        {
            if (midi->getManualAdjustmentMs() != s.adjustSeconds * 1000.0)
                midi->setManualAdjustmentMs (s.adjustSeconds * 1000.0);

            midi->recordingEnabled = s.midiRecords;
        }

        // Last, as it rebuilds what's playing, which then reads the rest
        if (device.getMonitorMode() != tracktionMonitorOf (s.monitor))
            device.setMonitorMode (tracktionMonitorOf (s.monitor));
    }
}

std::shared_ptr<inputs::Store::Entry> inputSettingsEntryOf (te::InputDevice& device)
{
    return inputSettingsFor (device.engine).entry (inputSettingsKey (device), [&device] { return readFromTracktion (device); });
}

inputs::Settings inputSettingsOf (te::InputDevice& device)
{
    auto s = inputSettingsEntryOf (device)->settings;

    // Switched on or off by Tracktion as devices come and go, and as tracks' own inputs are
    // given things to record: that's still Tracktion's to say
    s.enabled = device.isEnabled();
    return s;
}

void setInputSettings (te::InputDevice& device, const inputs::Settings& s)
{
    inputSettingsEntryOf (device);
    inputSettingsFor (device.engine).set (inputSettingsKey (device), s);
    writeToTracktion (device, s);
}

void setInputMonitor (te::InputDevice& device, inputs::Monitor m)
{
    auto s = inputSettingsOf (device);
    s.monitor = m;
    setInputSettings (device, s);
}

void setInputGainDb (te::InputDevice& device, float db)
{
    auto s = inputSettingsOf (device);
    s.gainDb = db;
    setInputSettings (device, s);
}

void setInputEnabled (te::InputDevice& device, bool on)
{
    auto s = inputSettingsOf (device);
    s.enabled = on;
    setInputSettings (device, s);
}

std::vector<int> deviceChannelsOf (te::WaveInputDevice& wave)
{
    auto& set = wave.getChannelSet();
    std::vector<int> channels ((size_t) set.size(), -1);

    for (const auto& ci : wave.getChannels())
    {
        const auto index = set.getChannelIndexForType (ci.channel);

        if (juce::isPositiveAndBelow (index, (int) channels.size()))
            channels[(size_t) index] = ci.indexInDevice;
    }

    return channels;
}
}
