// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../devices/DeviceBase.h"
#include "SongDevices.h"
#include "TracktionControls.h"

namespace elsewhere
{
//==============================================================================
/**
    One of Elsewhere's devices shown to Tracktion as a plug-in, while Tracktion still keeps the
    song: the one place a device meets te::Plugin. It takes its device from the engine, which
    keeps it by its node (SongDevices: made from the node by DeviceRegistry, with a host from
    the song), answers Tracktion from what the device is
    (its kind(), tail, latency and note names), plays it through ProcessorPlugin, and makes
    Tracktion's parameters to match its controls.

    Code holding one of Tracktion's plug-ins finds the device in it with deviceOf().
*/
class DevicePlugin final : public ProcessorPlugin,
                           public engine::edits::StoredParameters
{
public:
    using Make = std::function<std::unique_ptr<ElsewhereDevice> (const DeviceMaking&)>;

    DevicePlugin (te::PluginCreationInfo info, const Make& make)
        : ProcessorPlugin (info), isNewPlugin (info.isNewPlugin)
    {
        made = devices.deviceFor (state, isNewPlugin, make);
        jassert (made != nullptr && ! made->isShown());     // shown by one plug-in at a time

        for (size_t i = 0; i < made->getNumControls(); ++i)
            tracktionControls->add (made->getEngineControl (i));

        made->shownAs = this;
        setProcessor (*made);
        devices.followSong (state);
    }

    ~DevicePlugin() override
    {
        notifyListenersOfDeletion();

        if (made->shownAs == this)
            made->shownAs = nullptr;
        tracktionControls.reset();      // (they follow the device's controls)
        made.reset();
        devices.shownNoLonger (state);
    }

    ElsewhereDevice& device() const noexcept        { return *made; }
    DeviceHost& host() noexcept                     { return made->host(); }
    bool isNew() const noexcept                     { return isNewPlugin; }

    /** Tracktion's parameter for one of the device's controls, made to match it. */
    te::AutomatableParameter& control (size_t i) const          { return (*tracktionControls)[i]; }

    // Tracktion playing it: its controls where Tracktion has them (see TracktionControls)
    void beforeTracktionPlays() override                        { if (tracktionControls != nullptr) tracktionControls->handOver(); }
    void afterTracktionPlays() override                         { if (tracktionControls != nullptr) tracktionControls->takeBack(); }

    juce::CachedValue<float>* storedValueOf (const te::AutomatableParameter& p) override
    {
        return tracktionControls->storedValueOf (p);
    }

    //==============================================================================
    // What it is, as Tracktion asks, from the device's kind() and how it's set
    juce::String getName() const override                   { return str (kind().name); }
    juce::String getPluginType() override                   { return str (kind().type); }
    juce::String getSelectableDescription() override        { return str (kind().describedAs()); }
    bool isSynth() override                                 { return kind().isInstrument(); }
    bool takesMidiInput() override                          { return kind().takesNotes(); }
    bool producesAudioWhenNoAudioInput() override
    {
        // A MIDI effect never; otherwise as Tracktion has it (while it's automated) if not always
        return ! kind().isMidiEffect() && (kind().soundsWithoutInput || isAutomationNeeded());
    }
    bool noTail() override                                  { return ! kind().rings; }
    double getTailLength() const override                   { return made->tailSeconds(); }
    double getLatencySeconds() override                     { return made->latencySeconds(); }
    int getNumOutputChannelsGivenInputs (int n) override    { return made->outputChannels (n); }

    BusLayout getBusses() const override
    {
        if (! kind().keyed)
            return BusLayout::singleStereoInOut();

        BusLayout b;
        b.inputs.push_back (te::ChannelConfiguration::stereo());
        b.inputs.push_back (te::ChannelConfiguration::stereo());     // the key
        b.outputs.push_back (te::ChannelConfiguration::stereo());
        return b;
    }

    void getChannelNames (juce::StringArray* ins, juce::StringArray* outs) override
    {
        if (! kind().keyed)
        {
            te::Plugin::getChannelNames (ins, outs);
            return;
        }

        if (ins != nullptr)  *ins = { "Left", "Right", "Key Left", "Key Right" };
        if (outs != nullptr) *outs = { "Left", "Right" };
    }

    bool hasNameForMidiNoteNumber (int note, int, juce::String& name) override
    {
        auto n = made->noteName (note);

        if (n.empty())
            return false;

        name = str (n);
        return true;
    }

    void restorePluginStateFromValueTree (const juce::ValueTree& v) override
    {
        tracktionControls->restore (v);
        made->restoreFrom (v);
    }

    void flushPluginStateToValueTree() override
    {
        te::Plugin::flushPluginStateToValueTree();
        made->saveState();
    }

    std::unique_ptr<EditorComponent> createEditor() override
    {
        return std::make_unique<ElsewhereDeviceEditor> (*made);
    }

private:
    static juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }
    const engine::DeviceKind& kind() const             { return made->kind(); }

    const bool isNewPlugin;
    SongDevices& devices { SongDevices::of (edit) };
    std::shared_ptr<ElsewhereDevice> made;          // the engine's, kept while this shows it
    std::unique_ptr<TracktionControls> tracktionControls { std::make_unique<TracktionControls> (*this) };
};

//==============================================================================
/** The device of a type a DeviceRegistry entry makes. */
template <typename DeviceType>
std::unique_ptr<ElsewhereDevice> makeDevice (const DeviceMaking& m)    { return std::make_unique<DeviceType> (m); }

/** One of Elsewhere's devices (of a type, or any) in one of Tracktion's plug-ins; null for
    another plug-in or another type. */
template <typename DeviceType = ElsewhereDevice>
DeviceType* deviceOf (const te::Plugin* plugin)
{
    if (auto* d = dynamic_cast<const DevicePlugin*> (plugin))
        return dynamic_cast<DeviceType*> (&d->device());

    return nullptr;
}

template <typename DeviceType = ElsewhereDevice>
DeviceType* deviceOf (const te::Plugin::Ptr& plugin)     { return deviceOf<DeviceType> (plugin.get()); }

/** The first of Elsewhere's devices of a type in a track's list; null if there's none. */
template <typename DeviceType>
DeviceType* findDevice (const te::PluginList& list)
{
    for (auto* p : list)
        if (auto* d = deviceOf<DeviceType> (p))
            return d;

    return nullptr;
}

//==============================================================================
inline te::AutomatableParameter& ElsewhereDevice::getTracktionControl (size_t i) const  { return plugin().control (i); }

} // namespace elsewhere
