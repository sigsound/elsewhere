// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ControlSurfaceTests.h"
#include "Project.h"
#include "ControlSurfaces.h"
#include "PluginWindow.h"
#include "engine/adapters/MackieSurface.h"
#include "io/adapters/DeviceLayer.h"

namespace elsewhere::ControlSurfaceTests
{
namespace
{
    struct Log
    {
        int failures = 0;
        juce::String text;
        void check (bool ok, const juce::String& what)  { text << (ok ? "  PASS  " : "  FAIL  ") << what << "\n"; if (! ok) ++failures; }
    };

    /** Turns the message loop until a condition holds. */
    bool waitFor (std::function<bool()> condition, int ms)
    {
        auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) ms;

        while (! condition())
        {
            if (juce::Time::getMillisecondCounter() > deadline)
                return false;

            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        }

        return true;
    }

    void sendToSurface (te::Engine& engine, std::initializer_list<int> bytes)
    {
        std::vector<juce::uint8> b;
        for (auto x : bytes) b.push_back ((juce::uint8) x);
        ControlSurfaces::receive (engine, juce::MidiMessage (b.data(), (int) b.size()));
    }

    bool tracktionLists (te::Engine& engine, const juce::String& input)
    {
        for (auto& d : engine.getDeviceManager().getMidiInDevices())
            if (d->getName() == input)
                return true;

        return false;
    }
}

int run (te::Engine& engine, const juce::File& outDir)
{
    Log log;
    outDir.deleteRecursively();
    outDir.createDirectory();

    Project a (engine, Project::createProjectFolder (outDir, "A"));
    auto& editA = a.getEdit();

    //==============================================================================
    // Mackie Control
    const bool own = engine::mackie::isOwn();
    log.check (ControlSurfaces::exists (engine), "a Mackie Control surface to set up");
    log.check ((engine::mackie::getSurface() != nullptr) == own && (ControlSurfaces::findMackie (engine) == nullptr) == own,
               juce::String ("it's ") + (own ? "the engine's" : "Tracktion's"));

    if (ControlSurfaces::exists (engine))
    {
        auto wasIn = ControlSurfaces::inputPort (engine), wasOut = ControlSurfaces::outputPort (engine);
        ControlSurfaces::setInputPort (engine, {});
        ControlSurfaces::setOutputPort (engine, {});
        log.check (! ControlSurfaces::isOn (engine) && ControlSurfaces::describe (engine).startsWith ("Choose the surface's MIDI ports"),
                   "off until it has ports, and says so (" + ControlSurfaces::describe (engine) + ")");

        editA.ensureNumberOfAudioTracks (3);
        auto tracks = te::getAudioTracks (editA);
        tracks[0]->setName ("Drums");
        tracks[1]->setName ("Hidden");
        tracks[2]->setName ("Bass");
        EditViewState::setTrackHidden (*tracks[1], true);

        engine::EditSelection sm (editA);
        EditViewState vs (editA, sm);
        ControlSurfaces::attach (vs);
        ElsewhereUIBehaviour::currentEdit() = &editA;    // what the surface's transport keys act on
        log.check (ControlSurfaces::isAttached (editA), "it follows the open project");
        log.check (ControlSurfaces::channelTrack (engine, 0) == tracks[0] && ControlSurfaces::channelTrack (engine, 1) == tracks[2],
                   "hidden tracks are skipped on the faders");

        // Fader 2 to the top: that's the bass
        auto before = tracks[2]->getVolumePlugin()->getSliderPos();
        sendToSurface (engine, { 0xe1, 0x70, 0x7e });
        auto after = tracks[2]->getVolumePlugin()->getSliderPos();
        log.check (after > 0.95f && before < 0.95f, "moving a fader moves the track's (" + juce::String (before, 2) + " to " + juce::String (after, 2) + ")");

        sendToSurface (engine, { 0x90, 0x10, 0x7f });
        sendToSurface (engine, { 0x90, 0x10, 0x00 });
        log.check (tracks[0]->isMuted (false), "its mute button mutes Drums");

        sendToSurface (engine, { 0x90, 0x5e, 0x7f });
        sendToSurface (engine, { 0x90, 0x5e, 0x00 });
        auto playing = waitFor ([&] { return Playback (editA).isPlaying(); }, 2000);
        log.check (playing, "Play plays");

        if (own)
        {
            // The surface on a port of its own: off the tracks' inputs while it has it
            const juce::String port ("Elsewhere Surface Test Port");
            DeviceLayer::setTestInput (port, true);
            waitFor ([&] { return tracktionLists (engine, port); }, 2000);
            const bool listedBefore = tracktionLists (engine, port);
            ControlSurfaces::setInputPort (engine, port);
            log.check (ControlSurfaces::isOn (engine), "with a port it's on");
            const bool hidden = waitFor ([&] { return ! tracktionLists (engine, port); }, 2000);
            log.check (listedBefore && hidden, "and its port is no longer one of the tracks' inputs");

            const juce::uint8 stop[] = { 0x90, 0x5d, 0x7f, 0x90, 0x5d, 0x00 };
            DeviceLayer::sendToTestInput (port, stop, 3);
            DeviceLayer::sendToTestInput (port, stop + 3, 3);
            auto stopped = waitFor ([&] { return ! Playback (editA).isPlaying(); }, 2000);
            log.check (stopped, "and Stop on it stops");

            ControlSurfaces::setInputPort (engine, {});
            const bool back = waitFor ([&] { return tracktionLists (engine, port); }, 2000);
            log.check (back, "letting go of the port gives it back to the tracks");
            DeviceLayer::setTestInput (port, false);
        }
        // Stop goes to Tracktion's surface's own project, which it only has once it's on: borrow
        // a real MIDI input for that (the engine won't take a virtual one), if this machine has one
        else if (auto ports = ControlSurfaces::inputPorts (engine); ports.size() > 1)
        {
            ControlSurfaces::setInputPort (engine, ports[1]);
            engine.getExternalControllerManager().setCurrentEdit (&editA, ControlSurfaces::tracktionSelection() != nullptr
                                                                             ? &ControlSurfaces::tracktionSelection()->getTracktionSelection() : nullptr);
            log.check (ControlSurfaces::isOn (engine), "with a port it's on (" + ports[1] + ")");

            sendToSurface (engine, { 0x90, 0x5d, 0x7f });
            sendToSurface (engine, { 0x90, 0x5d, 0x00 });
            auto stopped = waitFor ([&] { return ! Playback (editA).isPlaying(); }, 2000);
            log.check (stopped, "and Stop stops");
        }
        else
        {
            Playback (editA).stop();
            log.text << "  SKIP  Stop (needs a MIDI input on this machine to switch the surface on)\n";
        }

        ControlSurfaces::detach (vs);
        log.check (! ControlSurfaces::isAttached (editA), "and lets go when the project closes");
        ElsewhereUIBehaviour::currentEdit() = nullptr;
        ControlSurfaces::setInputPort (engine, wasIn);
        ControlSurfaces::setOutputPort (engine, wasOut);
    }

    std::cout << "Control surface tests\n" << log.text << (log.failures == 0 ? "All passed\n" : juce::String (log.failures) + " failed\n");
    return log.failures;
}
}
