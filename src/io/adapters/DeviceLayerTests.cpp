// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "DeviceLayerTests.h"
#include "AudioMidiSettings.h"
#include "../IoTests.h"
#include "../MidiIo.h"

#include <sstream>

namespace elsewhere::DeviceLayerTests
{
namespace
{
    struct Checks
    {
        std::ostream& log;
        int failures = 0;

        void check (const juce::String& what, bool ok, const juce::String& detail = {})
        {
            log << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << (detail.isEmpty() ? juce::String() : "  (" + detail + ")") << std::endl;
            if (! ok) ++failures;
        }

        void note (const juce::String& s)   { log << "NOTE " << s << std::endl; }
    };

    template <typename Fn>
    bool waitFor (Fn&& done, int ms)
    {
        const auto until = juce::Time::getMillisecondCounter() + (juce::uint32) ms;

        while (! done())
        {
            if (juce::Time::getMillisecondCounter() > until)
                return false;

            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        }

        return true;
    }

    juce::StringArray sorted (juce::StringArray a)  { a.sort (false); return a; }

    //==============================================================================
    void audioChecks (Checks& c, te::Engine& engine)
    {
        auto& adm = engine.getDeviceManager().deviceManager;

        juce::StringArray types;
        for (auto* t : adm.getAvailableDeviceTypes())
            types.add (t->getTypeName());
        c.note ("audio device types: " + types.joinIntoString (", "));

        auto* device = adm.getCurrentAudioDevice();
        c.check ("the engine has an audio device", device != nullptr, adm.getCurrentAudioDeviceType());

        if (device == nullptr)
            return;

        c.note ("device: " + device->getName() + " (" + device->getTypeName() + ") "
                + juce::String (device->getCurrentSampleRate()) + " Hz / " + juce::String (device->getCurrentBufferSizeSamples())
                + ", latency in " + juce::String (device->getInputLatencyInSamples()) + " out " + juce::String (device->getOutputLatencyInSamples()));

        // Device names and channel names as JUCE's layer lists them, so the saved audio setup and
        // track inputs ("In 1 ...") still match
        std::unique_ptr<juce::AudioIODeviceType> juceType;
       #if JUCE_MAC
        juceType.reset (juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
       #elif JUCE_WINDOWS
        juceType.reset (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::shared));
       #endif

        juce::AudioIODeviceType* ours = nullptr;
        for (auto* t : adm.getAvailableDeviceTypes())
            if (juceType != nullptr && t->getTypeName() == juceType->getTypeName())
                ours = t;

        if (DeviceLayer::isOwn())
        {
            c.check ("runs on Elsewhere's device layer, under the same type name", ours != nullptr && types.size() == 1
                         && device->getTypeName() == ours->getTypeName(), types.joinIntoString (", "));
        }

        if (juceType != nullptr && ours != nullptr)
        {
            juceType->scanForDevices();
            ours->scanForDevices();

            for (bool inputs : { false, true })
            {
                const auto a = sorted (ours->getDeviceNames (inputs)), b = sorted (juceType->getDeviceNames (inputs));
                c.check (juce::String ("device names match JUCE's: ") + (inputs ? "inputs" : "outputs"), a == b,
                         "ours: " + a.joinIntoString (", ") + " | JUCE: " + b.joinIntoString (", "));
            }

            std::unique_ptr<juce::AudioIODevice> theirs (juceType->createDevice (device->getName(), {}));
            if (theirs != nullptr)
                c.check ("channel names match JUCE's", theirs->getOutputChannelNames() == device->getOutputChannelNames(),
                         device->getOutputChannelNames().joinIntoString (", ") + " | " + theirs->getOutputChannelNames().joinIntoString (", "));
        }

        // Audio through the device manager, as the engine, previews and the talk mic get it
        struct Counter : juce::AudioIODeviceCallback
        {
            void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outs, int numOuts, int n, const juce::AudioIODeviceCallbackContext& ctx) override
            {
                ++count;
                frames += n;
                withTime = withTime || ctx.hostTimeNs != nullptr;
                for (int ch = 0; ch < numOuts; ++ch)
                    juce::FloatVectorOperations::clear (outs[ch], n);
            }
            void audioDeviceAboutToStart (juce::AudioIODevice*) override    { started = true; }
            void audioDeviceStopped() override                              { stopped = true; }

            std::atomic<int> count { 0 };
            std::atomic<juce::int64> frames { 0 };
            std::atomic<bool> started { false }, stopped { false }, withTime { false };
        } counter;

        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        adm.addAudioCallback (&counter);
        waitFor ([] { return false; }, 1000);
        adm.removeAudioCallback (&counter);
        const auto seconds = (juce::Time::getMillisecondCounterHiRes() - t0) * 0.001;
        const auto ratio = (double) counter.frames.load() / (device->getCurrentSampleRate() * seconds);

        c.check ("callbacks through the device manager", counter.started && counter.count > 10, juce::String (counter.count.load()) + " callbacks");
        c.check ("and at the device's rate", ratio > 0.85 && ratio < 1.1, juce::String (ratio, 3));
        // Elsewhere's layer stamps each callback with the host time and can change the buffer size of a
        // shared-mode device. JUCE's shared-mode WASAPI does neither (no host time, and the buffer is
        // the device's period), so there with --juce-devices these are noted, not checked.
       #if JUCE_WINDOWS
        const bool own = DeviceLayer::isOwn();
       #else
        const bool own = true;
       #endif

        if (own)
            c.check ("with the host time", counter.withTime.load());
        else
            c.note (juce::String ("host time (JUCE's layer): ") + (counter.withTime.load() ? "yes" : "no"));
        c.check ("the engine follows the device", std::abs (engine.getDeviceManager().getSampleRate() - device->getCurrentSampleRate()) < 0.5
                                                  && engine.getDeviceManager().getBlockSize() == device->getCurrentBufferSizeSamples());

        // Restart: what the settings window does when you change the buffer size
        auto setup = adm.getAudioDeviceSetup();
        const auto oldSize = setup.bufferSize;
        setup.bufferSize = oldSize == 256 ? 512 : 256;
        const auto err = adm.setAudioDeviceSetup (setup, true);
        waitFor ([] { return false; }, 300);
        const bool changed = err.isEmpty() && adm.getCurrentAudioDevice() != nullptr
                               && adm.getCurrentAudioDevice()->getCurrentBufferSizeSamples() == setup.bufferSize;

        if (own)
            c.check ("changes buffer size", changed, err);
        else
            c.note ("buffer size change (JUCE's layer): asked " + juce::String (setup.bufferSize) + ", got "
                    + (adm.getCurrentAudioDevice() != nullptr ? juce::String (adm.getCurrentAudioDevice()->getCurrentBufferSizeSamples()) : juce::String ("no device"))
                    + (err.isNotEmpty() ? " (" + err + ")" : juce::String()));
        setup.bufferSize = oldSize;
        adm.setAudioDeviceSetup (setup, true);
        waitFor ([] { return false; }, 300);
        c.check ("and back", adm.getCurrentAudioDevice() != nullptr && adm.getCurrentAudioDevice()->getCurrentBufferSizeSamples() == oldSize);
    }

    //==============================================================================
    struct Heard : te::PhysicalMidiInputDevice::Listener
    {
        void handleIncomingMidiMessage (const juce::MidiMessage& m) override
        {
            const juce::ScopedLock sl (lock);
            messages.add (m);
        }

        int size()  { const juce::ScopedLock sl (lock); return messages.size(); }

        juce::CriticalSection lock;
        juce::Array<juce::MidiMessage> messages;
    };

    void midiChecks (Checks& c, te::Engine& engine)
    {
        auto& dm = engine.getDeviceManager();

        if (DeviceLayer::isOwn())
        {
            // Port names and IDs as JUCE lists them: tracks and control surfaces keep their inputs
            auto ids = [] (const juce::Array<juce::MidiDeviceInfo>& list)
            {
                juce::StringArray s;
                for (auto& d : list) s.add (d.name + " [" + d.identifier + "]");
                return sorted (s);
            };

            const auto ourIns = ids (DeviceLayer::midiPorts().getMidiInputs()), juceIns = ids (juce::MidiInput::getAvailableDevices());
            const auto ourOuts = ids (DeviceLayer::midiPorts().getMidiOutputs()), juceOuts = ids (juce::MidiOutput::getAvailableDevices());
            c.check ("MIDI inputs match JUCE's names and IDs", ourIns == juceIns, ourIns.joinIntoString (", ") + " | JUCE: " + juceIns.joinIntoString (", "));
            c.check ("MIDI outputs match JUCE's names and IDs", ourOuts == juceOuts, ourOuts.joinIntoString (", ") + " | JUCE: " + juceOuts.joinIntoString (", "));
        }

        auto midi = io::MidiBackend::create();
        if (midi == nullptr || ! midi->supportsVirtualPorts())
        {
            c.note ("no virtual MIDI ports here: skipping the engine loopback");
            return;
        }

        // A keyboard appears: a port another app publishes
        std::string error;
        auto keyboard = midi->createVirtualOutput ("Elsewhere Engine Loopback", error);
        c.check ("publishes a test port", keyboard != nullptr, error);
        if (keyboard == nullptr)
            return;

        auto findIn = [&dm] () -> std::shared_ptr<te::MidiInputDevice>
        {
            for (auto& d : dm.getMidiInDevices())
                if (d->getName() == "Elsewhere Engine Loopback")
                    return d;
            return {};
        };

        c.check ("the engine finds a new MIDI input by itself", waitFor ([&] { return findIn() != nullptr; }, 6000));
        auto device = findIn();
        if (device == nullptr)
            return;

        if (! device->isEnabled())
        {
            device->setEnabled (true);
            waitFor ([&] { auto d = findIn(); return d != nullptr && d->isEnabled(); }, 3000);
            device = findIn();
        }

        auto* physical = dynamic_cast<te::PhysicalMidiInputDevice*> (device.get());
        c.check ("as a physical MIDI input with its own source ID", physical != nullptr && device->getMPESourceID() != 0);

        if (physical == nullptr)
            return;

        Heard heard;
        physical->addListener (&heard);
        waitFor ([] { return false; }, 200);

        const std::uint8_t notes[] = { 0x91, 64, 90, 0x81, 64, 0 };
        const auto sentAt = juce::Time::getMillisecondCounterHiRes() * 0.001;
        keyboard->send (notes, sizeof (notes));

        c.check ("notes reach the engine's input", waitFor ([&] { return heard.size() >= 2; }, 2000), juce::String (heard.size()) + " messages");

        {
            const juce::ScopedLock sl (heard.lock);
            if (heard.messages.size() >= 2)
            {
                auto& m = heard.messages.getReference (0);
                c.check ("as the notes sent", m.isNoteOn() && m.getNoteNumber() == 64 && m.getChannel() == 2 && heard.messages[1].isNoteOff());
                const auto offset = (m.getTimeStamp() - sentAt) * 1000.0;
                // (JUCE's own layer stamps packets sent "now" wrongly, so this is only checked on ours)
                if (DeviceLayer::isOwn())
                    c.check ("timestamped on the engine's clock", offset > -2.0 && offset < 20.0, juce::String (offset, 2) + " ms");
                else
                    c.note ("timestamp offset on JUCE's layer: " + juce::String (offset, 2) + " ms");
            }
        }

        physical->removeListener (&heard);

        // And out: the engine's MIDI output, to a port another app listens on
        std::atomic<int> got { 0 };
        std::vector<std::uint8_t> last;
        std::mutex lastLock;
        auto listener = midi->createVirtualInput ("Elsewhere Engine Out", [&] (const std::uint8_t* d, std::size_t n, std::uint64_t)
        {
            std::lock_guard<std::mutex> sl (lastLock);
            last.assign (d, d + n);
            ++got;
        }, error);

        if (listener != nullptr)
        {
            listener->start();

            auto findOut = [&dm] () -> te::MidiOutputDevice*
            {
                for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                    if (auto o = dm.getMidiOutDevice (i); o != nullptr && o->getName() == "Elsewhere Engine Out")
                        return o;
                return nullptr;
            };

            c.check ("the engine finds a new MIDI output", waitFor ([&] { return findOut() != nullptr; }, 6000));

            if (auto out = findOut())
            {
                if (! out->isEnabled())
                {
                    out->setEnabled (true);
                    waitFor ([&] { auto o = findOut(); return o != nullptr && o->isEnabled(); }, 3000);
                }

                if (findOut() != nullptr)
                {
                    // Enabling opens the port on the engine's next device scan: send until it's there
                    const bool arrived = waitFor ([&]
                    {
                        if (auto now = findOut())
                            now->fireMessage (juce::MidiMessage::controllerEvent (5, 1, 77));
                        return waitFor ([&] { return got.load() > 0; }, 200);
                    }, 3000);
                    std::lock_guard<std::mutex> sl (lastLock);
                    c.check ("the engine's MIDI output sends", arrived && last == std::vector<std::uint8_t> { 0xb4, 1, 77 });
                    if (auto now = findOut())
                        now->setEnabled (false);
                }
            }
        }

        // The keyboard goes away again
        if (auto d = findIn())
            d->setEnabled (false);

        keyboard.reset();
        listener.reset();
        c.check ("the engine drops a port that's gone", waitFor ([&] { return findIn() == nullptr; }, 6000));
    }
}

int run (te::Engine& engine, const juce::File& outDir)
{
    // The layer's own tests open the interface themselves: the engine lets go of it meanwhile
    auto& adm = engine.getDeviceManager().deviceManager;
    adm.closeAudioDevice();

    std::ostringstream core;
    const int coreFailures = io::IoTests::run (core);
    std::cout << core.str();

    adm.restartLastAudioDevice();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);

    Checks c { std::cout };
    c.note ("device layer: " + DeviceLayer::describe());
    audioChecks (c, engine);
    midiChecks (c, engine);

    const int total = coreFailures + c.failures;
    std::cout << "DEVICE LAYER TESTS: " << total << " failures" << std::endl;

    if (outDir != juce::File())
    {
        outDir.createDirectory();
        outDir.getChildFile ("io-test.txt").replaceWithText (core.str());

        // What Options > Audio / MIDI Settings shows
        AudioMidiSettings settings (engine);
        settings.setSize (560, juce::jmax (420, settings.idealHeight()));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        auto image = settings.createComponentSnapshot (settings.getLocalBounds(), true, 2.0f);
        juce::FileOutputStream out (outDir.getChildFile ("audio-midi-settings.png"));
        if (out.openedOk())
        {
            out.setPosition (0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream (image, out);
        }
    }

    return total;
}

} // namespace elsewhere::DeviceLayerTests
