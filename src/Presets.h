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

    // A device here is a SongDevice (as the views hold one) or a device's own host (DeviceHost,
    // for its panel): each gives its folder, makes a preset and takes one

    /** Presets are grouped per device, e.g. Presets/Reverb or Presets/Serum. */
    template <typename Device>
    juce::File getPresetFolder (const Device& d)
    {
        return getRoot().getChildFile ("Presets").getChildFile (juce::File::createLegalFileName (d.presetFolder().trim()));
    }

    template <typename Device>
    juce::Array<juce::File> getPresets (const Device& d)
    {
        auto files = getPresetFolder (d).findChildFiles (juce::File::findFiles, false,
                                                         juce::String ("*") + presetExtension + ";*" + Legacy::presetExtension);
        files.sort();
        return files;
    }

    /** Saves a device's preset to a file: what the engine keeps of it (its node, and every control's
        value), written by the engine. */
    template <typename Device>
    bool savePresetTo (const Device& d, const juce::File& file)
    {
        auto preset = d.preset();
        return preset != nullptr && engine::Xml::writeFile (*preset, file.getFullPathName().toStdString());
    }

    /** Saves a device's preset by name, in its folder (see getPresetFolder). */
    template <typename Device>
    bool savePreset (const Device& d, const juce::String& name)
    {
        auto folder = getPresetFolder (d);
        folder.createDirectory();
        return savePresetTo (d, folder.getChildFile (juce::File::createLegalFileName (name) + presetExtension));
    }

    /** Puts a saved preset on a device, as one step to undo; false if it can't be read or is
        another kind of device's. */
    template <typename Device>
    bool loadPreset (Device&& d, const juce::File& f)
    {
        auto xml = juce::XmlDocument::parse (f);

        if (xml == nullptr)
            return false;

        auto v = Legacy::upgradeIdentifiers (juce::ValueTree::fromXml (*xml));
        OldEffects::upgrade (v);
        return d.putPreset (v);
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
