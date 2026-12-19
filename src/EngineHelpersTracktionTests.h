// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/adapters/Launching.h"

namespace elsewhere
{
//==============================================================================
/**
    For the checks: the helpers that build and read songs through Tracktion's tracks, inputs
    and devices, as the app had them before it worked the song by id. The checks still make
    songs this way until they're reference tests (15h-7).
*/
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

    inline void removeFXPlugins (te::AudioTrack& track)
    {
        for (auto p : track.pluginList.getPlugins())
            if (p != track.getVolumePlugin() && p != track.getLevelMeterPlugin())
                engine::edits::removeDevice (*p);
    }

    inline te::Plugin::Ptr insertBuiltInPlugin (te::AudioTrack& track, const juce::String& xmlType, int index = -1)
    {
        return engine::edits::addDevice (track.pluginList, xmlType, index);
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

}
}
