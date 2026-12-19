// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <JuceHeader.h>
#include "LambdaTimer.h"

namespace te = tracktion;
using namespace tracktion::literals;
using namespace std::literals;

namespace elsewhere
{
//==============================================================================
/** Small helpers around Tracktion Engine that the UI uses in many places. */
/** "Finder" on a Mac, "Explorer" on Windows: for "Show in ..." menu items. */
inline juce::String fileManagerName()
{
   #if JUCE_MAC
    return "Finder";
   #elif JUCE_WINDOWS
    return "Explorer";
   #else
    return "File Manager";
   #endif
}

// Where a time falls as "bar.beat.sixteenth", from the song's tempo as the engine reads it
// (engine/adapters/SongTempo.h, which needs this file)
namespace engine
{
    juce::String barsBeatsText (const te::Edit&, te::TimePosition);

    class EditSelection;    // what's selected (engine/adapters/EditSelection.h)
}

// Song edits made through the engine (engine/adapters/EditSongWriter.h, which needs this file)
namespace engine::edits
{
    bool insertDevice (te::PluginList&, const te::Plugin::Ptr&, int index, engine::EditSelection*);
    te::Plugin* addDevice (te::PluginList&, const juce::String& type, int index, engine::EditSelection* = nullptr,
                           const std::function<void (juce::ValueTree&)>& setUp = {});
    te::Plugin* addHostedDevice (te::PluginList&, const juce::PluginDescription&, int index, engine::EditSelection* = nullptr);
    void removeDevice (te::Plugin&);
    void setProperty (te::Edit&, const juce::ValueTree&, const juce::Identifier&, const juce::var&, bool undoable);
    void removeProperty (te::Edit&, const juce::ValueTree&, const juce::Identifier&, bool undoable);
    void appendChild (te::Edit&, const juce::ValueTree& parent, const juce::ValueTree& child, bool undoable);
    void removeChild (te::Edit&, const juce::ValueTree& child, bool undoable);
    tl::expected<te::InputDeviceInstance::Destination*, juce::String>
        setTarget (te::InputDeviceInstance&, te::EditItemID, bool only, bool undoable, std::optional<int> index);
    juce::Result removeTarget (te::InputDeviceInstance&, te::EditItemID, bool undoable);
    void setRecordingEnabled (te::InputDeviceInstance&, te::EditItemID, bool);
    void setLoopRange (te::Edit&, te::TimeRange);
    void setLooping (te::Edit&, bool);
    void setPunching (te::Edit&, bool);
}

namespace EngineHelpers
{
    /** Set on a track armed with its arm button (or from the phone), as opposed to one armed
        because it's selected: the keyboard moves on from a selected track when another is
        selected, and stays on a track armed by hand. */
    inline const juce::Identifier& armedByHandProp()    { static const juce::Identifier id ("armedByHand"); return id; }

    inline juce::Colour trackColourFor (int index)
    {
        // Muted clip palette
        static const juce::uint32 palette[] = { 0xffff9a3c, 0xfff3d34a, 0xff9ad64b, 0xff4cc9a6,
                                                0xff4fb3ff, 0xff8f7cff, 0xffe06cd8, 0xffff6b6b,
                                                0xffc9a27a, 0xff7fd1c7, 0xffb5c95a, 0xff6c8cff };
        return juce::Colour (palette[(size_t) index % std::size (palette)]);
    }

    /** The instrument a new MIDI track (or an imported MIDI file) starts with: Elsewhere Poly. */
    static constexpr const char* defaultInstrumentType = "elsewherePoly";

    /** Whether a device type is one Elsewhere keeps itself at the end of a chain: the fader,
        the meter and the live-session tap. */
    inline bool isMixerDeviceType (const juce::String& type)
    {
        return type == "volume" || type == "level" || type == "elsewhereLiveTap";
    }

    /** Turns an engine extension list ("wav;aif;mid") into a file-chooser pattern ("*.wav;*.aif;*.mid"). */
    inline juce::String toWildcards (const juce::String& extensions)
    {
        auto list = juce::StringArray::fromTokens (extensions, ";", {});
        list.removeEmptyStrings();

        for (auto& e : list)
            e = "*." + e.trim().trimCharactersAtStart ("*.");

        return list.joinIntoString (";");
    }

    inline juce::String formatTime (double seconds)
    {
        auto ms = juce::roundToInt (seconds * 1000.0);
        return juce::String::formatted ("%d:%02d.%03d", ms / 60000, (ms / 1000) % 60, ms % 1000);
    }
}

//==============================================================================
/** Things that need to reach up to the application (e.g. to open another project). */
struct AppActions
{
    virtual ~AppActions() = default;
    virtual void newProject() = 0;
    virtual void newMasteringProject() = 0;
    virtual void openProject() = 0;
    virtual void openProject (const juce::File&) = 0;
    virtual void saveProject() = 0;
    virtual void saveProjectAs() = 0;
    virtual void exportAudio() = 0;
    virtual void exportSeveralProjects() = 0;
    virtual void importSession() = 0;
    virtual void exportDawProject() = 0;
    virtual void showAudioSettings() = 0;
    virtual void showPluginManager() = 0;
    virtual void showControlSurfaces() = 0;
};

} // namespace elsewhere

#include "Playback.h"
