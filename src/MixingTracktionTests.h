// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Mixing.h"

namespace elsewhere
{
//==============================================================================
/**
    Return tracks, solo and meters on Tracktion's tracks, as the app did them before it worked
    on the song by id: kept for the checks that compare against them, and that build songs
    with them.
*/
namespace Mixing
{
    inline int getReturnBus (const te::Track& t)
    {
        return engine::returnBusOf (t);
    }

    inline juce::Array<te::AudioTrack*> getReturnTracks (te::Edit& edit)
    {
        juce::Array<te::AudioTrack*> result;

        for (auto t : te::getAudioTracks (edit))
            if (isReturnTrack (*t))
                result.add (t);

        return result;
    }

    inline juce::Array<int> getReturnBuses (te::Edit& edit)
    {
        juce::Array<int> buses;

        for (auto t : getReturnTracks (edit))
            buses.addIfNotAlreadyThere (getReturnBus (*t));

        buses.sort();
        return buses;
    }

    /** A click on a track's solo button. Solos add up, so soloing a
        guitar and then its return plays both. Cmd-click solos just this track (or, when it's
        already the only one, un-solos it). */
    inline void clickSolo (te::Track& track)
    {
        engine::edits::clickSolo (track, juce::ModifierKeys::currentModifiers.isCommandDown());
    }

    inline te::LevelMeterPlugin* findMeter (te::Track& t)
    {
        for (auto p : t.pluginList)
            if (auto m = dynamic_cast<te::LevelMeterPlugin*> (p))
                return m;

        return nullptr;
    }

    /** Creates return track A, B, C... with a reverb or delay already loaded. */
    inline te::AudioTrack* createReturnTrack (te::Edit& edit)
    {
        auto buses = getReturnBuses (edit);
        int bus = 0;
        while (buses.contains (bus))
            ++bus;

        if (bus >= 8)
            return nullptr;

        // Returns live at the end of the track list
        auto track = engine::edits::insertNewAudioTrack (edit, nullptr, te::getAllTracks (edit).getLast());

        if (track == nullptr)
            return nullptr;

        bool isReverb = bus % 2 == 0;
        auto name = busLetter (bus) + " " + (isReverb ? "Reverb" : "Delay");
        engine::edits::setProperty (track->edit, track->state, returnBusProp, bus, false);
        engine::edits::setName (*track, name);
        engine::edits::setColour (*track, juce::Colour (0xff8b8e94));
        edit.setAuxBusName (bus, name);

        engine::edits::addDevice (track->pluginList, te::AuxReturnPlugin::xmlTypeName, 0, nullptr,
                                  [bus] (juce::ValueTree& v) { v.setProperty (te::IDs::busNum, bus, nullptr); });

        // Elsewhere's Reverb or Tape Echo, fully wet as a return should be
        if (auto* fx = engine::edits::addDevice (track->pluginList, isReverb ? "elsewhereReverb" : "elsewhereEcho", 1))
        {

            for (auto param : fx->getAutomatableParameters())
            {
                if (param->paramID == "mix" || param->paramID == "echo")
                    SongControl (*param).set (param->getValueRange().getEnd());
                else if (param->paramID == "dry")
                    SongControl (*param).set (param->getValueRange().getStart());
            }
        }

        ensureSendsOnAllTracks (edit);
        return track.get();
    }
}

} // namespace elsewhere
