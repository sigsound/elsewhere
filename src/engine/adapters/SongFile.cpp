// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongFile.h"
#include "MidiLearn.h"
#include "EditHistory.h"
#include "SongState.h"
#include "../SongUpgrades.h"
#include "../TreeXml.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine::SongFile
{
namespace
{
    /** The song read from text with its names brought up to date (those from before
        Elsewhere was renamed), from the song's own XML or Tracktion's binary form. */
    juce::ValueTree readAsIs (const void* data, size_t size, std::string& reason)
    {
        if (size == 0)
        {
            reason = "it's empty";
            return {};
        }

        if (auto node = Xml::read (std::string_view (static_cast<const char*> (data), size), &reason))
        {
            node = upgrades::renameTandemNames (std::move (node));

            if (node->hasType ("EDIT"))
                return toValueTree (*node);

            reason = "it isn't a song";
            return {};
        }

        if (auto binary = juce::ValueTree::readFromData (data, size); binary.hasType (te::IDs::EDIT))
        {
            int renamed = 0;
            auto node = upgrades::renameTandemNames (toNode (binary), &renamed);
            return renamed > 0 ? toValueTree (*node) : binary;
        }

        return {};
    }

    /** A tree read from text brought up to date: the song's own, or Tracktion's binary form
        (which starts with a byte no XML file can). */
    juce::ValueTree fromData (const void* data, size_t size, std::string* error)
    {
        std::string reason;
        auto state = readAsIs (data, size, reason);

        if (! state.isValid())
        {
            if (error != nullptr)
                *error = reason;

            return {};
        }

        // (from formats older than Elsewhere; leaves a current song as it is)
        return te::updateLegacyEdit (state);
    }
}

juce::ValueTree read (const juce::File& file, std::string* error)
{
    juce::MemoryBlock data;

    if (! file.loadFileAsData (data))
    {
        if (error != nullptr)
            *error = "can't open " + file.getFullPathName().toStdString();

        return {};
    }

    return fromData (data.getData(), data.getSize(), error);
}

bool isSong (const juce::File& file)
{
    juce::MemoryBlock data;
    std::string reason;
    return file.existsAsFile() && file.loadFileAsData (data) && readAsIs (data.getData(), data.getSize(), reason).isValid();
}

juce::ValueTree read (const juce::MemoryBlock& data, std::string* error)
{
    return fromData (data.getData(), data.getSize(), error);
}

bool write (te::Edit& edit, const juce::File& file, std::string* error)
{
    if (edit.isSaveInhibited())
    {
        if (error != nullptr)
            *error = "the song is being changed for a moment";

        return false;
    }

    // Devices and controls put what they hold into the song (the engine's copy follows)
    edit.flushState();
    file.getParentDirectory().createDirectory();
    return Xml::writeFile (songOf (edit), file.getFullPathName().toStdString(), error);
}

bool save (te::Edit& edit, const juce::File& file, bool warnOfFailure)
{
    if (file == juce::File())
        return false;

    // What the edit keeps for its control surfaces goes into the song too
    te::CustomControlSurface::saveAllSettings (edit.engine);
    midiLearn::saveMappings (edit);

    std::string error;

    if (! write (edit, file, &error))
    {
        // (nothing to say when the song's being changed for a moment: it's saved next time)
        if (warnOfFailure && ! edit.isSaveInhibited())
        {
            juce::String message ("Elsewhere couldn't save \"" + edit.getName() + "\" to " + file.getFullPathName() + ".");

            if (! file.getParentDirectory().hasWriteAccess() || (file.existsAsFile() && ! file.hasWriteAccess()))
                message << "\n\nThe file or its folder can't be written to.";

            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't save", message);
        }

        return false;
    }

    edit.resetChangedStatus();
    return true;
}

} // namespace elsewhere::engine::SongFile
