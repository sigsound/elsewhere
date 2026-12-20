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

        // Winding, by the engine: fast forward and rewind held, the jog wheel (and onto the
        // song's beats with snapping on)
        if (own)
        {
            Playback p (editA);
            p.stop();
            p.setPosition (4.0);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

            // (snapping, on unless the song says otherwise, a press waits half a second to wind)
            sendToSurface (engine, { 0x90, 0x5c, 0x7f });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1100);
            const bool held = p.isWinding() && p.isUserDragging();
            sendToSurface (engine, { 0x90, 0x5c, 0x00 });
            const double wound = p.getPosition();
            log.check (held && ! p.isWinding() && ! p.isUserDragging() && wound > 4.3 && wound < 4.0 + 1.2 * 6.0,
                       "holding fast forward winds the play head on, dragging it, and letting go stops (4 to " + juce::String (wound, 3) + ")");

            sendToSurface (engine, { 0x90, 0x5b, 0x7f });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (900);
            sendToSurface (engine, { 0x90, 0x5b, 0x00 });
            const double back = p.getPosition();
            log.check (back < wound - 0.1, "and rewind winds it back (" + juce::String (wound, 3) + " to " + juce::String (back, 3) + ")");

            p.setPosition (2.0);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

            for (int i = 0; i < 4; ++i)
                sendToSurface (engine, { 0xb0, 0x3c, 0x01 });

            const double jogged = p.getPosition();
            log.check (std::abs (jogged - 2.2) < 1.0e-6, "the jog wheel moves it a twentieth of a second a click (2 to " + juce::String (jogged, 4) + ")");

            // Snapping (on unless the song says otherwise), to the millisecond
            p.setPosition (2.1004);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            sendToSurface (engine, { 0xb0, 0x3c, 0x01 });
            const double snapped = p.getPosition();
            log.check (std::abs (snapped - 2.151) < 1.0e-9, "and snapping, onto the next millisecond (2.1004 to " + juce::String (snapped, 6) + ")");

            editA.getTransport().snapToTimecode = false;
            p.setPosition (2.1004);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            sendToSurface (engine, { 0xb0, 0x3c, 0x01 });
            const double free = p.getPosition();
            log.check (std::abs (free - 2.1504) < 1.0e-9, "and with snapping off, not (2.1004 to " + juce::String (free, 6) + ")");
            editA.getTransport().snapToTimecode = true;
            p.setPosition (0.0);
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
