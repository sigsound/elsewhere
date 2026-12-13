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

namespace engine::Launching
{
    void backToArrangement (te::AudioTrack&);   // engine/adapters/Launching.h
}

namespace EngineHelpers
{
    inline bool trackHasInput (te::AudioTrack& t)
    {
        for (auto instance : t.edit.getAllInputDevices())
            if (te::isOnTargetTrack (*instance, t, 0))
                return true;

        return false;
    }

    inline bool isTrackArmed (te::AudioTrack& t)
    {
        for (auto instance : t.edit.getAllInputDevices())
            if (te::isOnTargetTrack (*instance, t, 0))
                return instance->isRecordingEnabled (t.itemID);

        return false;
    }

    /** Set on a track armed with its arm button (or from the phone), as opposed to one armed
        because it's selected: the keyboard moves on from a selected track when another is
        selected, and stays on a track armed by hand. */
    inline const juce::Identifier& armedByHandProp()    { static const juce::Identifier id ("armedByHand"); return id; }

    inline bool isArmedByHand (te::Track& t)            { return t.state.getProperty (armedByHandProp(), false); }

    inline void armTrack (te::AudioTrack& t, bool arm)
    {
        for (auto instance : t.edit.getAllInputDevices())
            if (te::isOnTargetTrack (*instance, t, 0))
                engine::edits::setRecordingEnabled (*instance, t.itemID, arm);

        engine::edits::setProperty (t.edit, t.state, armedByHandProp(), arm, false);
    }

    /** Auto arm: every MIDI input goes to this track, armed, and leaves the other tracks it was
        on, except those armed by hand (and targets that aren't tracks, such as a Session slot
        being recorded into). */
    inline void routeMidiInputsTo (te::AudioTrack& at)
    {
        auto& edit = at.edit;

        for (auto instance : edit.getAllInputDevices())
        {
            auto type = instance->getInputDevice().getDeviceType();

            if (type != te::InputDevice::physicalMidiDevice && type != te::InputDevice::virtualMidiDevice)
                continue;

            // Off every other track it was following, unless that track was armed by hand (a target
            // that isn't a track, a Session slot recording, is left alone)
            for (auto target : instance->getTargets())
                if (target != at.itemID)
                    if (auto t = te::findTrackForID (edit, target); t != nullptr && ! EngineHelpers::isArmedByHand (*t))
                        [[maybe_unused]] auto r = engine::edits::removeTarget (*instance, target, false);

            if (! instance->getTargets().contains (at.itemID))
                [[maybe_unused]] auto res = engine::edits::setTarget (*instance, at.itemID, false, false, std::nullopt);

            engine::edits::setRecordingEnabled (*instance, at.itemID, true);
        }
    }

    inline te::InputDeviceInstance* getInputOnTrack (te::AudioTrack& t)
    {
        for (auto instance : t.edit.getAllInputDevices())
            if (te::isOnTargetTrack (*instance, t, 0))
                return instance;

        return nullptr;
    }

    /** Routes the given input to a track (and only that track). */
    inline void assignInputToTrack (te::InputDeviceInstance& instance, te::AudioTrack& t)
    {
        [[maybe_unused]] auto res = engine::edits::setTarget (instance, t.itemID, true, true, 0);
    }

    inline void clearInputsFromTrack (te::AudioTrack& t)
    {
        for (auto instance : t.edit.getAllInputDevices())
            if (te::isOnTargetTrack (*instance, t, 0))
                [[maybe_unused]] auto res = engine::edits::removeTarget (*instance, t.itemID, true);
    }

    inline bool isInstrumentTrack (te::AudioTrack& t)
    {
        for (auto p : t.pluginList)
            if (p->isSynth())
                return true;

        return false;
    }

    /** Once a Session clip plays on a track, the track plays Session clips instead of
        its Arrangement clips until you go "back to arrangement". */
    inline bool isPlayingSessionClips (te::AudioTrack& t)   { return t.playSlotClips.get(); }

    inline void backToArrangement (te::AudioTrack& t)      { engine::Launching::backToArrangement (t); }

    inline bool anyTrackPlayingSessionClips (te::Edit& edit)
    {
        for (auto t : te::getAudioTracks (edit))
            if (isPlayingSessionClips (*t))
                return true;

        return false;
    }

    inline juce::Colour trackColourFor (int index)
    {
        // Muted clip palette
        static const juce::uint32 palette[] = { 0xffff9a3c, 0xfff3d34a, 0xff9ad64b, 0xff4cc9a6,
                                                0xff4fb3ff, 0xff8f7cff, 0xffe06cd8, 0xffff6b6b,
                                                0xffc9a27a, 0xff7fd1c7, 0xffb5c95a, 0xff6c8cff };
        return juce::Colour (palette[(size_t) index % std::size (palette)]);
    }

    inline void removeFXPlugins (te::AudioTrack& track)
    {
        for (auto p : track.pluginList.getPlugins())
            if (p != track.getVolumePlugin() && p != track.getLevelMeterPlugin())
                engine::edits::removeDevice (*p);
    }

    /** The instrument a new MIDI track (or an imported MIDI file) starts with: Elsewhere Poly. */
    static constexpr const char* defaultInstrumentType = "elsewherePoly";

    inline te::Plugin::Ptr insertBuiltInPlugin (te::AudioTrack& track, const juce::String& xmlType, int index = -1)
    {
        auto p = track.edit.getPluginCache().createNewPlugin (xmlType, {});

        if (p == nullptr)
        {
            // Elsewhere's own devices are made from a state tree, as the engine makes custom plug-ins
            juce::ValueTree v (te::IDs::PLUGIN);
            v.setProperty (te::IDs::type, xmlType, nullptr);
            p = track.edit.getPluginCache().createNewPlugin (v);
        }

        if (p != nullptr)
        {
            engine::edits::insertDevice (track.pluginList, p, index, nullptr);
            return p;
        }

        return {};
    }

    /** Returns the user-visible plugins on a track, i.e. everything except the
        built-in volume/pan and meter that every track carries. */
    /** Plugins Elsewhere manages itself at the end of a chain: faders, meters, the live-session tap. */
    inline bool isMixerPlugin (te::Plugin& p)
    {
        return dynamic_cast<te::VolumeAndPanPlugin*> (&p) != nullptr
            || dynamic_cast<te::LevelMeterPlugin*> (&p) != nullptr
            || p.getPluginType() == "elsewhereLiveTap";
    }

    inline juce::Array<te::Plugin*> getUserPlugins (te::Track& track)
    {
        juce::Array<te::Plugin*> result;
        te::Plugin* mixerVolume = nullptr;

        if (auto at = dynamic_cast<te::AudioTrack*> (&track))
            mixerVolume = at->getVolumePlugin();
        else if (auto ft = dynamic_cast<te::FolderTrack*> (&track))
            mixerVolume = ft->getVolumePlugin();

        // Sends, returns, meters and the fader live in the mixer, not the device chain
        for (auto p : track.pluginList)
            if (p != mixerVolume
                 && dynamic_cast<te::LevelMeterPlugin*> (p) == nullptr
                 && p->getPluginType() != "elsewhereLiveTap"
                 && dynamic_cast<te::AuxSendPlugin*> (p) == nullptr
                 && dynamic_cast<te::AuxReturnPlugin*> (p) == nullptr)
                result.add (p);

        return result;
    }

    inline juce::String formatBarsBeats (te::Edit& edit, double seconds)   { return engine::barsBeatsText (edit, te::TimePosition::fromSeconds (seconds)); }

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
