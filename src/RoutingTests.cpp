// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RoutingTests.h"
#include "EngineHelpersTracktionTests.h"
#include "Export.h"
#include "ExportTracktionTests.h"
#include "Project.h"
#include "Routing.h"
#include "RoutingTracktionTests.h"
#include "MixingTracktionTests.h"
#include "TrackHeader.h"
#include "devices/CompressorDevice.h"
#include "engine/adapters/DevicePluginTracktionTests.h"

namespace elsewhere::RoutingTests
{
namespace
{
    struct Log
    {
        int failures = 0;
        juce::String text;
        void check (bool ok, const juce::String& what)  { text << (ok ? "  PASS  " : "  FAIL  ") << what << "\n"; if (! ok) ++failures; }
    };

    void writeSine (const juce::File& f, double seconds, float freq, float level)
    {
        f.getParentDirectory().createDirectory();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> out (f.createOutputStream().release());
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (out.get(), 48000.0, 1, 24, {}, 0));

        if (w == nullptr)
            return;

        out.release();
        juce::AudioBuffer<float> b (1, (int) (48000.0 * seconds));

        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, level * std::sin ((float) i * freq));

        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }

    juce::AudioBuffer<float> readAll (const juce::File& f)
    {
        juce::AudioFormatManager m;
        m.registerBasicFormats();
        juce::AudioBuffer<float> b;

        if (std::unique_ptr<juce::AudioFormatReader> r (m.createReaderFor (f)); r != nullptr)
        {
            b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
            r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
        }

        return b;
    }

    /** Level in dB of the left channel between two times. */
    float levelDb (const juce::AudioBuffer<float>& b, double from, double to)
    {
        auto s = juce::jlimit (0, b.getNumSamples(), (int) (from * 48000.0));
        auto e = juce::jlimit (0, b.getNumSamples(), (int) (to * 48000.0));
        return e > s ? juce::Decibels::gainToDecibels (b.getRMSLevel (0, s, e - s), -150.0f) : -150.0f;
    }

    te::ClipPosition secs (double a, double b)  { return { { te::TimePosition::fromSeconds (a), te::TimePosition::fromSeconds (b) }, {} }; }

    /** Renders what an export plan would write, waiting for it. */
    void render (te::Edit& edit, Export::Plan& plan)
    {
        plan.folder.createDirectory();

        // As the export's queue renders them, waited for here
        juce::ignoreUnused (edit);
        engine::RenderQueue::renderAndWait (plan.jobs);
    }

    juce::AudioBuffer<float> renderMix (te::Edit& edit, const juce::File& folder, const juce::String& name)
    {
        Export::Settings s;
        s.tails = false;
        s.format = Export::Format::wav;
        s.bitDepth = 32;
        s.sampleRate = 48000.0;
        engine::EditSelection selection (edit);
        engine::OpenSong song (edit, selection);
        auto plan = Export::plan (song, s, folder, name);
        render (edit, plan);
        return readAll (plan.mixFile);
    }

    void set (ElsewhereDevice::Param& p, float v)     { p.param().setParameter (v, juce::sendNotificationSync); }
}

int run (te::Engine& engine, const juce::File& outDir)
{
    Log log;
    outDir.deleteRecursively();
    outDir.createDirectory();

    auto editFile = Project::createProjectFolder (outDir, "Routing");
    auto samples = editFile.getParentDirectory().getChildFile ("Samples/Imported");
    writeSine (samples.getChildFile ("kick.wav"), 1.0, 0.008f, 0.8f);
    writeSine (samples.getChildFile ("bass.wav"), 2.0, 0.02f, 0.25f);
    writeSine (samples.getChildFile ("pad.wav"), 2.0, 0.05f, 0.25f);

    Project p (engine, editFile);
    auto& edit = p.getEdit();
    auto& um = edit.getUndoManager();
    engine::EditSelection selection (edit);
    engine::OpenSong song (edit, selection);
    auto getOutputName = [&song] (te::Track& t) { return SongMixer::outputName (song, t.itemID.getRawID()); };
    auto renders = p.getFolder().getChildFile ("Renders");

    // Kick (the first second only), Bass and Pad (two seconds each)
    edit.ensureNumberOfAudioTracks (3);
    auto tracks = te::getAudioTracks (edit);
    auto& kick = *tracks[0];
    auto& bass = *tracks[1];
    auto& pad = *tracks[2];
    kick.setName ("Kick");
    bass.setName ("Bass");
    pad.setName ("Pad");
    kick.insertWaveClip ("kick", samples.getChildFile ("kick.wav"), secs (0, 1), false);
    bass.insertWaveClip ("bass", samples.getChildFile ("bass.wav"), secs (0, 2), false);
    pad.insertWaveClip ("pad", samples.getChildFile ("pad.wav"), secs (0, 2), false);
    auto ret = Mixing::createReturnTrack (edit);

    for (auto plugin : edit.getMasterPluginList().getPlugins())
        if (dynamic_cast<te::VolumeAndPanPlugin*> (plugin) == nullptr && dynamic_cast<te::LevelMeterPlugin*> (plugin) == nullptr)
            plugin->deleteFromParent();

    // A compressor on the bass, set to clamp down hard on anything it hears
    auto plugin = DeviceRegistry::create (edit, CompressorDevice::xmlTypeName);
    auto comp = deviceOf<CompressorDevice> (plugin.get());
    log.check (comp != nullptr, "a compressor to key");

    if (comp == nullptr)
        return 1;

    bass.pluginList.insertPlugin (plugin, 0, nullptr);
    set (comp->threshold, -40.0f);
    set (comp->ratio, 30.0f);
    set (comp->attack, 1.0f);
    set (comp->release, 20.0f);
    set (comp->autoGain, 0.0f);
    set (comp->model, (float) CompressorDevice::clean);

    // Which routes are offered
    log.check (Routing::canSidechain (*plugin), "the compressor takes a key");
    log.check (Routing::canSidechainFrom (*plugin, kick), "the bass can hear the kick");
    log.check (! Routing::canSidechainFrom (*plugin, bass), "but not itself");
    log.check (ret != nullptr && ! Routing::canSidechainFrom (*plugin, *ret), "nor a return, which the bass sends into");

    um.beginNewTransaction();
    Routing::setSidechain (*plugin, &kick);
    log.check (Routing::getSidechainSource (*plugin) == &kick && plugin->getNumWires() == 4, "keyed from the kick, its channels wired in (" + juce::String (plugin->getNumWires()) + " wires)");
    log.check (Routing::getSidechainTargets (kick).contains (plugin.get()), "and the kick knows what it keys");

    auto kickComp = DeviceRegistry::create (edit, CompressorDevice::xmlTypeName);
    kick.pluginList.insertPlugin (kickComp, 0, nullptr);
    log.check (! Routing::canSidechainFrom (*kickComp, bass), "a compressor on the kick can't hear the bass now: that would loop");
    kickComp->deleteFromParent();

    // Audio: the kick keys the bass but isn't heard itself (the pad waits for the bus, below)
    pad.setMute (true);
    Routing::setNoOutput (kick);
    log.check (getOutputName (kick) == "No Output", "a track can have no output (" + getOutputName (kick) + ")");

    {
        auto mix = renderMix (edit, renders, "keyed");
        auto under = levelDb (mix, 0.2, 0.9), free = levelDb (mix, 1.3, 1.9);
        log.check (free > -20.0f && under < free - 12.0f, "the bass ducks while the kick plays (" + juce::String (under, 1) + " dB, then " + juce::String (free, 1) + " dB)");
    }

    set (comp->listen, 1.0f);
    {
        auto mix = renderMix (edit, renders, "listen");
        auto keyLevel = levelDb (mix, 0.2, 0.9), after = levelDb (mix, 1.3, 1.9);
        log.check (keyLevel > -10.0f && after < -60.0f, "Listen plays the key in place of the track (" + juce::String (keyLevel, 1) + " dB, then " + juce::String (after, 1) + " dB)");
    }
    set (comp->listen, 0.0f);

    um.beginNewTransaction();
    Routing::setSidechain (*plugin, nullptr);
    log.check (Routing::getSidechainSource (*plugin) == nullptr && plugin->getNumWires() == 0, "the key comes off");
    {
        auto mix = renderMix (edit, renders, "unkeyed");
        auto first = levelDb (mix, 0.2, 0.9), second = levelDb (mix, 1.3, 1.9);
        log.check (std::abs (first - second) < 1.5f, "without it the bass compresses evenly, and the silent kick isn't heard (" + juce::String (first, 1) + ", " + juce::String (second, 1) + " dB)");
    }

    um.undo();
    log.check (Routing::getSidechainSource (*plugin) == &kick, "undo puts the key back");
    plugin->setEnabled (false);

    // Buses
    pad.setMute (false);
    auto bus = Routing::createBus (edit);
    log.check (bus != nullptr && bus->getName() == "Bus" && Routing::isBus (*bus), "a new bus");

    if (bus == nullptr)
        return log.failures;

    log.check (te::getAllTracks (edit).indexOf (bus) < te::getAllTracks (edit).indexOf (ret), "placed before the returns");
    Routing::setOutput (pad, bus);
    log.check (pad.getOutput().outputsToDestTrack (*bus) && getOutputName (pad) == juce::String::fromUTF8 ("\xe2\x86\x92 Bus"), "the pad plays into it (" + getOutputName (pad) + ")");
    log.check (! Routing::canOutputTo (*bus, pad), "the bus can't play back into the pad");

    auto padComp = DeviceRegistry::create (edit, CompressorDevice::xmlTypeName);
    pad.pluginList.insertPlugin (padComp, 0, nullptr);
    log.check (! Routing::canSidechainFrom (*padComp, *bus) && Routing::canSidechainFrom (*padComp, kick), "the pad's devices can't hear the bus (the pad is in it), but can hear the kick");
    padComp->deleteFromParent();

    {
        auto before = levelDb (renderMix (edit, renders, "bus"), 0.2, 1.9);
        bus->setMute (true);
        auto muted = levelDb (renderMix (edit, renders, "busmuted"), 0.2, 1.9);
        bus->setMute (false);
        bass.setMute (true);
        auto padOnly = levelDb (renderMix (edit, renders, "padonly"), 0.2, 1.9);
        bass.setMute (false);
        log.check (padOnly > -30.0f && muted < before - 1.0f, "the pad is heard through the bus: muting the bus takes it out ("
                     + juce::String (before, 1) + " dB, " + juce::String (muted, 1) + " muted, pad alone " + juce::String (padOnly, 1) + ")");
    }

    // Stems: what reaches Main. The pad is in the bus's; the kick, with no output, isn't one
    Export::Settings s;
    s.what = Export::What::stems;
    s.tails = false;
    s.format = Export::Format::wav;
    s.bitDepth = 32;
    {
        juce::String detail;
        log.check (Export::tracktionWay::sameAsTracktion (song, s.range, detail), "stems, tracks playing to nothing and range by id, as Tracktion's way (" + detail + ")");
    }
    auto plan = Export::plan (song, s, renders, "Song");
    juce::StringArray names;
    for (auto& job : plan.jobs)
        names.add (job.destination().getFileNameWithoutExtension());
    log.check (names.joinIntoString (", ") == "01 Bass, 02 Bus, 03 A Reverb", "stems: " + names.joinIntoString (", "));

    render (edit, plan);
    auto busStem = readAll (plan.folder.getChildFile ("02 Bus.wav"));
    log.check (levelDb (busStem, 0.2, 1.9) > -30.0f, "the bus stem has the pad in it (" + juce::String (levelDb (busStem, 0.2, 1.9), 1) + " dB)");

    um.beginNewTransaction();
    Routing::setOutput (pad, nullptr);
    log.check (getOutputName (pad) == "Main" && ! Routing::getFeeders (*bus).contains (&pad), "and back to Main");

    // Moving tracks into and out of a group (dragging headers, or Move to Group)
    {
        const auto retBus = Mixing::getReturnBus (*ret);
        auto hasSend = [retBus] (te::Track& t) { return Mixing::findSend (t, retBus) != nullptr; };
        using Mixing::TrackDrop;

        um.beginNewTransaction();
        auto group = Mixing::groupTracks (edit, { &kick });
        log.check (group != nullptr && kick.getParentTrack() == group && hasSend (bass), "a group with the kick in it; the bass sends on its own");

        log.check (! Mixing::canMoveTracks (edit, { group }, kick, TrackDrop::after), "a group can't go inside itself");
        log.check (! Mixing::canMoveTracks (edit, { &bass }, *ret, TrackDrop::after) && Mixing::canMoveTracks (edit, { &bass }, *ret, TrackDrop::before),
                   "tracks can go just before the returns but not among them");
        log.check (! Mixing::canMoveTracks (edit, { &bass }, pad, TrackDrop::into), "only groups take tracks into them");

        um.beginNewTransaction();
        Mixing::moveTracks (edit, { &bass }, *group, TrackDrop::into);
        auto inGroup = group->getAllSubTracks (false);
        log.check (bass.getParentTrack() == group && inGroup.indexOf (&bass) == 1 && ! hasSend (bass),
                   "dropped on the group, the bass goes in after the kick and sends through the group");

        um.beginNewTransaction();
        Mixing::moveTracks (edit, { &bass }, *group, TrackDrop::after);
        auto top = te::getTopLevelTracks (edit);
        log.check (bass.getParentTrack() == nullptr && top.indexOf (&bass) == top.indexOf (group) + 1 && hasSend (bass),
                   "dropped after the group, it comes out with its own send again");

        um.beginNewTransaction();
        Mixing::moveTracks (edit, { &pad, &bass }, kick, TrackDrop::before);
        inGroup = group->getAllSubTracks (false);
        log.check (inGroup.size() == 3 && inGroup[0] == &bass && inGroup[1] == &pad && inGroup[2] == &kick && ! hasSend (pad),
                   "two at once, dropped before the kick, keep their order and join the group");

        // Undoing a move between groups makes new track objects, so find them again
        const auto bassID = bass.itemID, padID = pad.itemID;
        um.undo();
        auto bassNow = te::findTrackForID (edit, bassID), padNow = te::findTrackForID (edit, padID);
        log.check (bassNow != nullptr && padNow != nullptr && bassNow->getParentTrack() == nullptr && padNow->getParentTrack() == nullptr
                     && hasSend (*bassNow) && hasSend (*padNow),
                   "undo takes them back out, sends and all");
    }

    // Auto arm: the MIDI keyboard follows the selected instrument track, and stays on one armed by hand
    {
        auto& dm = engine.getDeviceManager();
        const juce::String keysName ("Routing Test Keys");
        auto findKeys = [&]() -> te::MidiInputDevice*
        {
            for (auto& d : dm.getMidiInDevices())
                if (d->getName() == keysName)
                    return d.get();
            return nullptr;
        };

        if (findKeys() == nullptr)
        {
            [[maybe_unused]] auto r = dm.createVirtualMidiDevice (keysName);
            dm.rescanMidiDeviceList();
            dm.dispatchPendingUpdates();
        }

        if (auto keys = findKeys())
            keys->setEnabled (true);


        Playback (edit).connect();

        juce::Array<te::AudioTrack*> synths;
        for (int i = 0; i < 3; ++i)
        {
            auto t = edit.insertNewAudioTrack (te::TrackInsertPoint (nullptr, te::getAudioTracks (edit).getLast()), nullptr);
            EngineHelpers::insertBuiltInPlugin (*t, EngineHelpers::defaultInstrumentType, 0);
            synths.add (t.get());
        }

        auto& a = *synths[0];
        auto& b = *synths[1];
        auto& c = *synths[2];
        log.check (a.pluginList.size() > 0 && a.pluginList[0]->getPluginType() == juce::String ("elsewherePoly") && EngineHelpers::isInstrumentTrack (a),
                   "a new MIDI track's instrument is Elsewhere Poly");

        te::InputDeviceInstance* keys = nullptr;
        for (auto instance : edit.getAllInputDevices())
            if (instance->getInputDevice().getName() == keysName)
                keys = instance;

        // (With --no-audio the device manager isn't started, so there's no MIDI to route)
        if (keys == nullptr && dm.getMidiInDevices().empty())
            log.text << "  SKIP  the keyboard following the selection: no MIDI devices with --no-audio\n";
        else
            log.check (keys != nullptr, "a MIDI keyboard to follow the selection");

        if (keys != nullptr)
        {
            auto on = [&] (te::AudioTrack& t) { return keys->getTargets().contains (t.itemID) && keys->isRecordingEnabled (t.itemID); };

            EngineHelpers::routeMidiInputsTo (a);
            log.check (on (a), "selecting a track puts the keyboard on it, armed");

            EngineHelpers::routeMidiInputsTo (b);
            log.check (on (b) && ! keys->getTargets().contains (a.itemID), "selecting the next moves the keyboard there");

            EngineHelpers::routeMidiInputsTo (a);
            log.check (on (a) && ! keys->getTargets().contains (b.itemID), "and back again, with nothing to undo first");

            EngineHelpers::armTrack (a, true);
            EngineHelpers::routeMidiInputsTo (c);
            log.check (on (c) && on (a), "a track armed by hand keeps the keyboard when another is selected");

            EngineHelpers::routeMidiInputsTo (b);
            log.check (on (b) && on (a) && ! keys->getTargets().contains (c.itemID), "while the selected one moves on");

            EngineHelpers::armTrack (a, false);
            EngineHelpers::routeMidiInputsTo (c);
            log.check (on (c) && ! keys->getTargets().contains (a.itemID) && ! keys->getTargets().contains (b.itemID),
                       "disarmed, it lets the keyboard go");
        }
    }

    std::cout << "Routing tests\n" << log.text << (log.failures == 0 ? "All passed\n" : juce::String (log.failures) + " failed\n");
    return log.failures;
}
}
