// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Mackie.h"

/**
    Mackie Control through the engine: the engine's desk (engine/MackieDesk.h) on the surface's
    own MIDI ports, opened through the device layer (and kept out of the tracks' inputs), and
    following the open song: its tracks on the faders, its transport, markers and the device
    picked last. What it asks for is done to the song as the app does it.

    With Tracktion's engine (--tracktion-engine) or JUCE's device layer (--juce-devices),
    Tracktion's own surface is used, through its surface manager.
*/
namespace elsewhere::engine::mackie
{
    /** The name a Mackie Control surface goes by, and its ports are kept under. */
    inline constexpr const char* surfaceName = "Mackie Control Universal";

    /** Whether the engine's surface is used (else Tracktion's). */
    bool isOwn();

    //==============================================================================
    /** A Mackie Control surface on MIDI ports, following a song. Message thread. */
    class EngineSurface final
    {
    public:
        /** A surface whose ports are kept under this name. */
        EngineSurface (te::Engine&, const juce::String& name);
        ~EngineSurface();

        /** The ports chosen (empty for none), kept for next time. */
        juce::String getInputPort() const;
        juce::String getOutputPort() const;
        void setInputPort (const juce::String&);
        void setOutputPort (const juce::String&);

        /** The MIDI ports there are to choose from. */
        static juce::StringArray getInputPorts();
        static juce::StringArray getOutputPorts();

        /** On once it hears its input port. */
        bool isOn() const;

        /** Follows a song: the tracks it shows on its faders are those `isVisible` says. */
        void attach (te::Edit&, engine::EditSelection*, std::function<bool (const te::Track&)> isVisible);
        void detach();
        te::Edit* getEdit() const;

        /** The song's tracks on the faders, in order, and how many there are. */
        te::Track* getChannelTrack (int index) const;
        int getNumChannels() const;

        /** As if the surface sent this (for tests). */
        void receive (const std::uint8_t* data, std::size_t size);

        /** For tests: whether there's anything still to do (what came in, or what the
            surface shows later), and catching up with the song now. */
        bool isWaiting() const;
        void follow();

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;

        JUCE_DECLARE_NON_COPYABLE (EngineSurface)
    };

    /** The app's surface (if the engine's is used), made at launch and gone at shutdown. */
    void addSurface (te::Engine&);
    void removeSurface();
    EngineSurface* getSurface();

    //==============================================================================
    /** For tests: the engine's Mackie Control protocol (engine/Mackie.h) as a Tracktion
        surface, told what to show as Tracktion's surface is, to compare the two. */
    te::ControlSurface* createSurface (te::ExternalControllerManager&);

    /** For tests: whether one of those has something still to show later (a timer running,
        or its displays to send). */
    bool isWaiting (te::ControlSurface&);
}
