// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "Hosted.h"
#include "LegacyNames.h"
#include "OldEffects.h"
#include "devices/DeviceBase.h"
#include "engine/TreeXml.h"
#include "engine/adapters/ValueTreeMirror.h"

namespace elsewhere
{
//==============================================================================
/** Device presets and project templates, stored under ~/Music/Elsewhere Projects. */
namespace Library
{
    inline juce::File getRoot()
    {
        auto music = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
        return Legacy::preferExisting (music.getChildFile ("Elsewhere Projects"), music.getChildFile ("Tandem Projects"));
    }

    inline juce::File getTemplatesFolder()      { return getRoot().getChildFile ("Templates"); }
    inline juce::File getDefaultTemplate()
    {
        auto f = getTemplatesFolder().getChildFile ("Default.elsewhere");
        auto legacy = f.withFileExtension (Legacy::projectExtension);
        return (! f.existsAsFile() && legacy.existsAsFile()) ? legacy : f;
    }

    //==============================================================================
    // Device presets
    inline constexpr const char* presetExtension = ".elsewherepreset";

    /** Presets are grouped per device, e.g. Presets/Reverb or Presets/Serum. */
    inline juce::File getPresetFolder (te::Plugin& p)
    {
        auto key = p.getName();

        if (auto* d = hosted::descriptionOf (p))
            key = d->manufacturerName + " " + d->name;

        return getRoot().getChildFile ("Presets").getChildFile (juce::File::createLegalFileName (key.trim()));
    }

    inline juce::Array<juce::File> getPresets (te::Plugin& p)
    {
        auto files = getPresetFolder (p).findChildFiles (juce::File::findFiles, false,
                                                         juce::String ("*") + presetExtension + ";*" + Legacy::presetExtension);
        files.sort();
        return files;
    }

    /** Saves a device's preset to a file: what the engine keeps of it (its node, and every control's
        value), written by the engine (engine::song::presetOf). */
    inline bool savePresetTo (te::Plugin& p, const juce::File& file)
    {
        p.flushPluginStateToValueTree();      // (a hosted plug-in's settings, from the plug-in)
        engine::EditSongWriter w (p.edit);
        auto* node = w.nodeFor (p.state);

        if (node == nullptr)
            return false;

        // Every control's value, as a device doesn't keep one at its default
        std::vector<engine::song::PresetValue> values;

        for (auto param : p.getAutomatableParameters())
            values.push_back ({ param->paramID.toStdString(), engine::toText (juce::var (SongControl (*param).current())) });

        return engine::Xml::writeFile (*engine::song::presetOf (*node, values), file.getFullPathName().toStdString());
    }

    /** Saves a device's preset by name, in its folder (see getPresetFolder). */
    inline bool savePreset (te::Plugin& p, const juce::String& name)
    {
        auto folder = getPresetFolder (p);
        folder.createDirectory();
        return savePresetTo (p, folder.getChildFile (juce::File::createLegalFileName (name) + presetExtension));
    }

    /** Puts a saved preset on a device, as one step to undo. One of Elsewhere's devices (or
        Tracktion's own kinds) has it put back by the engine on its node (engine::song::putPreset);
        a hosted plug-in, or one of Tracktion's instruments, is given its settings by
        Tracktion's plug-in. */
    inline bool loadPreset (te::Plugin& p, const juce::File& f)
    {
        auto xml = juce::XmlDocument::parse (f);

        if (xml == nullptr)
            return false;

        auto v = Legacy::upgradeIdentifiers (juce::ValueTree::fromXml (*xml));
        OldEffects::upgrade (v);

        if (! v.isValid() || v[te::IDs::type].toString() != p.state[te::IDs::type].toString())
            return false;

        p.edit.getUndoManager().beginNewTransaction ("Load preset");

        auto setControls = [&p] (const std::vector<engine::song::PresetValue>& values)
        {
            for (auto param : p.getAutomatableParameters())
                for (auto& value : values)
                    if (param->paramID.toStdString() == value.id)
                        SongControl (*param).set (juce::String (value.value).getFloatValue());
        };

        auto listed = [] (const juce::ValueTree& preset)
        {
            std::vector<engine::song::PresetValue> values;
            auto params = preset.getChildWithName ("ELSEWHERE_PARAMS");

            for (auto item : params)
                values.push_back ({ item["id"].toString().toStdString(), item["value"].toString().toStdString() });

            return values;
        };

        if (hosted::isHosted (p)
             || dynamic_cast<te::FourOscPlugin*> (&p) != nullptr
             || dynamic_cast<te::SamplerPlugin*> (&p) != nullptr)
        {
            auto pluginState = v.createCopy();
            pluginState.removeChild (pluginState.getChildWithName ("ELSEWHERE_PARAMS"), nullptr);
            p.restorePluginStateFromValueTree (pluginState);

            if (! hosted::isHosted (p))
                setControls (listed (v));

            return true;
        }

        engine::EditSongWriter w (p.edit);

        if (auto* node = w.nodeFor (p.state))
        {
            const bool own = deviceOf<ElsewhereDevice> (&p) != nullptr;
            setControls (engine::song::putPreset (w, *node, *engine::toNode (v), own));
            return true;
        }

        return false;
    }

    //==============================================================================
    // Project templates

    /** Removes audio clips (whose files wouldn't exist in a new project) from an edit's state. */
    inline void stripAudioClips (juce::ValueTree v)
    {
        for (int i = v.getNumChildren(); --i >= 0;)
        {
            auto child = v.getChild (i);

            if (child.hasType (te::IDs::AUDIOCLIP))
                v.removeChild (i, nullptr);
            else
                stripAudioClips (child);
        }
    }

    inline bool saveTemplate (const juce::File& savedEditFile, const juce::File& destination)
    {
        auto xml = juce::XmlDocument::parse (savedEditFile);

        if (xml == nullptr)
            return false;

        auto v = juce::ValueTree::fromXml (*xml);
        stripAudioClips (v);
        destination.getParentDirectory().createDirectory();

        if (auto out = v.createXml())
            return out->writeTo (destination);

        return false;
    }

    inline juce::Array<juce::File> getTemplates()
    {
        auto files = getTemplatesFolder().findChildFiles (juce::File::findFiles, false, Legacy::projectWildcard (".elsewhere"));
        files.sort();
        return files;
    }
}

} // namespace elsewhere
