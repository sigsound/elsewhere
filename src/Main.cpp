// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MainComponent.h"
#include "ProjectAudioTests.h"
#include "TakesTests.h"
#include "MidiLanesTests.h"
#include "RoutingTests.h"
#include "EngineHelpersTracktionTests.h"
#include "ControlSurfaceTests.h"
#include "Routing.h"
#include "devices/CompressorDevice.h"
#include "devices/OrganicDevice.h"
#include "MidiLanes.h"
#include "ExportTests.h"
#include "MasteringTests.h"
#include "Export.h"
#include "ExportBatch.h"
#include "Mastering.h"
#include "PluginWindow.h"
#include "KnownPlugins.h"
#include "PluginManagerView.h"
#include "Mixing.h"
#include "PluginScanner.h"
#include "HostedFormat.h"
#include "HostTests.h"
#include "Presets.h"
#include "Comments.h"
#include "devices/DeviceTests.h"
#include "devices/DrumKits.h"
#include "PluginTests.h"
#include "platform/MacDockIcon.h"
#include "AboutWindow.h"
#include "Updater.h"
#include "DawProject.h"
#include "DawProjectTests.h"
#include "AafTests.h"
#include "ImportInspector.h"
#include "AbletonTests.h"
#include "CubaseTests.h"
#include "PerfTest.h"
#include "RecordTests.h"
#include "Showcase.h"
#include "SomewhereBeat.h"
#include "devices/SomewhereControlDevice.h"
#include "io/adapters/AudioMidiSettings.h"
#include "io/adapters/DeviceLayerTests.h"
#include "engine/adapters/Meters.h"
#include "engine/adapters/EngineTests.h"
#include "engine/adapters/StretchedClips.h"
#include "engine/adapters/LivePlayback.h"
#include "engine/adapters/RenderPlanning.h"
#include "engine/adapters/RenderQueue.h"
#include "engine/adapters/MidiLearn.h"
#include "engine/adapters/MackieSurface.h"
#include "engine/adapters/InputSettings.h"
#include "engine/adapters/AudioDevices.h"
#include "engine/adapters/FileInfo.h"

namespace elsewhere
{
//==============================================================================
class MainWindow : public juce::DocumentWindow
{
public:
    MainWindow() : DocumentWindow ("Elsewhere", Colours::background, DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
        setResizable (true, false);
        setResizeLimits (900, 600, 10000, 10000);
    }

    std::function<void()> onClose;
    void closeButtonPressed() override { if (onClose) onClose(); }
};

//==============================================================================
namespace ReleaseShots
{
    /** A beat folder as Somewhere exports it: four bars at 92 BPM, drums on three pads (made here),
        chords on Haze and a line on Poly, and the stems. For the release screenshots. */
    inline juce::File writeDemoBeat (const juce::File& parent)
    {
        constexpr double rate = 44100.0, bpm = 92.0;
        constexpr int steps = 64;
        const double stepSeconds = 60.0 / bpm / 4.0;
        const int length = (int) (steps * stepSeconds * rate) + (int) rate;

        auto folder = parent.getChildFile ("Beats/2026-11-27 10.30.00 Sunday Beat 92bpm");
        folder.deleteRecursively();
        folder.getChildFile ("Sounds").createDirectory();

        auto writeWav = [] (const juce::File& f, const juce::AudioBuffer<float>& b)
        {
            f.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> out (f.createOutputStream().release());
            if (auto w = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (out.get(), rate, 1, 16, {}, 0)))
            {
                out.release();
                w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            }
        };

        // The one-shots
        juce::Random rng (7);
        auto shot = [&] (int which)
        {
            juce::AudioBuffer<float> b (1, (int) (rate * 0.5));
            float phase = 0.0f, last = 0.0f;
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const float t = (float) i / (float) rate;
                float v = 0.0f;
                if (which == 0)
                {
                    phase += juce::MathConstants<float>::twoPi * (45.0f + 75.0f * std::exp (-t * 30.0f)) / (float) rate;
                    v = 0.9f * std::sin (phase) * std::exp (-t * 7.0f);
                }
                else if (which == 1)
                {
                    phase += juce::MathConstants<float>::twoPi * 185.0f / (float) rate;
                    v = (0.5f * (rng.nextFloat() * 2.0f - 1.0f) + 0.4f * std::sin (phase) * std::exp (-t * 25.0f)) * std::exp (-t * 14.0f);
                }
                else
                {
                    const float n = rng.nextFloat() * 2.0f - 1.0f;
                    v = 0.5f * (n - last) * std::exp (-t * 60.0f);
                    last = n;
                }
                b.setSample (0, i, v);
            }
            return b;
        };

        const char* names[] = { "Kick", "Snare", "Hat" };
        std::vector<std::vector<std::pair<int, int>>> hits (3);     // step, velocity
        for (int bar = 0; bar < 4; ++bar)
        {
            for (int st : { 0, 7, 10 })   hits[0].push_back ({ bar * 16 + st, st == 0 ? 120 : 96 });
            for (int st : { 4, 12 })      hits[1].push_back ({ bar * 16 + st, 110 });
            for (int st = 0; st < 16; st += 2) hits[2].push_back ({ bar * 16 + st, st % 4 == 0 ? 100 : 70 });
        }
        if (! hits[1].empty()) hits[1].push_back ({ 63, 80 });

        juce::MidiMessageSequence drums;
        for (int pad = 0; pad < 3; ++pad)
        {
            auto one = shot (pad);
            writeWav (folder.getChildFile ("Sounds/0" + juce::String (pad + 1) + " " + names[pad] + ".wav"), one);

            juce::AudioBuffer<float> stem (1, length);
            stem.clear();
            for (auto [st, vel] : hits[(size_t) pad])
            {
                const int at = (int) (st * stepSeconds * rate);
                stem.addFrom (0, at, one, 0, 0, juce::jmin (one.getNumSamples(), length - at), (float) vel / 127.0f);
                drums.addEvent (juce::MidiMessage::noteOn (10, 36 + pad, (juce::uint8) vel), st * 24);
                drums.addEvent (juce::MidiMessage::noteOff (10, 36 + pad), st * 24 + 12);
            }
            writeWav (folder.getChildFile ("0" + juce::String (pad + 1) + " " + names[pad] + ".wav"), stem);
        }

        auto writeMidi = [] (const juce::File& f, juce::MidiMessageSequence seq)
        {
            seq.updateMatchedPairs();
            juce::MidiFile mf;
            mf.setTicksPerQuarterNote (96);
            mf.addTrack (seq);
            f.deleteFile();
            juce::FileOutputStream out (f);
            mf.writeTo (out);
        };
        writeMidi (folder.getChildFile ("Beat.mid"), drums);

        // Chords on Haze, a line on Poly
        const std::vector<std::vector<int>> chords = { { 57, 60, 64, 67 }, { 53, 57, 60, 64 }, { 48, 55, 60, 64 }, { 55, 59, 62, 67 } };
        const std::vector<int> line = { 69, 72, 76, 74, 72, 69, 67, 64, 65, 69, 72, 69, 67, 64, 62, 64,
                                        64, 67, 72, 71, 67, 64, 62, 60, 62, 67, 71, 74, 71, 67, 62, 59 };
        juce::MidiMessageSequence haze, poly, all;
        for (int bar = 0; bar < 4; ++bar)
            for (int n : chords[(size_t) bar])
            {
                haze.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 84), bar * 384);
                haze.addEvent (juce::MidiMessage::noteOff (1, n), bar * 384 + 372);
            }
        for (size_t i = 0; i < line.size(); ++i)
        {
            poly.addEvent (juce::MidiMessage::noteOn (1, line[i], (juce::uint8) (i % 2 == 0 ? 100 : 76)), (int) i * 48);
            poly.addEvent (juce::MidiMessage::noteOff (1, line[i]), (int) i * 48 + 36);
        }
        all.addSequence (haze, 0); all.addSequence (poly, 0);
        writeMidi (folder.getChildFile ("Keys 17.mid"), haze);
        writeMidi (folder.getChildFile ("Keys 18.mid"), poly);
        writeMidi (folder.getChildFile ("Keys.mid"), all);

        // The keys' stem: the chords as soft sines, so the stem track has a shape
        {
            juce::AudioBuffer<float> stem (1, length);
            stem.clear();
            for (int bar = 0; bar < 4; ++bar)
                for (int n : chords[(size_t) bar])
                {
                    const double hz = 440.0 * std::pow (2.0, (n - 69) / 12.0);
                    const int at = (int) (bar * 16 * stepSeconds * rate), len = (int) (16 * stepSeconds * rate);
                    for (int i = 0; i < len && at + i < length; ++i)
                    {
                        const float env = juce::jmin (1.0f, (float) i / 2000.0f) * std::exp (-(float) i / (float) rate * 1.2f);
                        stem.addSample (0, at + i, 0.12f * env * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / rate));
                    }
                }
            writeWav (folder.getChildFile ("17 Keys Haze Pastel Mall.wav"), stem);
        }

        folder.getChildFile ("beat.somewhere.json").replaceWithText (R"j({"app":"Somewhere","format":1,"bpm":92,"swing":0,"patterns":[1,1,1,1],"steps":64,"sender":"Somewhere",
  "keysSound":"Haze Pastel Mall","keysPad":17,"keysPads":[17,18],
  "keysSynth":{"pad":17,"synth":"Haze","patch":1,"patchName":"Pastel Mall"},
  "keysSynths":[{"pad":17,"synth":"Haze","patch":1,"patchName":"Pastel Mall"},{"pad":18,"synth":"Poly","patch":0}],
  "sounds":[{"pad":1,"name":"Kick","file":"Sounds/01 Kick.wav"},{"pad":2,"name":"Snare","file":"Sounds/02 Snare.wav"},{"pad":3,"name":"Hat","file":"Sounds/03 Hat.wav"}]})j");
        return folder;
    }
}

class ElsewhereApplication : public juce::JUCEApplication,
                          public AppActions,
                          private juce::MenuBarModel,
                          private juce::ChangeListener,
                          private juce::DarkModeSettingListener
{
public:
    const juce::String getApplicationName() override       { return "Elsewhere"; }
    const juce::String getApplicationVersion() override    { return ELSEWHERE_VERSION; }
    bool moreThanOneInstanceAllowed() override
    {
        // Plug-in scan helpers run alongside the main app
        // (dev snapshot runs too, so they work while you have Elsewhere open)
        auto args = getCommandLineParameterArray();
        return args.contains (PluginScanner::scanArg) || args.contains ("--snapshot") || args.contains ("--collab-test") || args.contains ("--net-test")
                || args.contains ("--live-test") || args.contains ("--device-test") || args.contains ("--plugin-test") || args.contains ("--clap-test") || args.contains ("--vst3-test") || args.contains ("--au-test")
                || args.contains ("--somewhere-test") || args.contains ("--render-kits")
                || args.contains ("--dawproject-test") || args.contains ("--aaf-test") || args.contains ("--import-test")
                || args.contains ("--ableton-test") || args.contains ("--cubase-test") || args.contains ("--perf-test") || args.contains ("--benchmark") || args.contains ("--song-check") || args.contains ("--record-test")
                || args.contains ("--project-audio-test") || args.contains ("--takes-test") || args.contains ("--midi-lanes-test") || args.contains ("--routing-test") || args.contains ("--surfaces-test") || args.contains ("--export-test")
                || args.contains ("--mastering-test") || args.contains ("--accessibility-test") || args.contains ("--showcase") || args.contains ("--update-test")
                || args.contains ("--io-test") || args.contains ("--engine-test");
    }

    void initialise (const juce::String& commandLine) override
    {
        if (getCommandLineParameterArray().contains (PluginScanner::scanArg))
        {
           #if JUCE_MAC
            juce::Process::setDockIconVisible (false);
           #endif
            // Scan once the message loop is running: some plug-ins wait for it while they start up,
            // and fail to load in a helper that never runs it, though they load fine in Elsewhere
            juce::MessageManager::callAsync ([this]
            {
                setApplicationReturnValue (PluginScanner::runChildScan (getCommandLineParameterArray()));
                quit();
            });
            return;
        }

        juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);
        setDockIconFromBundle();

        // Automated test runs get their own settings (~/Library/Elsewhere Test), so they can never
        // touch your recent projects, audio setup or plug-in list
        isTestRun = commandLine.contains ("--snapshot") || commandLine.contains ("--showcase") || commandLine.contains ("--collab-test") || commandLine.contains ("--net-test")
                     || commandLine.contains ("--live-test") || commandLine.contains ("--device-test") || commandLine.contains ("--plugin-test") || commandLine.contains ("--clap-test") || commandLine.contains ("--vst3-test") || commandLine.contains ("--au-test")
                     || commandLine.contains ("--somewhere-test") || commandLine.contains ("--render-kits")
                     || commandLine.contains ("--dawproject-test") || commandLine.contains ("--aaf-test")
                     || commandLine.contains ("--import-test") || commandLine.contains ("--ableton-test")
                     || commandLine.contains ("--cubase-test") || commandLine.contains ("--project-audio-test")
                     || commandLine.contains ("--takes-test") || commandLine.contains ("--midi-lanes-test") || commandLine.contains ("--routing-test") || commandLine.contains ("--surfaces-test") || commandLine.contains ("--export-test")
                     || commandLine.contains ("--mastering-test") || commandLine.contains ("--accessibility-test") || commandLine.contains ("--update-test")
                     || commandLine.contains ("--io-test") || commandLine.contains ("--engine-test");   // a normal window for Somewhere tests: use with --open <copy>

        // Dev aid: --perf-test <project.elsewhere> <outDir> [buffer] [seconds] times audio callbacks
        // on its own engine (no audio device) and quits
        // Dev aid: --benchmark <outDir> [--quick] [--against <file>] measures the engine
        // against Tracktion, live and rendering (see PerfTest.h), and quits
        if (commandLine.contains ("--benchmark"))
        {
            setApplicationReturnValue (PerfTest::benchmark (getCommandLineParameterArray()));
            quit();
            return;
        }

        // Dev aid: --song-check <song> <outDir> renders and plays a real song on both engines and
        // compares them (see PerfTest.h), and quits
        if (commandLine.contains ("--song-check"))
        {
            setApplicationReturnValue (PerfTest::songCheck (getCommandLineParameterArray()));
            quit();
            return;
        }

        if (commandLine.contains ("--perf-test"))
        {
            setApplicationReturnValue (PerfTest::run (getCommandLineParameterArray()));
            quit();
            return;
        }

        // Dev aid: --record-test <outDir> records a known signal through its own engine (no audio
        // device), checks what landed on disk and on the timeline, and quits
        if (commandLine.contains ("--record-test"))
        {
            setApplicationReturnValue (RecordTests::run (getCommandLineParameterArray()) == 0 ? 0 : 1);
            quit();
            return;
        }

        // The engine's audio worker threads join the interface's audio workgroup, so macOS
        // schedules them as part of the real-time audio work (on Apple Silicon, on performance
        // cores, by its deadline). Without it, a worker woken late made the whole buffer late:
        // pops across the mix in big projects
        te::EditPlaybackContext::enableAudioWorkgroup (true);

        // Settings and sound packs saved while the app was called Tandem move to the new folders
        if (! isTestRun)
            Legacy::moveAppFolders();

        // (runs side by side each have their own folder: "Elsewhere Test 2" for ELSEWHERE_TEST_FOLDER=2)
        const auto testFolder = ("Elsewhere Test " + juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_FOLDER", {}).retainCharacters ("0123456789")).trim();
        const auto appFolder = isTestRun ? testFolder : juce::String ("Elsewhere");

        appLog = std::make_unique<AppLog> (appFolder);
        ElsewhereUIBehaviour::alertsLogged() = isTestRun;
        engine = std::make_unique<te::Engine> (appFolder, std::make_unique<ElsewhereUIBehaviour>(), std::make_unique<ElsewhereEngineBehaviour> (! commandLine.contains ("--no-audio")));
        Settings::current() = &engine->getPropertyStorage().getPropertiesFile();    // (Tracktion's file until 15h, see Settings)
        Export::registerMp3Encoder (*engine);
        KnownPlugins::load (*engine);                           // the plug-ins found, as Elsewhere keeps them
        elsewhere::engine::StretchedClips::install (*engine);   // stretched clips' sound made by the engine
        elsewhere::engine::RenderQueue::installForFiles();      // bounces and freezes rendered by the engine
        elsewhere::engine::LivePlayback::install (*engine);     // songs played live by the engine, where it can
        elsewhere::engine::mackie::addSurface (*engine);        // Mackie Control surfaces driven by the engine

        // Test runs start from the default layout, but on the Session grid with its scenes
        // (the snapshot steps were written for that)
        if (isTestRun)
        {
            auto& props = Settings::file();

            auto keys = props.getAllProperties().getAllKeys();   // a copy: removing changes the original

            for (auto& k : keys)
                if (k.startsWith ("layout.") || k.startsWith ("workspace") || k == "editMode")
                    props.removeValue (k);

            props.setValue (ViewLayout::key ("view"), (int) ViewLayout::MainView::session);
            props.setValue (ViewLayout::key ("scenes"), true);
        }

        // Test runs keep the dark theme so their snapshots stay comparable
        if (! isTestRun)
        {
            A11y::refresh();
            applyAppearance (false);
            juce::Desktop::getInstance().addDarkModeSettingListener (this);
            systemSettingsWatcher.onChange = [this] { systemAccessibilityChanged(); };
            systemSettingsWatcher.startTimer (1000);
        }

        // Dev aid: --plugin-test <outDir> checks the installed test plug-ins and quits
        if (commandLine.contains ("--plugin-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (PluginTests::run (*engine, juce::File (args[args.indexOf ("--plugin-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        // Dev aid: --clap-test, --vst3-test or --au-test <outDir> checks hosting that format with the
        // installed Surge XT and quits
        for (auto [flag, format] : { std::pair { "--clap-test", PluginFormats::clap },
                                     std::pair { "--vst3-test", PluginFormats::vst3 },
                                     std::pair { "--au-test", PluginFormats::audioUnit } })
        {
            if (commandLine.contains (flag))
            {
                auto args = getCommandLineParameterArray();
                setApplicationReturnValue (HostTests::run (*engine, juce::File (args[args.indexOf (flag) + 1]), format) == 0 ? 0 : 1);
                quit();
                return;
            }
        }

        // Dev aid: --render-kits <outDir> writes the synthesised drum kits as FLAC files (for the
        // shared sound library, sounds/catalog.json) and quits
        if (commandLine.contains ("--render-kits"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (renderKits (juce::File (args[args.indexOf ("--render-kits") + 1])) ? 0 : 1);
            quit();
            return;
        }

        // Dev aid: --input-check listens to the audio interface as it is set up for real, and
        // prints what arrives on each input and what reaches a track given the third one. Quits.
        if (commandLine.contains ("--input-check"))
        {
            auto wait = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };
            wait (1500);
            enableAllChannels();
            wait (700);

            if (auto* d = engine::AudioDevices::getSetup (*engine).getCurrentAudioDevice())
                std::cout << "DEVICE " << d->getName() << " rate=" << d->getCurrentSampleRate() << " buffer=" << d->getCurrentBufferSizeSamples()
                          << " ins=" << d->getActiveInputChannels().countNumberOfSetBits() << std::endl;

            auto edit = te::createEmptyEdit (*engine, juce::File::createTempFile (".tracktionedit"));
            edit->ensureNumberOfAudioTracks (1);
            auto track = te::getAudioTracks (*edit).getFirst();
            engine::edits::setVolumeDb (*edit->getMasterVolumePlugin(), -100.0f);   // (listen, don't play)
            Playback (*edit).connect();

            for (auto wave : engine::AudioDevices::getAudioInputs (*engine))
                engine::setInputMonitor (*wave, engine::inputs::Monitor::automatic);

            int mono = 0;
            for (auto wave : engine::AudioDevices::getAudioInputs (*engine))
                if (wave->getChannels().size() == 1 && ++mono == 3)
                {
                    [[maybe_unused]] auto res = engine::edits::setTarget (*edit, *wave, track->itemID, true, true, 0);
                    [[maybe_unused]] auto armed = engine::edits::setRecordingEnabled (*edit, *wave, track->itemID, true);
                    std::cout << "TRACK input=" << wave->getName() << std::endl;
                }

            edit->dispatchPendingUpdatesSynchronously();
            wait (500);

            auto waves = engine::AudioDevices::getAudioInputs (*engine);
            std::vector<std::unique_ptr<engine::Meters::InputTap>> clients;
            for (auto wave : waves)
                clients.push_back (std::make_unique<engine::Meters::InputTap> (*wave));

            std::unique_ptr<engine::Meters::Tap> trackTap;
            if (auto meter = track->getLevelMeterPlugin())
                trackTap = std::make_unique<engine::Meters::Tap> (*meter);

            std::vector<float> peak (clients.size(), -200.0f);
            float trackPeak = -200.0f;

            for (int i = 0; i < 60; ++i)
            {
                wait (50);
                for (size_t c = 0; c < clients.size(); ++c)
                    peak[c] = juce::jmax (peak[c], clients[c]->takeLevel (0));
                if (trackTap != nullptr)
                    trackPeak = juce::jmax (trackPeak, trackTap->takeLevel (0));
            }

            for (size_t c = 0; c < clients.size(); ++c)
                std::cout << "INPUT " << waves[(int) c]->getName() << " peak=" << juce::String (peak[c], 1) << " dB" << std::endl;
            std::cout << "TRACK peak=" << juce::String (trackPeak, 1) << " dB" << std::endl;

            clients.clear();
            trackTap.reset();

            edit.reset();
            quit();
            return;
        }

        // Dev aid: --device-test <outDir> checks the DSP of Elsewhere's built-in devices and quits
        if (commandLine.contains ("--device-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (DeviceTests::run (*engine, juce::File (args[args.indexOf ("--device-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        // Dev aid: --io-test <outDir> checks the audio and MIDI device layer (src/io) and the
        // engine running on it, and quits
        if (commandLine.contains ("--io-test"))
        {
            auto args = getCommandLineParameterArray();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (500);   // let the device open
            setApplicationReturnValue (DeviceLayerTests::run (*engine, juce::File (args[args.indexOf ("--io-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        // Dev aid: --engine-test <outDir> [--projects <dir>] [--device-baseline <file>] checks Elsewhere's own engine (src/engine)
        // against JUCE and Tracktion, and quits
        if (commandLine.contains ("--engine-test"))
        {
            auto args = getCommandLineParameterArray();
            auto projects = args.indexOf ("--projects");
            auto baseline = args.indexOf ("--device-baseline");
            setApplicationReturnValue (EngineTests::run (*engine, juce::File (args[args.indexOf ("--engine-test") + 1]),
                                                         projects >= 0 ? juce::File (args[projects + 1]) : juce::File(),
                                                         baseline >= 0 ? juce::File (args[baseline + 1]) : juce::File()) == 0 ? 0 : 1);
            quit();
            return;
        }

        // Dev aid: --dawproject-test <outDir> checks DAWproject import/export and quits
        // Dev aid: --import-test <session file> <outDir> imports a Pro Tools, AAF or DAWproject file
        // and lists what came across
        if (commandLine.contains ("--import-test"))
        {
            auto args = getCommandLineParameterArray();
            auto i = args.indexOf ("--import-test");
            setApplicationReturnValue (ImportInspector::run (*engine, juce::File (args[i + 1]), juce::File (args[i + 2])));
            quit();
            return;
        }

        if (commandLine.contains ("--cubase-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (CubaseTests::run (*engine, juce::File (args[args.indexOf ("--cubase-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--ableton-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (AbletonTests::run (*engine, juce::File (args[args.indexOf ("--ableton-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--export-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (ExportTests::run (*engine, juce::File (args[args.indexOf ("--export-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--mastering-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (MasteringTests::run (*engine, juce::File (args[args.indexOf ("--mastering-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--surfaces-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (ControlSurfaceTests::run (*engine, juce::File (args[args.indexOf ("--surfaces-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--routing-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (RoutingTests::run (*engine, juce::File (args[args.indexOf ("--routing-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--midi-lanes-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (MidiLanesTests::run (*engine, juce::File (args[args.indexOf ("--midi-lanes-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--takes-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (TakesTests::run (*engine, juce::File (args[args.indexOf ("--takes-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--project-audio-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (ProjectAudioTests::run (*engine, juce::File (args[args.indexOf ("--project-audio-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--aaf-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (AafTests::run (*engine, juce::File (args[args.indexOf ("--aaf-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }

        if (commandLine.contains ("--dawproject-test"))
        {
            auto args = getCommandLineParameterArray();
            setApplicationReturnValue (DawProjectTests::run (*engine, juce::File (args[args.indexOf ("--dawproject-test") + 1])) == 0 ? 0 : 1);
            quit();
            return;
        }


        // The engine's first MIDI device scan rebuilds all devices, which stops playback. Left
        // alone it happens ~4 s after launch (so pressing play straight away got cut off);
        // do it now, before any project is open.
        engine::AudioDevices::rescanMidi (*engine);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (250);
        engine::midiLearn::start (*engine);

        // Tracktion expects every channel of the interface to be open (tracks choose their own
        // inputs), so keep all channels enabled whenever the device changes
        engine::AudioDevices::getSetup (*engine).addChangeListener (this);
        enableAllChannels();

        window = std::make_unique<MainWindow>();
        window->onClose = [this] { systemRequestedQuit(); };
        window->addKeyListener (&escapeCancelsMapping);
        window->addKeyListener (commandManager.getKeyMappings());

        // Asked before the shortcuts: Tab moves between controls while navigating by keyboard
        keyboardNavigation.getHome = [this] () -> juce::Component* { return mainComponent; };
        keyboardNavigation.isEscapeTaken = [] { return ModulationMap::isActive(); };
        window->addKeyListener (&keyboardNavigation);

       #if JUCE_MAC
        juce::PopupMenu appMenu;
        appMenu.addItem (6200, "About Elsewhere");
        appMenu.addItem (6201, "Check for Updates...");
        juce::MenuBarModel::setMacMainMenu (this, &appMenu);
       #else
        window->setMenuBar (this);
       #endif

        // Open the file we were launched with, or the most recent project, or a fresh one
        auto toOpen = juce::File::createFileWithoutCheckingPath (commandLine.fromLastOccurrenceOf ("--open ", false, false).upToFirstOccurrenceOf (" --", false, false).unquoted().trim());

        if (! toOpen.existsAsFile())
            toOpen = getRecentProject();

        if (commandLine.contains ("--showcase"))
            loadProject (Project::createProjectFolder (showcaseDir().getChildFile ("project"), Showcase::projectName));
        else if (toOpen.existsAsFile())
            loadProject (toOpen);
        else
            loadProject (Project::createProjectFolder (Project::getDefaultProjectsFolder(), "Untitled"));

        window->centreWithSize (1400, 860);
        window->setVisible (true);

        if (mainComponent != nullptr)
            mainComponent->grabKeyboardFocus();

        // Dev aid: --meter-report opens the app as usual, listens for a few seconds, prints what
        // each input receives and what each track's meter shows, and quits
        if (commandLine.contains ("--meter-report"))
        {
            juce::Timer::callAfterDelay (3000, [this]
            {
                if (mainComponent == nullptr) { std::cout << "REPORT no project open" << std::endl; quit(); return; }

                struct Listening
                {
                    juce::OwnedArray<engine::Meters::InputTap> inputs;
                    juce::OwnedArray<engine::Meters::Tap> tracks;
                    juce::Array<te::WaveInputDevice*> waves;
                    juce::Array<te::AudioTrack*> audioTracks;
                    std::vector<float> inputPeak, trackPeak;
                };

                auto l = std::make_shared<Listening>();
                auto& edit = mainComponent->getProject().getEdit();
                for (auto wave : engine::AudioDevices::getAudioInputs (*engine))
                    l->waves.add (wave);

                for (auto wave : l->waves)
                    l->inputs.add (new engine::Meters::InputTap (*wave));

                for (auto t : te::getAudioTracks (edit))
                    if (auto meter = t->getLevelMeterPlugin())
                    {
                        l->audioTracks.add (t);
                        l->tracks.add (new engine::Meters::Tap (*meter));
                    }

                l->inputPeak.assign ((size_t) l->inputs.size(), -200.0f);
                l->trackPeak.assign ((size_t) l->tracks.size(), -200.0f);

                for (int i = 1; i <= 40; ++i)
                    juce::Timer::callAfterDelay (i * 100, [this, l, i]
                    {
                        for (int c = 0; c < l->inputs.size(); ++c)
                            l->inputPeak[(size_t) c] = juce::jmax (l->inputPeak[(size_t) c], l->inputs[c]->takeLevel (0));
                        for (int c = 0; c < l->tracks.size(); ++c)
                            l->trackPeak[(size_t) c] = juce::jmax (l->trackPeak[(size_t) c], l->tracks[c]->takeLevel (0));

                        if (i < 40)
                            return;

                        for (int c = 0; c < l->inputs.size(); ++c)
                            if (l->waves[c]->getChannels().size() == 1)
                                std::cout << "REPORT input " << l->waves[c]->getName() << " " << juce::String (l->inputPeak[(size_t) c], 1) << " dB" << std::endl;

                        for (int c = 0; c < l->tracks.size(); ++c)
                        {
                            auto& t = *l->audioTracks[c];
                            auto in = engine::Recording::inputOnTrack (t);
                            std::cout << "REPORT track " << t.getName() << " in=" << (in != nullptr ? in->getInputDevice().getName() : juce::String ("none"))
                                      << " armed=" << (int) (in != nullptr && in->isRecordingEnabled (t.itemID))
                                      << " live=" << (int) (in != nullptr && in->isLivePlayEnabled (t))
                                      << " meter=" << juce::String (l->trackPeak[(size_t) c], 1) << " dB" << std::endl;
                        }

                        l->inputs.clear();
                        l->tracks.clear();
                        quit();
                    });
            });
        }

        // Dev aid: --live-test <A|B> <outDir> runs a scripted two-person live session
        if (commandLine.contains ("--live-test"))
        {
            auto args = getCommandLineParameterArray();
            auto i = args.indexOf ("--live-test");
            runLiveTest (args[i + 1], juce::File (args[i + 2]));
            return;
        }

        // Dev aid: --net-test <A|B> <outDir>: editing together over the live connection alone
        // (scripts/tests/collab-network.sh syncs only the connection handshake between the two)
        if (commandLine.contains ("--net-test"))
        {
            auto args = getCommandLineParameterArray();
            auto i = args.indexOf ("--net-test");
            runNetTest (args[i + 1], juce::File (args[i + 2]));
            return;
        }

        // Dev aid: --collab-test <A|B> <outDir> runs a scripted two-person editing session
        if (commandLine.contains ("--collab-test"))
        {
            auto args = getCommandLineParameterArray();
            auto i = args.indexOf ("--collab-test");
            runCollabTest (args[i + 1], juce::File (args[i + 2]));
            return;
        }

        // --showcase <dir>: the README screenshots, from a demo project (src/Showcase.h)
        // Add --device-shots for a picture of each built-in device's panel instead (for design work)
        if (commandLine.contains ("--showcase"))
        {
            if (commandLine.contains ("--device-shots"))
                juce::Timer::callAfterDelay (2500, [this] { takeDeviceShots (showcaseDir()); });
            else if (commandLine.contains ("--together-shots"))
                juce::Timer::callAfterDelay (2500, [this] { takeTogetherShots (showcaseDir()); });
            else if (commandLine.contains ("--collab-shots"))
                juce::Timer::callAfterDelay (2500, [this] { takeCollabShots (showcaseDir()); });
            else if (commandLine.contains ("--release-shots"))
                juce::Timer::callAfterDelay (2500, [this] { takeReleaseShots (showcaseDir()); });
            else
                juce::Timer::callAfterDelay (2500, [this] { takeShowcase (showcaseDir()); });
            return;
        }

        // Dev aid: --accessibility-test <file> writes what screen readers are given (the window's
        // accessibility tree) and checks the keyboard navigation, then quits
        if (commandLine.contains ("--accessibility-test"))
        {
            auto file = juce::File (commandLine.fromFirstOccurrenceOf ("--accessibility-test ", false, false).upToFirstOccurrenceOf (" --", false, false).unquoted().trim());
            // (Started outside the timer: the test runs message loops of its own, which would fire it again)
            juce::Timer::callAfterDelay (2500, [this, file] { juce::MessageManager::callAsync ([this, file] { runAccessibilityTest (file); }); });
            return;
        }

        // Dev aid: --snapshot <dir> renders both main views to PNGs and quits
        if (commandLine.contains ("--snapshot"))
        {
            auto dir = juce::File (commandLine.fromFirstOccurrenceOf ("--snapshot ", false, false).upToFirstOccurrenceOf (" ", false, false));
            juce::Timer::callAfterDelay (2500, [this, dir] { takeSnapshots (dir); });
            return;
        }

        // Dev aid: --update-test <dir>: finds the latest release, downloads and checks it as an
        // update would (on a Mac, unpacking the new app into <dir>), without installing it
        if (commandLine.contains ("--update-test"))
        {
            auto args = getCommandLineParameterArray();
            runUpdateTest (juce::File (args[args.indexOf ("--update-test") + 1]));
            return;
        }

        // First launch: help the user pick their interface
        if (! isTestRun && ! Settings::file().containsKey ("hasShownAudioSetup"))
        {
            Settings::file().setValue ("hasShownAudioSetup", true);
            juce::MessageManager::callAsync ([this] { showAudioSettings(); });
        }

        // A newer Elsewhere: looked for a little after starting, at most once a day
        auto& settings = Settings::file();

        if (! isTestRun && settings.getBoolValue ("updatesAutomatic", true)
             && juce::Time::currentTimeMillis() - (juce::int64) settings.getValue ("updatesLastCheck", "0").getLargeIntValue() > 24 * 3600 * 1000LL)
            juce::Timer::callAfterDelay (8000, [this] { checkForUpdates (false); });
    }

    //==============================================================================
    // Updating from inside Elsewhere (Updater.h)
    std::shared_ptr<std::atomic<bool>> appAlive = std::make_shared<std::atomic<bool>> (true);
    bool checkingForUpdates = false;

    juce::PropertiesFile& settingsFile()    { return Settings::file(); }

    /** Looks for a newer release. `userAsked`: from the menu, so say what was found either way. */
    void checkForUpdates (bool userAsked)
    {
        if (checkingForUpdates || engine == nullptr)
            return;

        checkingForUpdates = true;

        juce::Thread::launch ([this, userAsked, alive = appAlive]
        {
            juce::String error;
            auto release = Updater::fetchLatest (error);

            juce::MessageManager::callAsync ([this, userAsked, alive, release, error]
            {
                if (! *alive)
                    return;

                checkingForUpdates = false;
                settingsFile().setValue ("updatesLastCheck", juce::String (juce::Time::currentTimeMillis()));

                if (! release)
                {
                    if (userAsked)
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't check for updates", error);
                    return;
                }

                if (Updater::compareVersions (release->version, ELSEWHERE_VERSION) <= 0)
                {
                    if (userAsked)
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Elsewhere is up to date",
                                                                "You have the latest version, " + juce::String (ELSEWHERE_VERSION) + ".");
                    return;
                }

                if (! userAsked && settingsFile().getValue ("updatesSkipped") == release->version)
                    return;

                offerUpdate (*release, userAsked);
            });
        });
    }

    void offerUpdate (const Updater::Release& release, bool userAsked)
    {
        auto* w = new juce::AlertWindow ("Elsewhere " + release.version + " is available",
                                         "You have " + juce::String (ELSEWHERE_VERSION) + ". Elsewhere can download and install it now, "
                                         "then start again (you'll be asked to save first).",
                                         juce::MessageBoxIconType::InfoIcon);
        w->addButton ("Update Now", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("What's New", 2);
        if (! userAsked)
            w->addButton ("Skip This Version", 3);
        w->addButton ("Later", 0, juce::KeyPress (juce::KeyPress::escapeKey));

        w->enterModalState (true, juce::ModalCallbackFunction::create ([this, release, alive = appAlive] (int result)
        {
            if (! *alive)
                return;

            if (result == 1)        installUpdate (release);
            else if (result == 2)   juce::URL (release.pageUrl).launchInDefaultBrowser();
            else if (result == 3)   settingsFile().setValue ("updatesSkipped", release.version);
        }), true);
    }

    /** Downloads and checks the update with a progress bar, then installs it as Elsewhere quits. */
    void installUpdate (const Updater::Release& release)
    {
        if (auto why = Updater::whyCantInstall(); why.isNotEmpty())
        {
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::InfoIcon, "Elsewhere can't update itself here",
                                                why + " Download Elsewhere " + release.version + " from its release page instead?",
                                                "Open the Release Page", "Cancel", nullptr,
                                                juce::ModalCallbackFunction::create ([url = release.pageUrl] (int r) { if (r == 1) juce::URL (url).launchInDefaultBrowser(); }));
            return;
        }

        struct Job : public juce::ThreadWithProgressWindow
        {
            Job (Updater::Release r, std::function<void (juce::File, juce::String)> d)
                : juce::ThreadWithProgressWindow ("Updating Elsewhere", true, true), release (std::move (r)), done (std::move (d)) {}

            void run() override
            {
                file = Updater::download (release, error,
                                          [this] (double p, const juce::String& text) { setProgress (p); setStatusMessage (text); },
                                          [this] { return threadShouldExit(); });
            }

            void threadComplete (bool cancelled) override
            {
                done (cancelled ? juce::File() : file, cancelled ? juce::String() : error);
                delete this;
            }

            Updater::Release release;
            std::function<void (juce::File, juce::String)> done;
            juce::File file;
            juce::String error;
        };

        (new Job (release, [this, release, alive = appAlive] (juce::File file, juce::String error)
        {
            if (! *alive)
                return;

            if (file == juce::File())
            {
                if (error.isNotEmpty())
                    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Elsewhere wasn't updated", error + " You can download it from its release page instead.",
                                                        "Open the Release Page", "Cancel", nullptr,
                                                        juce::ModalCallbackFunction::create ([url = release.pageUrl] (int r) { if (r == 1) juce::URL (url).launchInDefaultBrowser(); }));
                return;
            }

           #if JUCE_MAC
            // The new app is swapped in once this one has quit (now, or whenever you do)
            if (! Updater::installAfterQuitting (file))
                return juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Elsewhere wasn't updated", "Couldn't start installing the update.");

            systemRequestedQuit();
           #else
            confirmDiscardChanges ([file]
            {
                if (Updater::installAfterQuitting (file))
                    quit();
            });
           #endif
        }))->launchThread();
    }

    void runUpdateTest (juce::File dir)
    {
        auto fail = [] (const juce::String& what) { std::cout << "UPDATE-FAIL " << what << std::endl; };

        if (Updater::compareVersions ("0.25.1", "0.26.0") >= 0 || Updater::compareVersions ("1.0", "0.99.9") <= 0
             || Updater::compareVersions ("v0.26.0", "0.26") != 0)
            fail ("version comparison");

        dir.createDirectory();

        juce::Thread::launch ([fail, dir]
        {
            juce::String error;
            auto release = Updater::fetchLatest (error);

            if (! release)
                fail (error);
            else
            {
                std::cout << "UPDATE-LATEST " << release->version << " " << release->assetName << " " << release->assetSize
                          << " bytes sha256=" << release->sha256 << std::endl;
                std::cout << "UPDATE-CAN-INSTALL " << (Updater::whyCantInstall().isEmpty() ? juce::String ("yes") : Updater::whyCantInstall()) << std::endl;

                auto got = Updater::download (*release, error, {}, {}, dir);

                if (got == juce::File())
                    fail (error);
                else
                {
                   #if JUCE_MAC
                    std::cout << "UPDATE-STAGED " << got.getFullPathName() << " team=" << Updater::teamOf (got) << std::endl;

                    // The swap, on a stand-in for the running app, once a stand-in for Elsewhere quits
                    auto standIn = dir.getChildFile ("Elsewhere.app");
                    standIn.deleteRecursively();
                    standIn.getChildFile ("old version").create();
                    juce::String pid;
                    Updater::run ({ "/bin/sh", "-c", "sleep 2 >/dev/null 2>&1 & echo $!" }, &pid);
                    std::cout << "UPDATE-WAITING " << (Updater::installAfterQuitting (got, standIn, pid.trim().getIntValue(), false) ? "yes" : "no") << std::endl;
                    juce::Thread::sleep (800);
                    if (standIn.getChildFile ("Contents/Info.plist").existsAsFile()) fail ("swapped in before the app quit");
                    juce::Thread::sleep (3500);
                    auto swapped = standIn.getChildFile ("Contents/Info.plist").existsAsFile() && ! got.exists()
                                    && ! standIn.getSiblingFile (".Elsewhere old.app").exists();
                    std::cout << "UPDATE-SWAPPED " << (swapped ? "yes" : "no") << std::endl;
                    if (! swapped) fail ("the new app wasn't swapped in");
                   #else
                    std::cout << "UPDATE-STAGED " << got.getFullPathName() << std::endl;
                   #endif
                    std::cout << "UPDATE-DONE downloaded, checked, swapped in" << std::endl;
                }
            }

            juce::MessageManager::callAsync ([] { quit(); });
        });
    }

    void shutdown() override
    {
        *appAlive = false;

        // (test runs: how many songs the engine held itself, with no context of Tracktion's)
        if (isTestRun)
        {
            const auto held = engine::LivePlayback::getHeld();
            std::cout << "SONGS HELD " << held.held << ", refused " << held.refused << ", blocks " << held.blocksPlayed
                      << ", declined " << held.blocksDeclined << "; not held: " << engine::LivePlayback::whyNotHeld() << std::endl;
        }
        PluginWindows::closeAll();

        if (engine != nullptr)
        {
            engine::AudioDevices::getSetup (*engine).removeChangeListener (this);
            engine::midiLearn::stop (*engine);
            engine::mackie::removeSurface();
        }

       #if JUCE_MAC
        juce::MenuBarModel::setMacMainMenu (nullptr);
       #else
        if (window != nullptr)
            window->setMenuBar (nullptr);
       #endif
        systemSettingsWatcher.stopTimer();
        juce::Desktop::getInstance().removeDarkModeSettingListener (this);

        if (window != nullptr)
            window->clearContentComponent();

        mainComponent = nullptr;
        window = nullptr;
        Settings::current() = nullptr;      // (goes with Tracktion's engine)

        // The audio device stopped while what plays through it is still there: closed with
        // the engine, its last block could reach a device manager already gone
        if (engine != nullptr)
            engine->getDeviceManager().deviceManager.closeAudioDevice();

        engine = nullptr;
        OrganicDevice::stopLoading();
        appLog = nullptr;
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void systemRequestedQuit() override
    {
        confirmDiscardChanges ([] { quit(); });
    }

    /** <outDir>/<kit id>_<pad 00-15>.flac for every synthesised kit (the centre variation). */
    static bool renderKits (const juce::File& outDir)
    {
        outDir.createDirectory();
        juce::FlacAudioFormat flac;
        auto& kits = DrumKits::kits();

        for (int k = 1; k < (int) kits.size(); ++k)
        {
            if (kits[(size_t) k].recorded)
                continue;

            for (int pad = 0; pad < 16; ++pad)
            {
                auto audio = DrumKits::render (k, pad, 1);
                auto file = outDir.getChildFile (juce::String (kits[(size_t) k].id) + "_" + juce::String (pad).paddedLeft ('0', 2) + ".flac");
                file.deleteFile();
                std::unique_ptr<juce::OutputStream> out (file.createOutputStream());
                auto writer = flac.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (DrumKits::rate)
                                                             .withNumChannels (audio.getNumChannels()).withBitsPerSample (24));
                if (writer == nullptr)
                    return false;
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            }
        }
        return true;
    }

    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        auto f = juce::File::createFileWithoutCheckingPath (commandLine.unquoted().trim());

        if (f.existsAsFile())
            openProject (f);
    }

    //==============================================================================
    // AppActions
    void newProject() override
    {
        // Start from the default template if there is one
        auto def = Library::getDefaultTemplate();
        newProjectFrom (def.existsAsFile() ? def : juce::File());
    }

    void newProjectFrom (juce::File templateFile)
    {
        confirmDiscardChanges ([this, templateFile]
        {
            chooser = std::make_unique<juce::FileChooser> ("Name your new project", Project::getDefaultProjectsFolder().getChildFile ("New Song"), "");
            Project::getDefaultProjectsFolder().createDirectory();

            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this, templateFile] (const juce::FileChooser& fc)
            {
                auto f = fc.getResult();

                if (f == juce::File())
                    return;

                auto editFile = Project::createProjectFolder (f.getParentDirectory(), f.getFileNameWithoutExtension());

                if (templateFile.existsAsFile())
                    templateFile.copyFileTo (editFile);

                loadProject (editFile);
                saveProject();
            });
        });
    }

    /** A project for mastering the songs of an album together (see Mastering.h). */
    void newMasteringProject() override
    {
        confirmDiscardChanges ([this]
        {
            Project::getDefaultProjectsFolder().createDirectory();
            chooser = std::make_unique<juce::FileChooser> ("Name your album", Project::getDefaultProjectsFolder().getChildFile ("New Album"), "");
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
            {
                auto f = fc.getResult();

                if (f == juce::File())
                    return;

                auto editFile = Mastering::createProject (*engine, f.getParentDirectory(), f.getFileNameWithoutExtension());
                loadProject (editFile);
                addRecentProject (editFile);
            });
        });
    }

    void openProject() override
    {
        confirmDiscardChanges ([this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Open an Elsewhere project", Project::getDefaultProjectsFolder(), Legacy::projectWildcard (Project::fileExtension) + ";" + SessionImport::wildcard);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
            {
                auto f = fc.getResult();

                if (SessionImport::canImport (f))
                    convertSession (f);
                else if (f.existsAsFile())
                    openProjectChecked (f);
            });
        });
    }

    void openProject (const juce::File& f) override
    {
        confirmDiscardChanges ([this, f] { openProjectChecked (f); });
    }

    void saveProject() override     { saveProjectThen ({}); }

    /** Saves, then says whether the project is on disk. Quitting and opening another project
        wait for this, so "Save" can't go on to close a project that wasn't saved: the answer
        may come later (the "open elsewhere" question) or be no (a full disk, a read-only folder). */
    void saveProjectThen (std::function<void (bool)> done)
    {
        if (mainComponent == nullptr)
        {
            if (done)
                done (false);

            return;
        }

        auto& p = mainComponent->getProject();

        if (auto lock = p.getForeignLock(); lock && ! Collab::isEnabled (p.getEdit()))
        {
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Project is open elsewhere",
                lock->user + " has this project open on " + lock->machine + ". If you both save, Dropbox will create a "
                "conflicted copy. Save anyway?", "Save", "Cancel", nullptr,
                juce::ModalCallbackFunction::create ([this, done] (int r)
                {
                    auto saved = r == 1 && saveNow();

                    if (done)
                        done (saved);
                }));
            return;
        }

        auto saved = saveNow();

        if (done)
            done (saved);
    }

    /** Writes the project, and says so if it couldn't. */
    bool saveNow()
    {
        if (mainComponent == nullptr)
            return false;

        auto& p = mainComponent->getProject();

        if (p.save (false))
        {
            addRecentProject (p.getEditFile());
            return true;
        }

        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't save",
            "\"" + p.getName() + "\" couldn't be saved to " + p.getFolder().getFullPathName() + ". Check that the disk isn't full "
            "and that you can write to that folder. The project is still open with your changes.");
        return false;
    }

    void saveProjectAs() override
    {
        if (mainComponent == nullptr)
            return;

        chooser = std::make_unique<juce::FileChooser> ("Save a copy of this project as...", Project::getDefaultProjectsFolder().getChildFile (mainComponent->getProject().getName() + " copy"), "");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();

            if (f == juce::File())
                return;

            auto& project = mainComponent->getProject();
            ProjectAudio::collectExternal (project);

            if (auto newFile = project.saveCopyAs (f.getParentDirectory(), f.getFileNameWithoutExtension()))
                loadProject (*newFile);
        });
    }

    void exportAudio() override
    {
        if (mainComponent == nullptr)
            return;

        if (mainComponent->exportMastering())
            return;

        auto& project = mainComponent->getProject();
        Export::showDialog (mainComponent->getViewState().song(), project.getFolder(), project.getName());
    }

    void exportSeveralProjects() override
    {
        if (mainComponent == nullptr)
            return;

        auto start = mainComponent->getProject().getFolder().getParentDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Choose the projects to export", start, juce::String ("*") + Project::fileExtension);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                | juce::FileBrowserComponent::canSelectMultipleItems,
                              [this] (const juce::FileChooser& fc)
        {
            juce::Array<juce::File> projects;

            for (auto& f : fc.getResults())
                if (f.existsAsFile())
                    projects.add (f);

            if (mainComponent != nullptr && ! projects.isEmpty())
                ExportBatch::run (*engine, projects, &mainComponent->getProject().getEdit());
        });
    }

    //==============================================================================
    // Sessions from other DAWs: AAF (Pro Tools, Logic...) and DAWproject (Bitwig, Studio One, Cubase)
    void importSession() override
    {
        confirmDiscardChanges ([this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Import a session from another DAW (Pro Tools, Ableton, Cubase, AAF or DAWproject)",
                                                           juce::File::getSpecialLocation (juce::File::userHomeDirectory), SessionImport::wildcard);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
            {
                if (fc.getResult().existsAsFile())
                    convertSession (fc.getResult());
            });
        });
    }

    /** Makes a new Elsewhere project from another DAW's session: asks where to put it, copies the
        audio in, then builds the arrangement. */
    void convertSession (const juce::File& source)
    {
        std::shared_ptr<SessionImport::Importer> importer = SessionImport::open (source);

        if (importer->getError().isNotEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Can't import " + source.getFileName(), importer->getError());
            return;
        }

        Project::getDefaultProjectsFolder().createDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Name the new Elsewhere project",
                                                       Project::getDefaultProjectsFolder().getChildFile (source.getFileNameWithoutExtension()), "");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                              [this, importer, source] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();

            if (f == juce::File())
                return;

            auto editFile = Project::createProjectFolder (f.getParentDirectory(), f.getFileNameWithoutExtension());
            auto folder = editFile.getParentDirectory();

            struct CopyJob : public juce::ThreadWithProgressWindow
            {
                CopyJob (std::shared_ptr<SessionImport::Importer> i, juce::File d, std::function<void (bool)> done)
                    : juce::ThreadWithProgressWindow ("Copying the audio into the project...", true, true),
                      importer (std::move (i)), dest (std::move (d)), onDone (std::move (done)) {}

                void run() override
                {
                    ok = importer->extractAudio (dest, [this] (double p) { setProgress (p); return ! threadShouldExit(); });
                }

                void threadComplete (bool cancelled) override
                {
                    onDone (ok && ! cancelled);
                    delete this;
                }

                std::shared_ptr<SessionImport::Importer> importer;
                juce::File dest;
                std::function<void (bool)> onDone;
                bool ok = false;
            };

            auto* job = new CopyJob (importer, folder.getChildFile ("Samples/Imported"), [this, importer, editFile, folder] (bool ok)
            {
                if (! ok)
                {
                    folder.deleteRecursively();
                    return;
                }

                loadProject (editFile);

                if (mainComponent == nullptr)
                    return;

                auto& project = mainComponent->getProject();
                auto& edit = project.getEdit();
                auto summary = importer->build (mainComponent->getViewState().song());
                summary.headroomDb = SessionImport::addHeadroom (edit);
                edit.getUndoManager().clearUndoHistory();
                saveProject();
                mainComponent->showWholeArrangement();

                auto message = summary.describe();
                auto deviceRate = engine::AudioDevices::getSampleRate (*engine);

                if (summary.firstSampleRate > 0.0 && deviceRate > 0.0 && ! juce::approximatelyEqual (summary.firstSampleRate, deviceRate))
                    message << "\n\nThe audio is " << juce::String (summary.firstSampleRate / 1000.0, 1) << " kHz but your interface is running at "
                            << juce::String (deviceRate / 1000.0, 1) << " kHz, so it's resampled on playback. Set the interface to "
                            << juce::String (summary.firstSampleRate / 1000.0, 1) << " kHz in Audio Settings for the best quality.";

                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Session imported", message);
            });

            job->launchThread();
        });
    }

    void exportDawProject() override
    {
        if (mainComponent == nullptr)
            return;

        auto& project = mainComponent->getProject();
        auto defaultFile = project.getFolder().getChildFile ("Exports").getChildFile (project.getName() + DawProject::fileExtension);
        defaultFile.getParentDirectory().createDirectory();

        chooser = std::make_unique<juce::FileChooser> ("Export DAWproject", defaultFile, "*.dawproject");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();

            if (f == juce::File() || mainComponent == nullptr)
                return;

            f = f.withFileExtension (DawProject::fileExtension);
            auto& p = mainComponent->getProject();
            Playback (p.getEdit()).stopAndDisconnect();

            struct WriteJob : public juce::ThreadWithProgressWindow
            {
                WriteJob (DawProject::ExportPlan p, juce::File d)
                    : juce::ThreadWithProgressWindow ("Exporting DAWproject...", true, false), plan (std::move (p)), dest (std::move (d)) {}

                void run() override     { setProgress (-1.0); result = DawProject::writeExport (plan, dest); }

                void threadComplete (bool) override
                {
                    if (result.wasOk())
                    {
                        dest.revealToUser();
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "DAWproject exported",
                            "Saved " + dest.getFileName() + ". Open it in Bitwig, Studio One or Cubase.\n\n" + plan.warnings.joinIntoString ("\n"));
                    }
                    else
                    {
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export failed", result.getErrorMessage());
                    }

                    delete this;
                }

                DawProject::ExportPlan plan;
                juce::File dest;
                juce::Result result = juce::Result::ok();
            };

            (new WriteJob (DawProject::planExport (p.getEdit(), p.getName()), f))->launchThread();
        });
    }

    void saveAsTemplate (bool asDefault)
    {
        if (mainComponent == nullptr)
            return;

        auto& project = mainComponent->getProject();
        project.save();

        if (asDefault)
        {
            if (Library::saveTemplate (project.getEditFile(), Library::getDefaultTemplate()))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Default Template",
                    "New projects will now start with these tracks, devices and settings.");
            return;
        }

        auto* aw = Theme::newAlertWindow ("Save as Template", "Tracks, devices, sends and routing are saved. Audio clips aren't.");
        Theme::addTextField (*aw, "name", project.getName());
        aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, aw] (int r)
        {
            auto name = juce::File::createLegalFileName (aw->getTextEditorContents ("name").trim());

            if (r == 1 && name.isNotEmpty() && mainComponent != nullptr)
                Library::saveTemplate (mainComponent->getProject().getEditFile(),
                                       Library::getTemplatesFolder().getChildFile (name + ".elsewhere"));
        }), true);
    }

    void showAudioSettings() override
    {
        juce::DialogWindow::LaunchOptions o;
        o.dialogTitle = "Audio / MIDI Settings";
        o.dialogBackgroundColour = Colours::panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;

        if (DeviceLayer::isOwn())
        {
            // The interface, then the engine's MIDI ports (from Elsewhere's device layer)
            auto* settings = new AudioMidiSettings (*engine);
            settings->setSize (560, juce::jmax (420, settings->idealHeight()));
            o.content.setOwned (settings);
            o.launchAsync();
            return;
        }

        // min == max hides the per-channel checkboxes: all channels are always open, and each
        // track picks its own input
        auto* selector = new juce::AudioDeviceSelectorComponent (engine::AudioDevices::getSetup (*engine),
                                                                 256, 256, 256, 256, true, true, false, false);
        selector->setSize (560, 620);
        o.content.setOwned (selector);
        o.launchAsync();
    }

    void showControlSurfaces() override
    {
        juce::DialogWindow::LaunchOptions o;
        o.dialogTitle = "Control Surfaces";
        o.dialogBackgroundColour = Colours::panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.content.setOwned (new ControlSurfaceSettings (*engine));
        o.launchAsync();
    }

    void showPluginManager() override
    {
        juce::DialogWindow::LaunchOptions o;
        o.dialogTitle = "Plug-in Manager";
        o.dialogBackgroundColour = Colours::panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;

        auto* list = new PluginManagerView();
        o.content.setOwned (list);
        o.launchAsync();
    }

private:
    //==============================================================================
    // Appearance: Auto follows macOS light / dark mode
    juce::String getAppearance()
    {
        auto a = Settings::file().getValue ("appearance", "auto");
        return a == "light" || a == "dark" ? a : juce::String ("auto");
    }

    void darkModeSettingChanged() override
    {
        if (getAppearance() == "auto")
            applyAppearance (true);
    }

    /** Increase Contrast: on when the system asks for it (Increase Contrast on macOS, a high
        contrast theme on Windows) or when it's switched on in Options > Appearance. */
    bool wantsMoreContrast()
    {
        return A11y::settings().moreContrast || Settings::file().getBoolValue ("moreContrast", false);
    }

    static juce::String systemSettingsName()
    {
       #if JUCE_MAC
        return "System Settings";
       #else
        return "Windows Settings";
       #endif
    }

    /** Checks the system's accessibility settings once a second and follows any change. */
    struct SystemSettingsWatcher : public juce::Timer
    {
        std::function<void()> onChange;
        void timerCallback() override   { if (A11y::refresh() && onChange) onChange(); }
    } systemSettingsWatcher;

    void systemAccessibilityChanged()
    {
        applyAppearance (true);

        // Reduce Motion: views that flash read the setting as they paint
        auto& desktop = juce::Desktop::getInstance();
        for (int i = 0; i < desktop.getNumComponents(); ++i)
            if (auto* c = desktop.getComponent (i))
                c->repaint();

        menuItemsChanged();
    }

    void applyAppearance (bool updateOpenWindows)
    {
        auto appearance = getAppearance();
        auto dark = appearance == "dark" || (appearance == "auto" && juce::Desktop::getInstance().isDarkModeActive());
        auto more = wantsMoreContrast();
        auto& palette = dark ? (more ? Themes::darkMoreContrast : Themes::dark)
                             : (more ? Themes::lightMoreContrast : Themes::light);

        setAppAppearance (appearance == "light" ? 1 : appearance == "dark" ? 2 : 0);
        switchTheme (palette, updateOpenWindows);
    }

    void switchTheme (const Palette& palette, bool updateOpenWindows)
    {
        if (Theme::current == &palette)
            return;

        // Colours already set on components are swapped for their equivalents in the new theme
        std::map<juce::uint32, juce::uint32> remap;
        auto colours = Theme::allColours();
        std::vector<juce::uint32> before;
        for (auto* c : colours)
            before.push_back (c->getARGB() & 0xffffff);

        Theme::apply (palette);
        lookAndFeel.refreshColours();

        for (size_t i = 0; i < colours.size(); ++i)
            remap.emplace (before[i], colours[i]->getARGB() & 0xffffff);

        if (! updateOpenWindows)
            return;

        auto& desktop = juce::Desktop::getInstance();

        for (int i = 0; i < desktop.getNumComponents(); ++i)
            if (auto* c = desktop.getComponent (i))
            {
                remapColours (*c, remap);
                c->sendLookAndFeelChange();
                c->repaint();
            }
    }

    static void remapColours (juce::Component& c, const std::map<juce::uint32, juce::uint32>& remap)
    {
        static const juce::String prefix ("jcclr_");
        auto& props = c.getProperties();

        for (int i = props.size(); --i >= 0;)
        {
            auto name = props.getName (i).toString();

            if (! name.startsWith (prefix))
                continue;

            auto argb = (juce::uint32) (int) props.getValueAt (i);

            if (auto it = remap.find (argb & 0xffffff); it != remap.end())
                c.setColour (name.substring (prefix.length()).getHexValue32(), juce::Colour ((argb & 0xff000000) | it->second));
        }

        for (auto* child : c.getChildren())
            remapColours (*child, remap);
    }

    ElsewhereLookAndFeel lookAndFeel;
    std::unique_ptr<AppLog> appLog;
    std::unique_ptr<te::Engine> engine;
    /** Esc leaves a modulator's Map mode. */
    struct EscapeCancelsMapping : public juce::KeyListener
    {
        bool keyPressed (const juce::KeyPress& k, juce::Component*) override
        {
            if (k != juce::KeyPress::escapeKey || ! ModulationMap::isActive())
                return false;
            ModulationMap::cancel();
            return true;
        }
    } escapeCancelsMapping;

    A11y::KeyboardNavigation keyboardNavigation;

    std::unique_ptr<MainWindow> window;
    MainComponent* mainComponent = nullptr;   // owned by the window
    juce::ApplicationCommandManager commandManager;
    std::unique_ptr<juce::FileChooser> chooser;
    bool isTestRun = false;

    //==============================================================================
    void enableAllChannels()
    {
        auto& dm = engine::AudioDevices::getSetup (*engine);
        auto* device = dm.getCurrentAudioDevice();

        if (device == nullptr)
            return;

        auto numIns = device->getInputChannelNames().size();
        auto numOuts = device->getOutputChannelNames().size();
        auto setup = dm.getAudioDeviceSetup();

        if (setup.inputChannels.countNumberOfSetBits() == numIns && setup.outputChannels.countNumberOfSetBits() == numOuts)
            return;

        setup.useDefaultInputChannels = false;
        setup.useDefaultOutputChannels = false;
        setup.inputChannels.clear();
        setup.inputChannels.setRange (0, numIns, true);
        setup.outputChannels.clear();
        setup.outputChannels.setRange (0, numOuts, true);
        dm.setAudioDeviceSetup (setup, true);
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (auto* d = engine::AudioDevices::getSetup (*engine).getCurrentAudioDevice())
            std::cout << "DEVICECHANGE t=" << juce::Time::getMillisecondCounter() << " ins=" << d->getActiveInputChannels().countNumberOfSetBits()
                      << "/" << d->getInputChannelNames().size() << " outs=" << d->getActiveOutputChannels().countNumberOfSetBits()
                      << "/" << d->getOutputChannelNames().size() << " sr=" << d->getCurrentSampleRate() << std::endl;

        // Defer: we're inside the device manager's own notification
        juce::MessageManager::callAsync ([this] { if (engine != nullptr) enableAllChannels(); });
    }

    /** Shuffle and Spot, on a scratch track: prints CHECK lines. */
    void runEditModeChecks()
    {
        auto& edit = mainComponent->getProject().getEdit();
        auto check = [] (const juce::String& what, bool ok) { std::cout << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << std::endl; };
        auto near = [] (auto a, double b)
        {
            if constexpr (std::is_arithmetic_v<decltype (a)>)  return std::abs (a - b) < 1.0e-3;
            else                                                return std::abs (a.inSeconds() - b) < 1.0e-3;
        };

        // The app's settings are the one file Tracktion keeps its own in too (until 15h)
        check ("settings: the app's are in the one file Tracktion keeps its own in",
               &Settings::file() == &edit.engine.getPropertyStorage().getPropertiesFile()
                 && Settings::folder() == edit.engine.getPropertyStorage().getAppPrefsFolder());

        // The count-in is the app's setting, and Tracktion's transport counts the same (until 15h)
        {
            const auto before = Settings::countIn();
            Settings::setCountIn (engine::CountIn::oneBar);
            const bool bar = edit.getNumCountInBeats() == edit.tempoSequence.getTimeSig (0)->numerator;
            Settings::setCountIn (engine::CountIn::twoBeats);
            const bool beats = edit.getNumCountInBeats() == 2;
            Settings::setCountIn (engine::CountIn::none);
            const bool none = edit.getNumCountInBeats() == 0;
            Settings::setCountIn (before);
            check ("count-in: set as the app's, counted the same by Tracktion's transport", bar && beats && none);
        }

        auto track = edit.insertNewAudioTrack (te::TrackInsertPoint (nullptr, te::getAllTracks (edit).getLast()), nullptr);
        engine::edits::setName (*track, "Shuffle test");
        juce::Array<te::Clip*> clips;

        for (int i = 0; i < 3; ++i)
            clips.add (track->insertMIDIClip ("c" + juce::String (i), { te::TimePosition::fromSeconds (i * 2.0), te::TimePosition::fromSeconds (i * 2.0 + 2.0) }, nullptr).get());

        auto c0 = clips[0], c2 = clips[2];
        auto& shuffleSong = mainComponent->getViewState().song();

        // Delete the middle one (by id, on the song): the last closes up
        EditModes::deleteClips (shuffleSong, { clips[1]->itemID.getRawID() }, true);
        check ("shuffle delete closes the gap", near (c2->getPosition().getStart(), 2.0) && near (c0->getPosition().getStart(), 0.0));

        // Drag the first to just past the second's middle: it slots in after it
        auto from = c0->getPosition().time;
        c0->setStart (te::TimePosition::fromSeconds (3.4), false, true);
        EditModes::shuffleDrop (shuffleSong, c0->itemID.getRawID(), track->itemID.getRawID(), from.getStart().inSeconds(), from.getEnd().inSeconds());
        check ("shuffle drop reorders", near (c2->getPosition().getStart(), 0.0) && near (c0->getPosition().getStart(), 2.0));

        // Delete without shuffle leaves the gap
        EditModes::deleteClips (shuffleSong, { c2->itemID.getRawID() }, false);
        check ("slip delete leaves the gap", near (c0->getPosition().getStart(), 2.0));

        const auto bar2 = edit.tempoSequence.toTime (te::tempo::BarsAndBeats { 1, {} }).inSeconds();
        const auto isBar2 = [&] (std::optional<double> t) { return t.has_value() && near (*t, bar2); };
        check ("spot parses bars", isBar2 (EditModes::parseSpotBars (*shuffleSong.tempo(), "2.1.1")) && isBar2 (EditModes::parseSpotBars (*shuffleSong.tempo(), "2")));
        check ("spot parses time", near (*EditModes::parseSpotTime ("1:02.5"), 62.5) && near (*EditModes::parseSpotTime ("7.25"), 7.25));
        check ("spot rejects junk", ! EditModes::parseSpotBars (*shuffleSong.tempo(), "abc") && ! EditModes::parseSpotTime ("x1"));
        check ("spot round trip", isBar2 (EditModes::parseSpotBars (*shuffleSong.tempo(), EditModes::formatSpotBars (*shuffleSong.tempo(), bar2))));

        // The Edit menu's commands on the clips picked, by id: duplicate puts a copy just after
        // each and picks the copies, split cuts the picked clip at the playhead, delete takes
        // the picked clips out
        {
            auto& vs = mainComponent->getViewState();
            auto& selection = vs.selectionManager.getSelection();
            auto& s = vs.song();
            using K = engine::Selection::Kind;
            auto clipsOn = [&] { return engine::song::Track { *s.track (track->itemID.getRawID()) }.clips(); };

            const auto c0id = c0->itemID.getRawID();
            selection.selectOnly ({ K::clip, c0id });
            commandManager.invokeDirectly (cmdDuplicate, false);
            auto picked = selection.ofKind (K::clip);
            auto* copy = picked.size() == 1 ? s.clip (picked.front().id) : nullptr;
            check ("duplicate puts a copy just after the clip and picks it",
                   clipsOn().size() == 2 && copy != nullptr && picked.front().id != c0id
                     && std::abs (engine::song::Clip { *copy }.startSeconds() - 4.0) < 1.0e-6);

            const auto copyId = picked.front().id;
            Playback (edit).setPosition (5.0);
            commandManager.invokeDirectly (cmdSplit, false);
            check ("split cuts the picked clip at the playhead",
                   clipsOn().size() == 3 && s.clip (copyId) != nullptr && std::abs (engine::song::Clip { *s.clip (copyId) }.endSeconds() - 5.0) < 1.0e-6);

            selection.selectOnly ({ { K::clip, c0id }, { K::clip, copyId } });
            commandManager.invokeDirectly (cmdDelete, false);
            check ("delete takes the picked clips out", clipsOn().size() == 1 && s.clip (c0id) == nullptr && s.clip (copyId) == nullptr);

            edit.getUndoManager().undo();
            check ("and undo brings them back", clipsOn().size() == 3 && s.clip (c0id) != nullptr && s.clip (copyId) != nullptr);
            Playback (edit).setPosition (0.0);
        }

        edit.deleteTrack (track.get());

        // Markers
        auto& song = mainComponent->getViewState().song();
        auto m1 = Markers::add (song, 2.0, "Verse");
        auto m2 = Markers::add (song, 5.0, "Chorus");
        {
            engine::EditSongWriter w (edit);
            auto* n1 = Markers::find (w.root(), m1);
            auto* n2 = Markers::find (w.root(), m2);
            check ("markers are numbered", n1 != nullptr && n2 != nullptr && n1 == engine::song::markerNumbered (w.root(), 1)
                                             && n2 == engine::song::markerNumbered (w.root(), 2)
                                             && n2->get ("name") == "Chorus");
        }
        Markers::goTo (song, 2);
        check ("go to marker 2", near (Playback (edit).getPosition(), 5.0));
        Markers::goToNext (song, false);
        check ("previous marker", near (Playback (edit).getPosition(), 2.0));
        Markers::goToNext (song, true);
        check ("next marker", near (Playback (edit).getPosition(), 5.0));
        Playback (edit).setPosition (0.0);

        // The clip list's clips and colours, read through the engine, as Tracktion has them: with a
        // folder of coloured tracks added, their clips long and short, one unnamed
        auto folder = edit.insertNewFolderTrack (te::TrackInsertPoint (nullptr, te::getAllTracks (edit).getLast()), nullptr, false);
        const juce::uint32 colours[] = { 0xff3a7bd5, 0, 0xffd53a7b, 0xff7bd53a };

        for (int i = 0; i < 4 && folder != nullptr; ++i)
            if (auto t = edit.insertNewAudioTrack (te::TrackInsertPoint (folder.get(), nullptr), nullptr))
            {
                t->setColour (juce::Colour (colours[i]));

                for (int j = 0; j < 3; ++j)
                    t->insertMIDIClip (i == 1 && j == 0 ? juce::String() : "Clip " + juce::String (i) + "." + juce::String (j),
                                       { te::TimePosition::fromSeconds (j * 70.0 + i * 0.37), te::TimePosition::fromSeconds (j * 70.0 + i * 0.37 + 1.5 + j * 30.0) }, nullptr);
            }

        if (folder != nullptr)
            folder->setColour (juce::Colour (0xffaa8844));

        {
            engine::EditSongWriter w (edit);
            int clipsSame = 0, clipsSeen = 0, coloursSame = 0, tracksSeen = 0;

            for (auto t : te::getAudioTracks (edit))
                if (auto* node = w.nodeFor (*t))
                {
                    const auto ours = engine::song::Track { *node }.clips();
                    const auto& theirs = t->getClips();
                    clipsSeen += theirs.size();

                    for (int i = 0; i < theirs.size() && i < (int) ours.size(); ++i)
                    {
                        const engine::song::Clip c { *ours[(size_t) i] };
                        clipsSame += c.id() == theirs[i]->itemID.getRawID()
                                       && juce::String::fromUTF8 (ours[(size_t) i]->get ("name").data(), (int) ours[(size_t) i]->get ("name").size()) == theirs[i]->getName()
                                       && std::abs (c.startSeconds() - theirs[i]->getPosition().getStart().inSeconds()) < 1e-9
                                       && std::abs (c.lengthSeconds() - theirs[i]->getPosition().getLength().inSeconds()) < 1e-9 ? 1 : 0;
                    }
                }

            for (auto t : te::getAllTracks (edit))
                if (auto* node = w.nodeFor (*t); node != nullptr && (t->isAudioTrack() || t->isFolderTrack() || t->isMasterTrack()))
                {
                    ++tracksSeen;
                    coloursSame += Theme::ofTrack (*node) == Theme::ofTrack (*t) ? 1 : 0;
                }

            check ("clip list: " + juce::String (clipsSeen) + " clips read through the engine as Tracktion has them", clipsSeen > 12 && clipsSame == clipsSeen);
            check ("clip list: " + juce::String (tracksSeen) + " tracks' colours (tones of a folder's) read from the song as from Tracktion's tracks",
                   tracksSeen > 6 && coloursSame == tracksSeen);
        }

        if (folder != nullptr)
        {
            for (auto t : folder->getAllSubTracks (true))
                edit.deleteTrack (t);

            edit.deleteTrack (folder.get());
        }

        // A clip renamed by its id, undone
        if (auto first = te::getAudioTracks (edit).getFirst(); first != nullptr && ! first->getClips().isEmpty())
        {
            auto* clip = first->getClips().getFirst();
            const auto was = clip->getName();
            edit.getUndoManager().beginNewTransaction ("Rename");
            engine::edits::setClipName (edit, clip->itemID.getRawID(), "Renamed in the list");
            const bool renamed = clip->getName() == "Renamed in the list";
            edit.getUndoManager().undo();
            check ("clip list: a clip renamed by its id, and undone", renamed && clip->getName() == was);
        }

        // Hidden tracks leave the arrangement and mixer
        if (auto first = te::getAudioTracks (edit).getFirst())
            EditViewState::setTrackHidden (*first, true);
    }

    juce::File showcaseDir() const
    {
        auto cl = getCommandLineParameters();
        return juce::File (cl.fromFirstOccurrenceOf ("--showcase ", false, false).upToFirstOccurrenceOf (" --", false, false).unquoted().trim());
    }

    /** Builds the demo song and saves each main view, dark then light, at Retina resolution:
        the README's screenshots. Run with --no-audio. */
    void takeShowcase (juce::File dir)
    {
        dir.createDirectory();
        auto* mc = mainComponent;
        if (mc == nullptr)
            return quit();

        auto tracks = std::make_shared<Showcase::Tracks> (Showcase::build (*mc));
        auto& vs = mc->getViewState();

        struct Step { juce::String name; std::function<void()> setUp; };
        auto views = [mc, tracks, &vs]
        {
            using V = ViewLayout::MainView;
            using D = EditViewState::DetailMode;
            auto select = [&vs] (te::Selectable* s, te::Track* focus, D mode)
            {
                vs.selectionManager.deselectAll();
                if (s != nullptr)
                    vs.selectionManager.selectOnly (s);
                if (focus != nullptr)
                    vs.focusTrack (focus);
                vs.detailMode = mode;
                vs.sendChangeMessage();
            };

            return std::vector<Step> {
                { "arrangement", [=] { mc->showView (V::arrangement, true); mc->showWholeArrangement(); select (tracks->keysClip, tracks->keys, D::clip); } },
                { "devices",     [=] { mc->showView (V::arrangement, true); select (nullptr, tracks->keys, D::devices); } },
                { "comments",    [=] { mc->showView (V::arrangement, true); select (nullptr, tracks->vocal, D::comments); } },
                { "drums",       [=] { mc->showView (V::arrangement, true); select (tracks->chorusDrums, tracks->drums, D::clip); } },
                { "session",     [=] { mc->showView (V::session, false); select (nullptr, tracks->keys, D::clip); } },
                { "mixer",       [=] { mc->showView (V::mixer, false); select (nullptr, tracks->vocal, D::clip); } },
            };
        }();

        auto save = [this, dir] (const juce::String& name)
        {
            auto* content = window->getContentComponent();
            auto img = content->createComponentSnapshot (content->getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };

        // Each step: set up, give the views a moment to lay out and draw, save. All of them in
        // the dark theme, then all again in light.
        auto steps = std::make_shared<std::vector<std::function<void()>>>();
        for (auto theme : { &Themes::dark, &Themes::light })
        {
            const auto suffix = theme == &Themes::light ? juce::String ("_light") : juce::String();
            steps->push_back ([this, theme] { switchTheme (*theme, true); });
            for (auto& v : views)
            {
                steps->push_back (v.setUp);
                steps->push_back ([mc] { Showcase::clearInputs (mc->getProject().getEdit()); mc->getViewState().sendChangeMessage(); });
                steps->push_back ([save, name = v.name + suffix] { save (name); });
            }
        }

        auto run = std::make_shared<std::function<void (size_t)>>();
        *run = [steps, run] (size_t i)
        {
            if (i >= steps->size())
                return quit();
            (*steps)[i]();
            juce::Timer::callAfterDelay (900, [run, i] { (*run) (i + 1); });
        };
        (*run) (0);
    }

    /** Pictures of editing together, for release notes, in the dark theme: two people in the demo
        song, one pointing in the arrangement (with a ping) while talking, the other's pointer in the
        piano roll; then the top bar following someone, and with someone we can't connect to.
        Run with --showcase <dir> --collab-shots --no-audio. */
    void takeCollabShots (juce::File dir)
    {
        dir.createDirectory();
        auto* mc = mainComponent;
        if (mc == nullptr)
            return quit();

        switchTheme (Themes::dark, true);
        auto tracks = std::make_shared<Showcase::Tracks> (Showcase::build (*mc));
        auto& vs = mc->getViewState();
        auto& bar = mc->getTransportBar();
        mc->getPresence()->staged = true;

        auto saveOf = [dir] (juce::Component& c, const juce::String& name)
        {
            auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };

        Collab::Identity jun { "jun00000showcase", "Jun", Collab::Identity::colourFor ("jun00000showcase") };
        Collab::Identity ada { "ada00000showcase", "Ada", Collab::Identity::colourFor ("ada00000showcase") };
        auto& edit = mc->getProject().getEdit();

        // Jun points at the vocal in bar 13 as he talks; Ada's pointer is on a note in the keys clip
        EditViewState::Pointer junAt;
        junAt.where = EditViewState::Pointer::Where::arrangement;
        junAt.track = tracks->vocal->itemID.getRawID();
        junAt.beat = 12 * vs.getBeatsPerBar();
        junAt.yInTrack = 0.45f;

        EditViewState::Pointer adaAt;
        adaAt.where = EditViewState::Pointer::Where::pianoRoll;
        adaAt.clip = tracks->keysClip->itemID.getRawID();
        auto& notes = tracks->keysClip->getSequence().getNotes();
        auto* note = notes.size() > 3 ? notes[3] : notes.getFirst();
        adaAt.beat = tracks->keysClip->getStartBeat().inBeats() - tracks->keysClip->getOffsetInBeats().inBeats()
                       + (note != nullptr ? note->getStartBeat().inBeats() + 0.3 : 2.0);
        adaAt.pitch = note != nullptr ? (float) note->getNoteNumber() + 0.5f : 60.5f;

        auto people = std::make_shared<std::vector<EditViewState::Collaborator>> (std::vector<EditViewState::Collaborator> {
            { jun.name, jun.colour, tracks->vocal->itemID.getRawID(), jun.userId, junAt },
            { ada.name, ada.colour, tracks->keys->itemID.getRawID(), ada.userId, adaAt } });

        auto setPeople = [mc, &vs, &bar, people] (const juce::String& following)
        {
            std::vector<TransportBar::Chip> chips;
            for (auto& p : *people)
                chips.push_back ({ p.userId, p.name, p.colour, p.userId == following });
            vs.collaborators = *people;
            vs.followingUserId = following;
            bar.setCollaborators (chips);
            vs.sendChangeMessage();
            juce::ignoreUnused (mc);
        };

        bar.getTalkingUserIds = [id = jun.userId] { return juce::StringArray (id); };
        bar.getMicLevel = [] { return 0.45f; };
        bar.getUnreachableUserIds = [] { return juce::StringArray(); };
        bar.setTalking (true);

        Showcase::clearInputs (edit);
        vs.selectionManager.deselectAll();
        vs.selectionManager.selectOnly (tracks->keysClip);
        vs.focusTrack (tracks->keys);
        vs.detailMode = EditViewState::DetailMode::clip;
        mc->showView (ViewLayout::MainView::arrangement, true);
        mc->showWholeArrangement();
        setPeople ({});

        juce::Timer::callAfterDelay (1500, [=, this, &vs, &bar]
        {
            // The ping a moment after Jun pressed P, while its rings are wide
            vs.pings.clear();
            vs.pings.push_back ({ jun.name, jun.colour, junAt, juce::Time::getMillisecondCounter() - 500 });

            juce::Timer::callAfterDelay (150, [=, this, &vs, &bar]
            {
                saveOf (*window->getContentComponent(), "editing-together");
                vs.pings.clear();

                // Following Jun
                setPeople (jun.userId);

                juce::Timer::callAfterDelay (700, [=, this, &bar]
                {
                    saveOf (bar, "following-and-talking");

                    // Ada on a network that won't connect
                    bar.setTalking (false);
                    bar.getTalkingUserIds = [] { return juce::StringArray(); };
                    bar.getUnreachableUserIds = [id = ada.userId] { return juce::StringArray (id); };
                    setPeople ({});

                    juce::Timer::callAfterDelay (700, [=, &bar]
                    {
                        saveOf (bar, "cant-connect");
                        quit();
                    });
                });
            });
        });
    }

    /** Pictures for release notes of working together (0.26): Jun's pointer over the top bar while
        Ada records with you, then the update prompt. Run with --showcase <dir> --together-shots --no-audio. */
    void takeTogetherShots (juce::File dir)
    {
        dir.createDirectory();
        auto* mc = mainComponent;
        if (mc == nullptr)
            return quit();

        switchTheme (Themes::dark, true);
        auto tracks = std::make_shared<Showcase::Tracks> (Showcase::build (*mc));
        auto& vs = mc->getViewState();
        auto& bar = mc->getTransportBar();
        mc->getPresence()->staged = true;

        auto saveOf = [dir] (juce::Component& c, const juce::String& name)
        {
            auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };

        Collab::Identity jun { "jun00000showcase", "Jun", Collab::Identity::colourFor ("jun00000showcase") };
        Collab::Identity ada { "ada00000showcase", "Ada", Collab::Identity::colourFor ("ada00000showcase") };

        // Jun's pointer on the loop controls in the top bar; Ada is recording
        EditViewState::Pointer junAt;
        junAt.where = EditViewState::Pointer::Where::window;
        junAt.region = "transport";
        junAt.fx = (float) juce::String (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_SHOT_X", "0.42")).getDoubleValue();
        junAt.fy = 0.45f;

        vs.collaborators = { { jun.name, jun.colour, tracks->vocal->itemID.getRawID(), jun.userId, junAt },
                             { ada.name, ada.colour, tracks->keys->itemID.getRawID(), ada.userId, {} } };
        bar.getTalkingUserIds = [] { return juce::StringArray(); };
        bar.getUnreachableUserIds = [] { return juce::StringArray(); };
        bar.getRecordingUserIds = [id = ada.userId] { return juce::StringArray (id); };
        bar.setCollaborators ({ { jun.userId, jun.name, jun.colour, false }, { ada.userId, ada.name, ada.colour, false } });

        Showcase::clearInputs (mc->getProject().getEdit());
        vs.selectionManager.deselectAll();
        vs.focusTrack (tracks->keys);
        mc->showView (ViewLayout::MainView::arrangement, true);
        mc->showWholeArrangement();
        vs.sendChangeMessage();

        juce::Timer::callAfterDelay (1500, [=, this, &bar]
        {
            bar.setStatusText ("Recording with Ada");
            juce::Timer::callAfterDelay (500, [=, this]
            {
                saveOf (*window->getContentComponent(), "pointers-and-recording");

                // The update prompt, as it looks when there's a newer version
                auto prompt = std::make_shared<juce::AlertWindow> ("Elsewhere 0.26.1 is available",
                                                                   "You have 0.26.0. Elsewhere can download and install it now, "
                                                                   "then start again (you'll be asked to save first).",
                                                                   juce::MessageBoxIconType::InfoIcon);
                prompt->addButton ("Update Now", 1);
                prompt->addButton ("What's New", 2);
                prompt->addButton ("Skip This Version", 3);
                prompt->addButton ("Later", 0);
                prompt->setVisible (true);

                juce::Timer::callAfterDelay (500, [=]
                {
                    saveOf (*prompt, "update-available");
                    quit();
                });
            });
        });
    }

    /** Pictures of newer features for release notes, in the dark theme: Somewhere Control in the
        keys track's chain, then an album of three songs (copies of the demo song) in a mastering
        project once every song has rendered. Run with --showcase <dir> --release-shots --no-audio. */
    void takeReleaseShots (juce::File dir)
    {
        dir.createDirectory();
        auto* mc = mainComponent;
        if (mc == nullptr)
            return quit();

        switchTheme (Themes::dark, true);
        auto tracks = std::make_shared<Showcase::Tracks> (Showcase::build (*mc));

        auto save = [this, dir] (const juce::String& name)
        {
            auto* content = window->getContentComponent();
            auto img = content->createComponentSnapshot (content->getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };

        // Somewhere Control first in the vocal's chain, on Delay, partway across the pad
        auto& vocal = *tracks->vocal;
        if (auto* sc = engine::edits::addDevice (vocal.pluginList, SomewhereControlDevice::xmlTypeName, 0))
        {
            if (auto d = SongDevice (mc->getViewState().song(), sc->itemID.getRawID()).as<SomewhereControlDevice>())
            {
                engine::edits::setParameter (d->effect.param(), 1.0f);
                engine::edits::setParameter (d->x.param(), 0.62f);
                engine::edits::setParameter (d->y.param(), 0.7f);
            }
        }
        Showcase::clearInputs (mc->getProject().getEdit());
        auto& vs = mc->getViewState();
        vs.selectionManager.deselectAll();
        vs.focusTrack (&vocal);
        vs.detailMode = EditViewState::DetailMode::devices;
        mc->showView (ViewLayout::MainView::arrangement, true);
        mc->showWholeArrangement();
        vs.sendChangeMessage();

        juce::Timer::callAfterDelay (1200, [this, save, dir]
        {
            save ("somewhere-control");
            mainComponent->getProject().save (false);
            takeBeatShot (dir, save);
        });
    }

    /** A beat from Somewhere imported into a new song, then the album. */
    void takeBeatShot (juce::File dir, std::function<void (const juce::String&)> save)
    {
        auto songFolder = mainComponent->getProject().getFolder();
        auto songFile = mainComponent->getProject().getEditFile();
        auto beatFile = Project::createProjectFolder (dir.getChildFile ("beat"), "Sunday Beat");
        loadProjectNow (beatFile, false);
        auto* mc = mainComponent;
        auto& p = mc->getProject();
        for (auto* t : te::getAudioTracks (p.getEdit()))      // the new song's empty tracks
            if (t->getClips().isEmpty())
                p.getEdit().deleteTrack (t);
        auto beatFolder = ReleaseShots::writeDemoBeat (dir.getChildFile ("phone"));
        if (auto beat = SomewhereBeat::read (beatFolder))
        {
            juce::Array<juce::File> stems;
            for (auto& st : beat->stems) stems.add (p.importAudioFile (st.file));
            auto& vs = mc->getViewState();
            auto r = SomewhereBeat::build (vs.song(), *beat, stems, 0.0, 0, [&p, sounds = beat->name + " Sounds"] (const juce::File& f) { return p.importAudioFile (f, sounds); });
            vs.selectionManager.deselectAll();
            if (r.drums != 0) vs.focusTrack (r.drums);
            vs.detailMode = EditViewState::DetailMode::devices;
            mc->showView (ViewLayout::MainView::arrangement, true);
            mc->showWholeArrangement();
            vs.sendChangeMessage();
        }

        juce::Timer::callAfterDelay (1500, [this, save, dir, songFolder, songFile]
        {
            Showcase::clearInputs (mainComponent->getProject().getEdit());
            mainComponent->getViewState().sendChangeMessage();
            juce::Timer::callAfterDelay (600, [this, save, dir, songFolder, songFile]
            {
            save ("somewhere-beat");
            mainComponent->getProject().save (false);
            takeAlbumShot (dir, save, songFolder, songFile);
            });
        });
    }

    /** Three copies of the demo song as an album in a mastering project, once every song has rendered. */
    void takeAlbumShot (juce::File dir, std::function<void (const juce::String&)> save, juce::File songFolder, juce::File songFile)
    {
        {

            // Three songs: the demo song under three names, and an album of them
            auto songs = dir.getChildFile ("songs");
            songs.deleteRecursively();
            juce::Array<juce::File> files;
            for (auto name : { "Night Drive", "Low Tide", "Paper Moon" })
            {
                auto folder = songs.getChildFile (name);
                songFolder.copyDirectoryTo (folder);
                auto from = folder.getChildFile (songFile.getFileName());
                auto to = folder.getChildFile (juce::String (name) + from.getFileExtension());
                if (from != to) from.moveFileTo (to);
                files.add (to);
            }

            auto albumFile = Mastering::createProject (*engine, dir.getChildFile ("album"), "Coastline");
            {
                Project album (*engine, albumFile);
                engine::EditSelection selection (album.getEdit());
                engine::OpenSong song (album.getEdit(), selection);
                for (auto& f : files)
                    Mastering::addSong (song, f);
                album.save (false);
            }
            loadProjectNow (albumFile, false);

            // Wait for every song to render, then take the album
            auto tries = std::make_shared<int> (0);
            auto wait = std::make_shared<std::function<void()>>();
            *wait = [save, tries, wait, this]
            {
                auto* mm = mainComponent;
                bool done = mm != nullptr;
                if (done)
                    for (auto id : Mastering::songsOf (mm->getViewState().song()))
                        done = done && Mastering::clipOf (mm->getViewState().song(), id) != 0;

                if (done || ++*tries > 180)
                {
                    juce::Timer::callAfterDelay (1500, [save] { save ("mastering-album"); quit(); });
                    return;
                }
                juce::Timer::callAfterDelay (1000, [wait] { (*wait)(); });
            };
            juce::Timer::callAfterDelay (1000, [wait] { (*wait)(); });
        }
    }

    /** <dir>/device_<type>.png (and _light) for each built-in device as the chain shows it, at the
        default detail height, plus an LFO. On the demo song's keys track, one device at a time. */
    void takeDeviceShots (juce::File dir)
    {
        dir.createDirectory();
        auto* mc = mainComponent;
        if (mc == nullptr)
            return quit();

        auto tracks = Showcase::build (*mc);
        auto& track = *tracks.keys;
        constexpr int height = 200;

        auto save = [dir] (juce::Component& c, const juce::String& name)
        {
            auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };

        for (auto theme : { &Themes::dark, &Themes::light })
        {
            switchTheme (*theme, true);
            const auto suffix = theme == &Themes::light ? juce::String ("_light") : juce::String();

            for (auto& d : DeviceRegistry::getAll())
            {
                if (d.hidden)
                    continue;

                if (auto* p = engine::edits::addDevice (track.pluginList, d.type, 0))
                {
                    {
                        DevicePanel panel (mainComponent->getViewState().song(), p->itemID.getRawID());
                        panel.setSize (panel.getIdealWidth(), height);
                        save (panel, "device_" + d.type + suffix);
                    }
                    engine::edits::deleteDevice (*p);
                }
            }

            auto& song = mainComponent->getViewState().song();

            if (auto lfo = Modulators::addLFO (song, track.itemID.getRawID()))
            {
                {
                    LfoPanel panel (song, lfo);
                    panel.setSize (LfoPanel::idealWidth, height);
                    save (panel, "device_lfo" + suffix);
                }
                SongModulator (song, lfo).remove();
            }
        }

        quit();
    }

    void runAccessibilityTest (juce::File file)
    {
        juce::String out;

        auto roleName = [] (juce::AccessibilityRole r) -> juce::String
        {
            using R = juce::AccessibilityRole;
            static const std::pair<R, const char*> names[] {
                { R::button, "button" }, { R::toggleButton, "toggle" }, { R::radioButton, "radio" }, { R::comboBox, "combo" },
                { R::image, "image" }, { R::slider, "slider" }, { R::label, "label" }, { R::staticText, "text" },
                { R::editableText, "editable" }, { R::group, "group" }, { R::window, "window" }, { R::dialogWindow, "dialog" },
                { R::scrollBar, "scrollbar" }, { R::list, "list" }, { R::listItem, "listItem" }, { R::tree, "tree" },
                { R::treeItem, "treeItem" }, { R::ignored, "ignored" }, { R::unspecified, "unspecified" } };

            for (auto& [role, name] : names)
                if (role == r)
                    return name;

            return "other";
        };

        std::function<void (juce::AccessibilityHandler&, int)> walk = [&] (juce::AccessibilityHandler& h, int depth)
        {
            juce::String line = juce::String::repeatedString ("  ", depth) + roleName (h.getRole());
            if (h.getTitle().isNotEmpty())          line << " \"" << h.getTitle() << "\"";
            if (h.getDescription().isNotEmpty())    line << " (" << h.getDescription() << ")";
            if (auto* v = h.getValueInterface())    line << " = " << v->getCurrentValueAsString();
            auto st = h.getCurrentState();
            if (st.isCheckable())                   line << (st.isChecked() ? " [on]" : " [off]");
            if (st.isSelected())                    line << " [selected]";
            if (h.getActions().contains (juce::AccessibilityActionType::press)) line << " [press]";
            out << line << "\n";

            for (auto* child : h.getChildren())
                walk (*child, depth + 1);
        };

        auto describeFocus = [] () -> juce::String
        {
            auto* f = juce::Component::getCurrentlyFocusedComponent();
            if (f == nullptr)
                return "nothing";

            juce::String region;
            for (auto* p = f->getParentComponent(); p != nullptr; p = p->getParentComponent())
                if (p->isKeyboardFocusContainer())
                {
                    region = p->getTitle();
                    break;
                }

            auto* h = f->getAccessibilityHandler();
            return (h != nullptr ? h->getTitle() : f->getName()) + " in " + (region.isEmpty() ? juce::String ("the window") : region);
        };

        auto* peer = window->getPeer();
        auto press = [&] (const juce::KeyPress& k, const juce::String& name)
        {
            const bool used = peer->handleKeyPress (k);
            out << "  " << name << (used ? "" : " (not used)") << ": focus on " << describeFocus();
            auto& song = mainComponent->getViewState().song();
            if (auto* t = song.track (mainComponent->getViewState().focusedTrackId()))
                out << "; track " << TrackSpeech::describe (song, *t);
            out << "\n";
        };

        // A dialog left open (e.g. about missing audio) would block the window
        while (auto* modal = juce::Component::getCurrentlyModalComponent())
        {
            out << "Closed a dialog: " << modal->getName() << " " << modal->getTitle() << "\n";
            modal->exitModalState (0);
            delete modal;
        }

        juce::Process::makeForegroundProcess();
        window->toFront (true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (500);

        out << "== Accessibility tree\n";
        if (auto* h = window->getAccessibilityHandler())
            walk (*h, 0);

        for (auto [command, name] : { std::pair { (int) cmdShowArrangement, "Arrangement" }, { (int) cmdToggleMixer, "Mixer" } })
        {
            commandManager.invokeDirectly (command, false);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
            out << "\n== Accessibility tree, " << name << "\n";
            walk (*window->getAccessibilityHandler(), 0);
        }

        commandManager.invokeDirectly (cmdShowArrangement, false);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);

        // The Live tab, pressed as a screen reader would
        std::function<juce::AccessibilityHandler* (juce::AccessibilityHandler&, const juce::String&)> find
            = [&] (juce::AccessibilityHandler& h, const juce::String& title) -> juce::AccessibilityHandler*
        {
            if (h.getTitle() == title && h.getRole() == juce::AccessibilityRole::button)
                return &h;
            for (auto* c : h.getChildren())
                if (auto* found = find (*c, title))
                    return found;
            return nullptr;
        };

        if (auto* liveTab = find (*window->getAccessibilityHandler(), "Live"))
        {
            liveTab->getActions().invoke (juce::AccessibilityActionType::press);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (500);

            if (auto* panel = find (*window->getAccessibilityHandler(), "Go Live"))
            {
                out << "\n== Live panel\n";
                for (auto* c : panel->getParent()->getChildren())
                    walk (*c, 1);
            }
        }

        out << "\n== Keyboard\n";
        mainComponent->grabKeyboardFocus();
        out << "  start: focus on " << describeFocus() << "\n";
        press (juce::KeyPress (juce::KeyPress::F6Key), "F6");
        for (int i = 0; i < 4; ++i)
            press (juce::KeyPress (juce::KeyPress::tabKey), "Tab");
        press (juce::KeyPress (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0), "Shift-Tab");
        press (juce::KeyPress (juce::KeyPress::F6Key), "F6");
        press (juce::KeyPress (juce::KeyPress::F6Key), "F6");
        press (juce::KeyPress (juce::KeyPress::F6Key, juce::ModifierKeys::shiftModifier, 0), "Shift-F6");
        press (juce::KeyPress (juce::KeyPress::escapeKey), "Escape");
        press (juce::KeyPress (juce::KeyPress::downKey), "Down");
        press (juce::KeyPress (juce::KeyPress::downKey), "Down");
        press (juce::KeyPress (juce::KeyPress::upKey), "Up");
        press (juce::KeyPress ('m', juce::ModifierKeys::altModifier, 0), "Alt-M");
        press (juce::KeyPress ('s', juce::ModifierKeys::altModifier, 0), "Alt-S");
        press (juce::KeyPress ('m', juce::ModifierKeys::altModifier, 0), "Alt-M");
        press (juce::KeyPress ('s', juce::ModifierKeys::altModifier, 0), "Alt-S");

        // A fader, through the value interface a screen reader uses
        out << "\n== Volume fader\n";
        std::function<juce::AccessibilityHandler* (juce::AccessibilityHandler&)> findVolume = [&] (juce::AccessibilityHandler& h) -> juce::AccessibilityHandler*
        {
            if (h.getRole() == juce::AccessibilityRole::slider && h.getTitle() == "Volume")
                return &h;
            for (auto* c : h.getChildren())
                if (auto* found = findVolume (*c))
                    return found;
            return nullptr;
        };

        if (auto* vol = findVolume (*window->getAccessibilityHandler()))
        {
            auto* v = vol->getValueInterface();
            const auto before = v->getCurrentValue();
            out << "  " << v->getCurrentValueAsString() << " at " << before << "\n";
            v->setValue (before + v->getRange().getInterval());
            out << "  increment: " << v->getCurrentValueAsString() << "\n";
            v->setValue (v->getCurrentValue() - v->getRange().getInterval());
            out << "  decrement: " << v->getCurrentValueAsString() << "\n";
        }
        else
        {
            out << "  no Volume slider found\n";
        }

        // What the focus ring and Increase Contrast look like
        auto snapshot = [this, dir = file.getParentDirectory()] (const juce::String& name)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (400);
            auto* content = window->getContentComponent();
            auto img = content->createComponentSnapshot (content->getLocalBounds(), true, 1.0f);
            juce::FileOutputStream stream (dir.getChildFile (name + ".png"));
            stream.setPosition (0);
            stream.truncate();
            juce::PNGImageFormat().writeImageToStream (img, stream);
        };

        mainComponent->grabKeyboardFocus();
        press (juce::KeyPress (juce::KeyPress::F6Key), "F6");
        press (juce::KeyPress (juce::KeyPress::tabKey), "Tab");
        press (juce::KeyPress (juce::KeyPress::tabKey), "Tab");
        press (juce::KeyPress (juce::KeyPress::tabKey), "Tab");
        snapshot ("focus-ring");

        switchTheme (Themes::darkMoreContrast, true);
        snapshot ("more-contrast-dark");
        switchTheme (Themes::lightMoreContrast, true);
        snapshot ("more-contrast-light");
        switchTheme (Themes::light, true);
        snapshot ("light");

        file.replaceWithText (out);
        quit();
    }

    void takeSnapshots (juce::File dir)
    {
        dir.createDirectory();

        // ELSEWHERE_TEST_SCALE=2: render at Retina resolution (for README screenshots)
        const auto scale = (float) juce::jlimit (1.0, 3.0, juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_SCALE", "1").getDoubleValue());

        auto save = [this, dir, scale] (const juce::String& name)
        {
            auto img = window->getContentComponent()->createComponentSnapshot (window->getContentComponent()->getLocalBounds(), true, scale);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };

        auto saveAbout = [dir] (const juce::String& name)
        {
            AboutComponent about;
            auto img = about.createComponentSnapshot (about.getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };

        // A dialog with a text field, as Add Comment shows it (the field must be easy to find)
        auto saveTextDialog = [dir] (const juce::String& name)
        {
            std::unique_ptr<juce::AlertWindow> aw (Theme::newAlertWindow ("Comment on Guitars", "bars 2-5"));
            Theme::addTextField (*aw, "text", {})->setTextToShowWhenEmpty ("Write a comment", Colours::textDim);
            aw->addButton ("Add Comment", 1);
            aw->addButton ("Cancel", 0);
            aw->setVisible (true);
            auto img = aw->createComponentSnapshot (aw->getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile (name + ".png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        };
        saveTextDialog ("text_dialog");

        // Optional: ELSEWHERE_TEST_EXPORT=<file.wav> renders the project, to check the audio really plays
        auto exportPath = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_EXPORT", {});

        if (exportPath.isNotEmpty() && mainComponent != nullptr)
        {
            auto& edit = mainComponent->getProject().getEdit();
            engine::RenderPlan::Spec spec;
            spec.time = std::pair { 0.0, edit.getLength().inSeconds() };
            spec.destination = juce::File (exportPath).getFullPathName().toStdString();
            spec.sampleRate = edit.engine.getDeviceManager().getSampleRate();
            spec.bitDepth = 24;
            spec.includeTails = false;
            juce::String error;
            auto ok = engine::RenderQueue::renderNow (edit, spec, "Export", error);
            std::cout << "CHECK export: " << (ok ? "OK" : "FAIL " + error) << std::endl;
        }

        // Put some content in so the clip views get exercised
        if (auto mc = mainComponent)
        {
            auto& edit = mc->getProject().getEdit();
            if (auto at = te::getAudioTracks (edit).getFirst())
            {
                auto& ts = edit.tempoSequence;
                if (auto clip = at->insertMIDIClip ("Chords", { ts.toTime (4_bp), ts.toTime (20_bp) }, nullptr))
                {
                    for (int i = 0; i < 4; ++i)
                        for (int n : { 48, 52, 55 })
                            clip->getSequence().addNote (n + i * 2, te::BeatPosition::fromBeats (i * 4.0), 3.5_bd, 100, 0, nullptr);
                    mc->getViewState().selectionManager.selectOnly (clip.get());

                    // ELSEWHERE_TEST_MIDI_LANES=velocity|<cc number>: shaped velocities, a mod wheel swell and
                    // some pitch bend, with that lane showing under the piano roll
                    if (auto lane = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_MIDI_LANES", {}); lane.isNotEmpty())
                    {
                        auto& seq = clip->getSequence();
                        auto notes = seq.getNotes();
                        for (int i = 0; i < notes.size(); ++i)
                            notes[i]->setVelocity (40 + (i * 37) % 88, nullptr);

                        mc->getViewState().song().change ({}, [&] (engine::song::Writer& w)
                        {
                            using U = engine::song::Writer::Undo;
                            auto& c = *mc->getViewState().song().clip (clip->itemID.getRawID());
                            MidiLanes::drawControllers (w, c, 1, 0.0, 0, 6.0, 110 << 7, 0.125, U::no);
                            MidiLanes::drawControllers (w, c, 1, 6.0, 110 << 7, 12.0, 20 << 7, 0.125, U::no);
                            MidiLanes::drawControllers (w, c, MidiLanes::pitchType, 4.0, 8192, 5.0, 12000, 0.0625, U::no);
                            MidiLanes::drawControllers (w, c, MidiLanes::pitchType, 5.0, 12000, 6.0, 8192, 0.0625, U::no);
                        });
                        MidiLanes::Lane::lastType() = lane == "velocity" ? MidiLanes::velocityType
                                                    : lane == "pitch" ? MidiLanes::pitchType : lane.getIntValue();
                    }
                }
                // ELSEWHERE_TEST_LOOP=1: Chords looping every 6 beats, with its track selected (not the
                // count-in: that's an app setting, and would stay set after the snapshot)
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_LOOP", {}).isNotEmpty())
                {
                    if (auto clip = at->getClips().getFirst())
                        clip->setLoopRangeBeats ({ 0_bp, 6_bp });

                    mc->getViewState().selectionManager.selectOnly (at);
                    mc->getViewState().focusTrack (at);
                }

                if (auto slot = at->getClipSlotList().getClipSlots()[0])
                    if (auto sc = te::insertMIDIClip (*slot, "Loop A", ts.toTime ({ 0_bp, 4_bd })))
                        sc->getSequence().addNote (60, 0_bp, 1_bd, 100, 0, nullptr);

                // ELSEWHERE_TEST_SENDS=1: two returns, sends turned up, one pre-fader
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_SENDS", {}).isNotEmpty())
                {
                    Mixing::createReturnTrack (mc->getViewState().song());
                    Mixing::createReturnTrack (mc->getViewState().song());
                    auto& song = mc->getViewState().song();

                    for (auto* n : song.tracks())
                    {
                        if (! n->hasType ("TRACK"))
                            continue;

                        const auto id = engine::OpenSong::idOf (*n);
                        const auto sends = SongMixer::sendsOf (song, id);

                        if (sends.size() >= 2)
                        {
                            SongControl (edit, sends[0], "send level").set (engine::Fader::positionFromDecibels (-6.0f));
                            SongControl (edit, sends[1], "send level").set (engine::Fader::positionFromDecibels (-12.0f));
                            song.newStep ("Pre-fader send");
                            SongMixer::setPreFader (song, id, sends[1], true);
                        }
                    }
                }

                // ELSEWHERE_TEST_DRUMS=1: a drum track with a Verse and a Chorus
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_DRUMS", {}).isNotEmpty())
                {
                    auto& song = mc->getViewState().song();

                    if (const auto dt = mc->addDrumTrack())
                        if (const auto chorus = DrumTrack::createSection (song, dt, 32.0, 64.0, "Chorus", drums::Style::rock))
                        {
                            const auto path = song.clip (chorus)->path();
                            song.change ({}, [&] (engine::song::Writer& w)
                            {
                                engine::song::setProperty (w, *w.root().at (path), "tdLoudness", engine::Values::fromDouble (0.9), engine::song::Writer::Undo::no);
                                engine::song::setProperty (w, *w.root().at (path), "tdComplexity", engine::Values::fromDouble (0.7), engine::song::Writer::Undo::no);
                            });
                            DrumTrack::regenerate (song, chorus);
                            mc->getViewState().selectionManager.getSelection().selectOnly ({ engine::Selection::Kind::clip, chorus });
                            mc->getViewState().detailMode = EditViewState::DetailMode::clip;
                            mc->getViewState().sendChangeMessage();
                        }
                }

                // ELSEWHERE_TEST_TAKES=<folder of audio files>: a take of bars 5-9 from each file on the
                // first track, comped from two of them, with the take lanes open and punch on
                if (auto takesDir = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_TAKES", {}); takesDir.isNotEmpty())
                {
                    auto files = juce::File (takesDir).findChildFiles (juce::File::findFiles, false, "*.wav");
                    files.sort();
                    const engine::TimeRange bars { ts.toTime (16_bp).inSeconds(), ts.toTime (32_bp).inSeconds() };

                    auto& song = mc->getViewState().song();
                    const auto first = at->itemID.getRawID();

                    for (auto& f : files)
                        Takes::addTake (song, first, f, bars, 0.0);

                    auto takes = Takes::getTakes (song, first);

                    if (takes.size() >= 2)
                    {
                        Takes::useWholeTake (song, first, takes.back());
                        Takes::comp (song, first, takes.front(), { ts.toTime (20_bp).inSeconds(), ts.toTime (24_bp).inSeconds() });
                    }

                    mc->getViewState().takeLanes.insert (at->itemID.getRawID());
                    Playback (edit).setPunching (true);
                    engine::edits::setLoopRange (edit, { ts.toTime (20_bp), ts.toTime (28_bp) });
                    mc->getViewState().sendChangeMessage();
                }

                // ELSEWHERE_TEST_GROUP=open|closed: a "Band" group of three MIDI tracks, to see its
                // tracks in tones of the group's colour, or its combined waveform when it's closed
                if (auto groupTest = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_GROUP", {}); groupTest.isNotEmpty())
                {
                    juce::Array<te::Track*> members;
                    te::Track* previous = at;
                    const char* names[] = { "Bass", "Guitar", "Keys" };

                    for (int i = 0; i < 3; ++i)
                        if (auto t = edit.insertNewAudioTrack (te::TrackInsertPoint (nullptr, previous), nullptr))
                        {
                            engine::edits::setName (*t, names[i]);
                            if (auto clip = t->insertMIDIClip (names[i], { ts.toTime (te::BeatPosition::fromBeats (4.0 * i)), ts.toTime (te::BeatPosition::fromBeats (32.0 + 8.0 * i)) }, nullptr))
                                for (int b = 0; b < 32; ++b)
                                    clip->getSequence().addNote (36 + i * 12 + (b * 5) % 12, te::BeatPosition::fromBeats (b * (i == 0 ? 1.0 : 0.75)),
                                                                 te::BeatDuration::fromBeats (i == 2 ? 2.0 : 0.5), 50 + (b * 37) % 77, 0, nullptr);
                            members.add (t.get());
                            previous = t.get();
                        }

                    std::vector<uint64_t> ids;
                    for (auto* m : members)
                        ids.push_back (m->itemID.getRawID());

                    if (auto group = mc->getViewState().song().tracktionTrack (Mixing::groupTracks (mc->getViewState().song(), ids)))
                    {
                        engine::edits::setName (*group, "Band");
                        group->setColour (EngineHelpers::trackColourFor (4));

                        if (groupTest == "closed")
                            mc->getViewState().collapsedGroups.insert (group->itemID.getRawID());

                        mc->getViewState().sendChangeMessage();
                    }
                }

                // ELSEWHERE_TEST_COMMENTS=1: two notes on the first track, with the book open at the second
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_COMMENTS", {}).isNotEmpty())
                {
                    auto& who = mc->getCollab()->getIdentity();
                    Comments::add (mc->getViewState().song(), who, at->itemID.getRawID(), { ts.toTime (4_bp).inSeconds(), ts.toTime (12_bp).inSeconds() }, "Chords could be wider here");
                    auto id = Comments::add (mc->getViewState().song(), who, at->itemID.getRawID(), { ts.toTime (14_bp).inSeconds(), ts.toTime (20_bp).inSeconds() }, "Hearing a bit of popping at the end");
                    mc->getViewState().openCommentId = id;
                    mc->getViewState().detailMode = EditViewState::DetailMode::comments;
                    mc->getViewState().sendChangeMessage();
                }

                // ELSEWHERE_TEST_ROUTING=1: a compressor on the first track keyed from the second, which
                // plays into a new bus with no other output of its own
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_ROUTING", {}).isNotEmpty())
                {
                    auto tracks = te::getAudioTracks (edit);

                    if (tracks.size() > 1)
                    {
                        engine::edits::setName (*tracks[1], "Kick");
                        auto& song = mc->getViewState().song();
                        const auto kick = tracks[1]->itemID.getRawID();

                        if (auto* p = engine::edits::addDevice (at->pluginList, CompressorDevice::xmlTypeName, 0))
                            SongMixer::setKey (SongDevice (song, p->itemID.getRawID()), kick);

                        if (const auto bus = Routing::createBus (song))
                        {
                            engine::edits::setName (*song.tracktionTrack (bus), "Drum Bus");
                            SongMixer::setOutput (song, kick, bus);
                        }
                    }

                    mc->getViewState().selectionManager.deselectAll();
                    mc->getViewState().focusTrack (at);
                    mc->getViewState().detailMode = EditViewState::DetailMode::devices;
                    mc->getViewState().sendChangeMessage();
                }

                // ELSEWHERE_TEST_DEVICES=1: load Elsewhere's own devices into the chain
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_DEVICES", {}).isNotEmpty())
                {
                    int index = 0;
                    for (auto& d : DeviceRegistry::getAll())
                        engine::edits::addDevice (at->pluginList, d.type, index++);

                    // ...and an LFO moving the first device's first knob
                    auto& song = mc->getViewState().song();

                    if (auto lfo = Modulators::addLFO (song, at->itemID.getRawID()))
                        if (auto first = at->pluginList[0])
                            if (auto p = first->getAutomatableParameters()[1])
                                SongModulator (song, lfo).move (first->itemID.getRawID(), p->paramID.toStdString(), 0.4f);

                    mc->getViewState().selectionManager.deselectAll();
                    mc->getViewState().detailMode = EditViewState::DetailMode::devices;
                    mc->getViewState().focusTrack (at);
                    mc->getViewState().sendChangeMessage();
                }
            }
        }

        // Optional stems scenario: ELSEWHERE_TEST_STEMS=<folder of audio files>
        auto stemsDir = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_STEMS", {});

        if (stemsDir.isNotEmpty())
        {
            auto files = juce::File (stemsDir).findChildFiles (juce::File::findFiles, false, "*.wav");
            mainComponent->importAsNewTracks (files, 0.0);

            juce::Timer::callAfterDelay (3000, [this, save]
            {
                auto& edit = mainComponent->getProject().getEdit();
                auto& vs = mainComponent->getViewState();
                commandManager.invokeDirectly (cmdNewReturnTrack, false);

                // Group the first two stems
                auto tracks = te::getAudioTracks (edit);
                juce::Array<te::Track*> toGroup;
                for (auto t : tracks)
                    if (t->getName().startsWith ("01") || t->getName().startsWith ("02"))
                        toGroup.add (t);
                vs.selectionManager.deselectAll();
                for (auto t : toGroup)
                    vs.selectionManager.addToSelection (t);
                commandManager.invokeDirectly (cmdGroupTracks, false);

                // Automate the keys' volume and send some to the reverb
                for (auto t : te::getAudioTracks (edit))
                {
                    if (t->getName().startsWith ("03"))
                    {
                        auto vol = t->getVolumePlugin()->volParam;
                        engine::edits::addPoint (vol->getCurve(), 0s, 0.2f, 0.0f);
                        engine::edits::addPoint (vol->getCurve(), 4s, 0.9f, 0.0f);
                        engine::edits::addPoint (vol->getCurve(), 8s, 0.5f, 0.0f);
                        vs.automationLanes[t->itemID.getRawID()] = EditViewState::choiceOf (*vol);

                        if (const auto sends = SongMixer::sendsOf (vs.song(), t->itemID.getRawID()); ! sends.empty())
                            SongControl (edit, sends.front(), "send level").set (engine::Fader::positionFromDecibels (-6.0f));
                    }
                }

                vs.sendChangeMessage();
                juce::Timer::callAfterDelay (6000, [this, save]
                {
                    save ("stems_arrangement");
                    commandManager.invokeDirectly (cmdToggleView, false);
                    juce::Timer::callAfterDelay (800, [this, save]
                    {
                        save ("stems_session");
                        juce::MessageManager::callAsync ([this, save] { runPhase1Checks (save); });
                    });
                });
            });
            return;
        }

        // ELSEWHERE_TEST_LAYOUT=1: the default layout, the mixer, the Session grid with its scenes
        // pinned, and the track inputs / outputs; then quit
        if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_LAYOUT", {}) == "1")
        {
            runEditModeChecks();
            commandManager.invokeDirectly (cmdShowArrangement, false);
            juce::Timer::callAfterDelay (800, [this, save]
            {
                save ("layout_arrangement");
                commandManager.invokeDirectly (cmdNewReturnTrack, false);
                commandManager.invokeDirectly (cmdToggleMixer, false);
                juce::Timer::callAfterDelay (1500, [this, save]
                {
                    save ("layout_mixer");
                    commandManager.invokeDirectly (cmdShowSession, false);
                    juce::Timer::callAfterDelay (800, [this, save]
                    {
                        save ("layout_session_scenes");
                        commandManager.invokeDirectly (cmdShowArrangement, false);
                        commandManager.invokeDirectly (cmdShowTrackIO, false);
                        commandManager.invokeDirectly (cmdShowClipList, false);

                        // Tab to transient on a clip of four hits, at 0.25, 0.75, 1.25 and 1.75 s
                        // (detection runs in the background first)
                        auto& edit = mainComponent->getProject().getEdit();
                        auto tracks = te::getAudioTracks (edit);
                        {
                            auto file = mainComponent->getProject().getFolder().getChildFile ("Samples/Recorded/hits.wav");
                            file.getParentDirectory().createDirectory();
                            file.deleteFile();
                            juce::AudioBuffer<float> hits (1, 96000);
                            hits.clear();

                            for (const double at : { 0.25, 0.75, 1.25, 1.75 })
                                for (int i = 0; i < 2400; ++i)
                                    hits.setSample (0, (int) (at * 48000.0) + i, 0.8f * std::exp (-(float) i / 400.0f)
                                                                                   * (float) std::sin (juce::MathConstants<double>::twoPi * 180.0 * i / 48000.0));

                            std::unique_ptr<juce::OutputStream> out (file.createOutputStream());
                            juce::WavAudioFormat wav;

                            if (auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (1).withBitsPerSample (24)))
                                writer->writeFromAudioSampleBuffer (hits, 0, hits.getNumSamples());

                            engine::edits::insertWaveClip (*tracks[1], "hits", file, { { 0s, te::TimePosition (2s) }, {} });
                        }
                        mainComponent->getViewState().focusTrack (tracks[1]);
                        Playback (edit).setPosition (0.0);
                        commandManager.invokeDirectly (cmdNextTransient, false);

                        juce::Timer::callAfterDelay (4000, [this, save]
                        {
                            auto& e = mainComponent->getProject().getEdit();
                            auto first = Playback (e).getPosition();
                            std::cout << "CHECK next transient moves the playhead: " << (first > 0.0 ? "OK" : "FAIL")
                                      << " (" << first << " s)" << std::endl;
                            commandManager.invokeDirectly (cmdNextTransient, false);
                            auto second = Playback (e).getPosition();
                            commandManager.invokeDirectly (cmdPrevTransient, false);
                            auto back = Playback (e).getPosition();
                            std::cout << "CHECK transients step forward and back: "
                                      << (second > first && std::abs (back - first) < 0.001 ? "OK" : "FAIL")
                                      << " (" << second << " s)" << std::endl;
                            save ("layout_track_io_lists");
                            quit();
                        });
                    });
                });
            });
            return;
        }

        save ("session");
        saveAbout ("about");

        // ELSEWHERE_TEST_SURFACES=1: the Control Surfaces window
        if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_SURFACES", {}).isNotEmpty() && mainComponent != nullptr)
        {
            ControlSurfaceSettings settings (*engine);
            auto img = settings.createComponentSnapshot (settings.getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile ("control_surfaces.png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
        }

        // ELSEWHERE_TEST_ROUTING: the keyed compressor's panel on its own
        if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_ROUTING", {}).isNotEmpty() && mainComponent != nullptr)
        {
            auto& song = mainComponent->getViewState().song();
            const auto tracks = song.tracks();
            const auto first = std::find_if (tracks.begin(), tracks.end(), [] (auto* t) { return t->hasType ("TRACK"); });

            for (auto* node : first != tracks.end() ? SongDevice::chainOf (song.root(), **first) : std::vector<const engine::Node*>())
                if (const auto id = engine::Values::getId (*node); SongDevice (song, id).is<CompressorDevice>())
                {
                    DevicePanel panel (song, id);
                    panel.setSize (panel.getIdealWidth(), 230);
                    auto img = panel.createComponentSnapshot (panel.getLocalBounds(), true, 2.0f);
                    juce::FileOutputStream out (dir.getChildFile ("routing_device.png"));
                    out.setPosition (0); out.truncate();
                    juce::PNGImageFormat().writeImageToStream (img, out);
                    break;
                }
        }

        // ELSEWHERE_TEST_EXPORT_DIALOG=1: the Export dialog, set for the mix and stems
        if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_EXPORT_DIALOG", {}).isNotEmpty() && mainComponent != nullptr)
        {
            auto& project = mainComponent->getProject();
            auto settings = Export::lastSettings();
            settings.what = Export::What::mixAndStems;
            settings.loudness = Export::Loudness::streaming;
            Export::DialogContent content (mainComponent->getViewState().song(), settings, project.getFolder().getChildFile ("Exports"), project.getFolder(), project.getName());
            std::unique_ptr<juce::AlertWindow> aw (Theme::newAlertWindow ("Export", project.getName()));
            aw->addCustomComponent (&content);
            aw->addButton ("Export", 1);
            aw->addButton ("Cancel", 0);
            aw->setVisible (true);
            auto img = aw->createComponentSnapshot (aw->getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out (dir.getChildFile ("export_dialog.png"));
            out.setPosition (0); out.truncate();
            juce::PNGImageFormat().writeImageToStream (img, out);
            aw->removeCustomComponent (0);
        }

        commandManager.invokeDirectly (cmdToggleView, false);
        juce::Timer::callAfterDelay (800, [this, save, saveAbout, saveTextDialog]
        {
            Playback (mainComponent->getProject().getEdit()).setPosition (6.0);
            save ("arrangement");
            commandManager.invokeDirectly (cmdToggleDetail, false);
            juce::Timer::callAfterDelay (800, [this, save, saveAbout, saveTextDialog]
            {
                save ("arrangement_clip");

                // ELSEWHERE_TEST_THEME=light: switch theme live, as the Appearance menu does, and snapshot again
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_THEME", {}) != "light")
                    return quit();

                switchTheme (Themes::light, true);
                juce::Timer::callAfterDelay (800, [this, save, saveAbout, saveTextDialog]
                {
                    save ("arrangement_clip_light");
                    saveAbout ("about_light");
                    saveTextDialog ("text_dialog_light");
                    commandManager.invokeDirectly (cmdToggleView, false);
                    juce::Timer::callAfterDelay (800, [this, save]
                    {
                        save ("session_light");

                        // ELSEWHERE_TEST_MIXER=1: the mixer too, light then dark
                        if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_MIXER", {}).isEmpty())
                            return quit();

                        commandManager.invokeDirectly (cmdToggleMixer, false);
                        juce::Timer::callAfterDelay (1200, [this, save]
                        {
                            save ("mixer_light");
                            switchTheme (Themes::dark, true);
                            juce::Timer::callAfterDelay (800, [save] { save ("mixer"); quit(); });
                        });
                    });
                });
            });
        });
    }

    /** The edit's state minus per-machine and bookkeeping bits, for comparing collaborators. */
    static juce::String canonicalState (te::Edit& edit)
    {
        auto v = edit.state.createCopy();

        for (auto type : { te::IDs::INPUTDEVICES, te::IDs::TRANSPORT })
            v.removeChild (v.getChildWithName (type), nullptr);

        std::function<void (juce::ValueTree)> strip = [&] (juce::ValueTree n)
        {
            for (auto prop : { "lastSignificantChange", "modifiedBy", "windowX", "windowY", "windowLocked",
                               "elsewhereCollabClock", "elsewhereSavedBy", "creationTime", "appVersion" })
                n.removeProperty (prop, nullptr);

            // Empty placeholders the engine adds when it loads a file
            for (int i = n.getNumChildren(); --i >= 0;)
                if (auto c = n.getChild (i); c.hasType ("MODIFIERASSIGNMENTS") && c.getNumChildren() == 0 && c.getNumProperties() == 0)
                    n.removeChild (i, nullptr);

            for (auto c : n)
                strip (c);

            // Inside a track, only the order of same-type children matters (e.g. plugin chain);
            // the engine doesn't care whether OUTPUTDEVICES comes before CLIPSLOTS
            if (n.hasType (te::IDs::TRACK))
            {
                juce::Array<juce::ValueTree> kids;
                for (auto c : n) kids.add (c);
                std::stable_sort (kids.begin(), kids.end(), [] (auto& a, auto& b) { return a.getType().toString() < b.getType().toString(); });
                n.removeAllChildren (nullptr);
                for (auto& c : kids) n.appendChild (c, nullptr);
            }
        };

        strip (v);
        return v.toXmlString();
    }

    /** Dev-only: two instances (ELSEWHERE_USER_ID=A / B) edit the same shared project at once. */
    /** Two people editing together with nothing but the live connection between them. Each step
        waits for the connection, then: an edit and how long it takes to arrive; undo that leaves
        the other person's later change alone; pointers, a ping, Follow and Bring Everyone Here;
        and both copies written out to compare. Prints NET lines (and NET-FAIL for failures). */
    void runNetTest (const juce::String& role, juce::File outDir)
    {
        outDir.createDirectory();
        auto start = juce::Time::getMillisecondCounter();
        auto fail = [role] (const juce::String& what) { std::cout << "NET-FAIL " << role << " " << what << std::endl; };

        // Steps on a shared clock: seconds after both are connected
        auto connectedAt = std::make_shared<juce::uint32> (0);
        auto at = [this, connectedAt] (double seconds, std::function<void()> fn)
        {
            auto ms = (int) (*connectedAt + seconds * 1000.0) - (int) juce::Time::getMillisecondCounter();
            juce::Timer::callAfterDelay (juce::jmax (1, ms), [fn, this] { if (mainComponent != nullptr) fn(); });
        };

        auto findTrack = [this] (const juce::String& prefix) -> te::AudioTrack*
        {
            for (auto t : te::getAudioTracks (mainComponent->getProject().getEdit()))
                if (t->getName().startsWith (prefix))
                    return t;
            return nullptr;
        };

        auto script = [=, this]
        {
            auto& edit = mainComponent->getProject().getEdit();
            auto& vs = mainComponent->getViewState();
            auto* presence = mainComponent->getPresence();

            // 1. A new track, timed from the moment Alice makes it to the moment Bob has it
            at (1.0, [=, this]
            {
                if (role != "A") return;
                auto t = mainComponent->getViewState().song().tracktionTrack (mainComponent->addTrack (false));
                engine::edits::setName (*t, "net " + juce::String ((juce::int64) juce::Time::currentTimeMillis()));
            });

            if (role == "B")
            {
                auto poll = std::make_shared<std::function<void (int)>>();
                *poll = [=] (int tries)
                {
                    if (auto t = findTrack ("net "))
                    {
                        auto sent = t->getName().fromFirstOccurrenceOf ("net ", false, false).getLargeIntValue();
                        std::cout << "NET B edit arrived in " << (juce::Time::currentTimeMillis() - sent) << " ms" << std::endl;
                        return;
                    }
                    if (tries > 1000) return fail ("the new track never arrived");
                    juce::Timer::callAfterDelay (5, [poll, tries] { (*poll) (tries + 1); });
                };
                at (1.0, [poll] { (*poll) (0); });
            }

            // 2. Undo only takes back your own change: Alice sets the track to -6 dB, Bob then
            //    sets it to -12 dB, Alice undoes. Bob's -12 dB should stay, on both copies
            at (3.0, [=, &edit] { if (role == "A") if (auto t = findTrack ("net ")) { edit.getUndoManager().beginNewTransaction ("vol"); engine::edits::setVolumeDb (*t->getVolumePlugin(), -6.0f); edit.getUndoManager().beginNewTransaction(); } });
            at (4.5, [=, &edit] { if (role == "B") if (auto t = findTrack ("net ")) { edit.getUndoManager().beginNewTransaction ("vol"); engine::edits::setVolumeDb (*t->getVolumePlugin(), -12.0f); } });
            at (5.8, [=]
            {
                if (role == "A")
                    if (auto t = findTrack ("net "))
                    {
                        auto db = t->getVolumePlugin()->getVolumeDb();
                        std::cout << "NET A volume once Bob's change is in: " << juce::String (db, 1) << " dB" << std::endl;
                        if (std::abs (db + 12.0f) > 0.2f) fail ("Bob's fader change didn't reach Alice's fader");
                    }
            });
            at (6.0, [=, &edit] { if (role == "A") edit.getUndoManager().undo(); });
            at (7.5, [=]
            {
                if (auto t = findTrack ("net "))
                {
                    auto db = t->getVolumePlugin()->getVolumeDb();
                    std::cout << "NET " << role << " volume after Alice's undo: " << juce::String (db, 1) << " dB" << std::endl;
                    if (std::abs (db + 12.0f) > 0.2f) fail ("undo took back Bob's change (expected -12 dB)");
                }
            });

            // 3. Alice's pointer over the new track, seen by Bob; then she points there (P)
            at (8.0, [=, &vs]
            {
                if (role != "A") return;
                if (auto t = findTrack ("net "))
                {
                    vs.holdLocalPointer = true;
                    vs.localPointer.where = EditViewState::Pointer::Where::arrangement;
                    vs.localPointer.track = t->itemID.getRawID();
                    vs.localPointer.beat = 13.5;
                    vs.localPointer.yInTrack = 0.5f;
                    presence->point();
                }
            });
            at (9.5, [=, &vs]
            {
                if (role != "B") return;
                bool seen = false, pinged = ! vs.pings.empty();
                for (auto& c : vs.collaborators)
                    seen = seen || (c.pointer.where == EditViewState::Pointer::Where::arrangement && std::abs (c.pointer.beat - 13.5) < 1.0e-6);
                std::cout << "NET B sees Alice's pointer: " << (seen ? "yes" : "no") << ", her ping: " << (pinged ? "yes" : "no") << std::endl;
                if (! seen) fail ("Alice's pointer didn't arrive");
                if (! pinged) fail ("Alice's ping didn't arrive");
            });

            // 4. Bob follows Alice; Alice scrolls and zooms; Bob's view goes there too
            at (10.0, [=, &vs]
            {
                if (role == "B")
                    for (auto& c : vs.collaborators)
                        presence->follow (c.userId);
            });
            at (11.0, [=, &vs] { if (role == "A") { vs.viewStartBeat = 37.0; vs.pixelsPerBeat = 48.0; vs.sendChangeMessage(); } });
            at (12.5, [=, &vs]
            {
                if (role != "B") return;
                std::cout << "NET B following: view at beat " << vs.viewStartBeat << ", " << vs.pixelsPerBeat << " px per beat" << std::endl;
                if (vs.viewStartBeat != 37.0 || vs.pixelsPerBeat != 48.0) fail ("following didn't take Bob's view to Alice's");
                presence->stopFollowing();
            });

            // 5. Alice brings everyone to her
            at (13.0, [=] { if (role == "A") presence->bringEveryoneHere(); });
            at (14.5, [=, &vs]
            {
                if (role != "B") return;
                std::cout << "NET B after Bring Everyone Here: " << (vs.followingUserId.isNotEmpty() ? "following Alice" : "not following") << std::endl;
                if (vs.followingUserId.isEmpty()) fail ("Bring Everyone Here didn't start Bob following");
            });

            // 6. Both edit at once for a bit (notes, a rename, a mute), then compare
            at (15.0, [=, this, &edit]
            {
                if (auto t = findTrack ("net "))
                {
                    if (role == "A")
                    {
                        if (auto mc = t->insertMIDIClip ("A riff", te::TimeRange (0s, te::TimePosition (4s)), nullptr))
                            for (int n : { 60, 64, 67 })
                                mc->getSequence().addNote (n, te::BeatPosition::fromBeats (n - 60), 1_bd, 100, 0, &edit.getUndoManager());
                    }
                    else
                    {
                        t->setMute (true);
                        engine::edits::setName (*mainComponent->getViewState().song().tracktionTrack (mainComponent->addTrack (false)), "B track");
                    }
                }
            });

            // 7. Bob talks (a tone in place of his microphone); Alice hears him, then he stops
            at (16.0, [=, this]
            {
                if (role != "B") return;
                mainComponent->getLive()->setTalkTestTone (true);
                mainComponent->getLive()->setTalking (true);
            });
            at (17.5, [=, this]
            {
                if (role != "A") return;
                auto* live = mainComponent->getLive();
                auto talking = live->getTalkingUserIds().contains ("bbbbbbbbbbbbbbbb");
                auto level = live->getTalkLevel ("bbbbbbbbbbbbbbbb");
                std::cout << "NET A hears Bob talking: " << (talking ? "yes" : "no") << ", level " << juce::String (level, 2) << std::endl;
                if (! talking || level < 0.1f) fail ("Bob's voice didn't reach Alice");
            });
            at (18.0, [=, this] { if (role == "B") mainComponent->getLive()->setTalking (false); });
            at (18.8, [=, this]
            {
                if (role != "A") return;
                if (mainComponent->getLive()->getTalkingUserIds().contains ("bbbbbbbbbbbbbbbb")) fail ("Bob still sounds like he's talking after he stopped");
            });

            // 8. Alice records something (a second of tone written into her Samples/Recorded);
            //    the file goes straight over the connection, and Bob's clip plays it
            at (19.0, [=, this]
            {
                if (role != "A") return;
                auto file = mainComponent->getProject().getFolder().getChildFile ("Samples/Recorded/net take.wav");
                file.getParentDirectory().createDirectory();
                file.deleteFile();
                {
                    juce::AudioBuffer<float> tone (1, 48000);
                    for (int i = 0; i < tone.getNumSamples(); ++i)
                        tone.setSample (0, i, 0.4f * (float) std::sin (juce::MathConstants<double>::twoPi * 330.0 * i / 48000.0));
                    std::unique_ptr<juce::OutputStream> out (file.createOutputStream());
                    juce::WavAudioFormat wav;
                    if (auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (1).withBitsPerSample (24)))
                        writer->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples());
                }
                if (auto t = findTrack ("B track"))
                    t->insertWaveClip ("net take", file, { { 8s, te::TimePosition (9s) }, {} }, false);
                else
                    fail ("no track for the recording");
            });
            // Checked from 8 s on, and again every half second while the file's still on its way
            // (a busy machine can take longer), up to 13 s after
            auto recordingArrived = std::make_shared<std::function<void (double)>>();
            *recordingArrived = [=, this, &edit] (double when)
            {
                if (role != "B") return;
                te::WaveAudioClip* clip = nullptr;
                for (auto t : te::getAudioTracks (edit))
                    for (auto c : t->getClips())
                        if (c->getName() == "net take")
                            clip = dynamic_cast<te::WaveAudioClip*> (c);
                if (clip == nullptr) return fail ("Alice's recording never appeared");
                auto f = clip->getOriginalFile();
                auto arrived = Project::getArrivedFolder (mainComponent->getProject().getEditFile());
                auto af = engine::FileInfo::of (edit.engine, f);
                const auto waiting = mainComponent->getCollab()->getWaitingMedia().size();

                if ((! f.isAChildOf (arrived) || ! af->valid) && waiting > 0 && when < 32.0)
                    return at (when + 0.5, [recordingArrived, when] { (*recordingArrived) (when + 0.5); });

                std::cout << "NET B recording: " << f.getFullPathName() << (af->valid ? ", playable" : ", not playable")
                          << ", waiting for " << (int) waiting << " file(s), after " << juce::String (when - 19.0, 1) << " s" << std::endl;
                if (! f.isAChildOf (arrived)) fail ("the recording didn't come over the connection");
                if (! af->valid || af->lengthInSeconds() < 0.9) fail ("the recording that arrived isn't playable");
            };
            at (27.0, [recordingArrived] { (*recordingArrived) (27.0); });

            // 9. Alice sets a loop; Bob's loop is the same
            at (20.0, [=, &edit]
            {
                if (role != "A") return;
                engine::edits::setLoopRange (edit, { te::TimePosition (2s), te::TimePosition (6s) });
                Playback (edit).setLooping (true);
            });
            at (21.5, [=, &edit]
            {
                if (role != "B") return;
                Playback t (edit);
                std::cout << "NET B loop: " << (t.isLooping() ? "on" : "off") << ", " << t.getLoopRange().start
                          << " to " << t.getLoopRange().end << " s" << std::endl;
                if (! t.isLooping() || std::abs (t.getLoopRange().start - 2.0) > 1.0e-6
                     || std::abs (t.getLoopRange().end - 6.0) > 1.0e-6)
                    fail ("Alice's loop didn't reach Bob");
            });

            // 10. Alice's pointer over the transport bar (not the tracks): Bob sees it there
            at (21.0, [=, &vs]
            {
                if (role != "A") return;
                vs.localPointer = {};
                vs.localPointer.where = EditViewState::Pointer::Where::window;
                vs.localPointer.region = "transport";
                vs.localPointer.fx = 0.3f;
                vs.localPointer.fy = 0.5f;
            });
            at (22.5, [=, &vs]
            {
                if (role != "B") return;
                bool seen = false;
                for (auto& c : vs.collaborators)
                    seen = seen || (c.pointer.where == EditViewState::Pointer::Where::window && c.pointer.region == "transport"
                                     && std::abs (c.pointer.fx - 0.3f) < 1.0e-4f);
                std::cout << "NET B sees Alice's pointer over the transport bar: " << (seen ? "yes" : "no") << std::endl;
                if (! seen) fail ("Alice's pointer over the transport bar didn't arrive");
            });

            // 11. Bob follows Alice; she plays, and so does he, from where she is; she stops, he stops
            at (22.6, [=, &vs, &edit]
            {
                if (role != "B") return;
                Playback (edit).setLooping (false);    // (only so the playhead check below is simple)
                for (auto& c : vs.collaborators)
                    presence->follow (c.userId);
            });
            // (Only that he plays and stops with her: the playhead only moves with an audio device,
            // which the test runs without)
            at (23.0, [=, &edit] { if (role == "A") { Playback (edit).setLooping (false); Playback (edit).play(); } });
            at (24.5, [=, &edit]
            {
                if (role != "B") return;
                Playback t (edit);
                std::cout << "NET B following Alice's playback: " << (t.isPlaying() ? "playing" : "stopped") << std::endl;
                if (! t.isPlaying()) fail ("Bob didn't start playing with Alice");
            });
            at (25.0, [=, &edit] { if (role == "A") Playback (edit).stop(); });
            at (26.3, [=, &edit]
            {
                if (role != "B") return;
                if (Playback (edit).isPlaying()) fail ("Bob kept playing after Alice stopped");
                presence->stopFollowing();
            });

            // 12. Both go live; Alice records, and Bob's computer records too; she stops, he stops
            at (26.5, [=, this] { mainComponent->getLive()->start(); });
            at (28.0, [=, &edit] { if (role == "A") Playback (edit).toggleRecord(); });
            at (29.5, [=, &edit]
            {
                if (role != "B") return;
                std::cout << "NET B when Alice records: " << (Playback (edit).isRecording() ? "recording" : "not recording") << std::endl;
                if (! Playback (edit).isRecording()) fail ("Bob didn't record with Alice");
            });
            at (29.6, [=, this]
            {
                if (role != "A") return;
                bool shown = false;
                for (auto& p : mainComponent->getCollab()->getOthersOnline())
                    shown = shown || (p.userId == "bbbbbbbbbbbbbbbb" && p.recording);
                std::cout << "NET A sees Bob recording: " << (shown ? "yes" : "no") << std::endl;
                if (! shown) fail ("Alice can't see that Bob's recording");
            });
            at (30.0, [=, &edit] { if (role == "A") Playback (edit).toggleRecord(); });
            at (31.5, [=, this, &edit]
            {
                if (role == "B" && Playback (edit).isRecording()) fail ("Bob kept recording after Alice stopped");
                mainComponent->getLive()->stop();
            });

            at (32.5, [=, this, &edit]
            {
                outDir.getChildFile (role + ".xml").replaceWithText (canonicalState (edit));
                Project::getArrivedFolder (mainComponent->getProject().getEditFile()).deleteRecursively();
                std::cout << "NET " << role << " done, tracks=" << te::getAudioTracks (edit).size() << std::endl;
                quit();
            });
        };

        // Wait for the connection (the handshake goes through the shared folder)
        auto waitForConnection = std::make_shared<std::function<void()>>();
        *waitForConnection = [=, this]
        {
            if (mainComponent == nullptr)
                return;

            auto* live = mainComponent->getLive();

            // A network that never allows a direct connection: each should say it can't reach the other
            if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_NO_DIRECT", {}).isNotEmpty())
            {
                auto other = role == "A" ? juce::String ("bbbbbbbbbbbbbbbb") : juce::String ("aaaaaaaaaaaaaaaa");

                if (live->getUnreachableUserIds().contains (other))
                {
                    std::cout << "NET " << role << " says it can't connect after " << (juce::Time::getMillisecondCounter() - start) / 1000.0 << " s" << std::endl;
                    if (live->getNumConnected() > 0) fail ("connected although direct connections were blocked");
                    outDir.getChildFile (role + ".xml").replaceWithText ("unreachable");
                    quit();
                    return;
                }

                if (juce::Time::getMillisecondCounter() - start > 40000)
                {
                    fail ("never said it couldn't connect");
                    quit();
                    return;
                }

                juce::Timer::callAfterDelay (100, *waitForConnection);
                return;
            }

            if (live->getNumConnected() > 0)
            {
                // Both start the script together: the second to connect waits a moment for the first
                *connectedAt = juce::Time::getMillisecondCounter() + 1500;
                std::cout << "NET " << role << " connected after " << (juce::Time::getMillisecondCounter() - start) / 1000.0 << " s" << std::endl;
                juce::Timer::callAfterDelay (1500, script);
                return;
            }

            if (juce::Time::getMillisecondCounter() - start > 90000)
            {
                fail ("never connected");
                quit();
                return;
            }

            juce::Timer::callAfterDelay (100, *waitForConnection);
        };

        juce::Timer::callAfterDelay (500, *waitForConnection);
    }

    void runCollabTest (const juce::String& role, juce::File outDir)
    {
        outDir.createDirectory();
        auto step = [] (int ms, std::function<void()> fn) { juce::Timer::callAfterDelay (ms, std::move (fn)); };

        // C: someone opening the project afterwards: just load, catch up, and report
        if (role == "C")
        {
            step (6000, [this, outDir]
            {
                auto& edit = mainComponent->getProject().getEdit();
                outDir.getChildFile ("C.xml").replaceWithText (canonicalState (edit));
                std::cout << "COLLAB C pending=" << mainComponent->getCollab()->getNumPendingRemote()
                          << " tracks=" << te::getAudioTracks (edit).size() << std::endl;
                quit();
            });
            return;
        }

        step (1500, [this, role]
        {
            auto& edit = mainComponent->getProject().getEdit();
            auto& um = edit.getUndoManager();
            auto findTrack = [&edit] (const juce::String& name) -> te::AudioTrack*
            {
                for (auto t : te::getAudioTracks (edit))
                    if (t->getName().startsWith (name))
                        return t;
                return nullptr;
            };

            if (role == "A")
            {
                auto t = dynamic_cast<te::AudioTrack*> (mainComponent->getViewState().song().tracktionTrack (mainComponent->addTrack (true)));
                engine::edits::setName (*t, "A track");
                engine::edits::setVolumeDb (*t->getVolumePlugin(), -6.0f);
                if (auto b = findTrack ("Bass")) engine::edits::setName (*b, "Bass renamed by A");
                if (auto d = findTrack ("drums"))
                    Comments::add (mainComponent->getViewState().song(), mainComponent->getCollab()->getIdentity(), d->itemID.getRawID(), { 4.0, 8.0 }, "Kick is too loud in the intro");

                if (auto mc = t->insertMIDIClip ("A riff", te::TimeRange (0s, te::TimePosition (4s)), nullptr))
                    for (int n : { 60, 64, 67 })
                        mc->getSequence().addNote (n, te::BeatPosition::fromBeats (n - 60), 1_bd, 100, 0, &um);
            }
            else
            {
                auto t = mainComponent->getViewState().song().tracktionTrack (mainComponent->addTrack (false));
                engine::edits::setName (*t, "B track");
                engine::edits::setBpm (*edit.tempoSequence.getTempo (0), 128.0);
                if (auto b = findTrack ("Bass")) engine::edits::setName (*b, "Bass renamed by B");
                if (auto g = findTrack ("Guitar")) g->setMute (true);
            }
        });

        step (3500, [this, role]
        {
            auto& edit = mainComponent->getProject().getEdit();

            if (role == "A")
            {
                for (auto t : te::getAudioTracks (edit))
                    if (t->getName() == "drums")
                        engine::edits::setVolumeDb (*t->getVolumePlugin(), -3.0f);

                // A drum track with a chorus section (its notes aren't synced: Bob generates his own)
                if (const auto dt = mainComponent->addDrumTrack())
                {
                    auto& song = mainComponent->getViewState().song();
                    const auto path = song.track (dt)->path();
                    song.change ({}, [&] (engine::song::Writer& w) { engine::song::setName (w, *w.root().at (path), "Drums by A"); });
                    DrumTrack::createSection (song, dt, 32.0, 48.0, "Chorus", drums::Style::rock);
                }

                // New audio arriving mid-session (tests audio that syncs after the edit that uses it)
                auto newAudio = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_NEW_AUDIO", {});
                if (newAudio.isNotEmpty())
                    mainComponent->importAsNewTracks ({ juce::File (newAudio) }, 0.0);
            }
            else
            {
                Mixing::createReturnTrack (mainComponent->getViewState().song());

                for (auto t : te::getAudioTracks (edit))
                    if (t->getName().startsWith ("hydra"))
                        edit.deleteTrack (t);
            }
        });

        // Both change the same drum section at the same moment: Alice the complexity, Bob the style
        step (9000, [this, role]
        {
            auto& edit = mainComponent->getProject().getEdit();
            for (auto t : te::getAudioTracks (edit))
                for (auto c : t->getClips())
                    if (DrumTrack::isSection (c->state) && DrumTrack::getLabel (c->state) == "Chorus")
                    {
                        edit.getUndoManager().beginNewTransaction ("test");
                        if (role == "A") engine::edits::setProperty (c->edit, c->state, DrumTrack::Props::complexity, 0.9, true);
                        else             engine::edits::setProperty (c->edit, c->state, DrumTrack::Props::style, (int) drums::Style::funk, true);
                    }
        });

        // Screenshot of the collaboration UI (presence chips, comments) while both are connected
        step (13000, [this, role, outDir]
        {
            if (role != "A")
                return;

            commandManager.invokeDirectly (cmdToggleView, false);
            auto& vs = mainComponent->getViewState();
            vs.detailMode = EditViewState::DetailMode::comments;
            vs.sendChangeMessage();

            juce::Timer::callAfterDelay (1200, [this, outDir]
            {
                auto* c = window->getContentComponent();
                auto img = c->createComponentSnapshot (c->getLocalBounds(), true, 1.0f);
                juce::FileOutputStream out (outDir.getChildFile ("A_ui.png"));
                juce::PNGImageFormat().writeImageToStream (img, out);
            });
        });

        // Let both sides exchange everything, save, then write out what each ended up with
        step (16000, [this] { mainComponent->getProject().save(); });

        step (20000, [this, role, outDir]
        {
            auto& edit = mainComponent->getProject().getEdit();
            outDir.getChildFile (role + ".xml").replaceWithText (canonicalState (edit));
            int missing = 0;
            for (auto t : te::getAudioTracks (edit))
                for (auto c : t->getClips())
                    if (auto ac = dynamic_cast<te::AudioClipBase*> (c); ac != nullptr && ! ac->getOriginalFile().existsAsFile())
                        ++missing;

            for (auto t : te::getAudioTracks (edit))
                for (auto c : t->getClips())
                    if (auto mc = dynamic_cast<te::MidiClip*> (c); mc != nullptr && DrumTrack::isSection (mc->state))
                    {
                        auto s = DrumTrack::readSettings (mc->state);
                        std::cout << "COLLAB-DRUMS " << role << " " << DrumTrack::getLabel (mc->state) << " style=" << drums::styleName (s.style)
                                  << " complexity=" << s.complexity << " notes=" << mc->getSequence().getNumNotes() << std::endl;
                    }

            std::cout << "COLLAB " << role << " pending=" << mainComponent->getCollab()->getNumPendingRemote()
                      << " tracks=" << te::getAudioTracks (edit).size() << " missingAudio=" << missing << std::endl;
            quit();
        });
    }

    /** Dev-only: both instances go live, play (muted), and report what they exchanged. */
    void runLiveTest (const juce::String& role, juce::File outDir)
    {
        outDir.createDirectory();

        juce::Timer::callAfterDelay (1500, [this]
        {
            auto& edit = mainComponent->getProject().getEdit();
            if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_NO_MUTE", {}).isEmpty())
                engine::edits::setVolumeDb (*edit.getMasterVolumePlugin(), -100.0f);   // silent speakers; capture happens before the master fader
            if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_REALTIME", {}).isNotEmpty())
                mainComponent->getLive()->setRealtime (true);

            if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_NO_LIVE", {}).isEmpty())
                mainComponent->toggleLive();

            Playback (edit).setPosition (0.0);
            Playback (edit).play();
        });

        // Shared Session view: Alice makes a Session clip (collab sync delivers it to Bob),
        // launches it, then stops everything; Bob reports what his copy is doing
        auto firstSlotClip = [this]() -> te::Clip*
        {
            if (auto t = te::getAudioTracks (mainComponent->getProject().getEdit()).getFirst())
                if (auto slot = t->getClipSlotList().getClipSlots()[0])
                    return slot->getClip();
            return nullptr;
        };

        if (role == "A")
        {
            juce::Timer::callAfterDelay (2000, [this]
            {
                auto& edit = mainComponent->getProject().getEdit();
                edit.getSceneList().ensureNumberOfScenes (1);
                if (auto t = te::getAudioTracks (edit).getFirst())
                {
                    t->getClipSlotList().ensureNumberOfSlots (1);
                    if (auto slot = t->getClipSlotList().getClipSlots()[0]; slot != nullptr && slot->getClip() == nullptr)
                        if (auto c = te::insertMIDIClip (*slot, "Shared", { 0s, edit.tempoSequence.toTime (te::BeatPosition::fromBeats (4.0)) }))
                            c->getSequence().addNote (60, te::BeatPosition(), te::BeatDuration::fromBeats (1.0), 100, 0, nullptr);
                }
            });
            juce::Timer::callAfterDelay (20000, [this, firstSlotClip] { if (auto c = firstSlotClip()) Launcher::userLaunchClip (mainComponent->getViewState().song(), c->itemID.getRawID()); });
            juce::Timer::callAfterDelay (30000, [this] { Launcher::userStopAll (mainComponent->getViewState().song()); });
        }
        else
        {
            // Bob records the session from 10 s to 40 s: Alice's computer records with him (her log
            // says LIVE-RECORD), onto her own armed tracks, so there's no copy of her mix on his
            juce::Timer::callAfterDelay (10000, [this] { Playback (mainComponent->getProject().getEdit()).toggleRecord(); });
            juce::Timer::callAfterDelay (40000, [this] { Playback (mainComponent->getProject().getEdit()).toggleRecord(); });
            juce::Timer::callAfterDelay (43000, [this]
            {
                int copies = 0;
                for (auto t : te::getAudioTracks (mainComponent->getProject().getEdit()))
                    copies += t->getName().endsWith ("(live)") ? 1 : 0;
                std::cout << "LIVE-REC-CHECK B copies of other players' mixes: " << copies << (copies == 0 ? " (right)" : " (wrong: they record their own)") << std::endl;
            });

            for (int t : { 26000, 36000 })
                juce::Timer::callAfterDelay (t, [this, firstSlotClip, t]
                {
                    auto c = firstSlotClip();
                    bool queued = false;
                    std::cout << "LIVE-LAUNCH-CHECK B T+" << t / 1000 << "s hasClip=" << (c != nullptr)
                              << " playing=" << (c != nullptr && Launcher::isPlayingOrQueued (mainComponent->getViewState().song(), c->itemID.getRawID(), queued)) << std::endl;
                });
        }

        // Optional: per-track meters while playing (ELSEWHERE_TEST_METERS=1), to find silent tracks
        if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_METERS", {}).isNotEmpty())
        {
            static std::map<juce::String, std::unique_ptr<engine::Meters::Tap>> meters;

            juce::Timer::callAfterDelay (2500, [this]
            {
                if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_BACK", {}).isNotEmpty())
                {
                    auto& song = mainComponent->getViewState().song();

                    for (auto* n : song.tracks())
                        if (n->hasType ("TRACK"))
                            engine::Launching::backToArrangement (song, engine::OpenSong::idOf (*n));
                }

                for (auto t : te::getAudioTracks (mainComponent->getProject().getEdit()))
                {
                    if (auto meter = t->getLevelMeterPlugin())
                        meters[t->getName()] = std::make_unique<engine::Meters::Tap> (*meter);
                }
            });

            for (int t = 5000; t < 20000; t += 5000)
                juce::Timer::callAfterDelay (t, [t]
                {
                    std::cout << "METERS T+" << t / 1000 << "s";
                    for (auto& [name, c] : meters)
                        std::cout << " | " << name << "=" << juce::roundToInt (juce::jmax (c->takeLevel (0), c->takeLevel (1)));
                    std::cout << std::endl;
                });
        }

        for (int t = 3000; t < 47000; t += 3000)
            juce::Timer::callAfterDelay (t, [this, t]
            {
                Playback tr (mainComponent->getProject().getEdit());
                std::cout << "t=" << juce::Time::getMillisecondCounter() << " T+" << t / 1000 << "s playing=" << tr.isPlaying() << " pos=" << tr.getPosition()
                          << " peers=" << mainComponent->getLive()->getPeers().size();

                for (auto& p : mainComponent->getLive()->getPeers())
                {
                    std::cout << " hearing " << p.name << " at level " << p.level;

                    if (mainComponent->getLive()->isRealtime())
                        std::cout << " latency~" << juce::roundToInt (p.estimatedLatencyMs) << "ms buffer=" << juce::roundToInt (p.jitterBufferMs)
                                  << "ms underruns=" << p.underruns << " rtt=" << juce::roundToInt (p.roundTripMs) << "ms"
                                  << " buffered=" << juce::roundToInt (p.bufferedMs) << "ms drift=" << juce::roundToInt (p.clockDriftPpm) << "ppm";
                }

                std::cout << std::endl;
            });

        juce::Timer::callAfterDelay (47000, [this, role, outDir]
        {
            commandManager.invokeDirectly (cmdToggleView, false);
            mainComponent->getViewState().detailMode = EditViewState::DetailMode::live;
            mainComponent->getViewState().sendChangeMessage();
            auto* c = window->getContentComponent();
            auto img = c->createComponentSnapshot (c->getLocalBounds(), true, 1.0f);
            juce::FileOutputStream out (outDir.getChildFile (role + "_live.png"));
            juce::PNGImageFormat().writeImageToStream (img, out);
        });

        juce::Timer::callAfterDelay (48000, [this, role]
        {
            auto* live = mainComponent->getLive();
            auto stats = live->getStats();
            std::cout << "LIVE " << role << " sent=" << stats.intervalsSent << " received=" << stats.intervalsReceived
                      << " interval=" << stats.currentInterval;

            for (auto& p : live->getPeers())
                std::cout << " | peer=" << p.name << " connected=" << p.connected << " rtt=" << juce::roundToInt (p.roundTripMs)
                          << "ms lastInterval=" << p.lastIntervalReceived << " state=" << p.state;

            std::cout << std::endl;
            live->stop();
            Playback (mainComponent->getProject().getEdit()).stopAndDisconnect();
            quit();
        });
    }

    /** Dev-only: exercises freeze, bounce, warp markers, presets and templates, writing results to stdout. */
    void runPhase1Checks (std::function<void (const juce::String&)> save)
    {
        static bool hasRun = false;
        if (hasRun) return;
        hasRun = true;


        auto& project = mainComponent->getProject();
        auto& edit = project.getEdit();
        auto& vs = mainComponent->getViewState();
        auto report = [] (const juce::String& what, bool ok) { std::cout << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << std::endl; };

        te::AudioTrack* keys = nullptr, *vocals = nullptr, *bass = nullptr, *ret = nullptr;
        for (auto t : te::getAudioTracks (edit))
        {
            if (t->getName().startsWith ("03")) keys = t;
            if (t->getName().startsWith ("04")) vocals = t;
            if (t->getName().startsWith ("02")) bass = t;
            if ((engine::returnBusOf (*t) >= 0)) ret = t;
        }

        // Presets: save the return's reverb, change it, load it back
        if (ret != nullptr)
        {
            auto userPlugins = EngineHelpers::getUserPlugins (*ret);
            if (auto reverb = userPlugins.getFirst())
            {
                auto param = reverb->getAutomatableParameters().getFirst();
                auto original = param->getCurrentValue();
                const SongDevice device (vs.song(), reverb->itemID.getRawID());
                report ("preset save", Library::savePreset (device, "Test Preset"));
                engine::edits::setParameter (*param, param->getValueRange().getStart());
                auto presetFile = Library::getPresetFolder (device).getChildFile ("Test Preset.elsewherepreset");
                report ("preset load", Library::loadPreset (device, presetFile));
                report ("preset restores value", std::abs (param->getCurrentValue() - original) < 0.001f);
                presetFile.deleteFile();
            }
        }

        // Template: should contain tracks but no audio clips
        auto templateFile = Library::getTemplatesFolder().getChildFile ("Test Template.elsewhere");
        project.save();
        report ("template save", Library::saveTemplate (project.getEditFile(), templateFile));
        auto templateText = templateFile.loadFileAsString();
        report ("template has no audio clips", templateText.isNotEmpty() && ! templateText.contains ("<AUDIOCLIP"));
        report ("template keeps tracks", templateText.contains ("03 Keys"));
        templateFile.deleteFile();

        // Freeze
        if (vocals != nullptr)
        {
            engine::edits::setFrozen (*vocals, true);
            report ("freeze", vocals->isFrozen (te::Track::individualFreeze));
        }

        // Bounce
        if (keys != nullptr)
        {
            auto before = te::getAudioTracks (edit).size();
            bounceTrack (*keys, edit, vs);
            report ("bounce adds track", te::getAudioTracks (edit).size() == before + 1);
            report ("bounce file written", project.getFolder().getChildFile ("Samples/Bounced").getNumberOfChildFiles (juce::File::findFiles) > 0);
        }

        // Warp markers + sample editor
        if (bass != nullptr)
        {
            if (auto clip = dynamic_cast<te::WaveAudioClip*> (bass->getClips().getFirst()))
            {
                clip->setWarpTime (true);
                auto& wtm = clip->getWarpTimeManager();
                auto n = wtm.getMarkers().size();
                wtm.insertMarker (te::WarpMarker (4s, 5s));
                report ("warp marker added", wtm.getMarkers().size() == n + 1);
                vs.selectionManager.selectOnly (clip);
                vs.detailMode = EditViewState::DetailMode::clip;
                vs.sendChangeMessage();
            }
        }

        commandManager.invokeDirectly (cmdToggleView, false);

        juce::Timer::callAfterDelay (2500, [this, save]
        {
            save ("phase1_arrangement");
            mainComponent->getProject().save();

            // Open (then close) every dialog, so assertion failures in them show up in the log
            std::cout << "CHECK-DIALOGS begin" << std::endl;
            mainComponent->showImportDialog();
            showAudioSettings();
            showPluginManager();
            mainComponent->showShareDialog();
            mainComponent->showVersionHistory();

            juce::Timer::callAfterDelay (1500, [this]
            {
                mainComponent->dismissFileChooser();
                juce::ModalComponentManager::getInstance()->cancelAllModalComponents();

                for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
                    if (auto dw = dynamic_cast<juce::DialogWindow*> (juce::TopLevelWindow::getTopLevelWindow (i)))
                        delete dw;

                std::cout << "CHECK-DIALOGS end" << std::endl;
                quit();
            });
        });
    }

    /** Opens a project. One whose file can't be read isn't opened (it would show as an empty
        project, and saving that would replace the real one); one with unsaved changes left by a
        session that didn't close properly opens as last saved, and asks about them. */
    void loadProject (const juce::File& editFile)
    {
        if (window == nullptr)
            return;

        if (Project::isDamaged (editFile))
            return projectIsDamaged (editFile);

        loadProjectNow (editFile, false);

        if (auto when = Project::getRecoveryTime (*engine, editFile); when && mainComponent != nullptr && mainComponent->getProject().hasRecoveryPending())
            askAboutRecovery (editFile, *when);
    }

    void askAboutRecovery (const juce::File& editFile, juce::Time when)
    {
        auto options = juce::MessageBoxOptions()
                         .withIconType (juce::MessageBoxIconType::QuestionIcon)
                         .withTitle ("Recover unsaved changes?")
                         .withMessage ("Elsewhere didn't close properly while \"" + editFile.getFileNameWithoutExtension() + "\" had unsaved changes, last kept at "
                                       + when.toString (true, true, false) + ". The project was last saved at "
                                       + editFile.getLastModificationTime().toString (true, true, false) + ".\n\n"
                                       "Recover opens those changes; nothing is saved over until you save. Open Last Saved keeps them "
                                       "in Version History instead.")
                         .withButton ("Recover")
                         .withButton ("Open Last Saved");

        juce::AlertWindow::showAsync (options, [this, editFile] (int result)
        {
            // Still the project the question was about?
            if (mainComponent == nullptr || mainComponent->getProject().getEditFile() != editFile
                 || ! mainComponent->getProject().hasRecoveryPending())
                return;

            if (result == 1)
                loadProjectNow (editFile, true);
            else
                mainComponent->getProject().setRecoveryAside();
        });
    }

    void projectIsDamaged (const juce::File& editFile)
    {
        // Something has to be open: at launch, that's a new project
        if (mainComponent == nullptr)
            loadProjectNow (Project::createProjectFolder (Project::getDefaultProjectsFolder(), "Untitled"), false);

        auto options = juce::MessageBoxOptions()
                         .withIconType (juce::MessageBoxIconType::WarningIcon)
                         .withTitle ("This project can't be read")
                         .withMessage ("\"" + editFile.getFileName() + "\" is damaged, or hasn't finished syncing. It hasn't been changed.\n\n"
                                       "If it's in a synced folder, wait for syncing to finish and open it again. Otherwise, Open Last Saved Version "
                                       "puts the most recent version from its history in its place, and keeps the damaged file in the history too.")
                         .withButton ("Open Last Saved Version")
                         .withButton ("Cancel");

        juce::AlertWindow::showAsync (options, [this, editFile] (int result)
        {
            if (result != 1)
                return;

            if (Project::restoreLatestBackup (editFile))
                confirmDiscardChanges ([this, editFile] { loadProject (editFile); });
            else
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "No saved version to open",
                    "This project's history has no saved version that can be read.");
        });
    }

    void loadProjectNow (const juce::File& editFile, bool recover)
    {
        window->clearContentComponent();
        mainComponent = nullptr;

        auto* mc = new MainComponent (*engine, editFile, *this, recover);
        mainComponent = mc;
        mc->setSize (1400, 860);
        mc->onTitleChanged = [this] { updateTitle(); };
        mc->onMenuStateChanged = [this] { menuItemsChanged(); };
        window->setContentOwned (mc, false);

        commandManager.registerAllCommandsForTarget (mc);
        commandManager.setFirstCommandTarget (mc);
        menuItemsChanged();

        addRecentProject (editFile);
        updateTitle();
        if (mc->isShowing())
            mc->grabKeyboardFocus();

        juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<MainComponent> (mc)]
        {
            if (sp != nullptr)
                sp->checkProjectAudio();
        });
    }

    void openProjectChecked (const juce::File& f)
    {
        // Is a friend editing this right now (via Dropbox)?
        auto lock = Project::readForeignLock (f.getParentDirectory());

        // Shared projects are meant to be open in several places at once
        if (! lock || Project::isSharedProjectFile (f))
            return loadProject (f);

        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Project in use",
            lock->user + " is currently working on this project (" + lock->machine + "). "
            "If you both make changes, Dropbox will create a conflicted copy. Open it anyway?",
            "Open Anyway", "Cancel", nullptr,
            juce::ModalCallbackFunction::create ([this, f] (int r) { if (r == 1) loadProject (f); }));
    }

    void confirmDiscardChanges (std::function<void()> then)
    {
        // Mid-take: stop and keep it first (stopping saves the project), then carry on
        if (mainComponent != nullptr)
        {
            auto& edit = mainComponent->getProject().getEdit();

            if (Playback (edit).isRecording())
            {
                Playback (edit).toggleRecord();
                mainComponent->getProject().save();
            }
        }

        if (mainComponent == nullptr || ! mainComponent->getProject().hasChangedSinceSaved())
            return then();

        auto options = juce::MessageBoxOptions()
                         .withIconType (juce::MessageBoxIconType::QuestionIcon)
                         .withTitle ("Save changes?")
                         .withMessage ("Do you want to save the changes to \"" + mainComponent->getProject().getName() + "\"?")
                         .withButton ("Save")
                         .withButton ("Don't Save")
                         .withButton ("Cancel");

        juce::AlertWindow::showAsync (options, [this, then] (int result)
        {
            // Only carry on once the project really is saved
            if (result == 1)       { saveProjectThen ([then] (bool saved) { if (saved) then(); }); }
            else if (result == 2)  { then(); }
        });
    }

    void updateTitle()
    {
        if (window != nullptr && mainComponent != nullptr)
        {
            auto& p = mainComponent->getProject();
            // Just the project: the menu bar and the wordmark already say it's Elsewhere
            auto name = p.getName().isNotEmpty() ? p.getName() : juce::String ("Elsewhere");
            window->setName (name + (p.hasChangedSinceSaved() ? " *" : ""));
        }
    }

    static bool isTemporaryLocation (const juce::File& f)
    {
        auto path = f.getFullPathName();
        return f.isAChildOf (juce::File::getSpecialLocation (juce::File::tempDirectory))
                || path.startsWith ("/private/var/folders/") || path.startsWith ("/var/folders/")
                || path.startsWith ("/tmp/") || path.startsWith ("/private/tmp/");
    }

    juce::File getRecentProject()
    {
        auto recent = Settings::file().getValue ("recentProjects");
        juce::RecentlyOpenedFilesList list;
        list.restoreFromString (recent);
        list.removeNonExistentFiles();

        // Never reopen something in a temporary folder (e.g. a copy made by a test run)
        for (int i = 0; i < list.getNumFiles(); ++i)
            if (! isTemporaryLocation (list.getFile (i)))
                return list.getFile (i);

        return {};
    }

    void addRecentProject (const juce::File& f)
    {
        if (isTestRun)
            return;

        auto& props = Settings::file();
        juce::RecentlyOpenedFilesList list;
        list.restoreFromString (props.getValue ("recentProjects"));
        list.addFile (f);

        for (int i = list.getNumFiles(); --i >= 0;)
            if (isTemporaryLocation (list.getFile (i)))
                list.removeFile (list.getFile (i));

        props.setValue ("recentProjects", list.toString());

        // macOS can only add files that exist on disk (new projects aren't saved yet)
        if (f.existsAsFile())
            list.registerRecentFileNatively (f);
    }

    //==============================================================================
    // MenuBarModel
    juce::StringArray getMenuBarNames() override
    {
       #if JUCE_MAC
        return { "File", "Edit", "Create", "View", "Options" };
       #else
        return { "File", "Edit", "Create", "View", "Options", "Help" };   // the Mac has About in the Elsewhere menu
       #endif
    }

    juce::PopupMenu getMenuForIndex (int index, const juce::String&) override
    {
        juce::PopupMenu m;
        auto* cm = &commandManager;

        if (index == 0)
        {
            m.addCommandItem (cm, cmdNewProject);
            m.addCommandItem (cm, cmdNewMasteringProject);

            juce::PopupMenu templates;
            auto templateFiles = Library::getTemplates();
            for (int i = 0; i < templateFiles.size(); ++i)
                templates.addItem (7000 + i, templateFiles[i].getFileNameWithoutExtension());
            if (templateFiles.isEmpty())
                templates.addItem (-1, "No templates yet", false);
            m.addSubMenu ("New Project from Template", templates);

            m.addCommandItem (cm, cmdOpenProject);

            juce::PopupMenu recent;
            juce::RecentlyOpenedFilesList list;
            list.restoreFromString (Settings::file().getValue ("recentProjects"));
            list.createPopupMenuItems (recent, 5000, true, true);
            m.addSubMenu ("Open Recent", recent);

            // A song opened from an album
            if (mainComponent != nullptr && Mastering::getReturn (Settings::file(),
                                                                  mainComponent->getProject().getEditFile()).existsAsFile())
                m.addCommandItem (cm, cmdBackToAlbum);

            m.addSeparator();
            m.addCommandItem (cm, cmdSave);
            m.addCommandItem (cm, cmdSaveAs);
            m.addSeparator();
            m.addCommandItem (cm, cmdImportAudio);
            if (mainComponent != nullptr && mainComponent->isMastering())
                m.addCommandItem (cm, cmdAddSong);
            m.addCommandItem (cm, cmdExport);
            m.addCommandItem (cm, cmdExportSeveral);
            m.addSeparator();
            m.addCommandItem (cm, cmdImportSession);
            m.addCommandItem (cm, cmdExportDawProject);
            m.addSeparator();
            m.addCommandItem (cm, cmdShareProject);
            m.addCommandItem (cm, cmdPointHere);
            m.addCommandItem (cm, cmdBringEveryoneHere);
            m.addCommandItem (cm, cmdTalk);
            m.addCommandItem (cm, cmdVersionHistory);
            m.addSeparator();
            m.addItem (6002, "Save as Template...");
            m.addItem (6003, "Save as Default Template");
            m.addSeparator();
            m.addItem (6001, "Show Project in " + fileManagerName());
        }
        else if (index == 1)
        {
            m.addCommandItem (cm, cmdUndo);
            m.addCommandItem (cm, cmdRedo);
            m.addSeparator();
            m.addCommandItem (cm, cmdDuplicate);
            m.addCommandItem (cm, cmdSplit);
            m.addCommandItem (cm, cmdDelete);
            m.addSeparator();
            m.addCommandItem (cm, cmdEditShuffle);
            m.addCommandItem (cm, cmdEditSlip);
            m.addCommandItem (cm, cmdEditSpot);
            m.addCommandItem (cm, cmdEditGrid);
        }
        else if (index == 2)
        {
            m.addCommandItem (cm, cmdNewAudioTrack);
            m.addCommandItem (cm, cmdNewMidiTrack);
            m.addCommandItem (cm, cmdNewDrumTrack);
            m.addCommandItem (cm, cmdNewReturnTrack);
            m.addSeparator();
            m.addCommandItem (cm, cmdGroupTracks);
        }
        else if (index == 3)
        {
            m.addCommandItem (cm, cmdShowArrangement);
            m.addCommandItem (cm, cmdShowSession);
            m.addCommandItem (cm, cmdToggleMixer);
            m.addCommandItem (cm, cmdToggleView);
            m.addSeparator();
            m.addCommandItem (cm, cmdShowTrackList);
            m.addCommandItem (cm, cmdToggleBrowser);
            m.addCommandItem (cm, cmdShowDetail);
            m.addCommandItem (cm, cmdToggleDetail);
            m.addCommandItem (cm, cmdShowClipList);
            m.addCommandItem (cm, cmdShowScenes);
            m.addCommandItem (cm, cmdShowTrackIO);
            m.addSeparator();
            m.addCommandItem (cm, cmdShowAutomation);
            m.addCommandItem (cm, cmdFollow);
            m.addCommandItem (cm, cmdFaderSnap);
            m.addSeparator();
            m.addCommandItem (cm, cmdZoomIn);
            m.addCommandItem (cm, cmdZoomOut);
            m.addCommandItem (cm, cmdZoomToFit);
            m.addSeparator();
            m.addCommandItem (cm, cmdPlayStop);
            m.addCommandItem (cm, cmdRecord);
            m.addCommandItem (cm, cmdCaptureMidi);
            m.addCommandItem (cm, cmdToggleLoop);
            m.addCommandItem (cm, cmdToggleMetronome);
            m.addCommandItem (cm, cmdAutomationArm);
            m.addSeparator();
            m.addCommandItem (cm, cmdAddMarker);
            m.addCommandItem (cm, cmdShowMarkers);
            m.addCommandItem (cm, cmdPrevMarker);
            m.addCommandItem (cm, cmdNextMarker);

            juce::PopupMenu goTo;
            for (int i = cmdGoToMarker1; i <= cmdGoToMarkerLast; ++i)
                goTo.addCommandItem (cm, i);
            m.addSubMenu ("Go to Marker", goTo);

            m.addCommandItem (cm, cmdPrevTransient);
            m.addCommandItem (cm, cmdNextTransient);
            m.addSeparator();
            m.addCommandItem (cm, cmdChooseReference);
            m.addCommandItem (cm, cmdListenReference);
            m.addSeparator();
            m.addCommandItem (cm, cmdGoLive);
        }
        else if (index == 4)
        {
            m.addCommandItem (cm, cmdAudioSettings);
            m.addCommandItem (cm, cmdPluginManager);
            m.addCommandItem (cm, cmdControlSurfaces);
            m.addSeparator();

            juce::PopupMenu appearance;
            auto current = getAppearance();
            appearance.addItem (6100, "Auto (match macOS)", true, current == "auto");
            appearance.addItem (6101, "Light", true, current == "light");
            appearance.addItem (6102, "Dark", true, current == "dark");
            appearance.addSeparator();
            appearance.addItem (6103, A11y::settings().moreContrast ? "Increase Contrast (on in " + systemSettingsName() + ")" : juce::String ("Increase Contrast"),
                                ! A11y::settings().moreContrast, wantsMoreContrast());
            m.addSubMenu ("Appearance", appearance);
            m.addSeparator();
            m.addCommandItem (cm, cmdMidiLearn);
            m.addCommandItem (cm, cmdSetName);
            m.addSeparator();
            m.addItem (6202, "Check for Updates Automatically", true, settingsFile().getBoolValue ("updatesAutomatic", true));
        }
        else if (index == 5)
        {
            m.addItem (6201, "Check for Updates...");
            m.addSeparator();
            m.addItem (6200, "About Elsewhere");
        }

        return m;
    }

    void menuItemSelected (int itemID, int) override
    {
        if (itemID >= 5000 && itemID < 5100)
        {
            juce::RecentlyOpenedFilesList list;
            list.restoreFromString (Settings::file().getValue ("recentProjects"));
            openProject (list.getFile (itemID - 5000));
        }
        else if (itemID >= 7000 && itemID < 7500)
        {
            newProjectFrom (Library::getTemplates()[itemID - 7000]);
        }
        else if (itemID >= 6100 && itemID <= 6102)
        {
            Settings::file().setValue ("appearance", juce::StringArray { "auto", "light", "dark" }[itemID - 6100]);
            applyAppearance (true);
        }
        else if (itemID == 6103)
        {
            auto& file = Settings::file();
            file.setValue ("moreContrast", ! file.getBoolValue ("moreContrast", false));
            applyAppearance (true);
        }
        else if (itemID == 6200)
        {
            AboutComponent::show();
        }
        else if (itemID == 6201)
        {
            checkForUpdates (true);
        }
        else if (itemID == 6202)
        {
            settingsFile().setValue ("updatesAutomatic", ! settingsFile().getBoolValue ("updatesAutomatic", true));
        }
        else if (itemID == 6002)
        {
            saveAsTemplate (false);
        }
        else if (itemID == 6003)
        {
            saveAsTemplate (true);
        }
        else if (itemID == 6001 && mainComponent != nullptr)
        {
            mainComponent->getProject().getEditFile().revealToUser();
        }
    }
};

} // namespace elsewhere

START_JUCE_APPLICATION (elsewhere::ElsewhereApplication)
