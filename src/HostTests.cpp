// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostTests.h"
#include "Hosted.h"
#include "KnownPlugins.h"
#include "PluginManagerView.h"
#include "engine/TreeXml.h"
#include "PluginWindows.h"
#include "engine/adapters/HostedPlugin.h"
#include "HostedFormat.h"
#include "PluginMenu.h"
#include "PluginScanner.h"
#include "Presets.h"
#include "engine/adapters/SongDevice.h"

namespace elsewhere::HostTests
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

    te::AutomatableParameter::Ptr findParam (te::Plugin& p, std::initializer_list<const char*> names)
    {
        for (auto* wanted : names)
            for (auto param : p.getAutomatableParameters())
                if (param->getParameterName() == wanted)
                    return param;

        return {};
    }

    juce::MemoryBlock stateOf (te::Plugin& p)    { return hosted::stateOf (p); }

    /** A plug-in that isn't one: for file formats, a bundle (a file on Windows) whose code is junk;
        for Audio Units, an id that no component has. */
    juce::String makeBrokenPlugin (const juce::File& dir, const juce::String& format)
    {
        if (format == PluginFormats::audioUnit)
            return "AudioUnit:Effects/aufx,Brkn,Elsw";

        auto broken = dir.getChildFile (format == PluginFormats::clap ? "Broken.clap" : "Broken.vst3");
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

        return broken.getFullPathName();
    }

    /** JUCE's own host for a format, to compare with Elsewhere's. */
    std::unique_ptr<juce::AudioPluginFormat> createJuceFormat (const juce::String& format)
    {
        if (format == PluginFormats::vst3)
            return std::make_unique<juce::VST3PluginFormat>();

       #if JUCE_MAC
        if (format == PluginFormats::audioUnit)
            return std::make_unique<juce::AudioUnitPluginFormat>();
       #endif

        return {};
    }

    juce::StringArray paramNames (juce::AudioPluginInstance& p)
    {
        juce::StringArray names;
        for (auto* param : p.getParameters())
            names.add (param->getName (256));
        return names;
    }

    juce::StringArray paramIds (juce::AudioPluginInstance& p)
    {
        juce::StringArray ids;
        for (auto* param : p.getParameters())
            if (auto* hosted = dynamic_cast<juce::HostedAudioProcessorParameter*> (param))
                ids.add (hosted->getParameterID());
        return ids;
    }

    /** One block, so parameter changes reach the plug-in's processing (and so its state). */
    void processOnce (juce::AudioPluginInstance& p)
    {
        juce::AudioBuffer<float> buffer (juce::jmax (2, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), 512);
        buffer.clear();
        juce::MidiBuffer midi;
        p.processBlock (buffer, midi);
        pump (50);
    }

    /** Elsewhere's host and JUCE's: the same description, parameters and state. */
    void checkMatchesJuce (Log& log, te::Engine& engine, juce::AudioPluginFormat& own, const juce::String& format,
                           const juce::String& identifier, const juce::PluginDescription& ownDesc, double sr)
    {
        auto juceFormat = createJuceFormat (format);

        if (juceFormat == nullptr)
            return;

        juce::OwnedArray<juce::PluginDescription> juceTypes;
        juceFormat->findAllTypesForFile (juceTypes, identifier);

        const juce::PluginDescription* jd = nullptr;
        for (auto* d : juceTypes)
            if (jd == nullptr && d->name == ownDesc.name)
                jd = d;

        log.check (jd != nullptr, "JUCE's host finds " + ownDesc.name + " too");

        if (jd == nullptr)
            return;

        log.check (jd->uniqueId == ownDesc.uniqueId && jd->deprecatedUid == ownDesc.deprecatedUid,
                   "the same ids as JUCE's host (" + juce::String (ownDesc.uniqueId) + " / " + juce::String (jd->uniqueId)
                       + ", " + juce::String (ownDesc.deprecatedUid) + " / " + juce::String (jd->deprecatedUid) + ")");
        log.check (jd->fileOrIdentifier == ownDesc.fileOrIdentifier && jd->manufacturerName == ownDesc.manufacturerName
                       && jd->version == ownDesc.version && jd->category == ownDesc.category && jd->isInstrument == ownDesc.isInstrument
                       && jd->numInputChannels == ownDesc.numInputChannels && jd->numOutputChannels == ownDesc.numOutputChannels,
                   "the same description as JUCE's host (" + jd->manufacturerName + " / " + ownDesc.manufacturerName + ", "
                       + jd->version + " / " + ownDesc.version + ", " + jd->category + " / " + ownDesc.category + ", "
                       + juce::String (jd->numInputChannels) + "-" + juce::String (jd->numOutputChannels) + " / "
                       + juce::String (ownDesc.numInputChannels) + "-" + juce::String (ownDesc.numOutputChannels) + ")");

        juce::String error;
        auto theirs = juceFormat->createInstanceFromDescription (*jd, sr, 512, error);
        auto ours = own.createInstanceFromDescription (ownDesc, sr, 512, error);
        log.check (theirs != nullptr && ours != nullptr, "both hosts load it" + (error.isNotEmpty() ? " (" + error + ")" : juce::String()));

        if (theirs == nullptr || ours == nullptr)
            return;

        // Automation is kept by parameter position, so the lists must match
        auto theirNames = paramNames (*theirs), ourNames = paramNames (*ours);
        int firstDifference = -1;
        for (int i = 0; i < juce::jmax (theirNames.size(), ourNames.size()) && firstDifference < 0; ++i)
            if (theirNames[i] != ourNames[i])
                firstDifference = i;

        log.check (firstDifference < 0, "the same parameters in the same order (" + juce::String (ourNames.size()) + " / "
                       + juce::String (theirNames.size())
                       + (firstDifference >= 0 ? ", first difference at " + juce::String (firstDifference) + ": " + ourNames[firstDifference]
                                                   + " / " + theirNames[firstDifference] : juce::String()) + ")");
        log.check (paramIds (*theirs) == paramIds (*ours), "the same parameter ids");

        theirs->prepareToPlay (sr, 512);
        ours->prepareToPlay (sr, 512);

        // A parameter both can set: the volume, or the first that isn't stepped
        int index = theirNames.indexOf ("Global Volume");
        for (int i = 0; i < theirNames.size() && index < 0; ++i)
            if (theirs->getParameters()[i]->getNumSteps() > 100 && theirs->getParameters()[i]->isAutomatable())
                index = i;

        if (index >= 0 && index < ourNames.size())
        {
            // Saved with JUCE's host, opened with Elsewhere's
            theirs->getParameters()[index]->setValueNotifyingHost (0.3f);
            processOnce (*theirs);
            juce::MemoryBlock fromJuce;
            theirs->getStateInformation (fromJuce);
            ours->setStateInformation (fromJuce.getData(), (int) fromJuce.getSize());
            processOnce (*ours);   // some plug-ins (Surge XT among them) take a new state at their next block
            auto opened = ours->getParameters()[index]->getValue();
            log.check (std::abs (opened - 0.3f) < 0.01f, "state saved by JUCE's host opens in Elsewhere's (" + theirNames[index] + " 0.300 -> "
                           + juce::String (opened, 3) + ", " + juce::String ((int) fromJuce.getSize()) + " bytes)");

            // And back
            ours->getParameters()[index]->setValueNotifyingHost (0.6f);
            processOnce (*ours);
            juce::MemoryBlock fromOurs;
            ours->getStateInformation (fromOurs);
            theirs->setStateInformation (fromOurs.getData(), (int) fromOurs.getSize());
            processOnce (*theirs);

            // Read back through the state JUCE's host now saves, opened as a project opens it (in a
            // new instance: a running one may take it at its next block without saying so)
            juce::MemoryBlock resaved;
            theirs->getStateInformation (resaved);
            auto back = -1.0f;

            if (auto reopened = own.createInstanceFromDescription (ownDesc, sr, 512, error))
            {
                reopened->setStateInformation (resaved.getData(), (int) resaved.getSize());
                back = reopened->getParameters()[index]->getValue();
            }

            log.check (std::abs (back - 0.6f) < 0.01f, "state saved by Elsewhere's host opens in JUCE's (" + theirNames[index] + " 0.600 -> "
                           + juce::String (back, 3) + " after a round trip, " + juce::String ((int) fromOurs.getSize()) + " bytes)");
        }
        else
        {
            log.check (false, "a parameter to carry across in the state");
        }

        theirs->releaseResources();
        ours->releaseResources();
        juce::ignoreUnused (engine);
    }
}

int run (te::Engine& engine, const juce::File& outDir, const juce::String& formatName)
{
    outDir.createDirectory();
    Log log;
    const double sr = 44100.0;
    const auto tag = formatName == PluginFormats::audioUnit ? juce::String ("au") : formatName.toLowerCase();
    auto outFile = [&] (const juce::String& name) { return outDir.getChildFile (tag + "-" + name); };

    log.text << formatName << (formatName == PluginFormats::clap || PluginFormats::ownHosts() ? " (Elsewhere's host)\n" : " (JUCE's host)\n");

    juce::AudioPluginFormat* format = nullptr;
    for (auto* f : engine.getPluginManager().pluginFormatManager.getFormats())
        if (f->getName() == formatName)
            format = f;

    log.check (format != nullptr, "the engine has the " + formatName + " format");
    if (format == nullptr)
    {
        std::cout << log.text << std::flush;
        return 1;
    }

    //==============================================================================
    log.text << "Finding and scanning\n";
    auto defaults = format->getDefaultLocationsToSearch();
    log.info ("default folders: " + defaults.toString());
    auto found = format->searchPathsForPlugins (defaults, true, false);
    log.info ("found: " + found.joinIntoString (", "));

    juce::String surgePath, fxPath;
    for (auto& f : found)
    {
        auto name = format->getNameOfPluginFromIdentifier (f);
        if (juce::File::isAbsolutePath (name))
            name = juce::File (name).getFileNameWithoutExtension();   // JUCE's VST3 host names plug-ins by path
        if (name == "Surge XT")          surgePath = f;
        if (name == "Surge XT Effects")  fxPath = f;
    }
    log.check (surgePath.isNotEmpty() && fxPath.isNotEmpty(), "Surge XT and Surge XT Effects are found");

    // Scanning runs in the helper process, as in the plug-in manager
    auto scanInHelper = [&] (const juce::String& path, juce::OwnedArray<juce::PluginDescription>& into)
    {
        bool hung = false;
        auto found = PluginScanner::scanOne (formatName, path, hung);

        if (found)
            for (auto& e : *found)
                into.add (new juce::PluginDescription (KnownPlugins::toJuce (e)));

        return found.has_value() && ! found->empty();
    };

    juce::OwnedArray<juce::PluginDescription> surgeTypes, fxTypes;
    auto scanStart = juce::Time::getMillisecondCounter();
    bool surgeScanned = surgePath.isNotEmpty() && scanInHelper (surgePath, surgeTypes);
    bool fxScanned = fxPath.isNotEmpty() && scanInHelper (fxPath, fxTypes);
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

    for (auto* d : surgeTypes)  KnownPlugins::add (*d);
    for (auto* d : fxTypes)     KnownPlugins::add (*d);

    // A broken plug-in: the scan fails in the helper and loading it says why, and Elsewhere carries on
    {
        auto broken = makeBrokenPlugin (outDir, formatName);
        juce::OwnedArray<juce::PluginDescription> brokenTypes;
        bool scanned = scanInHelper (broken, brokenTypes);
        log.check (! scanned && brokenTypes.isEmpty(), "a broken plug-in fails its scan without taking Elsewhere down (scan "
                       + juce::String (scanned ? "succeeded" : "failed") + ", " + juce::String (brokenTypes.size()) + " found)");

        juce::PluginDescription d;
        d.name = "Broken";
        d.pluginFormatName = formatName;
        d.fileOrIdentifier = broken;
        juce::String error;
        auto instance = engine.getPluginManager().pluginFormatManager.createPluginInstance (d, sr, 512, error);
        log.check (instance == nullptr && error.isNotEmpty(), "loading it fails with a reason (" + error + ")");
    }

    // A whole scan, as the plug-in manager runs one, of a folder with Surge XT Effects and a
    // broken plug-in in it
    if (PluginScanner::isFileBased (formatName) && fxPath.isNotEmpty())
    {
        log.text << "Scanning a folder\n";
        auto folder = outDir.getChildFile ("scan-folder");
        folder.deleteRecursively();
        folder.createDirectory();
        auto fxCopy = folder.getChildFile (juce::File (fxPath).getFileName());
        const bool linked = juce::File (fxPath).createSymbolicLink (fxCopy, true) || juce::File (fxPath).copyDirectoryTo (fxCopy);
        auto broken = juce::File (makeBrokenPlugin (folder, formatName));
        const auto foldersBefore = PluginScanner::foldersFor (formatName);
        PluginScanner::setFolders (formatName, { folder.getFullPathName() });
        const auto listBefore = KnownPlugins::get();

        auto runScan = [&] (PluginScanner::Scan::Options o)
        {
            o.formats = { formatName };
            PluginScanner::Scan::Progress result;
            bool done = false;
            PluginScanner::Scan scanning (o, [&] (const PluginScanner::Scan::Progress& p) { if (p.finished) { result = p; done = true; } });
            scanning.start();

            for (int i = 0; i < 1800 && ! done; ++i)
                pump (100);

            return result;
        };

        auto inFolder = [&] (const juce::File& f) { return KnownPlugins::get().inFile (formatName.toStdString(), f.getFullPathName().toStdString()); };

        auto first = runScan ({});
        log.check (linked && first.finished && ! first.cancelled && first.added == fxTypes.size() && first.failed == 1 && first.total == 2,
                   "a scan adds what it finds and lists what fails (" + juce::String (first.added) + " added, " + juce::String (first.failed) + " failed of "
                       + juce::String (first.total) + ")");
        log.check (inFolder (fxCopy).size() == (size_t) fxTypes.size() && KnownPlugins::get().hasFailed (broken.getFullPathName().toStdString()),
                   "the list has them, and the broken one as failed");

        auto second = runScan ({});
        log.check (second.finished && second.total == 0 && second.added == 0, "scanning again leaves what hasn't changed (" + juce::String (second.total) + " scanned)");

        PluginScanner::Scan::Options all;
        all.plan.rescanAll = true;
        auto third = runScan (all);
        log.check (third.finished && third.total == 1 && inFolder (fxCopy).size() == (size_t) fxTypes.size(),
                   "scanning all again scans it again, still once in the list, and leaves the failed one alone");

        // Saved, and read back the same
        {
            auto saved = engine.getPropertyStorage().getXmlProperty (te::SettingID::knownPluginList64);
            auto node = saved != nullptr ? engine::Xml::read (saved->toString().toStdString()) : nullptr;
            log.check (node != nullptr && KnownPlugins::List::fromSaved (*node) == KnownPlugins::get(), "the list is saved as it is");
        }

        fxCopy.deleteRecursively();
        fxCopy.deleteFile();
        auto gone = runScan ({});
        log.check (gone.finished && gone.removed >= 1 && inFolder (fxCopy).empty(), "one no longer there is taken out");

        PluginScanner::Scan::Options retry;
        retry.plan.retryFailed = true;
        auto again = runScan (retry);
        log.check (again.finished && again.total == 1 && again.failed == 1, "the failed one is tried again when asked");

        // As the plug-in manager shows them
        {
            PluginManagerView view;
            view.setFilter ("Surge XT");
            const auto shownSurge = view.getNumRowsShown();
            view.setFilter ("no such plug-in");
            const auto shownNone = view.getNumRowsShown();
            view.setFilter ({});
            log.check (shownSurge >= 1 && shownNone == 0 && view.getNumRowsShown() == (int) KnownPlugins::get().entries().size()
                         && view.getStatusText().contains ("failed"),
                       "the plug-in manager shows them, searched, with the failed counted (" + view.getStatusText() + "; " + juce::String (shownSurge)
                           + " Surge, " + juce::String (shownNone) + " of none, " + juce::String (view.getNumRowsShown()) + " in all)");
            view.setFilter ("Surge XT");
            juce::PNGImageFormat png;
            juce::FileOutputStream out (outFile ("plugin-manager.png"));
            if (out.openedOk())
                png.writeImageToStream (view.createComponentSnapshot (view.getLocalBounds()), out);
        }

        // Put back as it was
        PluginScanner::setFolders (formatName, foldersBefore);
        KnownPlugins::change ([&] (KnownPlugins::List& l) { l = listBefore; });
        folder.deleteRecursively();
    }

    if (surgeTypes.isEmpty() || fxTypes.isEmpty())
    {
        log.text << "\n" << log.failures << " FAILURE(S)\n";
        std::cout << log.text << std::flush;
        return juce::jmax (1, log.failures);
    }

    //==============================================================================
    log.text << "Playing\n";
    auto editFile = outFile ("test.tracktionedit");
    editFile.deleteFile();
    auto edit = te::createEmptyEdit (engine, editFile);
    edit->ensureNumberOfAudioTracks (1);
    auto& ts = edit->tempoSequence;
    auto beats = [&] (double b) { return ts.toTime (te::BeatPosition::fromBeats (b)); };

    // In the menu, as the add-device button shows it
    {
        int items = 0;
        auto menu = PluginMenu::build (*edit, [] (const PluginMenu::Choice&) {});
        for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
            if (it.getItem().text.startsWith ("Surge XT") && it.getItem().text.endsWith ("(" + formatName + ")"))
                ++items;
        log.check (items == surgeTypes.size() + fxTypes.size(), "the plug-in menu lists them (" + juce::String (items) + " " + formatName + " items)");
    }

    auto track = te::getAudioTracks (*edit)[0];
    auto surge = edit->getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, *surgeTypes[0]);
    const bool surgeLoaded = surge != nullptr && hosted::isLoaded (*surge);
    log.check (surgeLoaded && surge->isSynth(),
               "Surge XT loads as an instrument" + (surge != nullptr && hosted::loadErrorOf (*surge).isNotEmpty() ? " (" + hosted::loadErrorOf (*surge) + ")" : juce::String()));
    log.check (surge != nullptr && (dynamic_cast<HostedPlugin*> (surge.get()) != nullptr) == HostedPlugin::isOn(),
               "made as " + hosted::typeInUse() + "'s type for hosted plug-ins");

    if (! surgeLoaded)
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
    auto dry = render (*edit, *track, 4.0, outFile ("surge.wav"));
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
    log.check (fx != nullptr && hosted::isLoaded (*fx) && ! fx->isSynth(), fxDesc->name + " loads as an effect");

    if (fx != nullptr)
    {
        PluginMenu::insertIntoTrack (*track, fx);

        pump (300);
        auto wet = render (*edit, *track, 4.0, outFile ("surge-fx.wav"));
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
        auto out = render (*edit, *track, 2.0, outFile ("automation.wav"));
        auto early = rmsDb (out, 0.1, 0.4, sr), late = rmsDb (out, 1.5, 1.9, sr);
        auto own = hosted::pluginValueOf (*surge, volume->getParameterName());
        log.check (early > late + 6.0f, "automating " + volume->getParameterName() + " changes the level (" + db (early) + " -> " + db (late) + ")");
        log.check (own.has_value() && std::abs (own->first - 0.2f) < 0.05f, "the plug-in's own value follows the curve ("
                       + (own.has_value() ? juce::String (own->first, 3) + ", " + own->second : juce::String ("missing")) + ")");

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

    render (*edit, *track, 0.5, outFile ("settle.wav"));   // hand the change over in a block, as playback does
    pump (100);
    auto savedState = stateOf (*surge);
    te::EditFileOperations (*edit).save (true, true, false);

    auto reopened = te::loadEditFromFile (engine, editFile);
    float restored = -1.0f;
    juce::MemoryBlock reopenedState;

    if (reopened != nullptr)
    {
        Playback (*reopened).connect();
        pump (500);

        if (auto t = te::getAudioTracks (*reopened)[0])
            for (auto p : t->pluginList)
                if (p->getName() == surgeTypes[0]->name)
                {
                    if (auto param = findParam (*p, { paramName.toRawUTF8() }))
                        restored = param->getCurrentValue();
                    reopenedState = stateOf (*p);

                    auto again = rmsDb (render (*reopened, *t, 1.0, outFile ("reopened.wav")), 0.2, 0.9, sr);
                    log.check (again > -40.0f, "the reopened project plays (" + db (again) + ")");
                }
    }

    log.check (paramName.isNotEmpty() && std::abs (restored - setTo) < 0.01f, "a setting survives saving and reopening ("
                   + paramName + " " + juce::String (setTo, 3) + " -> " + juce::String (restored, 3) + ")");
    log.check (savedState.getSize() > 0 && savedState == reopenedState, "the plug-in's state comes back the same ("
                   + juce::String ((int) savedState.getSize()) + " / " + juce::String ((int) reopenedState.getSize()) + " bytes)");
    reopened.reset();

    // Its preset, kept and put back through the song by its id (DevicePresets.h)
    if (auto p = findParam (*surge, { paramName.toRawUTF8() }))
    {
        engine::EditSelection selection (*edit);
        engine::OpenSong song (*edit, selection);
        const SongDevice device (song, surge->itemID.getRawID());
        auto file = outFile ("hosted.elsewherepreset");
        auto own = [&] { auto v = hosted::pluginValueOf (*surge, paramName); return v.has_value() ? v->first : -1.0f; };

        const bool written = Library::savePresetTo (device, file);
        p->setParameter (0.81f, juce::sendNotification);
        render (*edit, *track, 0.5, outFile ("settle.wav"));
        pump (100);
        const auto moved = own();
        const bool loaded = Library::loadPreset (device, file);
        render (*edit, *track, 0.5, outFile ("settle.wav"));
        pump (300);
        const auto back = own();

        log.check (written && loaded && std::abs (moved - 0.81f) < 0.02f && std::abs (back - setTo) < 0.02f,
                   "a preset puts the plug-in's settings back (" + paramName + " " + juce::String (setTo, 3) + " -> "
                       + juce::String (moved, 3) + " -> " + juce::String (back, 3) + ")");
        log.check (Library::getPresetFolder (device).getFileName()
                       == juce::File::createLegalFileName ((surgeTypes[0]->manufacturerName + " " + surgeTypes[0]->name).trim()),
                   "its presets are kept under its maker and name (" + Library::getPresetFolder (device).getFileName() + ")");
    }

    //==============================================================================
    log.text << "Editor\n";
    {
        // As the plug-in window opens it
        auto ed = hosted::createEditor (*surge);
        log.check (ed != nullptr && ed->getWidth() > 200 && ed->getHeight() > 200, "Surge XT's editor opens"
                       + (ed != nullptr ? " (" + juce::String (ed->getWidth()) + "x" + juce::String (ed->getHeight()) + ")" : juce::String()));

        if (ed != nullptr)
        {
            // On screen for a moment, so its timers and drawing run
            juce::DocumentWindow window (formatName + " test", juce::Colours::black, 0);
            window.setUsingNativeTitleBar (true);
            window.setContentNonOwned (ed.get(), true);
            window.setTopLeftPosition (80, 80);
            window.setVisible (true);
            pump (1500);
            log.check (window.isShowing() && ed->isShowing(), "it shows in a window and keeps running");
            window.clearContentComponent();
            ed.reset();
        }
    }

    //==============================================================================
    log.text << "Its window\n";
    {
        auto& um = edit->getUndoManager();
        auto onScreen = [] (juce::Component& win)
        {
            for (auto& d : juce::Desktop::getInstance().getDisplays().displays)
                if (d.userBounds.toNearestInt().intersects (win.getBounds().withHeight (30)))
                    return true;

            return false;
        };

        surge->state.removeProperty (te::IDs::windowX, nullptr);
        surge->state.removeProperty (te::IDs::windowY, nullptr);
        PluginWindows::show (*surge);
        PluginWindows::show (*surge);
        pump (800);
        auto* win = PluginWindows::windowFor (*surge);
        log.check (PluginWindows::isShowing (*surge) && PluginWindows::numOpen() == 1 && win != nullptr && win->getContentComponent() != nullptr
                     && win->getContentComponent()->getWidth() > 200,
                   "Surge XT's window opens, once however often it's asked for, with its editor in it");
        log.check (win != nullptr && onScreen (*win), "where it can be grabbed");

        if (win != nullptr)
        {
            um.beginNewTransaction();
            const auto undoSteps = um.getNumActionsInCurrentTransaction();
            const auto canUndo = um.canUndo();
            const auto workArea = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userBounds.toNearestInt();
            const juce::Point<int> to (workArea.getX() + 141, workArea.getY() + 97);

            for (int i = 0; i < 10; ++i)    // dragged there
                win->setTopLeftPosition (to.x - (10 - i) * 7, to.y);

            win->setTopLeftPosition (to.x, to.y);
            pump (800);
            log.check (surge->state[te::IDs::windowX].toString() == juce::String (to.x) && surge->state[te::IDs::windowY].toString() == juce::String (to.y),
                       "where it's left is kept with the project, as windowX and windowY ("
                           + surge->state[te::IDs::windowX].toString() + ", " + surge->state[te::IDs::windowY].toString() + ")");
            log.check (um.getNumActionsInCurrentTransaction() == undoSteps && um.canUndo() == canUndo, "and isn't a step to undo");

            surge->flushPluginStateToValueTree();
            log.check (surge->state[te::IDs::windowX].toString() == juce::String (to.x) && surge->state[te::IDs::windowY].toString() == juce::String (to.y),
                       "saving keeps it");

            PluginWindows::close (*surge);
            pump (200);
            log.check (! PluginWindows::isShowing (*surge) && PluginWindows::numOpen() == 0, "it closes");

            PluginWindows::show (*surge);
            pump (500);
            win = PluginWindows::windowFor (*surge);
            log.check (win != nullptr && win->getPosition() == to, "and opens again where it was left"
                           + (win != nullptr ? " (" + win->getPosition().toString() + ")" : juce::String()));
            PluginWindows::close (*surge);

            // Left on a display that's gone
            surge->state.setProperty (te::IDs::windowX, -20000, nullptr);
            surge->state.setProperty (te::IDs::windowY, 9000, nullptr);
            PluginWindows::show (*surge);
            pump (500);
            win = PluginWindows::windowFor (*surge);
            log.check (win != nullptr && onScreen (*win), "left where there's no display, it opens where it can be grabbed"
                           + (win != nullptr ? " (" + win->getPosition().toString() + ")" : juce::String()));
            PluginWindows::close (*surge);
        }

        // Its device taken off the track, and gone
        if (fx != nullptr)
        {
            PluginWindows::show (*fx);
            pump (500);
            const bool opened = PluginWindows::isShowing (*fx);
            fx->deleteFromParent();
            pump (300);
            log.check (opened && ! PluginWindows::isShowing (*fx) && PluginWindows::numOpen() == 0,
                       fxDesc->name + "'s window closes when it's taken off its track");
            fx.reset();
        }

        PluginWindows::show (*surge);
        pump (300);
        surge->deleteFromParent();
        surge.reset();
        pump (300);
        log.check (PluginWindows::numOpen() == 0, "and Surge XT's as it goes, with nothing left behind");
    }

    //==============================================================================
    if (formatName != PluginFormats::clap && PluginFormats::ownHosts())
    {
        log.text << "Compared with JUCE's host\n";
        checkMatchesJuce (log, engine, *format, formatName, surgePath, *surgeTypes[0], sr);
    }

    log.text << (log.failures == 0 ? "\nALL " + formatName.toUpperCase() + " TESTS PASSED\n" : "\n" + juce::String (log.failures) + " FAILURE(S)\n");
    std::cout << log.text << std::flush;
    outFile ("results.txt").replaceWithText (log.text);

    // The edit goes last, as the function returns: the plug-ins and clips held above unregister
    // from it as they're deleted
    return log.failures;
}

} // namespace elsewhere::HostTests
