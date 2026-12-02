// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ClapTests.h"
#include "ClapFormat.h"
#include "PluginMenu.h"
#include "PluginScanner.h"

namespace elsewhere::ClapTests
{
namespace
{
    struct Log
    {
        int failures = 0;
        juce::String text;
        void check (bool ok, const juce::String& what)  { text << (ok ? "  PASS  " : "  FAIL  ") << what << "\n"; if (! ok) ++failures; }
        void info (const juce::String& what)            { text << "        " << what << "\n"; }
    };

    void pump (int ms)
    {
        for (int waited = 0; waited < ms; waited += 20)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    }

    juce::AudioBuffer<float> render (te::Edit& edit, te::AudioTrack& track, double seconds, const juce::File& file)
    {
        file.deleteFile();
        juce::BigInteger tracks;
        tracks.setBit (track.getIndexInEditTrackList());
        te::Renderer::renderToFile ("Test", file, edit, te::TimeRange (te::TimePosition(), te::TimePosition::fromSeconds (seconds)), tracks, true, false, {}, true);

        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
        juce::AudioBuffer<float> b (2, reader != nullptr ? (int) reader->lengthInSamples : 0);
        if (reader != nullptr)
            reader->read (&b, 0, b.getNumSamples(), 0, true, true);
        return b;
    }

    float rmsDb (const juce::AudioBuffer<float>& b, double from, double to, double sr)
    {
        auto s = juce::jlimit (0, b.getNumSamples(), (int) (from * sr)), e = juce::jlimit (0, b.getNumSamples(), (int) (to * sr));
        return e > s ? juce::Decibels::gainToDecibels (b.getRMSLevel (0, s, e - s), -150.0f) : -150.0f;
    }

    juce::String db (float v)    { return juce::String (v, 1) + " dB"; }

    te::ExternalPlugin* external (te::Plugin* p)    { return dynamic_cast<te::ExternalPlugin*> (p); }

    juce::AudioProcessorParameter* instanceParam (te::Plugin& p, const juce::String& name)
    {
        if (auto ext = external (&p); ext != nullptr && ext->getAudioPluginInstance() != nullptr)
            for (auto* ip : ext->getAudioPluginInstance()->getParameters())
                if (ip->getName (128) == name)
                    return ip;

        return nullptr;
    }

    te::AutomatableParameter::Ptr findParam (te::Plugin& p, std::initializer_list<const char*> names)
    {
        for (auto* wanted : names)
            for (auto param : p.getAutomatableParameters())
                if (param->getParameterName() == wanted)
                    return param;

        return {};
    }

    juce::MemoryBlock stateOf (te::Plugin& p)
    {
        juce::MemoryBlock mb;
        if (auto ext = external (&p); ext != nullptr && ext->getAudioPluginInstance() != nullptr)
            ext->getAudioPluginInstance()->getStateInformation (mb);
        return mb;
    }

    /** A .clap that isn't one: a bundle (a file on Windows) whose code is junk. */
    juce::File makeBrokenPlugin (const juce::File& dir)
    {
        auto broken = dir.getChildFile ("Broken.clap");
        broken.deleteRecursively();

       #if JUCE_MAC
        auto contents = broken.getChildFile ("Contents");
        contents.getChildFile ("MacOS").createDirectory();
        contents.getChildFile ("Info.plist").replaceWithText (R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleExecutable</key><string>Broken</string><key>CFBundlePackageType</key><string>BNDL</string></dict></plist>)");
        contents.getChildFile ("MacOS/Broken").replaceWithText ("this is not a plug-in");
       #else
        broken.replaceWithText ("this is not a plug-in");
       #endif

        return broken;
    }
}

int run (te::Engine& engine, const juce::File& outDir)
{
    outDir.createDirectory();
    Log log;
    const double sr = 44100.0;

    juce::AudioPluginFormat* clap = nullptr;
    for (auto* f : engine.getPluginManager().pluginFormatManager.getFormats())
        if (f->getName() == ClapPluginFormat::formatName)
            clap = f;

    log.check (clap != nullptr, "the engine has the CLAP format");
    if (clap == nullptr)
    {
        std::cout << log.text << std::flush;
        return 1;
    }

    //==============================================================================
    log.text << "Finding and scanning\n";
    auto defaults = clap->getDefaultLocationsToSearch();
    log.info ("default folders: " + defaults.toString());
    auto found = clap->searchPathsForPlugins (defaults, true, false);
    log.info ("found: " + found.joinIntoString (", "));

    juce::String surgePath, fxPath;
    for (auto& f : found)
    {
        if (juce::File (f).getFileName() == "Surge XT.clap")          surgePath = f;
        if (juce::File (f).getFileName() == "Surge XT Effects.clap")  fxPath = f;
    }
    log.check (surgePath.isNotEmpty() && fxPath.isNotEmpty(), "Surge XT and Surge XT Effects are found in the CLAP folders");

    // Scanning runs in the helper process, as in the plug-in manager
    PluginScanner::OutOfProcessScanner scanner;
    juce::OwnedArray<juce::PluginDescription> surgeTypes, fxTypes;
    auto scanStart = juce::Time::getMillisecondCounter();
    bool surgeScanned = surgePath.isNotEmpty() && scanner.findPluginTypesFor (*clap, surgeTypes, surgePath);
    bool fxScanned = fxPath.isNotEmpty() && scanner.findPluginTypesFor (*clap, fxTypes, fxPath);
    log.info ("helper scans took " + juce::String (juce::Time::getMillisecondCounter() - scanStart) + " ms");

    log.check (surgeScanned && surgeTypes.size() == 1 && surgeTypes[0]->isInstrument && surgeTypes[0]->numOutputChannels >= 2,
               "Surge XT scans as an instrument"
                   + (surgeTypes.isEmpty() ? juce::String() : " (" + surgeTypes[0]->manufacturerName + " " + surgeTypes[0]->version
                                                               + ", " + juce::String (surgeTypes[0]->numInputChannels) + " in, "
                                                               + juce::String (surgeTypes[0]->numOutputChannels) + " out)"));

    juce::StringArray fxNames;
    bool anyInstrument = false;
    for (auto* d : fxTypes)
    {
        fxNames.add (d->name);
        anyInstrument = anyInstrument || d->isInstrument;
    }
    log.check (fxScanned && ! fxTypes.isEmpty() && ! anyInstrument, "Surge XT Effects scans as an effect");
    log.info (fxNames.joinIntoString (", "));

    juce::StringArray ids;
    for (auto* d : fxTypes)
        ids.addIfNotAlreadyThere (juce::String (d->uniqueId));
    log.check (ids.size() == fxTypes.size(), "each effect in the bundle has its own id");

    auto& known = engine.getPluginManager().knownPluginList;
    for (auto* d : surgeTypes)  known.addType (*d);
    for (auto* d : fxTypes)     known.addType (*d);

    // A broken .clap: the scan fails in the helper and loading it says why, and Elsewhere carries on
    {
        auto broken = makeBrokenPlugin (outDir);
        juce::OwnedArray<juce::PluginDescription> brokenTypes;
        bool scanned = scanner.findPluginTypesFor (*clap, brokenTypes, broken.getFullPathName());
        log.check (! scanned && brokenTypes.isEmpty(), "a broken .clap fails its scan without taking Elsewhere down (scan "
                       + juce::String (scanned ? "succeeded" : "failed") + ", " + juce::String (brokenTypes.size()) + " found)");

        juce::PluginDescription d;
        d.name = "Broken";
        d.pluginFormatName = ClapPluginFormat::formatName;
        d.fileOrIdentifier = broken.getFullPathName();
        juce::String error;
        auto instance = engine.getPluginManager().pluginFormatManager.createPluginInstance (d, sr, 512, error);
        log.check (instance == nullptr && error.isNotEmpty(), "loading it fails with a reason (" + error + ")");
    }

    if (surgeTypes.isEmpty() || fxTypes.isEmpty())
    {
        log.text << "\n" << log.failures << " FAILURE(S)\n";
        std::cout << log.text << std::flush;
        return juce::jmax (1, log.failures);
    }

    //==============================================================================
    log.text << "Playing\n";
    auto editFile = outDir.getChildFile ("clap-test.tracktionedit");
    editFile.deleteFile();
    auto edit = te::createEmptyEdit (engine, editFile);
    edit->ensureNumberOfAudioTracks (1);
    auto& ts = edit->tempoSequence;
    auto beats = [&] (double b) { return ts.toTime (te::BeatPosition::fromBeats (b)); };

    // In the menu, as the add-device button shows it
    {
        int clapItems = 0;
        auto menu = PluginMenu::build (*edit, [] (te::Plugin::Ptr) {});
        for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
            if (it.getItem().text.endsWith ("(CLAP)"))
                ++clapItems;
        log.check (clapItems == surgeTypes.size() + fxTypes.size(), "the plug-in menu lists them (" + juce::String (clapItems) + " CLAP items)");
    }

    auto track = te::getAudioTracks (*edit)[0];
    auto surge = edit->getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, *surgeTypes[0]);
    auto surgeExt = external (surge.get());
    log.check (surgeExt != nullptr && surgeExt->getAudioPluginInstance() != nullptr && surge->isSynth(),
               "Surge XT loads as an instrument" + (surgeExt != nullptr && surgeExt->getLoadError().isNotEmpty() ? " (" + surgeExt->getLoadError() + ")" : juce::String()));

    if (surgeExt == nullptr || surgeExt->getAudioPluginInstance() == nullptr)
    {
        log.text << "\n" << log.failures << " FAILURE(S)\n";
        std::cout << log.text << std::flush;
        return log.failures;
    }

    PluginMenu::insertIntoTrack (*track, surge);
    log.info (juce::String (surge->getAutomatableParameters().size()) + " automatable parameters");

    auto clip = track->insertMIDIClip ("Chord", { beats (0), beats (8) }, nullptr);
    for (int n : { 57, 60, 64 })
        clip->getSequence().addNote (n, te::BeatPosition(), te::BeatDuration::fromBeats (2.0), 100, 0, nullptr);

    pump (300);
    auto dry = render (*edit, *track, 4.0, outDir.getChildFile ("clap-surge.wav"));
    auto playing = rmsDb (dry, 0.2, 0.9, sr), after = rmsDb (dry, 2.5, 3.5, sr);
    log.check (playing > -40.0f, "Surge XT plays the chord (" + db (playing) + " RMS, " + db (after) + " after it ends)");

    // An effect from the shared bundle, after the synth
    const juce::PluginDescription* fxDesc = nullptr;
    for (auto* d : fxTypes)
        if (fxDesc == nullptr && d->name == "Surge XT Effects")
            fxDesc = d;
    if (fxDesc == nullptr)
        fxDesc = fxTypes[0];

    auto fx = edit->getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, *fxDesc);
    log.check (fx != nullptr && external (fx.get())->getAudioPluginInstance() != nullptr && ! fx->isSynth(), fxDesc->name + " loads as an effect");

    if (fx != nullptr)
    {
        PluginMenu::insertIntoTrack (*track, fx);

        pump (300);
        auto wet = render (*edit, *track, 4.0, outDir.getChildFile ("clap-surge-fx.wav"));
        // Its default is a delay: echoes just after the synth's notes have died away
        auto dryTail = rmsDb (dry, 1.25, 2.0, sr);
        auto wetPlaying = rmsDb (wet, 0.2, 0.9, sr), wetTail = rmsDb (wet, 1.25, 2.0, sr);
        log.check (wetPlaying > -40.0f && wetTail > dryTail + 40.0f, fxDesc->name + " processes the synth and adds echoes ("
                       + db (dryTail) + " -> " + db (wetTail) + ")");
        fx->setEnabled (false);
    }

    //==============================================================================
    log.text << "Automation\n";
    if (auto volume = findParam (*surge, { "Global Volume", "Volume" }))
    {
        auto& curve = volume->getCurve();
        curve.addPoint (te::TimePosition::fromSeconds (0.0), 0.9f, 0.0f, nullptr);
        curve.addPoint (te::TimePosition::fromSeconds (2.0), 0.2f, 0.0f, nullptr);
        auto out = render (*edit, *track, 2.0, outDir.getChildFile ("clap-automation.wav"));
        auto early = rmsDb (out, 0.1, 0.4, sr), late = rmsDb (out, 1.5, 1.9, sr);
        auto* ip = instanceParam (*surge, volume->getParameterName());
        log.check (early > late + 6.0f, "automating " + volume->getParameterName() + " changes the level (" + db (early) + " -> " + db (late) + ")");
        log.check (ip != nullptr && std::abs (ip->getValue() - 0.2f) < 0.05f, "the plug-in's own value follows the curve ("
                       + (ip != nullptr ? juce::String (ip->getValue(), 3) + ", " + ip->getCurrentValueAsText() : juce::String ("missing")) + ")");

        for (int i = curve.getNumPoints(); --i >= 0;)
            curve.removePoint (i, nullptr);
    }
    else
    {
        log.check (false, "Surge XT has a volume parameter to automate");
    }

    //==============================================================================
    log.text << "Saving and reopening\n";
    juce::String paramName;
    float setTo = 0.0f;
    if (auto p = findParam (*surge, { "A Osc 1 Pitch", "Global Volume" }))
    {
        paramName = p->getParameterName();
        setTo = 0.37f;
        p->setParameter (setTo, juce::sendNotification);
    }

    render (*edit, *track, 0.5, outDir.getChildFile ("clap-settle.wav"));   // hand the change over in a block, as playback does
    pump (100);
    auto savedState = stateOf (*surge);
    te::EditFileOperations (*edit).save (true, true, false);

    auto reopened = te::loadEditFromFile (engine, editFile);
    float restored = -1.0f;
    juce::MemoryBlock reopenedState;

    if (reopened != nullptr)
    {
        reopened->getTransport().ensureContextAllocated();
        pump (500);

        if (auto t = te::getAudioTracks (*reopened)[0])
            for (auto p : t->pluginList)
                if (p->getName() == surgeTypes[0]->name)
                {
                    if (auto param = findParam (*p, { paramName.toRawUTF8() }))
                        restored = param->getCurrentValue();
                    reopenedState = stateOf (*p);

                    auto again = rmsDb (render (*reopened, *t, 1.0, outDir.getChildFile ("clap-reopened.wav")), 0.2, 0.9, sr);
                    log.check (again > -40.0f, "the reopened project plays (" + db (again) + ")");
                }
    }

    log.check (paramName.isNotEmpty() && std::abs (restored - setTo) < 0.01f, "a setting survives saving and reopening ("
                   + paramName + " " + juce::String (setTo, 3) + " -> " + juce::String (restored, 3) + ")");
    log.check (savedState.getSize() > 0 && savedState == reopenedState, "the plug-in's state comes back the same ("
                   + juce::String ((int) savedState.getSize()) + " / " + juce::String ((int) reopenedState.getSize()) + " bytes)");
    reopened.reset();

    //==============================================================================
    log.text << "Editor\n";
    {
        auto* instance = surgeExt->getAudioPluginInstance();
        std::unique_ptr<juce::AudioProcessorEditor> ed (instance->createEditorAndMakeActive());
        log.check (ed != nullptr && ed->getWidth() > 200 && ed->getHeight() > 200, "Surge XT's editor opens"
                       + (ed != nullptr ? " (" + juce::String (ed->getWidth()) + "x" + juce::String (ed->getHeight()) + ")" : juce::String()));

        if (ed != nullptr)
        {
            // On screen for a moment, so its timers and drawing run
            juce::DocumentWindow window ("CLAP test", juce::Colours::black, 0);
            window.setUsingNativeTitleBar (true);
            window.setContentNonOwned (ed.get(), true);
            window.setTopLeftPosition (80, 80);
            window.setVisible (true);
            pump (1500);
            log.check (window.isShowing() && ed->isShowing(), "it shows in a window and keeps running");
            window.clearContentComponent();
            instance->editorBeingDeleted (ed.get());
            ed.reset();
        }
    }

    log.text << (log.failures == 0 ? "\nALL CLAP TESTS PASSED\n" : "\n" + juce::String (log.failures) + " FAILURE(S)\n");
    std::cout << log.text << std::flush;
    outDir.getChildFile ("clap-results.txt").replaceWithText (log.text);

    // No edit.reset() here: the plug-in and clip pointers declared after it reach back into it as they
    // go, so it has to outlive them, which leaving it to scope does
    return log.failures;
}

} // namespace elsewhere::ClapTests
