// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "DevicePresets.h"
#include "EditSongWriter.h"
#include "HostedSound.h"
#include "SongDevice.h"
#include "../../Hosted.h"
#include "../../devices/DeviceBase.h"

namespace elsewhere::presets
{
namespace
{
    const engine::Node* nodeOf (const engine::song::Writer& w, uint64_t device)     { return SongDevice::find (w.root(), device); }

    te::Plugin::Ptr pluginOf (te::Edit& edit, uint64_t device)
    {
        return te::findPluginForID (edit, te::EditItemID::fromRawID (device));
    }

    juce::String makerAndName (const juce::PluginDescription& d)    { return d.manufacturerName + " " + d.name; }
}

juce::String folderOf (te::Edit& edit, uint64_t device)
{
    auto& devices = SongDevices::of (edit);

    if (auto sound = devices.findSound (device))
        return makerAndName (sound->getDescription());

    if (auto name = devices.nameOf (device))
        return *name;

    if (auto p = pluginOf (edit, device))
    {
        auto* d = hosted::descriptionOf (*p);
        return d != nullptr ? makerAndName (*d) : p->getName();
    }

    return {};
}

std::unique_ptr<engine::Node> presetOf (te::Edit& edit, uint64_t device)
{
    // Every control's value, as a device doesn't keep one at its default
    std::vector<engine::song::PresetValue> values;
    auto add = [&] (const std::string& id, float value) { values.push_back ({ id, engine::toText (juce::var (value)) }); };

    if (auto d = SongDevices::of (edit).findDevice (device))
    {
        d->saveState();

        for (size_t i = 0; i < d->getNumControls(); ++i)
            add (d->getEngineControl (i).getId(), d->getEngineControl (i).get());
    }
    else if (auto p = pluginOf (edit, device))
    {
        p->flushPluginStateToValueTree();      // (a hosted plug-in's settings, from the plug-in)

        for (auto* param : p->getAutomatableParameters())
            add (param->paramID.toStdString(), SongControl (*param).current());
    }

    engine::EditSongWriter w (edit);
    auto* node = nodeOf (w, device);
    return node != nullptr ? engine::song::presetOf (*node, values) : nullptr;
}

bool put (te::Edit& edit, uint64_t device, const juce::ValueTree& preset)
{
    engine::EditSongWriter w (edit);
    auto* node = nodeOf (w, device);

    if (node == nullptr || ! preset.isValid() || preset[te::IDs::type].toString().toStdString() != node->get ("type"))
        return false;

    edit.getUndoManager().beginNewTransaction ("Load preset");

    // A hosted plug-in's told its settings itself: the song has them from it as it's saved
    auto settings = [&]
    {
        auto v = preset.createCopy();
        v.removeChild (v.getChildWithName ("ELSEWHERE_PARAMS"), nullptr);
        return v;
    };

    auto& devices = SongDevices::of (edit);

    if (auto sound = devices.findSound (device))
    {
        sound->restoreState (settings());
        return true;
    }

    if (devices.findDevice (device) != nullptr)
    {
        engine::song::putPreset (w, *node, *engine::toNode (preset), true);
        return true;
    }

    auto p = pluginOf (edit, device);

    if (p == nullptr)
        return false;

    if (hosted::isHosted (*p))
    {
        p->restorePluginStateFromValueTree (settings());
        return true;
    }

    const auto notKept = engine::song::putPreset (w, *node, *engine::toNode (preset), false);

    for (auto* param : p->getAutomatableParameters())
        for (auto& value : notKept)
            if (param->paramID.toStdString() == value.id)
                SongControl (*param).set (juce::String (value.value).getFloatValue());

    return true;
}

} // namespace elsewhere::presets
