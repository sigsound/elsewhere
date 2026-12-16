#pragma once

#include "Common.h"
#include "engine/SongUpgrades.h"
#include "engine/adapters/EditHistory.h"
#include "engine/adapters/ValueTreeMirror.h"

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere was called Tandem until version 0.17. Projects, presets, templates and settings
    saved under the old name still open: these helpers translate the old names as they're read.

    A project keeps the extension it was created with (an old "Song.tandem" goes on saving
    backups and collaboration snapshots as .tandem), so a shared folder stays consistent.
    Collaborators all need a version from after the rename, though: the device and property
    names inside the file changed.
*/
namespace Legacy
{
    inline constexpr const char* projectExtension = ".tandem";
    inline constexpr const char* presetExtension  = ".tandempreset";

    /** Renames Tandem-era identifiers in a saved preset or part of a song: node types
        ("TANDEM_COMMENTS"), properties ("tandemSavedBy") and device types ("tandemDrums"),
        as the engine does (engine::upgrades). Returns the upgraded tree, a new one if
        anything was renamed. (Songs are upgraded as they're read: engine::SongFile.) */
    inline juce::ValueTree upgradeIdentifiers (juce::ValueTree v)
    {
        int renamed = 0;
        auto node = engine::upgrades::renameTandemNames (engine::toNode (v), &renamed);
        return renamed > 0 ? engine::toValueTree (*node) : v;
    }

    /** An attribute of a project file read without loading it, under its new or old name. */
    inline juce::String getAttribute (const juce::XmlElement& xml, const juce::String& name)
    {
        if (xml.hasAttribute (name))
            return xml.getStringAttribute (name);

        return xml.getStringAttribute ("tandem" + name.fromFirstOccurrenceOf ("elsewhere", false, false));
    }

    /** The folder to use: the new one, unless only the Tandem-era one exists (so existing
        projects, templates and presets stay where people put them). */
    inline juce::File preferExisting (const juce::File& folder, const juce::File& legacyFolder)
    {
        return (! folder.exists() && legacyFolder.isDirectory()) ? legacyFolder : folder;
    }

    /** "*.elsewhere;*.tandem": project files, including ones saved before the rename. */
    inline juce::String projectWildcard (const juce::String& extension)
    {
        return "*" + extension + ";*" + projectExtension;
    }

    /** Moves the app's own data (settings, plug-in list, downloaded sound packs) from the Tandem
        folders to the Elsewhere ones, the first time Elsewhere starts. */
    inline void moveAppFolders()
    {
        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);

        auto move = [] (const juce::File& from, const juce::File& to)
        {
            if (from.isDirectory() && ! to.exists())
                from.moveFileTo (to);
        };

        move (base.getChildFile ("Tandem"), base.getChildFile ("Elsewhere"));
       #if JUCE_MAC
        move (base.getChildFile ("Application Support/Tandem"), base.getChildFile ("Application Support/Elsewhere"));
       #endif
    }
}

} // namespace elsewhere
