// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EngineTests.h"
#include "ValueTreeMirror.h"
#include "../CoreTests.h"
#include "../TreeXml.h"

#include "../../Markers.h"
#include "../../Mixing.h"
#include "../../PluginMenu.h"
#include "../../Project.h"
#include "../../devices/DeviceBase.h"

#include <random>
#include <sstream>

namespace elsewhere::EngineTests
{
namespace
{
    struct Checks
    {
        std::ostream& log;
        juce::File outDir;
        int failures = 0;

        bool check (const juce::String& what, bool ok, const juce::String& detail = {})
        {
            log << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << (detail.isEmpty() ? juce::String() : "  (" + detail + ")") << std::endl;
            if (! ok) ++failures;
            return ok;
        }

        void note (const juce::String& s)   { log << "NOTE " << s << std::endl; }

        /** Writes two versions of something that should have matched, to compare. */
        void keep (const juce::String& name, const std::string& expected, const std::string& got)
        {
            auto folder = outDir.getChildFile ("mismatches");
            folder.createDirectory();
            folder.getChildFile (name + ".expected.xml").replaceWithData (expected.data(), expected.size());
            folder.getChildFile (name + ".got.xml").replaceWithData (got.data(), got.size());
        }
    };

    std::string juceText (const juce::ValueTree& v)
    {
        if (auto xml = v.createXml())
            return xml->toString().toStdString();

        return {};
    }

    std::string fileText (const juce::File& f)
    {
        juce::MemoryBlock mb;
        f.loadFileAsData (mb);
        return std::string (static_cast<const char*> (mb.getData()), mb.getSize());
    }

    //==============================================================================
    struct Random
    {
        std::mt19937 rng;

        explicit Random (uint32_t seed) : rng (seed) {}

        int below (int n)       { return n <= 0 ? 0 : std::uniform_int_distribution<int> (0, n - 1) (rng); }

        juce::Identifier name()
        {
            static const char* names[] = { "id", "name", "start", "length", "colour", "volume", "type", "source", "elsewhereBus", "x", "state" };
            return names[below ((int) std::size (names))];
        }

        juce::Identifier type()
        {
            static const char* types[] = { "TRACK", "AUDIOCLIP", "MIDICLIP", "NOTE", "PLUGIN", "AUTOMATIONCURVE", "TAKE" };
            return types[below ((int) std::size (types))];
        }

        /** The kinds of value the app and the engine put in edits: text (with the characters
            that need care), whole and fractional numbers, booleans, and now and then binary. */
        juce::var value()
        {
            switch (below (6))
            {
                case 0:     return below (100000) - 50000;
                case 1:     return std::uniform_real_distribution<double> (-1000.0, 1000.0) (rng);
                case 2:     return below (2) == 1;
                case 3:
                {
                    juce::MemoryBlock mb;
                    for (int i = below (40); --i >= 0;)
                    {
                        const auto byte = (char) below (256);
                        mb.append (&byte, 1);
                    }
                    return mb;
                }
                default:
                {
                    static const char* pieces[] = { "0.5", "Lead Vox", "a&b", "<x>", "\"quoted\"", "it's", "line\r\nbreak", "tab\there",
                                                    "caf\xc3\xa9", "\xe2\x99\xab", "\xf0\x9f\x8e\xb8", "", " ", "100%", "#ff8800", "a=b;c" };
                    juce::String s;
                    for (int n = 1 + below (3); --n >= 0;)
                        s += juce::String::fromUTF8 (pieces[below ((int) std::size (pieces))]);
                    return s;
                }
            }
        }

        juce::ValueTree tree (int depth)
        {
            juce::ValueTree v (type());

            for (int i = below (5); --i >= 0;)
                v.setProperty (name(), value(), nullptr);

            if (depth > 0)
                for (int i = below (4); --i >= 0;)
                    v.appendChild (tree (depth - 1), nullptr);

            return v;
        }

        juce::ValueTree anyNode (juce::ValueTree root)
        {
            juce::Array<juce::ValueTree> all;
            std::function<void (juce::ValueTree)> add = [&] (juce::ValueTree v) { all.add (v); for (auto c : v) add (c); };
            add (root);
            return all[below (all.size())];
        }

        /** A random change, made the way the app makes them, with an undo manager or without.
            Returns what it did. */
        juce::String change (juce::ValueTree root, juce::UndoManager* um)
        {
            auto v = anyNode (root);
            const juce::String where = v.getType().toString() + (um != nullptr ? " (undoable)" : "");

            switch (below (7))
            {
                case 0:
                case 1:     { auto n = name(); v.setProperty (n, value(), um); return "set " + n.toString() + " on " + where; }
                case 2:     if (v.getNumProperties() > 0) { auto n = v.getPropertyName (below (v.getNumProperties())); v.removeProperty (n, um); return "remove " + n.toString() + " from " + where; } break;
                case 3:     { auto i = below (v.getNumChildren() + 1); v.addChild (tree (1), i, um); return "add child " + juce::String (i) + " to " + where; }
                case 4:     if (v.getNumChildren() > 0) { auto i = below (v.getNumChildren()); v.removeChild (i, um); return "remove child " + juce::String (i) + " from " + where; } break;
                case 5:     if (v.getNumChildren() > 1) { auto a = below (v.getNumChildren()), b = below (v.getNumChildren()); v.moveChild (a, b, um); return "move child " + juce::String (a) + " to " + juce::String (b) + " in " + where; } break;
                default:    if (v != root) { v.copyPropertiesAndChildrenFrom (tree (1), um); return "copy over " + where; } break;
            }

            return "nothing";
        }
    };

    //==============================================================================
    /** Trees written by JUCE and by the engine come out the same, and each reads the other's. */
    void xmlAgainstJuce (Checks& c)
    {
        Random r (2026);
        int written = 0, read = 0;
        const int rounds = 500;

        for (int i = 0; i < rounds; ++i)
        {
            auto v = r.tree (5);
            const auto juceXml = juceText (v);
            auto node = engine::toNode (v);
            const auto ours = engine::Xml::write (*node);

            if (ours == juceXml)
                ++written;
            else if (written == i)
                c.keep ("random-" + juce::String (i), juceXml, ours);

            auto parsedByJuce = juce::ValueTree::fromXml (juceXml);
            auto parsedByUs = engine::Xml::read (juceXml);

            if (parsedByUs != nullptr && parsedByUs->sameAs (*engine::toNode (parsedByJuce)))
                ++read;
        }

        c.check ("xml: random trees are written byte for byte as JUCE writes them", written == rounds, juce::String (written) + " of " + juce::String (rounds));
        c.check ("xml: what JUCE writes reads as the tree JUCE reads", read == rounds, juce::String (read) + " of " + juce::String (rounds));
    }

    //==============================================================================
    /** A project file reads as the tree JUCE reads, and writes back as JUCE writes it. */
    struct FileResult { bool readSame = false, writtenSame = false, sameAsFile = false; };

    FileResult checkFile (Checks& c, const juce::File& f, const juce::String& label)
    {
        FileResult result;
        std::string error;
        const auto text = fileText (f);
        auto ours = engine::Xml::read (text, &error);
        auto juceTree = juce::ValueTree::fromXml (text);

        if (ours == nullptr || ! juceTree.isValid())
        {
            c.note (label + ": unreadable (" + juce::String (error) + (juceTree.isValid() ? "" : "; JUCE can't read it either") + ")");
            result.readSame = ours == nullptr && ! juceTree.isValid();
            return result;
        }

        auto expected = engine::toNode (juceTree);
        result.readSame = ours->sameAs (*expected);

        const auto juceXml = juceText (juceTree);
        const auto written = engine::Xml::write (*ours);
        result.writtenSame = written == juceXml;
        result.sameAsFile = written == text;

        if (! result.readSame)
            c.keep (label + ".read", engine::Xml::write (*expected), written);
        else if (! result.writtenSame)
            c.keep (label + ".write", juceXml, written);

        return result;
    }

    void projectFiles (Checks& c, juce::Array<juce::File> files)
    {
        int readSame = 0, writtenSame = 0, sameAsFile = 0, n = 0;

        for (auto& f : files)
        {
            auto label = juce::String (n++) + "-" + f.getFileNameWithoutExtension().retainCharacters ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
            auto r = checkFile (c, f, label);
            readSame += r.readSame ? 1 : 0;
            writtenSame += r.writtenSame ? 1 : 0;
            sameAsFile += r.sameAsFile ? 1 : 0;

            if (! r.readSame || ! r.writtenSame)
                c.note ("differs: " + f.getFullPathName());
        }

        c.check ("projects: each reads as the tree JUCE reads", readSame == files.size(), juce::String (readSame) + " of " + juce::String (files.size()));
        c.check ("projects: each writes back exactly as JUCE writes it", writtenSame == files.size(), juce::String (writtenSame) + " of " + juce::String (files.size()));
        c.note ("projects written back byte for byte the same as the file on disk: " + juce::String (sameAsFile) + " of " + juce::String (files.size())
                + " (files saved by older versions can be laid out differently)");
    }

    //==============================================================================
    void writeSine (const juce::File& f, double seconds)
    {
        f.getParentDirectory().createDirectory();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> out (f.createOutputStream().release());

        if (std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (out.get(), 48000.0, 1, 24, {}, 0)); w != nullptr)
        {
            out.release();
            juce::AudioBuffer<float> b (1, (int) (48000.0 * seconds));

            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.25f * std::sin ((float) i * 0.03f));

            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
    }

    /** Builds up a song through the engine's and the app's own calls, checking after each step
        that the mirror still matches the edit. Returns the saved project file. */
    juce::File mirrorOfAnEdit (Checks& c, te::Engine& engine, const juce::File& folder)
    {
        auto editFile = Project::createProjectFolder (folder, "Mirror");
        auto sine = editFile.getParentDirectory().getChildFile ("Samples/Imported/sine.wav");
        writeSine (sine, 4.0);

        Project p (engine, editFile);
        auto& edit = p.getEdit();
        auto& um = edit.getUndoManager();
        engine::ValueTreeMirror mirror (edit.state);

        juce::StringArray failedSteps;
        int steps = 0, transactions = 0;

        auto step = [&] (const juce::String& what, std::function<void()> fn, bool undoable = true)
        {
            if (undoable)
            {
                um.beginNewTransaction (what);
                ++transactions;
            }

            fn();
            ++steps;

            if (! mirror.tree().root().sameAs (*engine::toNode (edit.state)))
            {
                if (failedSteps.isEmpty())
                    c.keep ("mirror-" + what.retainCharacters ("abcdefghijklmnopqrstuvwxyz"), juceText (edit.state), engine::Xml::write (mirror.tree().root()));

                failedSteps.add (what);
            }
        };

        auto tracks = [&edit] { return te::getAudioTracks (edit); };
        auto secs = [] (double a, double b) { return te::ClipPosition { { te::TimePosition::fromSeconds (a), te::TimePosition::fromSeconds (b) }, {} }; };

        step ("tracks", [&] { edit.ensureNumberOfAudioTracks (4); });
        step ("names and colours", [&]
        {
            auto t = tracks();
            t[0]->setName ("Guitar \xe2\x99\xab");
            t[1]->setName ("Keys & \"Pads\"");
            t[2]->setColour (juce::Colours::orange);
        });
        step ("audio clips", [&]
        {
            tracks()[0]->insertWaveClip ("riff", sine, secs (0, 2), false);
            tracks()[0]->insertWaveClip ("riff 2", sine, secs (2.5, 4), false);
        });
        step ("a MIDI clip with notes", [&]
        {
            auto clip = tracks()[1]->insertMIDIClip ("chords", { te::TimePosition(), te::TimePosition::fromSeconds (4.0) }, nullptr);

            for (int n = 0; n < 32; ++n)
                clip->getSequence().addNote (48 + n % 12, te::BeatPosition::fromBeats (n * 0.5), te::BeatDuration::fromBeats (0.5), 64 + n, 0, &um);
        });
        step ("devices", [&]
        {
            int added = 0;

            for (auto& e : DeviceRegistry::getAll())
            {
                if (e.hidden)
                    continue;

                if (auto p = DeviceRegistry::create (edit, e.type))
                {
                    PluginMenu::insertIntoTrack (*tracks()[e.isInstrument ? 1 : 2], p);
                    ++added;
                }
            }

            c.note ("devices added: " + juce::String (added));
        });
        step ("parameter changes", [&]
        {
            for (auto* plugin : tracks()[2]->pluginList.getPlugins())
                for (auto* param : plugin->getAutomatableParameters())
                    param->setParameter (0.3f, juce::sendNotificationSync);
        });
        step ("automation", [&]
        {
            if (auto vol = tracks()[0]->getVolumePlugin())
                for (int i = 0; i < 8; ++i)
                    vol->volParam->getCurve().addPoint (te::TimePosition::fromSeconds (i * 0.5), (float) i / 8.0f, 0.0f, &um);
        });
        step ("tempo and time signature", [&]
        {
            edit.tempoSequence.getTempo (0)->setBpm (97.0);
            edit.tempoSequence.insertTempo (te::BeatPosition::fromBeats (16.0), 140.0, 0.0f);
            edit.tempoSequence.insertTimeSig (te::BeatPosition::fromBeats (32.0));
        });
        step ("a marker", [&] { Markers::add (edit, te::TimePosition::fromSeconds (3.0), "Chorus"); }, false);
        step ("a return track", [&] { Mixing::createReturnTrack (edit); });
        step ("a group", [&] { Mixing::groupTracks (edit, { tracks()[2], tracks()[3] }); });
        step ("moving a clip", [&]
        {
            if (auto* clip = tracks()[0]->getClips().getFirst())
                clip->setStart (te::TimePosition::fromSeconds (0.25), false, true);
        });
        step ("splitting a clip", [&]
        {
            if (auto* clip = tracks()[0]->getClips().getLast())
                tracks()[0]->splitClip (*clip, te::TimePosition::fromSeconds (3.0));
        });
        step ("raw changes", [&]
        {
            auto t = tracks()[0]->state;
            t.setProperty ("elsewhereHidden", true, nullptr);
            juce::ValueTree takes ("ELSEWHERE_TAKES");
            takes.setProperty ("cid", "takes", nullptr);

            for (int i = 0; i < 3; ++i)
            {
                juce::ValueTree take ("TAKE");
                take.setProperty ("number", i + 1, &um);
                take.setProperty ("start", 1.5 * i, &um);
                takes.appendChild (take, nullptr);
            }

            t.appendChild (takes, &um);
            takes.moveChild (0, 2, &um);
            t.removeProperty ("elsewhereHidden", nullptr);
            edit.state.setProperty ("elsewherePreRollBars", 2, nullptr);
        });
        step ("deleting a track", [&] { edit.deleteTrack (tracks()[3]); });

        int undone = 0;

        while (um.canUndo() && undone < transactions + 4)
        {
            step ("undo " + um.getUndoDescription(), [&] { um.undo(); }, false);
            ++undone;
        }

        int redone = 0;

        while (um.canRedo())
        {
            step ("redo " + um.getRedoDescription(), [&] { um.redo(); }, false);
            ++redone;
        }

        c.note ("mirror: " + juce::String (steps) + " steps (" + juce::String (undone) + " undone, " + juce::String (redone) + " redone), "
                + juce::String ((int) mirror.numOps()) + " changes, " + juce::String ((int) mirror.tree().root().count()) + " nodes");
        c.check ("mirror: matches a live edit after every change, undo and redo", failedSteps.isEmpty(), failedSteps.joinIntoString (", "));

        p.save (false);
        c.check ("mirror: writes the same file the edit does",
                 engine::Xml::write (mirror.tree().root()) == juceText (edit.state));
        return editFile;
    }

    /** A mirror of a plain ValueTree through thousands of random changes, with and without undo. */
    void mirrorFuzz (Checks& c)
    {
        Random r (7);
        const int rounds = 200;
        int mismatches = 0;
        size_t changes = 0;

        for (int round = 0; round < rounds; ++round)
        {
            auto root = r.tree (4);
            juce::UndoManager um;
            engine::ValueTreeMirror mirror (root);

            juce::String firstWrong;
            auto same = [&] { return mirror.tree().root().sameAs (*engine::toNode (root)); };

            for (int i = 0; i < 300; ++i)
            {
                um.beginNewTransaction();
                auto what = r.change (root, i % 2 == 0 ? &um : nullptr);

                if (firstWrong.isEmpty() && ! same())
                    firstWrong = what;
            }

            for (int i = 0; um.canUndo(); ++i)
            {
                um.undo();

                if (firstWrong.isEmpty() && ! same())
                    firstWrong = "undo " + juce::String (i);
            }

            for (int i = 0; i < 3 && um.canRedo(); ++i)
                um.redo();

            if (firstWrong.isNotEmpty())
                c.note ("mirror fuzz round " + juce::String (round) + " first went wrong at: " + firstWrong);

            changes += mirror.numOps();

            if (! mirror.tree().root().sameAs (*engine::toNode (root)))
            {
                if (mismatches++ == 0)
                    c.keep ("mirror-fuzz-" + juce::String (round), juceText (root), engine::Xml::write (mirror.tree().root()));
            }
        }

        c.check ("mirror: " + juce::String (rounds) + " trees through 300 random changes each, then undone", mismatches == 0,
                 juce::String (mismatches) + " differ after " + juce::String ((int) changes) + " changes");
    }
}

//==============================================================================
int run (te::Engine& engine, const juce::File& outDir, const juce::File& projectsDir)
{
    outDir.deleteRecursively();
    outDir.createDirectory();

    std::ostringstream log;
    const int coreFailures = engine::CoreTests::run (log);

    Checks c { log, outDir };
    xmlAgainstJuce (c);
    mirrorFuzz (c);

    auto made = mirrorOfAnEdit (c, engine, outDir.getChildFile ("projects"));

    juce::Array<juce::File> files { made };

    if (projectsDir != juce::File())
    {
        for (auto& f : projectsDir.findChildFiles (juce::File::findFiles, true, "*.elsewhere;*.tandem;*.elsewherepreset;*.tandempreset"))
            files.add (f);

        c.note ("projects in " + projectsDir.getFullPathName() + ": " + juce::String (files.size() - 1));
    }

    projectFiles (c, files);

    const int total = coreFailures + c.failures;
    log << "ENGINE TESTS: " << total << " failures" << std::endl;

    std::cout << log.str();
    outDir.getChildFile ("engine-test.txt").replaceWithText (log.str());
    return total;
}

} // namespace elsewhere::EngineTests
