// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "CoreTests.h"
#include "Automation.h"
#include "BeatAudio.h"
#include "AutomationTake.h"
#include "CountIn.h"
#include "Graph.h"
#include "Clips.h"
#include "FoldDown.h"
#include "Collaboration.h"
#include "History.h"
#include "HostedDevice.h"
#include "HostedPluginState.h"
#include "WindowPlacement.h"
#include "PluginList.h"
#include "NoteTranspose.h"
#include "LiveCallback.h"
#include "LiveInputs.h"
#include "InputRouting.h"
#include "SongUpgrades.h"
#include "SongTransport.h"
#include "Winding.h"
#include "Transport.h"
#include "LiveTiming.h"
#include "TransportPlan.h"
#include "LevelMeter.h"
#include "Launcher.h"
#include "BeatClock.h"
#include "LiveMidiInput.h"
#include "MidiIntake.h"
#include "NoDenormals.h"
#include "RecordedMidi.h"
#include "RenderPlan.h"
#include "MidiFile.h"
#include "AudioWriter.h"
#include "Loudness.h"

#include <chrono>
#include <fstream>
#include "MidiSending.h"
#include "MidiRecorder.h"
#include "Processor.h"
#include "Recorder.h"
#include "Session.h"
#include "SessionRecording.h"
#include "Song.h"
#include "SongEdits.h"
#include "MidiControl.h"
#include "Mackie.h"
#include "MackieDesk.h"
#include "Stretch.h"
#include "TakeLayout.h"
#include "Selection.h"
#include "Summary.h"
#include "Transients.h"
#include "Modulation.h"
#include "TempoMap.h"
#include "Tree.h"
#include "TreeXml.h"
#include "AudioFiles.h"
#include "StretchPlan.h"
#include "Values.h"
#include "VolumeAndPan.h"
#include "TakePlan.h"
#include "RecordingNames.h"
#include "WavFile.h"
#include <filesystem>
#include <cstring>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include <iomanip>
#include <random>
#include <sstream>
#include <thread>

namespace elsewhere::engine::CoreTests
{
namespace
{
    struct Checks
    {
        std::ostream& log;
        int failures = 0;

        void check (const std::string& what, bool ok, const std::string& detail = {})
        {
            log << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << (detail.empty() ? "" : "  (" + detail + ")") << std::endl;
            if (! ok) ++failures;
        }
    };

    //==============================================================================
    struct Random
    {
        std::mt19937 rng;

        explicit Random (uint32_t seed) : rng (seed) {}

        size_t below (size_t n)     { return n == 0 ? 0 : std::uniform_int_distribution<size_t> (0, n - 1) (rng); }
        bool chance (double p)      { return std::uniform_real_distribution<double> (0, 1) (rng) < p; }

        std::string name()
        {
            static const char* names[] = { "id", "name", "start", "length", "colour", "volume", "type", "source", "elsewhereBus", "x" };
            return names[below (std::size (names))];
        }

        std::string type()
        {
            static const char* types[] = { "TRACK", "AUDIOCLIP", "MIDICLIP", "NOTE", "PLUGIN", "AUTOMATIONCURVE", "TAKE" };
            return types[below (std::size (types))];
        }

        /** Text with the characters that need care: markup, quotes, line ends, tabs, and
            characters beyond ASCII. */
        std::string value()
        {
            static const char* pieces[] = { "0.5", "Lead Vox", "a&b", "<x>", "\"quoted\"", "it's", "line\r\nbreak", "tab\there",
                                            "caf\xc3\xa9", "\xe2\x99\xab", "\xf0\x9f\x8e\xb8", "", " ", "100%", "#ff8800", "a=b;c" };
            std::string s;

            for (size_t n = 1 + below (3); n-- > 0;)
                s += pieces[below (std::size (pieces))];

            return s;
        }

        std::unique_ptr<Node> tree (int depth)
        {
            auto n = std::make_unique<Node> (type());

            for (size_t i = below (5); i-- > 0;)
                n->set (name(), value());

            if (depth > 0)
                for (size_t i = below (4); i-- > 0;)
                    n->insert (tree (depth - 1));

            return n;
        }

        /** Any node in the tree. */
        const Node& anyNode (const Node& root)
        {
            std::vector<const Node*> all;
            root.visit ([&all] (const Node& n) { all.push_back (&n); });
            return *all[below (all.size())];
        }

        Op op (const Node& root)
        {
            auto& n = anyNode (root);
            const auto path = n.path();

            switch (below (5))
            {
                case 0:  return Op::set (path, name(), value());
                case 1:  return Op::remove (path, n.properties().empty() ? name() : n.properties()[below (n.properties().size())].name);
                case 2:  return Op::insert (path, below (n.numChildren() + 1), std::shared_ptr<const Node> (tree (1)));
                case 3:  return Op::erase (path, below (n.numChildren() + 1));
                default: return Op::move (path, below (n.numChildren()), below (n.numChildren()));
            }
        }
    };

    //==============================================================================
    void nodeChecks (Checks& c)
    {
        Node n ("TRACK");
        n.set ("id", "1");
        n.set ("name", "Bass");
        n.set ("colour", "ff0000");
        n.set ("name", "Keys");
        c.check ("node: a changed property keeps its place", n.properties()[1] == Property { "name", "Keys" } && n.properties().size() == 3);

        n.remove ("id");
        n.set ("id", "1");
        c.check ("node: a removed property comes back on the end", n.properties().back().name == "id" && n.properties().front().name == "name");
        c.check ("node: get with a fallback", n.get ("name") == "Keys" && n.get ("nope", "x") == "x" && ! n.has ("nope"));

        auto& clip = n.insert (std::make_unique<Node> ("MIDICLIP"));
        auto& seq = clip.insert (std::make_unique<Node> ("SEQUENCE"));
        seq.insert (std::make_unique<Node> ("NOTE"));
        auto& note = seq.insert (std::make_unique<Node> ("NOTE"), 0);
        note.set ("p", "60");
        c.check ("node: paths lead back to the node", note.path() == std::vector<size_t> { 0, 0, 0 } && n.at ({ 0, 0, 0 }) == &note && n.at ({ 0, 5 }) == nullptr);
        c.check ("node: parents", note.parent() == &seq && seq.parent() == &clip && clip.parent() == &n);

        auto copy = n.clone();
        c.check ("node: a copy is the same", copy->sameAs (n) && copy->count() == 5);
        copy->at ({ 0, 0, 1 })->set ("p", "61");
        c.check ("node: a changed copy isn't", ! copy->sameAs (n));

        seq.move (0, 1);
        c.check ("node: moving a child", seq.indexOf (note) == 1);
    }

    void opChecks (Checks& c)
    {
        Random r (1234);

        for (int round = 0; round < 50; ++round)
        {
            auto start = r.tree (4);
            Tree tree (start->clone());

            struct Counter : Tree::Listener
            {
                size_t n = 0;
                void changed (const Tree&, const Op&) override  { ++n; }
            } counter;

            tree.addListener (&counter);

            std::vector<Op> done, undos;

            for (int i = 0; i < 200; ++i)
            {
                auto op = r.op (tree.root());

                if (auto undo = tree.apply (op))
                {
                    done.push_back (op);
                    undos.push_back (*undo);
                }
            }

            auto end = tree.root().clone();

            for (auto u = undos.rbegin(); u != undos.rend(); ++u)
                tree.apply (*u);

            const bool undone = tree.root().sameAs (*start);

            for (auto& op : done)
                tree.apply (op);

            const bool redone = tree.root().sameAs (*end);
            tree.removeListener (&counter);

            if (! undone || ! redone || counter.n != done.size() * 3)
            {
                c.check ("ops: random changes undo and redo exactly (round " + std::to_string (round) + ")", false,
                         "undone " + std::to_string (undone) + ", redone " + std::to_string (redone));
                return;
            }
        }

        c.check ("ops: 50 rounds of 200 random changes undo and redo exactly, and listeners hear each", true);

        Tree tree (std::make_unique<Node> ("EDIT"));
        tree.apply (Op::set ({}, "a", "1"));
        c.check ("ops: setting a value it already has changes nothing", ! tree.apply (Op::set ({}, "a", "1")).has_value());
        c.check ("ops: removing what isn't there changes nothing", ! tree.apply (Op::remove ({}, "b")).has_value());
        c.check ("ops: a path that doesn't exist changes nothing", ! tree.apply (Op::set ({ 3 }, "a", "1")).has_value());
        c.check ("ops: an index past the end changes nothing", ! tree.apply (Op::erase ({}, 0)).has_value()
                                                                  && ! tree.apply (Op::insert ({}, 1, std::make_shared<Node> ("X"))).has_value());
    }

    //==============================================================================
    void xmlChecks (Checks& c)
    {
        constexpr const char* header = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n";

        {
            Node n ("EDIT");
            c.check ("xml: an empty node", Xml::write (n) == std::string (header) + "<EDIT/>\r\n");
        }

        {
            Node n ("A");
            n.set ("v", "a&b <c> \"d\" it's\r\n\tcaf\xc3\xa9 \xe2\x99\xab \xf0\x9f\x8e\xb8 x>y");
            const auto expected = std::string (header)
                + "<A v=\"a&amp;b &lt;c&gt; &quot;d&quot; it's&#13;&#10;&#9;caf&#233; &#9835; &#127928; x&gt;y\"/>\r\n";
            c.check ("xml: characters are escaped as they've always been", Xml::write (n) == expected, Xml::write (n) == expected ? "" : Xml::write (n));
        }

        {
            Node n ("TRACK");
            n.set ("id", "1001");
            n.set ("name", "Lead vocal, double tracked");
            n.set ("colour", "ff8800ff");
            n.set ("height", "77.5");
            auto& clip = n.insert (std::make_unique<Node> ("AUDIOCLIP"));
            clip.set ("name", "take 1");
            n.insert (std::make_unique<Node> ("PLUGIN")).set ("type", "volume");

            const auto expected = std::string (header)
                + "<TRACK id=\"1001\" name=\"Lead vocal, double tracked\" colour=\"ff8800ff\"\r\n"
                  "       height=\"77.5\">\r\n"
                  "  <AUDIOCLIP name=\"take 1\"/>\r\n"
                  "  <PLUGIN type=\"volume\"/>\r\n"
                  "</TRACK>\r\n";
            c.check ("xml: indents, and wraps attributes after 60 characters", Xml::write (n) == expected, Xml::write (n) == expected ? "" : Xml::write (n));
        }

        {
            const char* text = "\xef\xbb\xbf<?xml version=\"1.0\"?>\n<!-- a comment -->\n<!DOCTYPE edit [ <!ENTITY x \"y\"> ]>\n"
                               "<EDIT a='single &AMP; &#x41;&#66;' b = \"2\" a=\"last\">\n  text <![CDATA[ <NOT/> ]]> <?pi?>\n"
                               "  <TRACK/><!-- --><TRACK n=\"&unknown;\"></TRACK>\n</EDIT>\n<!-- after -->";
            std::string error;
            auto n = Xml::read (text, &error);
            c.check ("xml: reads past a BOM, declaration, comments, a DOCTYPE, text, CDATA and processing instructions",
                     n != nullptr && n->numChildren() == 2 && n->child (1).get ("n") == "&unknown;", error);

            if (n != nullptr)
                c.check ("xml: entities, character references, single quotes, and a repeated attribute keeps its place with its last value",
                         n->properties() == std::vector<Property> { { "a", "last" }, { "b", "2" } });
        }

        for (auto* bad : { "<A>", "<A></B>", "<A x=\"1></A>", "<A x=1/>", "", "  ", "<A x=\"&#xZZ;\"/>", "<A x=\"&#99999999;\"/>" })
        {
            std::string error;
            auto n = Xml::read (bad, &error);
            c.check ("xml: refuses " + std::string (*bad == 0 ? "an empty document" : bad), n == nullptr && ! error.empty(), error);
        }

        Random r (99);
        bool same = true;

        for (int i = 0; i < 300 && same; ++i)
        {
            auto t = r.tree (5);
            auto back = Xml::read (Xml::write (*t));
            same = back != nullptr && back->sameAs (*t) && Xml::write (*back) == Xml::write (*t);
        }

        c.check ("xml: 300 random trees read back the same as they were written", same);
    }

    //==============================================================================
    void valueChecks (Checks& c)
    {
        using namespace Values;

        c.check ("values: numbers", toDouble ("0.5") == 0.5 && toDouble (" 12") == 12.0 && toDouble ("1e3") == 1000.0
                                       && toDouble ("-2.5e-2") == -0.025 && toDouble ("+7") == 7.0 && toDouble (".25") == 0.25
                                       && toDouble ("97.000000000000014") == 97.000000000000014);
        c.check ("values: unreadable numbers are 0, and reading stops at the first stray character",
                 toDouble ("abc") == 0.0 && toDouble ("") == 0.0 && toDouble ("3.5beats") == 3.5 && toDouble ("1e") == 1.0);
        c.check ("values: nan and infinity", std::isnan (toDouble ("nan")) && toDouble ("  inf") == INFINITY && toDouble ("-Inf") == -INFINITY);
        c.check ("values: only 18 significant digits count",
                 toDouble ("1234567890123456789012") == toDouble ("1234567890123456780000") && toDouble ("0.1234567890123456789") == toDouble ("0.123456789012345678"));
        c.check ("values: whole numbers", toInt ("4") == 4 && toInt ("4.0") == 4 && toInt (" -3x") == -3 && toInt ("") == 0 && toInt ("x1") == 0);
        c.check ("values: switches", toBool ("1") && toBool ("true") && toBool (" YES ") && toBool ("2") && ! toBool ("0") && ! toBool ("false") && ! toBool (""));
    }

    //==============================================================================
    bool near (double a, double b, double tolerance = 1.0e-9)    { return std::abs (a - b) <= tolerance; }

    void tempoChecks (Checks& c)
    {
        {
            TempoMap m;
            c.check ("tempo: 120 BPM in 4/4 by default", m.toBeats (1.0) == 2.0 && m.toSeconds (4.0) == 2.0 && m.bpmAt (10.0) == 120.0
                                                            && m.timeSignatureAt (0.0).numerator == 4);

            auto bb = m.toBarsAndBeats (2.75);
            c.check ("tempo: bars and beats", bb.bars == 1 && bb.beats == 1.5 && bb.numerator == 4 && m.toSeconds (BarsAndBeats { 1, 1.5, 4 }) == 2.75);
            c.check ("tempo: before the start", m.toBeats (-1.0) == -2.0 && m.toBarsAndBeats (-0.5).bars == -1 && m.toBarsAndBeats (-0.5).beats == 3.0);
        }

        {
            TempoMap m ({ { 0.0, 120.0, 0.0f } }, { { 0.0, 6, 8, false } });
            c.check ("tempo: a beat follows the time signature (an eighth note in 6/8)", m.toSeconds (1.0) == 0.25 && m.toBarsAndBeats (1.5).bars == 1);

            TempoMap q ({ { 0.0, 120.0, 0.0f } }, { { 0.0, 6, 8, false } }, {}, BeatLength::alwaysQuarterNote);
            c.check ("tempo: or is always a quarter note", q.toSeconds (1.0) == 0.5);
        }

        {
            // 120 for 8 beats, then a jump to 60
            TempoMap m ({ { 0.0, 120.0, 1.0f }, { 8.0, 60.0, 0.0f } }, { {} });
            c.check ("tempo: a change of tempo", m.toSeconds (8.0) == 4.0 && m.toSeconds (9.0) == 5.0 && m.bpmAt (4.5) == 60.0 && m.toBeats (5.0) == 9.0);
        }

        {
            // A ramp from 60 to 120 over 8 beats: quicker than 60 and slower than 120 throughout
            TempoMap m ({ { 0.0, 60.0, 0.0f }, { 8.0, 120.0, 0.0f } }, { {} });
            const auto t = m.toSeconds (8.0);
            c.check ("tempo: a ramp takes between the time of its two tempos", t > 4.0 && t < 8.0, std::to_string (t));
            c.check ("tempo: a ramp is stepped four times a beat", m.sections().size() == 33);

            bool rising = true;

            for (size_t i = 1; i < 32; ++i)
                rising = rising && m.sections()[i].bpm > m.sections()[i - 1].bpm;

            c.check ("tempo: and rises the whole way", rising);
        }

        {
            // 4/4, then 3/4 from beat 6: the new bars start at the next bar line, beat 8
            TempoMap m ({ {} }, { { 0.0, 4, 4, false }, { 6.0, 3, 4, false } });
            auto at8 = m.toBarsAndBeats (m.toSeconds (8.0));
            auto at11 = m.toBarsAndBeats (m.toSeconds (11.0));
            c.check ("tempo: a time signature change takes over at the next bar line",
                     at8.bars == 2 && near (at8.beats, 0.0) && at8.numerator == 3 && at11.bars == 3 && near (at11.beats, 0.0));
        }

        {
            // Out of order and doubled changes are put right, as they are when a project opens
            TempoMap m ({ { 3.0, 100.0, 1.0f }, { 8.0, 90.0, 1.0f }, { 4.0, 80.0, 1.0f } }, { { 2.0, 4, 4, false }, { 0.0, 3, 4, false } });
            c.check ("tempo: the first change is at the start, and none comes before the one before it",
                     m.tempos()[0].beat == 0.0 && m.tempos()[2].beat == 8.0 && m.timeSigs()[1].beat == 1.0);
        }

        {
            std::mt19937 rng (42);
            std::uniform_real_distribution<double> u (0.0, 1.0);
            double worst = 0.0;

            for (int round = 0; round < 200; ++round)
            {
                std::vector<TempoChange> tempos { { 0.0, 20.0 + u (rng) * 280.0, (float) (u (rng) * 2.0 - 1.0) } };
                double beat = 0.0;

                for (int i = (int) (u (rng) * 6); --i >= 0;)
                {
                    beat += std::floor (u (rng) * 16.0) + 1.0;
                    tempos.push_back ({ beat, 20.0 + u (rng) * 280.0, (float) (u (rng) * 2.0 - 1.0) });
                }

                TempoMap m (tempos, { { 0.0, 3 + (int) (u (rng) * 5), 4, false } });

                for (int i = 0; i < 50; ++i)
                {
                    const auto b = u (rng) * 100.0 - 10.0;
                    worst = std::max (worst, std::abs (m.toBeats (m.toSeconds (b)) - b));
                }
            }

            c.check ("tempo: beats to seconds and back over 200 random tempo maps", worst < 1.0e-9, "worst " + std::to_string (worst));
        }

        {
            Node edit ("EDIT");
            auto& seq = edit.insert (std::make_unique<Node> ("TEMPOSEQUENCE"));
            auto& t1 = seq.insert (std::make_unique<Node> ("TEMPO"));
            t1.set ("startBeat", "0.0");
            t1.set ("bpm", "90.0");
            t1.set ("curve", "1.0");
            auto& t2 = seq.insert (std::make_unique<Node> ("TEMPO"));
            t2.set ("startBeat", "16.0");
            t2.set ("bpm", "150.0");
            auto& sig = seq.insert (std::make_unique<Node> ("TIMESIG"));
            sig.set ("numerator", "7");
            sig.set ("denominator", "8");
            auto& pitches = edit.insert (std::make_unique<Node> ("PITCHSEQUENCE"));
            pitches.insert (std::make_unique<Node> ("PITCH")).set ("startBeat", "5.0");

            auto m = TempoMap::fromSong (edit);
            c.check ("tempo: read from a song", m.tempos().size() == 2 && m.tempos()[0].bpm == 90.0 && m.tempos()[1].curve == 0.0f
                                                && m.timeSigs()[0].numerator == 7 && m.timeSigs()[0].denominator == 8
                                                && m.sections().size() == 3 && m.sections()[1].startBeat == 5.0);

            auto empty = TempoMap::fromSong (Node ("EDIT"));
            c.check ("tempo: a song without one is 120 BPM in 4/4", empty.bpmAt (0.0) == 120.0 && empty.timeSignatureAt (0.0).denominator == 4);
        }

        c.check ("tempo: samples", toSamples (1.0, 48000.0) == 48000 && toSamples (0.5 / 48000.0, 48000.0) == 1 && toSamples (-1.0, 44100.0) == -44100
                                       && toSeconds ((int64_t) 24000, 48000.0) == 0.5);
    }

    //==============================================================================
    void processorChecks (Checks& c)
    {
        {
            // A sound dying away reaches silence, not numbers too small to be normal (slow, and
            // unheard); and the thread is as it was afterwards
            volatile float tiny = 1.0e-37f, factor = 0.01f;
            volatile float inside = 1.0f, after = 0.0f;
            {
                const NoDenormals noDenormals;
                inside = tiny * factor;
            }
            after = tiny * factor;
            c.check ("processing: numbers too small to be normal are 0 while blocks are processed, and only then",
                     inside == 0.0f && after != 0.0f);
        }

        MidiBuffer b;
        const uint8_t on60[] = { 0x90, 60, 100 }, off60[] = { 0x80, 60, 0 }, on62[] = { 0x90, 62, 90 },
                      zeroOn[] = { 0x91, 64, 0 }, cc[] = { 0xb0, 1, 64 }, sysex[] = { 0xf0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0xf7 };

        b.add (on60, 3, 0.002, 7);
        b.add (cc, 3, 0.001);
        b.add (off60, 3, 0.002);
        b.add (sysex, sizeof (sysex), 0.0);
        b.add (on62, 3, 0.002);
        b.add (zeroOn, 3, 0.002);
        c.check ("midi: messages keep their bytes, time and source", b.size() == 6 && b[0].source == 7 && b[0].time == 0.002
                   && b[3].size == sizeof (sysex) && b[3].data[10] == 0xf7 && b[1].data[1] == 1);
        c.check ("midi: note-ons and note-offs, a note-on with no velocity being an off",
                 b[0].isNoteOn() && ! b[0].isNoteOff() && b[2].isNoteOff() && b[5].isNoteOff() && ! b[5].isNoteOn() && ! b[1].isNoteOn());

        b.sortByTime();
        std::string order;
        for (auto m : b)
            order += std::to_string (m.data[0]) + "/" + std::to_string (m.size > 1 ? m.data[1] : 0) + " ";
        c.check ("midi: sorted by time, note-offs before note-ons at the same time, otherwise in order",
                 order == "240/1 176/1 128/60 145/64 144/60 144/62 ", order);

        const auto before = b.changes();
        MidiBuffer other;
        other.allNotesOff = true;
        other.add (cc, 3, 0.0);
        b.swapWith (other);
        c.check ("midi: swapping swaps the messages and all-notes-off, and counts as a change",
                 b.size() == 1 && b.allNotesOff && other.size() == 6 && ! other.allNotesOff && b.changes() != before);
        b.clear();
        c.check ("midi: clearing empties it and clears all-notes-off", b.empty() && ! b.allNotesOff);

        Parameter p ("cutoff", "Cutoff", 1000.0f, { 20.0f, 20000.0f, 0.0f, 0.3f }, [] (float v) { return std::to_string ((int) v) + " Hz"; });
        const bool startsAtDefault = p.get() == 1000.0f;
        p.set (440.0f);
        std::atomic<float> elsewhere { 880.0f };
        const bool setWorks = p.get() == 440.0f;
        p.follow (&elsewhere);
        const bool follows = p.get() == 880.0f;
        elsewhere = 220.0f;
        const bool followsChanges = p.get() == 220.0f;
        p.follow (nullptr);
        c.check ("parameter: starts at its default, takes a value, follows another and lets it go",
                 startsAtDefault && setWorks && follows && followsChanges && p.get() == 440.0f && p.toText (440.0f) == "440 Hz");

        MidiBuffer v;
        const uint8_t on[] = { 0x90, 60, 5 }, on2[] = { 0x92, 61, 3 }, off[] = { 0x80, 60, 100 }, loud[] = { 0x90, 62, 100 }, ctl[] = { 0xb0, 7, 100 };
        for (auto* m : { on, on2, off, loud, ctl })
            v.add (m, 3, 0.0);
        v.multiplyVelocities (0.5f);
        const bool halved = v[0].byte (2) == 2 && v[1].byte (2) == 2 && v[2].byte (2) == 50 && v[3].byte (2) == 50 && v[4].byte (2) == 100;
        v.multiplyVelocities (3.0f);
        c.check ("midi: velocities scale, halves rounding to even, within 0 to 127, controllers left alone",
                 halved && v[2].byte (2) == 127 && v[3].byte (2) == 127 && v[4].byte (2) == 100);
    }

    //==============================================================================
    /** A take's file kept in memory; it can be held shut, to stand for a disk that's slow. */
    struct MemoryFile final : public RecordingFile
    {
        std::vector<float>& samples;
        std::atomic<bool>* open = nullptr;

        explicit MemoryFile (std::vector<float>& s, std::atomic<bool>* gate = nullptr) : samples (s), open (gate) {}

        bool write (const float* const* channels, int, int numSamples) override
        {
            while (open != nullptr && ! open->load())
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            samples.insert (samples.end(), channels[0], channels[0] + numSamples);
            return true;
        }
    };

    void recorderChecks (Checks& c)
    {
        // One channel at 1000 samples a second; each sample is its place in what came in
        Recorder recorder;

        auto take = [&] (Recorder::TakeSettings settings, double from, int blocks, std::vector<float>& file,
                         std::function<float (int64_t)> signal = {}, std::atomic<bool>* gate = nullptr,
                         std::vector<bool>* mutes = nullptr, std::function<void (Recorder::Take&, int)> each = {})
        {
            settings.sampleRate = 1000.0;
            settings.numChannels = 1;
            auto t = recorder.startTake (settings, std::make_unique<MemoryFile> (file, gate));
            std::vector<float> block (100);

            for (int b = 0; b < blocks; ++b)
            {
                const auto start = (int64_t) std::llround (from * 1000.0) + b * 100;

                for (int i = 0; i < 100; ++i)
                    block[(size_t) i] = signal ? signal (start + i) : (float) (start + i);

                const float* chans[] = { block.data() };
                const bool mute = t->addBlock ((double) start / 1000.0, chans, 100);

                if (mutes != nullptr)
                    mutes->push_back (mute);

                if (each)
                    each (*t, b);
            }

            if (gate != nullptr)
                gate->store (true);

            t->finish();
            return t;
        };

        auto runOf = [] (const std::vector<float>& f, float first, size_t length)
        {
            if (f.size() != length)
                return false;

            for (size_t i = 0; i < length; ++i)
                if (f[i] != first + (float) i)
                    return false;

            return true;
        };

        Recorder::TakeSettings s;
        s.punch = { 1.0, 2.0 };
        s.blocks = { 1.0, 2.0 };
        s.adjustSamples = 10;

        {
            // Complete once it's been handed a block reaching where it records to, and not before
            std::vector<float> f;
            std::vector<bool> complete;
            take (s, 0.8, 15, f, {}, nullptr, nullptr, [&] (Recorder::Take& t, int) { complete.push_back (t.isComplete()); });
            c.check ("recorder: a take's complete once it's handed the block reaching its end, and not before",
                     complete.size() == 15 && ! complete[10] && complete[11] && complete[14]);

            std::vector<bool> stopped;
            take (s, 0.8, 8, f, {}, nullptr, nullptr, [&] (Recorder::Take& t, int b)
            {
                if (b == 3)
                    t.setBlocksEnd (1.4);

                stopped.push_back (t.isComplete());
            });
            c.check ("recorder: stopped partway, complete once the block reaching the new end's come",
                     stopped.size() == 8 && ! stopped[4] && stopped[5]);
        }

        {
            std::vector<float> f;
            take (s, 0.8, 15, f);
            c.check ("recorder: keeps the blocks in the take, less the input's delay from the start",
                     runOf (f, 1010.0f, 990), std::to_string (f.size()) + " samples, from " + (f.empty() ? "-" : std::to_string (f[0])));
        }

        {
            // The first block comes 50 samples late (recording started as it played): that much
            // less is dropped, the rest goes in as silence first, and the block follows, so
            // everything after lands where it was played
            std::vector<float> f;
            take (s, 1.05, 10, f);
            const bool silent = f.size() > 40 && std::all_of (f.begin(), f.begin() + 40, [] (float v) { return v == 0.0f; });
            c.check ("recorder: a first block that comes late puts silence first, then the block",
                     silent && f.size() == 1040 && runOf ({ f.begin() + 40, f.end() }, 1050.0f, 1000), std::to_string (f.size()) + " samples");
        }

        {
            // Quiet until 1.3 s, then loud: the take starts at the first loud block
            auto trig = s;
            trig.triggerDb = -20.0f;
            trig.adjustSamples = 0;
            std::vector<float> f;
            auto t = take (trig, 1.0, 10, f, [] (int64_t n) { return n >= 1300 ? 0.5f : 0.01f; });
            c.check ("recorder: nothing is kept until the trigger level is reached, and the take starts there, with nothing before it",
                     t->hasHitThreshold() && std::abs (t->getPunchIn() - 1.3) < 1.0e-9 && f.size() == 700 && f[0] == 0.5f,
                     std::to_string (f.size()) + " samples from " + std::to_string (t->getPunchIn()));
        }

        {
            // Told to stop at 1.5 s partway through, and the clips silenced between 1.25 and 1.35
            auto stop = s;
            stop.adjustSamples = 0;
            stop.mute = { 1.25, 1.35 };
            std::vector<float> f;
            std::vector<bool> mutes;
            take (stop, 1.0, 10, f, {}, nullptr, &mutes, [] (Recorder::Take& t, int b) { if (b == 2) t.setBlocksEnd (1.5); });
            c.check ("recorder: records up to where it's told to stop",
                     runOf (f, 1000.0f, 500), std::to_string (f.size()) + " samples");
            c.check ("recorder: says when to silence the track's clips",
                     mutes == std::vector<bool> { false, false, true, true, false, false, false, false, false, false });
        }

        {
            // A disk that doesn't keep up: the take holds 65536 samples without allocating, and
            // what comes in after that waits in memory, so nothing's lost or out of order
            auto slow = s;
            slow.adjustSamples = 0;
            slow.blocks = { 0.0, 1000.0 };
            slow.bufferSeconds = 1.0;
            std::atomic<bool> gate { false };
            std::vector<float> f;
            auto t = take (slow, 0.0, 700, f, {}, &gate);
            c.check ("recorder: when the writer falls behind by more than the take holds, the rest waits, and all of it is written in order",
                     t->getOverflowedSamples() == 4500 && t->getDroppedSamples() == 0 && runOf (f, 0.0f, 70000),
                     std::to_string (t->getOverflowedSamples()) + " waited, " + std::to_string (t->getDroppedSamples()) + " dropped, "
                       + std::to_string (f.size()) + " written");
        }

        {
            // Several takes at once, each into its own file
            std::vector<float> a, b;
            auto settings = s;
            settings.sampleRate = 1000.0;
            settings.numChannels = 1;
            settings.adjustSamples = 0;
            auto ta = recorder.startTake (settings, std::make_unique<MemoryFile> (a));
            auto tb = recorder.startTake (settings, std::make_unique<MemoryFile> (b));
            std::vector<float> block (100);

            for (int n = 0; n < 10; ++n)
            {
                for (int i = 0; i < 100; ++i)
                    block[(size_t) i] = (float) (1000 + n * 100 + i);

                const float* chans[] = { block.data() };
                ta->addBlock (1.0 + n * 0.1, chans, 100);
                tb->addBlock (1.0 + n * 0.1, chans, 100);
            }

            c.check ("recorder: takes recording at once", recorder.getNumTakes() == 2);
            ta->finish();
            tb->finish();
            c.check ("recorder: each writes its own file in full", runOf (a, 1000.0f, 1000) && runOf (b, 1000.0f, 1000) && recorder.getNumTakes() == 0);
        }
    }

    void midiRecorderChecks (Checks& c)
    {
        auto message = [] (double time, uint8_t status, uint8_t note)
        {
            const uint8_t bytes[] = { status, note, 100 };
            return MidiMessage (time, bytes, 3);
        };

        {
            // As it came, even out of order in time, from two threads at once
            MidiTake take;
            take.add (message (2.0, 0x90, 60));
            take.add (message (1.5, 0x80, 60));

            std::thread other ([&] { for (int i = 0; i < 1000; ++i) take.add (message (3.0 + i, 0x90, 61)); });

            for (int i = 0; i < 1000; ++i)
                take.add (message (3.0 + i, 0x90, 62));

            other.join();
            auto all = take.take();
            c.check ("midi take: keeps every message, in the order it came",
                     all.size() == 2002 && all[0] == message (2.0, 0x90, 60) && all[1] == message (1.5, 0x80, 60),
                     std::to_string (all.size()));
            c.check ("midi take: taking empties it", take.size() == 0 && take.take().empty());

            const uint8_t sysex[] = { 0xf0, 1, 2, 3, 4, 5, 6, 0xf7 };
            take.add (MidiMessage (4.0, sysex, sizeof (sysex)));
            c.check ("midi take: a long message whole", take.take()[0].bytes.size() == sizeof (sysex));
        }

        {
            // Kept for as long as the cutoff allows: 30 s behind the newest
            MidiHistory history;

            for (int i = 0; i < 100; ++i)
                history.add (message (i, 0x90, 60), (double) i - 30.0);

            auto kept = history.take();
            c.check ("midi history: keeps what's newer than the cutoff, and lets go of the rest",
                     kept.size() == 31 && kept.front().time == 69.0 && kept.back().time == 99.0, std::to_string (kept.size()));

            history.add (message (5.0, 0x90, 60), 10.0);
            c.check ("midi history: a message older than the cutoff isn't kept, and taking empties it",
                     history.size() == 0 && history.take().empty());
        }

        {
            // A song's clock: beats since it started, counting on through jumps and loops
            BeatClock clock;
            const TempoMap tempo;    // 120 BPM: a beat is half a second
            const double rate = 48000.0;
            auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9; };

            clock.advance ({ 0, 512 }, { 0, 512 }, 512, rate, tempo);
            auto r = clock.advance ({ 512, 1024 }, { 512, 1024 }, 1024, rate, tempo);
            c.check ("beat clock: counts the beats played, and says where in the song each block started and ended",
                     near (r.end.monotonicBeat, 1024.0 / 24000.0) && near (r.start.monotonicBeat, 512.0 / 24000.0)
                       && r.end.referenceSample == 1024 && r.start.referenceSample == 512
                       && near (r.start.time, 512.0 / rate) && near (r.end.beat, 1024.0 / 24000.0) && near (r.end.unloopedTime, 1024.0 / rate));

            // A jump to beat 10, then going round a loop: the count goes on
            r = clock.advance ({ 1024, 1536 }, { 240000, 240512 }, 1536, rate, tempo);
            const auto afterJump = r.end.monotonicBeat;
            c.check ("beat clock: a jump doesn't move the count, only where it is",
                     near (afterJump, 1536.0 / 24000.0) && near (r.start.beat, 10.0) && near (r.start.monotonicBeat, 1024.0 / 24000.0));

            r = clock.advance ({ 1536, 2048 }, { 0, 0 }, 2048, rate, tempo);
            c.check ("beat clock: stopped, it stands still", near (r.end.monotonicBeat, afterJump) && r.end.referenceSample == 2048);

            // On a tempo map that speeds up: each piece's beats as the map has them
            const TempoMap faster ({ { 0.0, 60.0, 0.0f }, { 4.0, 120.0, 0.0f } }, { { 0.0, 4, 4, false } }, {});
            clock.reset();
            double sum = 0.0;

            for (int64_t s0 = 0; s0 < 48000 * 6; s0 += 480)
                sum = clock.advance ({ s0, s0 + 480 }, { s0, s0 + 480 }, s0 + 480, rate, faster).end.monotonicBeat;

            c.check ("beat clock: on a changing tempo, the count's the map's beats", near (sum, faster.toBeats (6.0)),
                     std::to_string (sum) + " for " + std::to_string (faster.toBeats (6.0)));
        }

        {
            // A take into a slot loops in whole bars
            c.check ("slot loop: rounded to the nearest whole bar, a bar at least, in any time signature",
                     Launcher::slotLoopBeats (5.9, 4.0) == 4.0 && Launcher::slotLoopBeats (6.1, 4.0) == 8.0
                       && Launcher::slotLoopBeats (0.3, 4.0) == 4.0 && Launcher::slotLoopBeats (7.0, 3.0) == 6.0
                       && Launcher::slotLoopBeats (2.0, 0.0) == 2.0);
        }

        {
            // Quantised as it's put in: 120 bpm, so a 16th is 0.125 s; the clip starts at 1 s
            const TempoMap tempo;
            auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9; };
            const uint8_t cc[] = { 0xb0, 1, 64 };
            std::vector<MidiMessage> played { message (0.0625, 0x90, 60), message (0.30, 0x80, 60),
                                              message (0.20, 0x90, 62), message (0.21, 0x80, 62),
                                              MidiMessage (0.33, cc, 3), message (0.05, 0x80, 64) };
            RecordQuantise q;
            q.fraction = 0.25;

            auto all = played;
            quantiseRecorded (all, tempo, 1.0, q);
            auto timeOf = [&all] (uint8_t status, uint8_t note)
            {
                for (auto& m : all)
                    if (m.bytes[0] == status && m.bytes[1] == note)
                        return m.time;

                return -1.0;
            };
            c.check ("record quantise: each note starts on the nearest 16th, a tie going later, and ends rounded up to one",
                     near (timeOf (0x90, 60), 0.125) && near (timeOf (0x80, 60), 0.375) && near (timeOf (0x90, 62), 0.25),
                     std::to_string (timeOf (0x90, 60)) + " " + std::to_string (timeOf (0x80, 60)) + " " + std::to_string (timeOf (0x90, 62)));
            c.check ("record quantise: a note whose end would land on its start ends a 16th later, not lost",
                     near (timeOf (0x80, 62), 0.375), std::to_string (timeOf (0x80, 62)));
            c.check ("record quantise: other messages stay put, an end with no start is rounded up, and they're in time order",
                     near (timeOf (0xb0, 1), 0.33) && near (timeOf (0x80, 64), 0.125)
                       && std::is_sorted (all.begin(), all.end(), [] (auto& a, auto& b) { return a.time < b.time; }));

            all = played;
            q.noteEnds = false;
            q.proportion = 0.5f;
            quantiseRecorded (all, tempo, 1.0, q);
            c.check ("record quantise: halfway there, keeping the length played",
                     near (timeOf (0x90, 60), 0.09375) && near (timeOf (0x80, 60), 0.33125) && near (timeOf (0x80, 64), 0.05),
                     std::to_string (timeOf (0x90, 60)) + " " + std::to_string (timeOf (0x80, 60)));

            all = played;
            quantiseRecorded (all, tempo, 1.0, RecordQuantise {});
            c.check ("record quantise: none leaves it as played", all == played);
        }
    }

    void volumeAndPanChecks (Checks& c)
    {
        using namespace Fader;
        const auto zero = positionFromDecibels (0.0f);
        c.check ("fader: 0 dB sits where it always has, and positions, decibels and gains agree",
                 std::abs (zero - 0.7408182f) < 1.0e-6f && positionFromDecibels (-100.0f) == 0.0f && decibelsFromPosition (0.0f) == -100.0f
                   && std::abs (decibelsFromPosition (zero)) < 1.0e-5f && std::abs (gainFromPosition (zero) - 1.0f) < 1.0e-5f
                   && std::abs (gainFromPosition (1.0f) - 1.9952623f) < 1.0e-5f && gainFromPosition (0.0f) == 0.0f);

        float l, r, l3, r3;
        gainsFromPositionAndPan (zero, -1.0f, PanLaw::linear, l, r);
        gainsFromPositionAndPan (zero, 0.0f, PanLaw::centre3dB, l3, r3);
        c.check ("pan: linear puts all of it on one side at twice the gain; equal power is 3 dB down in the middle",
                 std::abs (l - 2.0f) < 1.0e-5f && std::abs (r) < 1.0e-6f && std::abs (l3 - 0.7071068f) < 1.0e-5f && std::abs (r3 - l3) < 1.0e-6f);

        SmoothedGain g;
        g.reset (1000.0, 0.015);    // 15 steps
        g.setTarget (1.0f);
        float ramp[20];
        std::fill (std::begin (ramp), std::end (ramp), 1.0f);
        g.apply (ramp, 20);
        c.check ("smoothed gain: glides to a new value in a straight line over its ramp, then holds",
                 std::abs (ramp[0] - 1.0f / 15.0f) < 1.0e-6f && std::abs (ramp[6] - 7.0f / 15.0f) < 1.0e-5f && ramp[14] == 1.0f && ramp[19] == 1.0f && ! g.isMoving());

        VolumeAndPan vp;
        vp.prepare ({ 1000.0, 64, 0.0 });
        float left[4] = { 1, 1, 1, 1 }, right[4] = { 1, 1, 1, 1 }, third[4] = { 1, 1, 1, 1 };
        float* chans[] = { left, right, third };
        ProcessContext ctx;
        ctx.audio = { chans, 3, 4 };
        ctx.numSamples = 4;
        vp.invertPolarity = true;
        vp.process (ctx);
        c.check ("volume and pan: inverting the polarity glides every channel from the gain to its inverse, channels past the second alongside",
                 vp.parameters().size() == 2 && vp.parameters()[0]->getId() == "volume" && left[0] < 1.0f && left[0] > 0.0f
                   && std::abs (left[0] - right[0]) < 1.0e-6f && std::abs (third[3] - left[3]) < 1.0e-6f);
    }

    void launcherChecks (Checks& c)
    {
        using namespace Launcher;

        auto block = [] (double from, double length) { return Block { { from, from + length }, { from, from + length } }; };

        {
            // Launched for a beat partway through a block: it plays from there
            LaunchHandle h;
            h.play (2.05);
            auto s = h.advance (block (2.0, 0.1));
            c.check ("launcher: a launch partway through a block splits it there",
                     s.isSplit && ! s.playing1 && s.playing2 && std::abs (s.range2.start - 2.05) < 1.0e-12
                        && h.getPlayingStatus() == LaunchHandle::PlayState::playing);

            h.stop (std::nullopt);
            s = h.advance (block (2.1, 0.1));
            c.check ("launcher: stopped now, it stops this block, and remembers what it played",
                     ! s.playing1 && h.getPlayingStatus() == LaunchHandle::PlayState::stopped
                        && h.getLastPlayedRange() && std::abs (h.getLastPlayedRange()->start - 2.05) < 1.0e-12);

            h.play (5.0);
            h.stop (std::nullopt);
            c.check ("launcher: stopping one still waiting calls off the launch", ! h.getQueuedStatus());
        }

        {
            // Launched in time with another, already playing: it carries on from where that one started
            LaunchHandle a, b;
            a.play (std::nullopt);
            a.advance (block (0.0, 1.0));
            a.advance (block (1.0, 1.0));
            b.playSynced (a, std::nullopt);
            b.playSynced (a, 2.0);
            auto s = b.advance (block (2.0, 0.5));
            c.check ("launcher: launched in time with another, it plays from where that one started, the whole block",
                     s.playing1 && s.playStart1 && std::abs (*s.playStart1) < 1.0e-12
                        && b.getPlayedRange() && std::abs (b.getPlayedRange()->length() - 2.5) < 1.0e-12,
                     s.playStart1 ? std::to_string (*s.playStart1) : std::string ("no start"));
        }

        {
            // When a launch lands: the next bar, or round the loop's start if that's past its end
            auto nextBar = [] (double b) { return std::ceil (b / 4.0 - 1.0e-10) * 4.0; };
            c.check ("launcher: a launch waits for the next bar", std::abs (launchOffset (nextBar, 5.0, std::nullopt) - 3.0) < 1.0e-12);
            c.check ("launcher: past the loop's end, it lands at the loop's first bar",
                     std::abs (launchOffset (nextBar, 9.0, Beats { 4.0, 10.0 }) - 1.0) < 1.0e-12,
                     std::to_string (launchOffset (nextBar, 9.0, Beats { 4.0, 10.0 })));
            c.check ("launcher: never before the song starts", std::abs (launchOffset (nextBar, -3.0, std::nullopt) - 3.0) < 1.0e-12);
        }

        auto near = [] (Beats a, double start, double end) { return std::abs (a.start - start) < 1.0e-9 && std::abs (a.end - end) < 1.0e-9; };

        {
            // Each time it plays is kept as it ends: stopped partway through a block, launched
            // again as it plays, and started again as it loops
            LaunchHandle h;
            h.play (1.0);
            h.advance (block (0.75, 0.5));
            h.stop (1.5);
            h.advance (block (1.25, 0.5));
            h.play (std::nullopt);
            h.advance (block (1.75, 0.5));
            h.play (2.5);
            h.advance (block (2.25, 0.5));
            h.setLooping (1.0);
            h.advance (block (2.75, 0.5));
            h.advance (block (3.25, 0.5));

            const auto runs = h.getRuns();
            const bool ok = runs.numFinished == 3 && runs.totalFinished == 3
                              && runs.finished[0].number == 1 && near (runs.finished[0].played, 1.0, 1.5)
                              && runs.finished[1].number == 2 && near (runs.finished[1].played, 1.75, 2.5)
                              && runs.finished[2].number == 3 && near (runs.finished[2].played, 2.5, 3.5)
                              && runs.playing && runs.playing->number == 4 && near (runs.playing->played, 3.5, 3.75);
            std::string got;

            for (int i = 0; i < runs.numFinished; ++i)
                got += std::to_string (runs.finished[(size_t) i].number) + ": " + std::to_string (runs.finished[(size_t) i].played.start)
                         + "-" + std::to_string (runs.finished[(size_t) i].played.end) + "  ";

            c.check ("launcher: each time a clip plays is kept as it ends, stopped, launched again or started again as it loops", ok, got);
        }

        {
            // Recording: runs while it records become takes, however many come between looks;
            // what finished before is left out, and what's playing when it stops ends there
            LaunchHandle a, b;
            SessionRecording rec;
            a.play (std::nullopt);
            a.advance (block (0.0, 1.0));
            a.stop (std::nullopt);
            a.advance (block (1.0, 1.0));
            b.play (std::nullopt);
            b.advance (block (1.0, 1.0));
            rec.look (1, a.getRuns());
            rec.look (2, b.getRuns());
            rec.doneLooking();

            rec.start (1.5);

            for (double at = 2.0; at < 3.0; at += 0.25)
            {
                a.play (std::nullopt);
                a.advance (block (at, 0.125));
                a.stop (std::nullopt);
                a.advance (block (at + 0.125, 0.125));
                b.advance (block (at, 0.25));
            }

            rec.look (1, a.getRuns());
            rec.look (2, b.getRuns());
            rec.doneLooking();
            const auto during = rec.takeFinished();

            b.advance (block (3.0, 0.5));
            rec.look (1, a.getRuns());
            rec.look (2, b.getRuns());
            rec.doneLooking();
            rec.stop();
            const auto after = rec.takeFinished();

            c.check ("session recording: four quick launches between two looks are four takes, none from before it records",
                     during.size() == 4 && during[0].clip == 1 && near (during[0].played, 2.0, 2.125) && near (during[3].played, 2.75, 2.875),
                     std::to_string (during.size()) + " takes");
            c.check ("session recording: a clip playing since before it records ends where it got to when it stops (cut later, by whoever writes it)",
                     after.size() == 1 && after[0].clip == 2 && near (after[0].played, 1.0, 3.5),
                     std::to_string (after.size()) + " takes");

            // A clip gone while it plays keeps what it played; once it's stopped, nothing more
            rec.start (4.0);
            b.advance (block (3.5, 1.0));
            rec.look (1, a.getRuns());
            rec.look (2, b.getRuns());
            rec.doneLooking();
            rec.look (1, a.getRuns());
            rec.doneLooking();
            const auto gone = rec.takeFinished();
            rec.stop();
            c.check ("session recording: a clip gone while it plays keeps what it played",
                     gone.size() == 1 && gone[0].clip == 2 && near (gone[0].played, 1.0, 4.5) && rec.takeFinished().empty(),
                     std::to_string (gone.size()) + " takes");
        }
    }

    void takeLayoutChecks (Checks& c)
    {
        using namespace TakeLayout;
        using Outcome = AudioLayout::Outcome;

        auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9; };
        auto rangeIs = [&] (Range r, double start, double end) { return near (r.start, start) && near (r.end, end); };
        auto show = [] (Range r) { return std::to_string (r.start) + " to " + std::to_string (r.end); };

        auto audio = [] (double punchIn, double stoppedAt, double fileSeconds)
        {
            AudioFacts f;
            f.sampleRate = 48000.0;
            f.punchIn = punchIn;
            f.stoppedAt = stoppedAt;
            f.fileSamples = static_cast<int64_t> (fileSeconds * 48000.0);
            return f;
        };

        {
            auto l = layOutAudio (audio (2.0, 5.0, 3.0));
            c.check ("take layout: a take goes where it was recorded, from the start of its file",
                     l.outcome == Outcome::clip && rangeIs (l.clip, 2.0, 5.0) && near (l.offset, 0.0) && ! l.clear && l.passes.empty(),
                     show (l.clip));

            l = layOutAudio (audio (2.0, 5.0, 1.0));
            c.check ("take layout: no longer than its file", l.outcome == Outcome::clip && rangeIs (l.clip, 2.0, 3.0), show (l.clip));

            c.check ("take layout: an empty file makes nothing", layOutAudio (audio (2.0, 5.0, 0.0)).outcome == Outcome::nothing);
            c.check ("take layout: a take too short to keep says so", layOutAudio (audio (2.0, 2.005, 1.0)).outcome == Outcome::tooShort);

            auto f = audio (2.0, 2.005, 1.0);
            f.hitThreshold = false;
            c.check ("take layout: and says if it never reached the trigger level", layOutAudio (f).outcome == Outcome::neverHitThreshold);

            f = audio (3.0, 2.9, 1.0);
            f.punching = true;
            f.loop = { 3.0, 4.0 };
            c.check ("take layout: or never got as far as the punch-in", layOutAudio (f).outcome == Outcome::neverReachedPunchIn);
        }

        {
            // Between punch markers, recorded from before them: only what's between them is heard
            auto f = audio (1.0, 5.0, 4.0);
            f.punching = true;
            f.loop = { 2.0, 3.5 };
            auto l = layOutAudio (f);
            c.check ("take layout: between punch markers, only what's between them, the audio staying where it was played",
                     l.outcome == Outcome::clip && rangeIs (l.clip, 2.0, 3.5) && near (l.offset, 1.0) && ! l.clear,
                     show (l.clip) + " from " + std::to_string (l.offset));

            f.replacing = true;
            l = layOutAudio (f);
            c.check ("take layout: replacing, what's between the markers is cleared first",
                     l.clear && rangeIs (*l.clear, 2.0, 3.5) && rangeIs (l.clip, 2.0, 3.5) && near (l.offset, 1.0),
                     l.clear ? show (*l.clear) : std::string ("nothing cleared"));

            f = audio (2.0, 5.0, 3.0);
            f.replacing = true;
            l = layOutAudio (f);
            c.check ("take layout: replacing, without markers, where it was recorded is cleared",
                     l.clear && rangeIs (*l.clear, 2.0, 5.0) && rangeIs (l.clip, 2.0, 5.0));
        }

        {
            // Round a loop: the clip is the loop, and the file's cut into a take for each pass
            auto f = audio (1.0, 6.0, 5.0);
            f.looping = true;
            f.loop = { 1.0, 2.5 };
            auto l = layOutAudio (f);
            const std::vector<Samples> passes { { 0, 72000 }, { 72000, 144000 }, { 144000, 216000 }, { 216000, 240000 } };
            c.check ("take layout: round a loop, the clip is the loop, with a take for each pass",
                     l.outcome == Outcome::clip && rangeIs (l.clip, 1.0, 2.5) && l.passes == passes,
                     show (l.clip) + ", " + std::to_string (l.passes.size()) + " passes");

            f.fileSamples = static_cast<int64_t> (4.55 * 48000.0);
            c.check ("take layout: a last pass under a tenth of a second isn't a take", layOutAudio (f).passes.size() == 3);

            f.fileSamples = 48000;
            l = layOutAudio (f);
            c.check ("take layout: stopped in the first pass, the file's kept whole",
                     l.passes.size() == 1 && l.passes[0] == Samples { 0, 48000 });
        }

        {
            // Cutting the file: each pass written from it, in order, a pass with no file skipped
            struct Counting final : TakeLayout::AudioReader
            {
                int getNumChannels() const override     { return 2; }
                int64_t getLength() const override      { return 200000; }

                bool read (float* const* channels, int numChannels, int64_t start, int numSamples) override
                {
                    for (int ch = 0; ch < numChannels; ++ch)
                        for (int i = 0; i < numSamples; ++i)
                            channels[ch][i] = static_cast<float> (start + i) * (ch == 0 ? 1.0f : -1.0f);

                    return true;
                }
            };

            struct Kept final : RecordingFile
            {
                explicit Kept (std::vector<float>& s) : samples (s) {}

                bool write (const float* const* channels, int, int numSamples) override
                {
                    for (int i = 0; i < numSamples; ++i)
                        samples.push_back (channels[0][i] == -channels[1][i] ? channels[0][i] : -1.0f);

                    return true;
                }

                std::vector<float>& samples;
            };

            Counting reader;
            std::vector<std::vector<float>> written (3);
            std::vector<size_t> asked;
            const bool ok = writePasses (reader, { { 0, 70000 }, { 70000, 140000 }, { 140000, 150000 } }, [&] (size_t pass)
                                         -> std::unique_ptr<RecordingFile>
            {
                asked.push_back (pass);
                return pass == 1 ? nullptr : std::make_unique<Kept> (written[pass]);
            });

            auto runs = [] (const std::vector<float>& v, float from, size_t n)
            {
                if (v.size() != n)
                    return false;

                for (size_t i = 0; i < n; ++i)
                    if (v[i] != from + static_cast<float> (i))
                        return false;

                return true;
            };

            c.check ("take layout: each pass written to its own file, from where it is in the recording",
                     ok && asked == std::vector<size_t> { 0, 1, 2 } && runs (written[0], 0.0f, 70000)
                        && written[1].empty() && runs (written[2], 140000.0f, 10000),
                     std::to_string (written[0].size()) + ", " + std::to_string (written[2].size()));
        }

        // MIDI
        auto msg = [] (double time, uint8_t status, uint8_t data1, uint8_t data2)
        {
            const uint8_t bytes[] = { status, data1, data2 };
            return MidiMessage (time, bytes, 3);
        };

        auto on = [&] (double t, uint8_t note) { return msg (t, 0x90, note, 100); };
        auto off = [&] (double t, uint8_t note) { return msg (t, 0x80, note, 64); };
        auto cc = [&] (double t) { return msg (t, 0xb0, 1, 50); };

        auto describe = [] (const std::vector<MidiMessage>& messages)
        {
            std::ostringstream s;
            s << std::fixed << std::setprecision (3);

            for (auto& m : messages)
            {
                const auto kind = m.bytes[0] & 0xf0;
                const bool isOff = kind == 0x80 || (kind == 0x90 && m.bytes[2] == 0);
                s << (kind == 0xb0 ? "cc" : (isOff ? "off" : "on")) << (kind == 0xb0 ? "" : std::to_string (m.bytes[1])) << "@" << m.time << " ";
            }

            return s.str();
        };

        {
            MidiFacts f;
            f.start = 1.0;
            f.stoppedAt = 3.0;
            auto clips = layOutMidi ({ on (0.5, 60), cc (0.7), on (1.2, 62), off (1.4, 62), off (1.5, 60), cc (2.0), on (2.8, 64),
                                       on (3.2, 65), off (3.3, 65), on (4.0, 67), off (4.1, 67) }, f);
            const std::string expected = "on60@0.000 on62@0.200 off62@0.400 off60@0.500 cc@1.000 on64@1.800 off64@2.000 on65@2.200 off65@2.300 ";
            c.check ("take layout: MIDI keeps what was played from the start; held notes begin with it, and notes still held stop at the end",
                     clips.size() == 1 && rangeIs (clips[0].position, 1.0, 3.0) && clips[0].how == MidiClip::How::newClip
                        && describe (clips[0].messages) == expected,
                     clips.empty() ? std::string ("no clips") : describe (clips[0].messages));

            clips = layOutMidi ({ on (1.2, 60), on (1.5, 60), off (1.7, 60) }, f);
            c.check ("take layout: a note played again before it's let go is let go first",
                     clips.size() == 1 && describe (clips[0].messages) == "on60@0.200 off60@0.500 on60@0.500 off60@0.700 ",
                     clips.empty() ? std::string ("no clips") : describe (clips[0].messages));
        }

        {
            MidiFacts f;
            f.start = 1.5;
            f.stoppedAt = 4.0;
            f.punching = true;
            f.loop = { 2.0, 3.0 };
            auto clips = layOutMidi ({ on (1.8, 60), off (2.2, 60), on (2.9, 62), off (3.4, 62), on (3.2, 64), off (3.25, 64) }, f);
            c.check ("take layout: MIDI between punch markers keeps only what's between them",
                     clips.size() == 1 && rangeIs (clips[0].position, 2.0, 3.0)
                        && describe (clips[0].messages) == "on60@0.000 off60@0.200 on62@0.900 off62@1.000 ",
                     clips.empty() ? std::string ("no clips") : describe (clips[0].messages));

            f.start = 1.0;
            f.stoppedAt = 1.8;
            c.check ("take layout: and nothing if it stopped before the punch-in", layOutMidi ({ on (1.2, 60), off (1.3, 60) }, f).empty());
        }

        {
            MidiFacts f;
            f.start = 1.0;
            f.stoppedAt = 3.5;
            f.looping = true;
            f.loop = { 1.0, 2.0 };
            f.keep = MidiKeep::takes;
            const std::vector<MidiMessage> played { on (1.2, 60), off (1.4, 60), on (1.9, 62), cc (2.05), off (2.3, 62),
                                                    on (2.5, 64), off (2.6, 64), on (3.1, 65), off (3.2, 65) };
            auto clips = layOutMidi (played, f);
            const std::vector<std::string> passes { "on60@0.200 off60@0.400 on62@0.900 off62@1.000 ",
                                                    "on62@0.000 cc@0.050 off62@0.300 on64@0.500 off64@0.600 ",
                                                    "on65@0.100 off65@0.200 " };

            bool asTakes = clips.size() == 3;

            for (size_t i = 0; asTakes && i < 3; ++i)
                asTakes = describe (clips[i].messages) == passes[i] && rangeIs (clips[i].position, 1.0, 2.0)
                           && clips[i].how == (i == 0 ? MidiClip::How::newClip : MidiClip::How::takeOfLast);

            c.check ("take layout: MIDI round a loop, a take for each pass, notes held across a pass split between them",
                     asTakes, std::to_string (clips.size()) + " clips" + (clips.size() > 1 ? ": " + describe (clips[1].messages) : std::string()));

            f.keep = MidiKeep::merge;
            clips = layOutMidi (played, f);
            c.check ("take layout: merged, each pass is merged in",
                     clips.size() == 3 && clips[0].how == MidiClip::How::merged && clips[2].how == MidiClip::How::merged
                        && describe (clips[1].messages) == passes[1]);

            f.keep = MidiKeep::replace;
            clips = layOutMidi (played, f);
            c.check ("take layout: replacing, the last pass played is kept",
                     clips.size() == 1 && clips[0].how == MidiClip::How::newClip && describe (clips[0].messages) == passes[2]);
        }
    }

    void sessionChecks (Checks& c)
    {
        using namespace Session;

        // A clip's notes: each (note, start beat, length), on channel 1
        auto clipOf = [] (std::vector<std::tuple<int, double, double>> notes)
        {
            LoopingMidi::Clip clip;

            for (auto [note, start, length] : notes)
            {
                const uint8_t on[] = { 0x90, (uint8_t) note, 100 }, off[] = { 0x80, (uint8_t) note, 0 };
                clip.sequence.add (on, 3, start);
                clip.sequence.add (off, 3, start + length);
            }

            return clip;
        };

        auto kept = []
        {
            auto k = std::make_shared<LoopingMidi::Kept>();
            return k;
        };

        // Played from `from` to `to` beats in parts a quarter of a beat long, at 120 BPM: each
        // note-on and note-off, at its beat
        struct Played { bool on; int note; double beat; };

        auto play = [] (LoopingMidi& m, double from, double to)
        {
            std::vector<Played> got;
            MidiBuffer out;

            for (double b = from; b < to - 1.0e-9; b += 0.25)
            {
                out.clear();
                LoopingMidi::Section s { 6000, { b, b + 0.25 }, b * 0.5, (b + 0.25) * 0.5, true, b > from };
                m.process (out, s);

                for (auto msg : out)
                    if (msg.isNoteOn() || msg.isNoteOff())
                        got.push_back ({ msg.isNoteOn(), msg.byte (1), b + msg.time / 0.5 * 1.0 });
            }

            return got;
        };

        auto ons = [] (const std::vector<Played>& got, int note)
        {
            std::vector<double> beats;

            for (auto& p : got)
                if (p.on && p.note == note)
                    beats.push_back (p.beat);

            return beats;
        };

        auto near = [] (const std::vector<double>& got, std::vector<double> want)
        {
            if (got.size() != want.size())
                return false;

            for (size_t i = 0; i < got.size(); ++i)
                if (std::abs (got[i] - want[i]) > 1.0e-6)
                    return false;

            return true;
        };

        auto list = [] (const std::vector<double>& beats)
        {
            std::string s;

            for (auto b : beats)
                s += (s.empty() ? "" : " ") + std::to_string (b);

            return s;
        };

        {
            // Round a loop two beats long: each pass plays again, a note over its end cut short
            auto clip = clipOf ({ { 60, 0.0, 0.5 }, { 64, 1.0, 1.5 } });
            clip.loop = { 0.0, 2.0 };
            LoopingMidi m (std::move (clip), kept());
            const auto got = play (m, 0.0, 4.0);
            std::vector<double> offs64;

            for (auto& p : got)
                if (! p.on && p.note == 64)
                    offs64.push_back (p.beat);

            c.check ("session: a looping clip plays each pass round its loop", near (ons (got, 60), { 0.0, 2.0 }) && near (ons (got, 64), { 1.0, 3.0 }),
                     list (ons (got, 60)) + " / " + list (ons (got, 64)));
            c.check ("session: a note over the loop's end stops there", ! offs64.empty() && offs64[0] <= 2.0 + 1.0e-6 && offs64[0] > 1.9,
                     list (offs64));
        }

        {
            // Launched at a beat and a quarter: it plays from there
            LoopingMidi m (clipOf ({ { 62, 0.0, 0.5 }, { 65, 1.0, 0.5 } }), kept());
            m.setDynamicOffset (1.25);
            const auto got = play (m, 0.0, 3.0);
            c.check ("session: launched later, its notes are later by as much", near (ons (got, 62), { 1.25 }) && near (ons (got, 65), { 2.25 }),
                     list (ons (got, 62)) + " / " + list (ons (got, 65)));
        }

        {
            // Quantised to half beats: a note at 0.3 plays at 0.5
            auto clip = clipOf ({ { 67, 0.3, 0.2 } });
            clip.quantise = { true, 0.5, 1.0f };
            LoopingMidi m (std::move (clip), kept());
            const auto got = play (m, 0.0, 2.0);
            c.check ("session: quantised, a note moves to the grid", near (ons (got, 67), { 0.5 }), list (ons (got, 67)));
        }

        {
            // Swung eighths: the off-beat plays a third of an eighth late; quantised first, so a
            // note at 0.45 lands on 0.5 and is swung from there
            auto clip = clipOf ({ { 60, 0.0, 0.2 }, { 62, 0.45, 0.2 }, { 64, 1.0, 0.2 } });
            clip.quantise = { true, 0.5, 1.0f };
            clip.groove = { 2, { 0.0, 0.66 } };
            LoopingMidi m (std::move (clip), kept());
            const auto got = play (m, 0.0, 2.0);
            c.check ("session: with a groove, notes take its feel after they're quantised",
                     near (ons (got, 60), { 0.0 }) && near (ons (got, 62), { 0.665 }) && near (ons (got, 64), { 1.0 }),
                     list (ons (got, 60)) + " / " + list (ons (got, 62)) + " / " + list (ons (got, 64)));
            c.check ("session: a groove of nothing changes nothing", ! Groove { 2, { 0.0, 0.0 } }.isActive() && ! Groove {}.isActive());
        }

        {
            // MPE, quantised: a note's expression moves with it (its starting bend still before
            // its note-on, its pressure as far after it as it was)
            LoopingMidi::Clip clip;
            clip.mpe = true;
            const uint8_t wheel[] = { 0xe1, 0, 70 }, on[] = { 0x91, 60, 100 }, pressure[] = { 0xd1, 90 }, off[] = { 0x81, 60, 0 };
            clip.sequence.add (wheel, 3, 0.3);
            clip.sequence.add (on, 3, 0.3);
            clip.sequence.add (pressure, 2, 0.4);
            clip.sequence.add (off, 3, 0.5);
            clip.quantise = { true, 0.5, 1.0f };
            LoopingMidi m (std::move (clip), kept());

            std::vector<std::pair<int, double>> got;
            MidiBuffer out;

            for (double b = 0.0; b < 2.0 - 1.0e-9; b += 0.25)
            {
                out.clear();
                m.process (out, { 6000, { b, b + 0.25 }, b * 0.5, (b + 0.25) * 0.5, true, b > 0.0 });

                for (auto msg : out)
                    got.push_back ({ msg.byte (0), b + msg.time / 0.5 });
            }

            auto when = [&got] (int status) { for (auto& [s, t] : got) if (s == status) return t; return -1.0; };
            const auto wheelAt = when (0xe1), onAt = when (0x91), pressureAt = when (0xd1);
            bool wheelFirst = false;

            for (auto& [st, t] : got)
                if (st == 0xe1 || st == 0x91) { wheelFirst = st == 0xe1; break; }

            c.check ("session: an MPE note quantised takes its expression with it",
                     std::abs (wheelAt - 0.5) < 1.0e-6 && std::abs (onAt - 0.5) < 1.0e-6 && std::abs (pressureAt - 0.6) < 1.0e-6 && wheelFirst,
                     std::to_string (wheelAt) + " " + std::to_string (onAt) + " " + std::to_string (pressureAt));
        }

        {
            // Played from partway through MPE notes: each held one starts as it did, then
            // finds where its expression is; on every member channel, 16 included
            std::vector<std::tuple<std::vector<uint8_t>, double>> events {
                { { 0xb1, 74, 10 }, 0.0 }, { { 0xd1, 5 }, 0.0 }, { { 0xe1, 100, 0 }, 0.0 }, { { 0x91, 60, 90 }, 0.0 },
                { { 0x92, 62, 90 }, 0.0 }, { { 0x9f, 70, 80 }, 0.5 }, { { 0xd1, 50 }, 1.0 }, { { 0x82, 62, 0 }, 1.0 },
                { { 0xe1, 40, 70 }, 2.0 }, { { 0x81, 60, 0 }, 5.0 }, { { 0x8f, 70, 0 }, 9.0 } };

            std::vector<mpe::Message> scene;
            mpe::sceneAt (events.size(),
                          [&] (size_t i)
                          {
                              auto& [bytes, t] = events[i];
                              return std::tuple<const uint8_t*, uint32_t, double> { bytes.data(), (uint32_t) bytes.size(), t };
                          },
                          3.0, scene);

            std::vector<std::vector<uint8_t>> want { { 0xb1, 74, 10 }, { 0xd1, 5 }, { 0xe1, 100, 0 }, { 0x91, 60, 90 }, { 0xd1, 50 }, { 0xe1, 40, 70 },
                                                     { 0xbf, 74, 64 }, { 0xdf, 0 }, { 0xef, 0, 64 }, { 0x9f, 70, 80 } };
            bool same = scene.size() == want.size();

            for (size_t i = 0; same && i < want.size(); ++i)
                same = scene[i].size == want[i].size() && std::equal (want[i].begin(), want[i].end(), scene[i].bytes.begin());

            c.check ("session: played from partway through MPE notes, each held one starts as it did, then finds its expression",
                     same, std::to_string (scene.size()) + " messages");
        }

        {
            // Muted: nothing plays, and what was held stops
            auto clip = clipOf ({ { 60, 0.0, 3.0 } });
            bool mute = false;
            clip.level = [&mute] { return LoopingMidi::Level { 1.0f, mute }; };
            LoopingMidi m (std::move (clip), kept());
            auto before = play (m, 0.0, 1.0);
            mute = true;
            MidiBuffer out;
            m.process (out, { 6000, { 1.0, 1.25 }, 0.5, 0.625, true, true });
            bool offed = false;

            for (auto msg : out)
                offed = offed || (msg.isNoteOff() && msg.byte (1) == 60);

            c.check ("session: muted, the notes it held stop", near (ons (before, 60), { 0.0 }) && offed);
        }

        {
            // A slot launched partway through a block, set to stop after two beats, with its follow
            // action told where
            auto handle = std::make_shared<Launcher::LaunchHandle>();
            std::optional<double> followed;
            Slot slot (handle, 2.0, [&followed] (double at) { followed = at; },
                       std::make_unique<LoopingMidi> (clipOf ({ { 72, 0.0, 0.25 }, { 74, 1.0, 0.25 } }), kept()), nullptr,
                       std::make_shared<Slot::Kept>());
            TempoMap tempo;
            handle->play (1.3);
            MidiBuffer out;
            std::vector<double> on72, on74;

            for (double b = 0.0; b < 5.0 - 1.0e-9; b += 0.5)
            {
                out.clear();
                Slot::Block block;
                block.midi = &out;
                block.numSamples = 12000;
                block.startSample = (int64_t) (b * 24000.0);
                block.playing = true;
                block.beats = { { b, b + 0.5 }, { b, b + 0.5 } };
                block.tempo = &tempo;
                slot.process (block);

                for (auto msg : out)
                    if (msg.isNoteOn())
                        (msg.byte (1) == 72 ? on72 : on74).push_back (b + msg.time / 0.5);
            }

            c.check ("session: a slot plays from where it's launched, partway through a block", near (on72, { 1.3 }) && near (on74, { 2.3 }),
                     list (on72) + " / " + list (on74));
            c.check ("session: set to stop after two beats, it does, telling its follow action when",
                     followed && std::abs (*followed - 3.3) < 1.0e-9 && handle->getPlayingStatus() == Launcher::LaunchHandle::PlayState::stopped,
                     followed ? std::to_string (*followed) : std::string ("not told"));
        }
    }

    void beatAudioChecks (Checks& c)
    {
        // A file with a short burst of tone on each of its beats, at 120 BPM
        struct Clicks final : AudioReader
        {
            explicit Clicks (int ch) : numChannels (ch) {}

            int getNumChannels() const override         { return numChannels; }
            double getSampleRate() const override       { return 48000.0; }
            int64_t getLengthInSamples() const override { return 48000 * 8; }

            bool read (const int*, float* const* dest, int num, int64_t start, int numSamples) override
            {
                for (int ch = 0; ch < num; ++ch)
                    for (int i = 0; i < numSamples; ++i)
                    {
                        const auto at = start + i;
                        const auto inBeat = at % 24000;
                        dest[ch][i] = at < 0 || at >= getLengthInSamples() || inBeat >= 480
                                        ? 0.0f : 0.8f * (float) std::sin (2.0 * 3.14159265358979 * 1000.0 * (double) inBeat / 48000.0);
                    }

                return true;
            }

            int numChannels;
        };

        auto clipOf = [] (int channels)
        {
            BeatAudio::Clip clip;
            clip.reader = std::make_shared<Clicks> (channels);
            clip.channels = channels == 2 ? std::vector<int> { 0, 1 } : std::vector<int> { 0 };
            clip.fileTempo = TempoMap ({ TempoChange { 0.0, 120.0, 1.0f } }, { TimeSigChange {} });
            return clip;
        };

        // Played for so long on a song at a tempo, in blocks of 512
        auto play = [] (BeatAudio& a, double bpm, double seconds)
        {
            const TempoMap song ({ TempoChange { 0.0, bpm, 0.0f } }, { TimeSigChange {} });
            const auto total = (int) (seconds * 48000.0);
            std::vector<std::vector<float>> out ((size_t) a.getNumChannels(), std::vector<float> ((size_t) total));
            std::vector<float*> pointers (out.size());
            a.prepare (48000.0, 512);

            for (int from = 0; from < total; from += 512)
            {
                const auto n = std::min (512, total - from);

                for (size_t ch = 0; ch < out.size(); ++ch)
                    pointers[ch] = out[ch].data() + from;

                BeatAudio::Section s;
                s.channels = pointers.data();
                s.numSamples = n;
                s.startSeconds = from / 48000.0;
                s.endSeconds = (from + n) / 48000.0;
                s.beats = { song.toBeats (s.startSeconds), song.toBeats (s.endSeconds) };
                s.contiguous = from > 0;
                s.firstOfLoop = from == 0;
                a.process (s);
            }

            return out;
        };

        // Where each burst comes out: the loudest sample near where each beat should land
        auto landsOn = [] (const std::vector<float>& out, int every, int count)
        {
            int worst = 0;

            for (int k = 0; k < count; ++k)
            {
                const auto from = std::max (0, k * every - 2400), to = std::min ((int) out.size(), k * every + 2400);
                int loudest = from;

                for (int i = from; i < to; ++i)
                    if (std::abs (out[(size_t) i]) > std::abs (out[(size_t) loudest]))
                        loudest = i;

                worst = std::max (worst, std::abs (loudest - (k * every + 240)));
            }

            return worst;
        };

        auto peak = [] (const std::vector<float>& v, size_t from = 0, size_t to = std::string::npos)
        {
            float p = 0.0f;

            for (size_t i = from; i < std::min (to, v.size()); ++i)
                p = std::max (p, std::abs (v[i]));

            return p;
        };

        {
            // Not following the tempo: launched a beat in at 90 BPM, it plays its file at its own
            // speed from there, sample for sample, whatever the song's tempo; at twice its speed
            // (resampled, its pitch going with it) its beats come twice as often
            auto fileAt = [] (int64_t at)
            {
                const auto inBeat = at % 24000;
                return at < 0 || at >= 48000 * 8 || inBeat >= 480 ? 0.0f : 0.8f * (float) std::sin (2.0 * 3.14159265358979 * 1000.0 * (double) inBeat / 48000.0);
            };

            auto ownSpeed = [&] (double speed)
            {
                auto clip = clipOf (1);
                clip.fileTempo = TempoMap ({ TempoChange { 0.0, 60.0, 1.0f } }, { TimeSigChange {} });
                clip.followsTempo = false;
                clip.songTempo = TempoMap ({ TempoChange { 0.0, 90.0, 0.0f } }, { TimeSigChange {} });
                clip.speed = speed;
                return clip;
            };

            BeatAudio a (ownSpeed (1.0), nullptr);
            a.setDynamicOffset (1.0);
            const auto out = play (a, 90.0, 3.0);
            float worst = 0.0f;

            for (int i = 0; i < 48000 * 2; ++i)
                worst = std::max (worst, std::abs (out[0][(size_t) (32000 + i)] - fileAt (i)));

            c.check ("beat audio: not following the tempo, it plays its file at its own speed from where it's launched",
                     worst < 1.0e-4f && peak (out[0], 0, 32000) == 0.0f && peak (out[0]) > 0.5f, std::to_string (worst));

            {
                // Played in uneven pieces, one a single sample just as it's launched (as a
                // Session splits a block where a clip starts): still sample for sample, no dip
                BeatAudio pieces (ownSpeed (1.0), nullptr);
                pieces.setDynamicOffset (1.0);
                pieces.prepare (48000.0, 512);
                const TempoMap song ({ TempoChange { 0.0, 90.0, 0.0f } }, { TimeSigChange {} });
                std::vector<float> got (48000 * 2, 0.0f);
                const int sizes[] = { 512, 300, 1, 7, 512, 129 };
                int from = 0;

                for (size_t n = 0; from < (int) got.size(); ++n)
                {
                    const auto size = from < 32000 ? std::min (32000 - from, 512) : std::min ((int) got.size() - from, sizes[n % 6]);
                    float* channels[] = { got.data() + from };
                    BeatAudio::Section sec;
                    sec.channels = channels;
                    sec.numSamples = size;
                    sec.startSeconds = from / 48000.0;
                    sec.endSeconds = (from + size) / 48000.0;
                    sec.beats = { song.toBeats (sec.startSeconds), song.toBeats (sec.endSeconds) };
                    sec.contiguous = from > 0;
                    sec.firstOfLoop = from == 0;
                    pieces.process (sec);
                    from += size;
                }

                float worstPieces = 0.0f;

                for (int i = 32000; i < (int) got.size(); ++i)
                    worstPieces = std::max (worstPieces, std::abs (got[(size_t) i] - fileAt (i - 32000)));

                c.check ("beat audio: not following the tempo, played in uneven pieces from its launch, still sample for sample",
                         worstPieces < 1.0e-4f, std::to_string (worstPieces));
            }

            BeatAudio twice (ownSpeed (2.0), nullptr);
            const auto faster = play (twice, 90.0, 2.0);
            const auto off = landsOn (faster[0], 12000, 6);   // each burst now half as long, so within it
            c.check ("beat audio: not following the tempo at twice its speed, its beats come twice as often",
                     off <= 240 && peak (faster[0]) > 0.5f, std::to_string (off) + " samples out");
        }

        {
            BeatAudio a (clipOf (1), nullptr);
            const auto out = play (a, 120.0, 2.0);
            const auto off = landsOn (out[0], 24000, 4);
            c.check ("beat audio: at the file's own tempo, its beats land on the song's", off < 480 && peak (out[0]) > 0.5f,
                     std::to_string (off) + " samples out");
        }

        {
            // How far behind the stretched sound comes out depends on how much it's stretched,
            // so it's how far apart its beats land that's checked
            BeatAudio a (clipOf (1), nullptr);
            const auto out = play (a, 60.0, 4.5);
            std::vector<int> loudest;

            for (int k = 1; k <= 3; ++k)
            {
                int at = k * 48000 - 12000;

                for (int i = at; i < k * 48000 + 12000; ++i)
                    if (std::abs (out[0][(size_t) i]) > std::abs (out[0][(size_t) at]))
                        at = i;

                loudest.push_back (at);
            }

            const auto gap1 = loudest[1] - loudest[0], gap2 = loudest[2] - loudest[1];
            c.check ("beat audio: the song at half the file's tempo, it's stretched to twice as long",
                     std::abs (gap1 - 48000) < 480 && std::abs (gap2 - 48000) < 480 && peak (out[0]) > 0.4f,
                     std::to_string (gap1) + ", " + std::to_string (gap2) + " samples apart");

            // And on the beat: each burst, stretched to twice as long, centred where its beat is
            // plus half its length (the stretcher fed as far ahead as it needs at this speed)
            int late = 0;

            for (int k = 0; k < 3; ++k)
                late = std::max (late, std::abs (loudest[(size_t) k] - ((k + 1) * 48000 + 480)));

            c.check ("beat audio: stretched, its beats still land on the song's", late < 240, std::to_string (late) + " samples out");
        }

        {
            auto clip = clipOf (1);
            clip.loop = { 0.0, 2.0 };
            BeatAudio a (std::move (clip), nullptr);
            const auto out = play (a, 120.0, 2.5);
            float apart = 0.0f;

            for (size_t i = 2048; i < 48000 + 24000 - 2048; ++i)
                apart = std::max (apart, std::abs (out[0][i + 48000] - out[0][i]));

            c.check ("beat audio: round a two-beat loop, each pass plays the same", apart < 1.0e-5f && peak (out[0]) > 0.5f,
                     std::to_string (apart));
        }

        {
            BeatAudio a (clipOf (1), nullptr);
            a.setDynamicOffset (1.5);
            const auto out = play (a, 120.0, 2.0);
            const auto before = peak (out[0], 0, 36000);
            int loudest = 36000;

            for (int i = 36000; i < 36000 + 2400; ++i)
                if (std::abs (out[0][(size_t) i]) > std::abs (out[0][(size_t) loudest]))
                    loudest = i;

            c.check ("beat audio: launched a beat and a half in, silent until then, and its first beat lands there",
                     before == 0.0f && std::abs (loudest - 36240) < 480, std::to_string (before) + ", " + std::to_string (loudest));
        }

        {
            // Warped: the file's first second slowed to fill a second and a half, its next sped
            // up to fill half a second, so its bursts (each half second) land at 0, 0.75, 1.5
            // and 1.75 seconds
            auto clip = clipOf (1);
            clip.warp = { { 0.0, 0.0 }, { 1.0, 1.5 }, { 2.0, 2.0 } };
            BeatAudio a (std::move (clip), nullptr);
            const auto out = play (a, 120.0, 2.5);
            const int expected[] = { 0, 36000, 72000, 84000 };
            int worst = 0;
            std::string where;

            for (auto e : expected)
            {
                const auto from = std::max (0, e - 2400), to = std::min ((int) out[0].size(), e + 2400);
                int loudest = from;

                for (int i = from; i < to; ++i)
                    if (std::abs (out[0][(size_t) i]) > std::abs (out[0][(size_t) loudest]))
                        loudest = i;

                worst = std::max (worst, std::abs (loudest - (e + 240)));
                where += std::to_string (loudest) + " ";
            }

            c.check ("beat audio: warped, each part of the file stretched to land where its markers put it",
                     worst < 600 && peak (out[0]) > 0.4f, where);

            // Markers that move nothing play just as no warp at all
            auto still = clipOf (1);
            still.warp = { { 0.0, 0.0 }, { 0.7, 0.7 }, { 2.0, 2.0 } };
            BeatAudio w (std::move (still), nullptr), plain (clipOf (1), nullptr);
            const auto a1 = play (w, 120.0, 2.0), a2 = play (plain, 120.0, 2.0);
            float apart = 0.0f;

            for (size_t i = 0; i < a1[0].size(); ++i)
                apart = std::max (apart, std::abs (a1[0][i] - a2[0][i]));

            c.check ("beat audio: warp markers that move nothing play as no warp", apart < 1.0e-4f, std::to_string (apart));
        }

        {
            auto quiet = clipOf (2);
            quiet.level = [] { return BeatAudio::Level { 0.5f, -1.0f }; };
            BeatAudio a (std::move (quiet), nullptr);
            BeatAudio full (clipOf (2), nullptr);
            const auto out = play (a, 120.0, 1.5), loud = play (full, 120.0, 1.5);

            // Its level's given to what's read, so it's heard once the stretcher has caught up
            // with what it was primed with (as clips always have been): from the second beat
            const auto ratio = peak (out[0], 24000) / peak (loud[0], 24000);
            c.check ("beat audio: at half its level panned hard left, the left as loud as at its full level in the middle, the right silent",
                     std::abs (ratio - 1.0f) < 0.01f && peak (out[1], 24000) == 0.0f,
                     std::to_string (ratio) + ", right " + std::to_string (peak (out[1], 24000)));
        }

        {
            // In the Arrangement, among a track's clips: from beat 2 to beat 6 of a song at 120 BPM
            // (1 to 3 seconds), rendered
            const TempoMap song ({ TempoChange { 0.0, 120.0, 0.0f } }, { TimeSigChange {} });
            auto clip = clipOf (1);
            clip.range = { 2.0, 6.0 };

            Clips::Audio inClips;
            inClips.startSeconds = 1.0;
            inClips.endSeconds = 3.0;
            inClips.channels = { 0 };
            inClips.inBeats = std::make_shared<BeatAudio> (std::move (clip), nullptr);

            Clips clips (song);
            clips.add (std::move (inClips));
            clips.prepare ({ 48000.0, 512 });

            const int total = 4 * 48000;
            std::vector<float> out ((size_t) total);

            for (int from = 0; from < total; from += 512)
            {
                float* channels[] = { out.data() + from };
                ProcessContext ctx;
                ctx.numSamples = std::min (512, total - from);
                ctx.audio = { channels, 1, ctx.numSamples };
                ctx.startSample = from;
                ctx.startSeconds = from / 48000.0;
                ctx.endSeconds = (from + ctx.numSamples) / 48000.0;
                ctx.playing = true;
                ctx.rendering = true;
                ctx.jumped = from == 0;
                clips.process (ctx);
            }

            const std::vector<float> inside (out.begin() + 48000, out.begin() + 3 * 48000);
            const auto off = landsOn (inside, 24000, 4);
            c.check ("beat audio: in the Arrangement, silent outside where it sits, and its beats land on the song's inside it",
                     peak (out, 0, 48000) == 0.0f && peak (out, 3 * 48000) == 0.0f && off < 480 && peak (inside) > 0.5f,
                     std::to_string (peak (out, 0, 48000)) + " before, " + std::to_string (peak (out, 3 * 48000)) + " after, "
                       + std::to_string (off) + " samples out");
        }
    }

    /** A device wrapped again for each new graph as the song changes is prepared once, not
        again (and so reset) by the next graph while the last still plays it. */
    void preparedOnceChecks (Checks& c)
    {
        struct Device : Processor
        {
            int prepared = 0;
            void prepare (const ProcessSpec&) override      { ++prepared; }
        };

        struct Wrapper : Processor
        {
            explicit Wrapper (Device& d) : device (d) {}
            void prepare (const ProcessSpec& s) override    { device.prepare (s); adopt (s); }
            void adopt (const ProcessSpec&) override        { ++adopted; }
            const void* preparationKey() const noexcept override { return &device; }
            Device& device;
            int adopted = 0;
        };

        Device device;
        Plan::Prepared prepared;
        const ProcessSpec spec { 48000.0, 512 };

        auto first = std::make_shared<Wrapper> (device);
        Plan::prepare (first, spec, prepared);
        auto second = std::make_shared<Wrapper> (device);
        Plan::prepare (second, spec, prepared);

        c.check ("prepared once: a device wrapped again for the next graph isn't prepared again while the last holds it",
                 device.prepared == 1 && first->adopted == 1 && second->adopted == 1,
                 std::to_string (device.prepared) + " " + std::to_string (second->adopted));

        auto third = std::make_shared<Wrapper> (device);
        Plan::prepare (third, { 44100.0, 512 }, prepared);
        c.check ("prepared once: but it is for another rate", device.prepared == 2);

        first.reset();
        second.reset();
        third.reset();
        auto fourth = std::make_shared<Wrapper> (device);
        Plan::prepare (fourth, spec, prepared);
        c.check ("prepared once: and once nothing holds it, the next prepares it", device.prepared == 3);

        auto own = std::make_shared<Device>();
        Plan::prepare (own, spec, prepared);
        Plan::prepare (own, spec, prepared);
        c.check ("prepared once: a processor of its own, once for each rate and block size", own->prepared == 1);
    }

    void automationTakeChecks (Checks& c)
    {
        auto near = [] (float a, float b) { return std::abs (a - b) < 1.0e-4f; };

        // Passes: held, moved, let go; the song looping back starts another
        {
            AutomationRecorder r;
            r.touch (1.0, 0.2f);
            r.move (1.5, 0.4f);
            r.move (2.0, 0.6f);
            const bool held = r.isHeld();
            r.release (2.25);
            auto takes = r.takeFinished();
            c.check ("automation writing: a pass from where it's taken to where it's let go",
                     held && ! r.isHeld() && takes.size() == 1 && takes[0].start == 1.0 && takes[0].end == 2.25
                       && takes[0].points.size() == 3 && takes[0].points[2].value == 0.6f && r.takeFinished().empty());

            r.touch (3.0, 0.1f);
            r.move (3.5, 0.2f);
            r.move (1.0, 0.3f);     // looped back
            r.move (1.4, 0.5f);
            r.release (1.6);
            takes = r.takeFinished();
            c.check ("automation writing: the song looping back starts another pass",
                     takes.size() == 2 && takes[0].start == 3.0 && takes[0].end == 3.5 && takes[1].start == 1.0 && takes[1].end == 1.6
                       && takes[1].points.size() == 2);

            r.move (5.0, 0.7f);     // moved without being taken first
            r.release (4.0);        // let go before its last change: ends there
            takes = r.takeFinished();
            c.check ("automation writing: moved without being taken hold of, and let go no earlier than its last change",
                     takes.size() == 1 && takes[0].start == 5.0 && takes[0].end == 5.0);
        }

        // Thinning: a straight run comes down to its ends; a bend stays
        {
            std::vector<AutomationPoint> straight;
            for (int i = 0; i <= 20; ++i)
                straight.push_back ({ i * 0.1, 0.05f * (float) i, 0.0f });

            std::vector<AutomationPoint> bent { { 0.0, 0.0f, 0.0f }, { 1.0, 0.5f, 0.0f }, { 1.5, 0.252f, 0.0f }, { 2.0, 0.0f, 0.0f } };
            const auto a = thinned (straight, 0.001f), b = thinned (bent, 0.01f);
            c.check ("automation writing: a straight run thinned to its ends, a bend kept",
                     a.size() == 2 && a[1].time == 2.0 && b.size() == 3 && b[1].time == 1.0);
        }

        // Into a curve: what was there kept outside, a glide back after
        {
            Automation existing;
            existing.points = { { 0.0, 0.5f, 0.0f }, { 2.0, 0.5f, 0.0f }, { 3.0, 1.0f, 0.0f }, { 6.0, 1.0f, 0.0f } };
            AutomationTake take { 1.0, 2.5, { { 1.0, 0.2f, 0.0f }, { 1.5, 0.1f, 0.0f }, { 2.0, 0.0f, 0.0f } } };
            const auto out = withTake (existing, take, 0.9f, 0.5, 0.001f, false);

            Automation result;
            result.points = out;
            AutomationReader reader;
            const bool before = near (reader.valueAt (result, 0.5), 0.5f);
            const bool start = near (out[1].value, 0.5f) && out[1].time == 1.0 && out[2].time == 1.0 && near (out[2].value, 0.2f);
            const bool held = near (reader.valueAt (result, 2.25), 0.0f);
            const bool glide = near (reader.valueAt (result, 3.0), 1.0f) && near (reader.valueAt (result, 2.75), 0.5f);
            const bool after = near (reader.valueAt (result, 5.0), 1.0f) && result.points.back().time == 6.0;
            const bool ordered = std::is_sorted (out.begin(), out.end(), [] (auto& x, auto& y) { return x.time < y.time; });
            c.check ("automation writing: a pass written in, from the curve's own value at its start, held to where it's let go, "
                     "gliding back, the rest as it was", before && start && held && glide && after && ordered);

            Automation none;
            const auto fresh = withTake (none, take, 0.9f, 0.5, 0.001f, false);
            result.points = fresh;
            c.check ("automation writing: a control with none yet returns to where it was set",
                     near (reader.valueAt (result, 0.0), 0.9f) && near (reader.valueAt (result, 1.5), 0.1f)
                       && near (reader.valueAt (result, 2.4), 0.0f) && near (reader.valueAt (result, 4.0), 0.9f));

            AutomationTake steps { 1.0, 2.0, { { 1.0, 0.0f, 0.0f }, { 1.5, 1.0f, 0.0f } } };
            result.points = withTake (none, steps, 0.0f, 0.0, 0.001f, true);
            c.check ("automation writing: a control that steps holds each value to the next",
                     near (reader.valueAt (result, 1.25), 0.0f) && near (reader.valueAt (result, 1.75), 1.0f));
        }
    }

    void countInChecks (Checks& c)
    {
        c.check ("count-in: its beats, a bar being the song's first bar",
                 countInBeats (CountIn::none, 4) == 0 && countInBeats (CountIn::oneBeat, 4) == 1 && countInBeats (CountIn::twoBeats, 7) == 2
                   && countInBeats (CountIn::oneBar, 3) == 3 && countInBeats (CountIn::twoBars, 6) == 12);
        c.check ("count-in: read from its setting as saved, anything else none",
                 countInFromSetting (1) == CountIn::oneBar && countInFromSetting (4) == CountIn::oneBeat
                   && countInFromSetting (-1) == CountIn::none && countInFromSetting (9) == CountIn::none);
        c.check ("count-in: named as the menu lists them",
                 countInName (CountIn::none) == "Off" && countInName (CountIn::twoBeats) == "2 Beats" && countInName (CountIn::twoBars) == "2 Bars"
                   && countIns.front() == CountIn::none && countIns.back() == CountIn::twoBars);
    }

    void transientChecks (Checks& c)
    {
        // Silence with 5 ms bursts at 0.5, 0.59 (too close to the next to keep both), 1.0 and
        // 2.4 seconds, at 48 kHz
        struct Bursts final : AudioReader
        {
            int getNumChannels() const override         { return 1; }
            double getSampleRate() const override       { return 48000.0; }
            int64_t getLengthInSamples() const override { return 48000 * 3; }

            bool read (const int*, float* const* dest, int, int64_t start, int numSamples) override
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    const auto at = start + i;
                    float v = 0.0f;

                    for (auto hit : { 24000, 28320, 48000, 115200 })
                        if (at >= hit && at < hit + 240)
                            v += ((at - hit) % 2 == 0 ? 0.5f : -0.5f) * (1.0f - (float) (at - hit) / 240.0f);

                    dest[0][i] = v;
                }

                return true;
            }
        };

        Bursts bursts;
        const auto times = Transients::find (bursts);
        auto near = [] (double a, double b) { return std::abs (a - b) < 0.002; };
        std::string got;

        for (auto t : times)
            got += std::to_string (t) + " ";

        c.check ("transients: each burst found where it starts, and of two too close together, the earlier dropped",
                 times.size() == 3 && near (times[0], 0.59) && near (times[1], 1.0) && near (times[2], 2.4), got);

        bool stopped = false;
        const auto none = Transients::find (bursts, [&stopped] { return stopped = true; });
        c.check ("transients: told to stop, it stops", stopped && none.empty());

        // Sound held in memory, any number of channels, at 48 kHz
        struct Held final : AudioReader
        {
            std::vector<std::vector<float>> channels;

            explicit Held (int numChannels, double seconds)
                : channels ((size_t) numChannels, std::vector<float> ((size_t) (48000.0 * seconds), 0.0f)) {}

            int getNumChannels() const override         { return (int) channels.size(); }
            double getSampleRate() const override       { return 48000.0; }
            int64_t getLengthInSamples() const override { return (int64_t) channels[0].size(); }

            bool read (const int* which, float* const* dest, int num, int64_t start, int numSamples) override
            {
                for (int d = 0; d < num; ++d)
                    for (int i = 0; i < numSamples; ++i)
                        dest[d][i] = channels[(size_t) which[d]][(size_t) (start + i)];

                return true;
            }

            /** A low hit: a sine at `hz` from its zero crossing, dying away. */
            void hit (int channel, double at, double hz, float level)
            {
                auto& ch = channels[(size_t) channel];

                for (int i = 0; i < 9600 && (size_t) ((int) (at * 48000.0) + i) < ch.size(); ++i)
                    ch[(size_t) ((int) (at * 48000.0) + i)] += level * std::exp (-(float) i / 2400.0f)
                                                                * (float) std::sin (2.0 * 3.14159265358979 * hz * i / 48000.0);
            }

            void tone (double hz, float level)
            {
                for (auto& ch : channels)
                    for (size_t i = 0; i < ch.size(); ++i)
                        ch[i] += level * (float) std::sin (2.0 * 3.14159265358979 * hz * (double) i / 48000.0);
            }
        };

        auto describe = [] (const std::vector<double>& ts)
        {
            std::string out;

            for (auto t : ts)
                out += std::to_string (t) + " ";

            return out;
        };

        auto atEach = [&near] (const std::vector<double>& ts, std::initializer_list<double> want)
        {
            if (ts.size() != want.size())
                return false;

            size_t i = 0;

            for (auto w : want)
                if (! near (ts[i++], w))
                    return false;

            return true;
        };

        {
            Held low (1, 3.0);
            low.hit (0, 0.5, 55.0, 0.9f);       // a kick
            low.hit (0, 1.2, 110.0, 0.5f);
            low.hit (0, 2.0, 180.0, 0.3f);
            const auto found = Transients::find (low);
            c.check ("transients: low hits (55, 110 and 180 Hz, rising over milliseconds), each found where it starts",
                     atEach (found, { 0.5, 1.2, 2.0 }), describe (found));
        }

        {
            Held side (2, 2.0);
            side.hit (1, 0.7, 2000.0, 0.6f);    // on the right alone
            const auto found = Transients::find (side);
            c.check ("transients: a hit on one side of a stereo file", atEach (found, { 0.7 }), describe (found));
        }

        {
            Held steady (1, 3.0);
            steady.tone (60.0, 0.5f);
            const auto found = Transients::find (steady);
            c.check ("transients: a steady low tone has none past its start", atEach (found, { 0.0 }), describe (found));

            Held over (1, 3.0);
            over.tone (80.0, 0.2f);
            over.hit (0, 1.5, 3000.0, 0.9f);
            const auto withHit = Transients::find (over);
            c.check ("transients: a hit over a steady tone", atEach (withHit, { 0.0, 1.5 }), describe (withHit));
        }
    }

    //==============================================================================
    std::unique_ptr<Node> historyNode (const std::string& type, const std::string& id)
    {
        auto n = std::make_unique<Node> (type);
        n->set ("id", id);
        return n;
    }

    /** Each node of a type, by id: its parent's id, its properties, and where it is among the
        children of its parent of the same type. */
    std::map<std::string, std::string> historyState (const Node& root, const std::string& type)
    {
        std::map<std::string, std::string> state;

        root.visit ([&] (const Node& n)
        {
            if (! n.hasType (type))
                return;

            std::string s = "parent=" + std::string (n.parent() != nullptr ? n.parent()->get ("id") : "") + ";";
            int place = 0;

            if (auto* p = n.parent())
                for (size_t i = 0; i < p->numChildren() && &p->child (i) != &n; ++i)
                    place += p->child (i).hasType (type) ? 1 : 0;

            s += "place=" + std::to_string (place) + ";";

            for (auto& prop : n.properties())
                s += prop.name + "=" + prop.value + ";";

            state[std::string (n.get ("id"))] = s;
        });

        return state;
    }

    void historyChecks (Checks& c)
    {
        // Rebasing, case by case
        {
            auto op = Op::set ({ 0, 2, 1 }, "x", "1");
            c.check ("rebase: a path past a child inserted before it moves on", rebase (op, Op::insert ({ 0 }, 1, nullptr)) && op.path == std::vector<size_t> { 0, 3, 1 });

            op = Op::set ({ 0, 2, 1 }, "x", "1");
            c.check ("rebase: a path before a child inserted after it stays", rebase (op, Op::insert ({ 0 }, 3, nullptr)) && op.path == std::vector<size_t> { 0, 2, 1 });

            op = Op::set ({ 0, 2, 1 }, "x", "1");
            c.check ("rebase: a path through a child removed has gone", ! rebase (op, Op::erase ({ 0 }, 2)));

            op = Op::set ({ 0, 2, 1 }, "x", "1");
            c.check ("rebase: a path past a child removed moves back", rebase (op, Op::erase ({ 0 }, 0)) && op.path == std::vector<size_t> { 0, 1, 1 });

            op = Op::set ({ 0, 2 }, "x", "1");
            c.check ("rebase: a path through a child moved follows it", rebase (op, Op::move ({ 0 }, 2, 5)) && op.path == std::vector<size_t> { 0, 5 });

            op = Op::set ({ 0, 3 }, "x", "1");
            c.check ("rebase: a path past a child moved from before it moves back", rebase (op, Op::move ({ 0 }, 1, 4)) && op.path == std::vector<size_t> { 0, 2 });

            op = Op::erase ({ 0 }, 3);
            c.check ("rebase: removing a child, past one inserted before it", rebase (op, Op::insert ({ 0 }, 3, nullptr)) && op.index == 4);

            op = Op::erase ({ 0 }, 3);
            c.check ("rebase: removing a child already removed has gone", ! rebase (op, Op::erase ({ 0 }, 3)));

            op = Op::insert ({ 0 }, 3, nullptr);
            c.check ("rebase: inserting where a child was removed stays", rebase (op, Op::erase ({ 0 }, 3)) && op.index == 3);

            op = Op::move ({ 0 }, 1, 4);
            c.check ("rebase: moving a child, the others removed before both", rebase (op, Op::erase ({ 0 }, 0)) && op.index == 0 && op.to == 3);

            op = Op::set ({ 1 }, "x", "1");
            c.check ("rebase: a property change elsewhere leaves it", rebase (op, Op::set ({ 0 }, "y", "2")) && op.path == std::vector<size_t> { 1 });
        }

        // A clip's notes made again and again in one transaction (a drag on the drums' pad
        // while it plays): quick, however many there are, and undone back to how it was
        {
            auto root = historyNode ("ROOT", "root");
            root->insert (historyNode ("CLIP", "c"));
            Tree tree (std::move (root));
            History h (100000000, 30);
            auto mine = [&] (const Op& op) { if (auto undo = tree.apply (op)) h.record (op, *undo); };

            for (int i = 0; i < 1000; ++i)
                mine (Op::insert ({ 0 }, (size_t) i, historyNode ("NOTE", "n")));

            auto start = tree.root().clone();
            const auto t0 = std::chrono::steady_clock::now();
            h.beginNewTransaction ("Drum feel");

            for (int move = 0; move < 40; ++move)
            {
                for (int i = 1000; --i >= 0;)
                    mine (Op::erase ({ 0 }, (size_t) i));

                for (int i = 0; i < 1000; ++i)
                {
                    mine (Op::insert ({ 0 }, (size_t) i, historyNode ("NOTE", "n")));
                    mine (Op::set ({ 0, (size_t) i }, "v", std::to_string (move)));
                }
            }

            const auto seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            const auto end = tree.root().clone();
            h.undo ([&] (const Op& op) { tree.apply (op); });
            const bool undone = tree.root().sameAs (*start);
            h.redo ([&] (const Op& op) { tree.apply (op); });

            c.check ("history: a clip's 1000 notes made again 40 times in one transaction take moments, and undo and redo",
                     seconds < 2.0 && undone && tree.root().sameAs (*end), std::to_string (seconds) + " s");
        }

        // Something added and set in the same transaction, put back holding something else
        {
            auto root = historyNode ("ROOT", "root");
            Tree tree (std::move (root));
            History h;
            auto mine = [&] (const Op& op) { if (auto undo = tree.apply (op)) h.record (op, *undo); };

            h.beginNewTransaction ("made");
            mine (Op::insert ({}, 0, historyNode ("CLIP", "d")));
            mine (Op::set ({ 0 }, "fade", "0.005"));
            mine (Op::insert ({ 0 }, 0, historyNode ("CURVE", "e")));
            mine (Op::set ({ 0, 0 }, "v", "1"));
            mine (Op::insert ({ 0 }, 0, historyNode ("CURVE", "f")));
            h.undo ([&] (const Op& op) { tree.apply (op); });

            // Put back as the very one, which (as listeners left it) holds another fade and value
            h.redo ([&] (const Op& op)
            {
                auto o = op;

                if (o.kind == Op::Kind::insert && o.node != nullptr && o.node->hasType ("CLIP"))
                {
                    auto held = o.node->clone();
                    held->set ("fade", "0");
                    held->child (1).set ("v", "9");
                    o.node = std::move (held);
                }

                tree.apply (o);
            });

            const auto& made = tree.root().child (0);
            c.check ("history: what's set in something just added is set again as it's redone, wherever it's moved to in it",
                     made.get ("fade") == "0.005" && made.child (1).get ("v") == "1" && made.child (0).get ("v").empty(),
                     std::string (made.get ("fade")) + " " + std::string (made.child (1).get ("v")));
        }

        // Transactions, as the app's undo has them
        {
            auto root = historyNode ("ROOT", "root");
            root->insert (historyNode ("MINE", "a"));
            root->child (0).set ("x", "0");
            Tree tree (std::move (root));
            History h;
            auto mine = [&] (const Op& op) { if (auto undo = tree.apply (op)) h.record (op, *undo); };
            auto applyOp = [&] (const Op& op) { tree.apply (op); };
            auto start = tree.root().clone();

            h.beginNewTransaction ("first");
            mine (Op::set ({ 0 }, "x", "1"));
            mine (Op::set ({ 0 }, "x", "2"));
            mine (Op::set ({ 0 }, "x", "3"));
            c.check ("history: a property set again and again is one step", h.getNumStepsInCurrentTransaction() == 1);
            auto afterFirst = tree.root().clone();

            h.beginNewTransaction ("second");
            c.check ("history: nothing's open until something's recorded", h.getNumStepsInCurrentTransaction() == 0 && h.getCurrentTransactionName() == "first");
            mine (Op::insert ({}, 1, historyNode ("MINE", "b")));
            mine (Op::set ({ 1 }, "y", "1"));
            mine (Op::insert ({ 1 }, 0, historyNode ("MINE", "c")));
            mine (Op::set ({ 1, 0 }, "z", "1"));
            c.check ("history: changes made in something just added are part of adding it", h.getNumStepsInCurrentTransaction() == 1);
            mine (Op::move ({}, 1, 0));
            mine (Op::remove ({ 1 }, "x"));
            auto afterSecond = tree.root().clone();

            c.check ("history: named", h.getUndoDescription() == "second" && h.canUndo() && ! h.canRedo());
            h.undo (applyOp);
            c.check ("history: undone to the first", tree.root().sameAs (*afterFirst) && h.getRedoDescription() == "second");
            h.undo (applyOp);
            c.check ("history: undone to the start", tree.root().sameAs (*start) && ! h.canUndo());
            h.redo (applyOp);
            h.redo (applyOp);
            c.check ("history: redone to the end", tree.root().sameAs (*afterSecond) && ! h.canRedo());

            h.undo (applyOp);
            h.beginNewTransaction ("third");
            mine (Op::set ({ 0 }, "z", "1"));
            c.check ("history: a change after undoing drops what could be redone", ! h.canRedo());
            h.undoCurrentTransactionOnly (applyOp);
            c.check ("history: taking back only that one brings it back", tree.root().sameAs (*afterFirst) && h.canRedo() && h.getRedoDescription() == "second");

            History small (4 * 72, 2);
            Tree t2 (historyNode ("ROOT", "root"));

            for (int i = 0; i < 6; ++i)
            {
                small.beginNewTransaction (std::to_string (i));
                auto op = Op::set ({}, "n", std::to_string (i));

                if (auto undo = t2.apply (op))
                    small.record (op, *undo);

                auto op2 = Op::set ({}, "m", std::to_string (i));

                if (auto undo = t2.apply (op2))
                    small.record (op2, *undo);
            }

            c.check ("history: the oldest dropped past its size, keeping the fewest it must", small.getNumUndoable() == 2);
        }

        // Something taken out and put back elsewhere (a track moved into a group): changes made
        // in it stay steps of their own, since undoing puts back the very one taken out
        {
            auto root = historyNode ("ROOT", "root");
            root->insert (historyNode ("MINE", "a"));
            root->insert (historyNode ("MINE", "b"));
            Tree tree (std::move (root));
            History h;
            auto applyOp = [&] (const Op& op) { tree.apply (op); };
            auto start = tree.root().clone();
            const auto same = std::shared_ptr<const void> (std::make_shared<int> (0));

            h.beginNewTransaction ("into b");
            auto out = Op::erase ({}, 0);

            if (auto undo = tree.apply (out))
            {
                undo->source = same;
                h.record (out, *undo);
            }

            auto in = Op::insert ({ 0 }, 0, std::shared_ptr<const Node> (historyNode ("MINE", "a")));
            in.source = same;

            if (auto undo = tree.apply (in))
                h.record (in, *undo);

            auto set = Op::set ({ 0, 0 }, "x", "1");

            if (auto undo = tree.apply (set))
                h.record (set, *undo);

            c.check ("history: changes made in something taken out and put back stay steps of their own", h.getNumStepsInCurrentTransaction() == 3);
            h.undo (applyOp);
            c.check ("history: and undoing it takes them back", tree.root().sameAs (*start));
        }

        // Something taken out and put into something new (a track moved into a new group): it
        // stays a step of its own, not part of the new group, so undoing takes it back out of
        // the group, freeing the very one to go back where it was
        {
            auto root = historyNode ("ROOT", "root");
            root->insert (historyNode ("MINE", "a"));
            Tree tree (std::move (root));
            History h;
            std::vector<std::string> undone;
            auto applyOp = [&] (const Op& op) { undone.push_back (op.describe()); tree.apply (op); };
            auto start = tree.root().clone();
            const auto same = std::shared_ptr<const void> (std::make_shared<int> (0));

            h.beginNewTransaction ("group");
            auto group = Op::insert ({}, 1, std::shared_ptr<const Node> (historyNode ("MINE", "group")));
            group.source = std::shared_ptr<const void> (std::make_shared<int> (1));

            if (auto undo = tree.apply (group))
                h.record (group, *undo);

            auto out = Op::erase ({}, 0);

            if (auto undo = tree.apply (out))
            {
                undo->source = same;
                h.record (out, *undo);
            }

            auto in = Op::insert ({ 0 }, 0, std::shared_ptr<const Node> (historyNode ("MINE", "a")));
            in.source = same;

            if (auto undo = tree.apply (in))
                h.record (in, *undo);

            c.check ("history: something moved into something new stays a step of its own", h.getNumStepsInCurrentTransaction() == 3);
            h.undo (applyOp);
            c.check ("history: and undoing takes it out of the new one before putting it back",
                     tree.root().sameAs (*start) && undone.size() == 3 && undone[0].rfind ("erase /0 [0]", 0) == 0,
                     undone.empty() ? "" : undone[0]);
        }

        // Kept changes interleaved with others it doesn't keep, at random: undoing takes back
        // exactly what was kept, leaving the others, and redoing puts it all back
        int worst = 0;
        std::string why;

        for (int seed = 1; seed <= 300 && why.empty(); ++seed)
        {
            std::mt19937 rng ((unsigned) seed);
            auto pick = [&rng] (size_t n) { return (size_t) std::uniform_int_distribution<size_t> (0, n - 1) (rng); };
            int ids = 0;

            auto root = historyNode ("ROOT", "root");

            for (int i = 0; i < 3; ++i)
            {
                root->insert (historyNode ("MINE", "m" + std::to_string (ids++)));
                root->insert (historyNode ("THEIRS", "t" + std::to_string (ids++)));
            }

            Tree tree (std::move (root));
            History h (1000000, 1000);
            std::map<std::string, std::string> theirs;     // what the others last set, by id
            std::set<std::string> touched;                 // nodes kept changes have been made in

            auto nodes = [&] (const std::function<bool (const Node&)>& want)
            {
                std::vector<const Node*> found;
                tree.root().visit ([&] (const Node& n) { if (want (n)) found.push_back (&n); });
                return found;
            };

            auto onlyMine = [] (const Node& n)
            {
                bool only = true;
                n.visit ([&] (const Node& d) { only = only && d.hasType ("MINE"); });
                return only;
            };

            auto noneMine = [] (const Node& n)
            {
                bool none = true;
                n.visit ([&] (const Node& d) { none = none && ! d.hasType ("MINE"); });
                return none;
            };

            // A change of one side's, at random
            auto change = [&] (bool isMine) -> std::optional<Op>
            {
                const std::string type = isMine ? "MINE" : "THEIRS";

                switch (pick (4))
                {
                    case 0:
                    {
                        auto all = nodes ([&] (const Node& n) { return n.hasType (type); });

                        if (all.empty())
                            return {};

                        auto* n = all[pick (all.size())];
                        return Op::set (n->path(), "p" + std::to_string (pick (3)), std::to_string (pick (100)));
                    }

                    case 1:
                    {
                        // Mine go anywhere; theirs only where undoing won't take them away
                        auto parents = nodes ([&] (const Node& n) { return isMine || ! n.hasType ("MINE"); });
                        auto* p = parents[pick (parents.size())];

                        if (! isMine && p->parent() != nullptr && ! noneMine (*p))
                            return {};

                        return Op::insert (p->path(), pick (p->numChildren() + 1),
                                           historyNode (type, (isMine ? "m" : "t") + std::to_string (ids++)));
                    }

                    case 2:
                    {
                        // (The others never remove what a kept change was made in: undoing it
                        // couldn't bring it back)
                        auto all = nodes ([&] (const Node& n)
                        {
                            if (n.parent() == nullptr)
                                return false;

                            if (isMine)
                                return onlyMine (n);

                            bool untouched = noneMine (n);
                            n.visit ([&] (const Node& d) { untouched = untouched && touched.count (std::string (d.get ("id"))) == 0; });
                            return untouched;
                        });

                        if (all.empty())
                            return {};

                        auto* n = all[pick (all.size())];
                        auto path = n->path();
                        const auto index = path.back();
                        path.pop_back();
                        return Op::erase (path, index);
                    }

                    default:
                    {
                        auto all = nodes ([&] (const Node& n) { return n.parent() != nullptr && n.hasType (type) && n.parent()->numChildren() > 1; });

                        if (all.empty())
                            return {};

                        auto* n = all[pick (all.size())];
                        auto path = n->path();
                        const auto from = path.back();
                        path.pop_back();
                        auto to = pick (n->parent()->numChildren());
                        return to == from ? std::optional<Op>() : Op::move (path, from, to);
                    }
                }
            };

            auto doTheirs = [&]
            {
                if (auto op = change (false))
                {
                    if (op->kind == Op::Kind::set)
                        theirs[std::string (tree.root().at (op->path)->get ("id")) + "." + op->name] = op->value;

                    if (tree.apply (*op))
                        h.rebase (*op);
                }
            };

            std::vector<std::map<std::string, std::string>> states { historyState (tree.root(), "MINE") };
            int numTransactions = 0;

            for (int t = 0; t < 12; ++t)
            {
                h.beginNewTransaction (std::to_string (t));
                const auto numMine = 1 + pick (4);

                for (size_t i = 0; i < numMine; ++i)
                {
                    if (pick (2) == 0)
                        doTheirs();

                    if (auto op = change (true))
                    {
                        if (auto* n = tree.root().at (op->path))
                            touched.insert (std::string (n->get ("id")));

                        if (auto undo = tree.apply (*op))
                            h.record (*op, *undo);
                    }
                }

                doTheirs();

                // (One that changed nothing isn't kept)
                if (h.getNumUndoable() > (size_t) numTransactions)
                {
                    ++numTransactions;
                    states.push_back (historyState (tree.root(), "MINE"));
                }
            }

            auto theirsKept = [&]
            {
                for (auto& [key, value] : theirs)
                {
                    const auto id = key.substr (0, key.find ('.'));
                    const auto name = key.substr (key.find ('.') + 1);
                    auto found = nodes ([&] (const Node& n) { return n.get ("id") == id; });

                    if (! found.empty() && found[0]->get (name) != value)
                        return false;
                }

                return true;
            };

            // The others change something as they hear of a step undone or redone, sometimes
            auto applyOp = [&] (const Op& op)
            {
                if (tree.apply (op) && pick (3) == 0)
                    doTheirs();
            };

            for (int t = numTransactions; t > 0 && why.empty(); --t)
            {
                if (pick (2) == 0)
                    doTheirs();

                h.undo (applyOp);

                if (historyState (tree.root(), "MINE") != states[(size_t) t - 1])
                    why = "seed " + std::to_string (seed) + ": undoing transaction " + std::to_string (t - 1);
                else if (! theirsKept())
                    why = "seed " + std::to_string (seed) + ": the others' changes undone with transaction " + std::to_string (t - 1);

                worst = std::max (worst, numTransactions - t + 1);
            }

            for (int t = 1; t <= numTransactions && why.empty(); ++t)
            {
                if (pick (2) == 0)
                    doTheirs();

                h.redo (applyOp);

                if (historyState (tree.root(), "MINE") != states[(size_t) t])
                    why = "seed " + std::to_string (seed) + ": redoing transaction " + std::to_string (t - 1);
            }

            if (why.empty() && (h.canRedo() || h.getNumUndoable() != (size_t) numTransactions))
                why = "seed " + std::to_string (seed) + ": " + std::to_string (h.getNumUndoable()) + " to undo at the end";
        }

        c.check ("history: 300 songs of 12 transactions with others' changes between, undone and redone exactly", why.empty(), why);
    }

    //==============================================================================
    void songEditChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT>
              <MARKERTRACK id="1"/>
              <FOLDERTRACK id="10" solo="1">
                <TRACK id="11" mute="0" name="Keys"/>
              </FOLDERTRACK>
              <TRACK id="12" solo="1"/>
              <MASTERTRACK id="2"/>
            </EDIT>)"));

        // Every change made, heard as it's made
        struct Heard : Tree::Listener
        {
            std::vector<std::string> ops;
            void changed (const Tree&, const Op& op) override   { ops.push_back (op.describe()); }
        } heard;

        tree.addListener (&heard);
        song::TreeWriter w (tree);
        auto& root = tree.root();
        auto& folder = root.child (1);
        auto& keys = folder.child (0);
        auto& other = root.child (2);

        song::setMuted (w, keys, true);
        c.check ("song edits: muting a track sets its switch in place", keys.properties()[1] == Property { "mute", "1" } && heard.ops.size() == 1);

        song::setSoloIsolated (w, keys, false);
        c.check ("song edits: a switch set off where it was missing is set, on the end, as it always has been",
                 keys.properties().back() == Property { "soloIsolate", "0" } && heard.ops.size() == 2);

        song::setMuted (w, keys, true);
        c.check ("song edits: setting what it is already changes nothing", heard.ops.size() == 2);

        song::setMuted (w, root.child (0), true);
        song::setSoloed (w, root.child (3), true);
        c.check ("song edits: markers and the master track can't be muted or soloed",
                 ! root.child (0).has ("mute") && ! root.child (3).has ("solo") && ! song::canMute (root.child (3)) && song::canMute (folder));

        song::clickSolo (w, keys, false);
        c.check ("song edits: a click on solo adds to the others", song::Track { keys }.soloed() && song::Track { folder }.soloed() && song::Track { other }.soloed());

        song::clickSolo (w, keys, false);
        c.check ("song edits: and another takes it off", ! song::Track { keys }.soloed() && song::Track { other }.soloed());

        song::clickSolo (w, keys, true);
        c.check ("song edits: soloing just one takes the others off", song::Track { keys }.soloed() && ! song::Track { folder }.soloed() && ! song::Track { other }.soloed()
                    && folder.get ("solo") == "0" && other.get ("solo") == "0");

        const auto before = heard.ops.size();
        song::clickSolo (w, keys, true);
        c.check ("song edits: soloing just one that's the only one takes its solo off", ! song::Track { keys }.soloed() && heard.ops.size() == before + 1);

        song::clickSolo (w, other, false);
        song::clickSolo (w, root.child (3), true);
        c.check ("song edits: soloing just the master track takes the others' solos off and does nothing more",
                 ! song::Track { other }.soloed() && ! root.child (3).has ("solo") && heard.ops.size() == before + 3);

        tree.removeListener (&heard);
    }

    void trackMoveChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT>
              <TEMPOSEQUENCE/>
              <TRACK id="1"/>
              <FOLDERTRACK id="2"><PLUGIN type="volume"/><TRACK id="3"/><TRACK id="4"/></FOLDERTRACK>
              <TRACK id="5"/>
              <TRACK id="6" elsewhereReturnBus="0"/>
              <TRACK id="7" elsewhereReturnBus="1"/>
              <MASTERTRACK id="8"/>
            </EDIT>)"));

        song::TreeWriter w (tree);
        auto& root = tree.root();
        auto byId = [&root] (const char* id) -> const Node*
        {
            const Node* found = nullptr;
            root.visit ([&] (const Node& n) { if (n.get ("id") == id && found == nullptr) found = &n; });
            return found;
        };
        auto order = [&root]
        {
            std::string ids;
            for (auto& t : song::tracksOf (root))
                ids += std::string (t.node.get ("id")) + (t.node.parent() != &root ? "'" : "") + " ";
            return ids;
        };

        auto* t1 = byId ("1"); auto* f2 = byId ("2"); auto* t3 = byId ("3"); auto* t4 = byId ("4");
        auto* t5 = byId ("5"); auto* r6 = byId ("6"); auto* r7 = byId ("7"); auto* m8 = byId ("8");

        c.check ("track moves: returns, by their bus", song::returnBus (*r7) == 1 && song::isReturnTrack (*r6) && ! song::isReturnTrack (*t5));
        c.check ("track moves: what can move leaves out returns, the master and what's in a folder that's moving, in the song's order",
                 song::movableTracks (root, { t5, r6, t3, m8, f2, nullptr, t1 }) == std::vector<const Node*> { t1, f2, t5 });
        c.check ("track moves: nothing goes into itself, into a track or among the returns (but just before the first)",
                 ! song::canMoveTracks (root, { f2 }, *t3, song::Drop::after)
                 && ! song::canMoveTracks (root, { t1 }, *t5, song::Drop::into)
                 && ! song::canMoveTracks (root, { t1 }, *r7, song::Drop::before)
                 && ! song::canMoveTracks (root, { t1 }, *r6, song::Drop::after)
                 && song::canMoveTracks (root, { t1 }, *r6, song::Drop::before)
                 && ! song::canMoveTracks (root, { r6 }, *t1, song::Drop::before)
                 && song::canMoveTracks (root, { t1 }, *f2, song::Drop::into));

        // Within a folder: after the one it follows
        song::moveTrack (w, *t3, f2, t4);
        c.check ("track moves: within a folder, after the one it follows", order() == "1 2 4' 3' 5 6 7 8 ", order());

        // Into a folder, with nothing to follow: just after what's first there, as always
        auto* moved = song::moveTrack (w, *t1, f2, nullptr);
        c.check ("track moves: into a folder with nothing to follow, after what's first there", order() == "2 1' 4' 3' 5 6 7 8 " && moved != nullptr && moved->get ("id") == "1", order());
        c.check ("track moves: moved as a copy by a writer that can't do better, and handed back", moved == byId ("1"));

        song::moveTrack (w, *f2, f2, nullptr);
        song::moveTrack (w, *f2, byId ("4"), nullptr);
        c.check ("track moves: a folder doesn't go into itself", byId ("2")->parent() == &root);

        // Dragging tracks out of a folder, before another
        std::vector<std::string> told;
        song::moveTracks (w, { byId ("3"), byId ("1") }, *t5, song::Drop::before, [&] (const Node& n, bool wasPart)
        {
            told.push_back (std::string (n.get ("id")) + (wasPart ? " from a submix" : ""));
        });
        c.check ("track moves: dragged out of a submix, keeping their order, each told of where it is and where it was",
                 order() == "2 4' 1 3 5 6 7 8 " && told == std::vector<std::string> { "1 from a submix", "3 from a submix" }, order());

        song::moveTracks (w, { byId ("5") }, *byId ("4"), song::Drop::after);
        c.check ("track moves: dragged after one in a folder goes into the folder", order() == "2 4' 5' 1 3 6 7 8 ", order());

        song::moveTracks (w, { byId ("1") }, *byId ("6"), song::Drop::before);
        c.check ("track moves: dragged to just before the returns", order() == "2 4' 5' 3 1 6 7 8 ", order());

        song::moveTracks (w, { byId ("3"), byId ("2") }, *byId ("2"), song::Drop::after);
        c.check ("track moves: not onto themselves", order() == "2 4' 5' 3 1 6 7 8 ", order());
    }

    void sendChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT>
              <TRACK id="1"><PLUGIN type="volume" id="2"/><PLUGIN type="level" id="3"/></TRACK>
              <FOLDERTRACK id="4"><PLUGIN type="volume" id="5"/><TRACK id="6"/></FOLDERTRACK>
              <TRACK id="7"/>
              <TRACK id="8" elsewhereReturnBus="1"/>
              <TRACK id="9" elsewhereReturnBus="0"/>
              <TRACK id="10" elsewhereReturnBus="1"/>
            </EDIT>)"));

        song::TreeWriter w (tree);
        auto& root = tree.root();
        auto types = [] (const Node& t)
        {
            std::string s;
            for (size_t i = 0; i < t.numChildren(); ++i)
            {
                auto& d = t.child (i);
                s += std::string (d.hasType ("PLUGIN") ? d.get ("type") : std::string_view (d.type()))
                       + (d.has ("busNum") ? std::string (d.get ("busNum")) : "") + " ";
            }
            return s;
        };

        c.check ("sends: the returns' buses, each once, lowest first", song::returnBuses (root) == std::vector<int> { 0, 1 });

        song::ensureSendsOnAllTracks (w);
        auto& first = root.child (0);
        c.check ("sends: one for each bus, after the fader and before the meter", types (first) == "volume auxsend0 auxsend1 level ", types (first));
        c.check ("sends: made silent, with new ids, as a send has always been made",
                 first.child (1).properties() == std::vector<Property> { { "type", "auxsend" }, { "id", "11" }, { "enabled", "1" },
                                                                          { "quickParamName", "send level" }, { "busNum", "0" }, { "auxSendSliderPos", "0.0" } }
                 && first.child (2).get ("id") == "12");
        c.check ("sends: a submix sends for what's in it, and a track with no devices gets them on the end",
                 types (root.child (1)) == "volume auxsend0 auxsend1 TRACK " && types (root.child (1).child (3)) == ""
                 && types (root.child (2)) == "auxsend0 auxsend1 ", types (root.child (1)) + "/" + types (root.child (2)));
        c.check ("sends: returns don't send", types (root.child (3)) == "" && types (root.child (4)) == "");

        const auto before = root.count();
        song::ensureSendsOnAllTracks (w);
        c.check ("sends: none made twice", root.count() == before);

        song::setPreFader (w, first, *song::sendFor (first, 1), true);
        c.check ("sends: switched before the fader", types (first) == "auxsend1 volume auxsend0 level " && song::isPreFader (first, *song::sendFor (first, 1)), types (first));

        song::setPreFader (w, first, *song::sendFor (first, 1), false);
        c.check ("sends: and back after it, before the meter", types (first) == "volume auxsend0 auxsend1 level ", types (first));

        song::setPreFader (w, root.child (2), *song::sendFor (root.child (2), 0), true);
        c.check ("sends: nothing to switch on a track with no fader", types (root.child (2)) == "auxsend0 auxsend1 ");

        song::removeSends (w, first);
        c.check ("sends: taken off", types (first) == "volume level ");
    }

    void newTrackChecks (Checks& c)
    {
        struct FollowingTempo final : song::Writer
        {
            explicit FollowingTempo (Tree& t) : tree (t) {}
            const Node& root() const override               { return tree.root(); }
            void apply (const Op& op, Undo) override        { tree.apply (op); }
            bool devicesFollowTempoChanges() const override { return true; }
            Tree& tree;
        };

        Tree tree (Xml::read (R"(<EDIT>
              <TEMPOSEQUENCE/>
              <TRACK id="1"/>
              <FOLDERTRACK id="2"><PLUGIN type="vca" id="3"/><TRACK id="4"/></FOLDERTRACK>
            </EDIT>)"));

        FollowingTempo w (tree);
        auto& root = tree.root();
        auto describe = [] (const Node& n) { return Xml::write (n).substr (Xml::write (n).find ('\n') + 1); };

        auto* t = song::insertAudioTrack (w, nullptr, &root.child (1));
        const bool made = t == &root.child (2)
                            && describe (*t) == "\r\n<TRACK id=\"5\">\r\n  <PLUGIN type=\"volume\" id=\"6\" enabled=\"1\" remapOnTempoChange=\"1\"/>\r\n"
                                                "  <PLUGIN type=\"level\" id=\"7\" enabled=\"1\"/>\r\n</TRACK>\r\n";
        c.check ("new tracks: just after the one it follows, with a new id, a fader and a meter (the fader following tempo)",
                 made, made ? "" : (t != nullptr ? describe (*t) : "none"));

        auto* bare = song::insertAudioTrack (w, &root.child (3), &root.child (1), false);
        c.check ("new tracks: first in a folder when what it follows isn't in it, and with no devices if asked",
                 bare == &root.child (3).child (0) && bare->numChildren() == 0 && bare->get ("id") == "8");

        auto* vca = song::insertFolderTrack (w, &root.child (3), &root.child (3).child (2), false);
        c.check ("new tracks: a folder that isn't a submix gets a VCA (following tempo)",
                 vca == &root.child (3).child (3) && vca->numChildren() == 1 && vca->child (0).get ("type") == "vca"
                   && vca->child (0).get ("remapOnTempoChange") == "1");

        auto* sub = song::insertFolderTrack (w, nullptr, nullptr, true);
        c.check ("new tracks: with nothing to follow, first; a submix gets a fader and a meter",
                 sub == &root.child (0) && sub->numChildren() == 2 && sub->child (0).get ("type") == "volume");
    }

    void duplicateAndDeleteChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT>
              <TEMPOSEQUENCE/>
              <MARKERTRACK id="1"/>
              <TRACK id="10" ghostTracks="11" source="12">
                <MIDICLIP id="20" source="99"><COMPSECTION track="10"/></MIDICLIP>
                <PLUGIN type="volume" id="21"/>
                <PLUGIN type="auxsend" id="22"/>
                <AUTOMATIONCURVE paramID="21" pluginID="22" targetID="7"/>
                <CLIPSLOTS hiddenClips="20|30" lockedClips=""/>
              </TRACK>
              <TRACK id="11" ghostTracks="10,12|10"/>
              <TRACK id="12" ghostTracks="11"/>
              <FOLDERTRACK id="13"><TRACK id="14"/></FOLDERTRACK>
              <MASTERTRACK id="2"/>
            </EDIT>)"));

        song::TreeWriter w (tree);
        auto& root = tree.root();
        auto line = [] (const Node& n) { return Xml::write (n).substr (Xml::write (n).find ('\n') + 1); };

        auto* copy = song::duplicateTrack (w, root.child (2));
        const std::string expected =
            "\r\n<TRACK id=\"23\" ghostTracks=\"\" source=\"12\">\r\n"
            "  <MIDICLIP id=\"24\" source=\"99\">\r\n    <COMPSECTION track=\"23\"/>\r\n  </MIDICLIP>\r\n"
            "  <PLUGIN type=\"volume\" id=\"25\"/>\r\n  <PLUGIN type=\"auxsend\" id=\"26\"/>\r\n"
            "  <AUTOMATIONCURVE paramID=\"25\" pluginID=\"26\" targetID=\"7\"/>\r\n"
            "  <CLIPSLOTS hiddenClips=\"24\" lockedClips=\"\"/>\r\n</TRACK>\r\n";
        const bool copied = copy == &root.child (3) && line (*copy) == expected;
        c.check ("duplicate: just after the track, ids of its own pointing among themselves, what points outside kept, lists only of its own",
                 copied, copied ? "" : (copy != nullptr ? line (*copy) : "none"));
        c.check ("duplicate: the track copied is left as it was", root.child (2).get ("id") == "10" && root.child (2).child (0).get ("id") == "20");
        c.check ("duplicate: only tracks that play clips", song::duplicateTrack (w, root.child (6)) == nullptr && song::duplicateTrack (w, root.child (1)) == nullptr);

        // Deleting: others stop ghosting it
        song::deleteTrack (w, root.child (2));
        c.check ("delete: taken out, and no longer a ghost on others (lists written as they always have been)",
                 root.child (2).get ("id") == "23" && root.child (3).get ("id") == "11" && root.child (3).get ("ghostTracks") == "12"
                   && root.child (4).get ("ghostTracks") == "11", line (root));

        song::deleteTrack (w, root.child (4));
        c.check ("delete: a list of ghosts left empty goes altogether", ! root.child (3).has ("ghostTracks") && root.child (4).hasType ("FOLDERTRACK"), line (root));

        song::deleteTrack (w, root.child (4));
        c.check ("delete: a folder goes with what's in it", root.numChildren() == 5 && root.child (4).hasType ("MASTERTRACK"));

        song::deleteTrack (w, root.child (4));
        song::deleteTrack (w, root.child (1));
        c.check ("delete: never the master or markers", root.numChildren() == 5 && ! song::canDelete (root.child (4)) && ! song::canDelete (root.child (1))
                                                          && song::canDelete (root.child (2)));

        // Ids handed out one after another, even by a writer that repeats itself until one's used
        Tree small (Xml::read (R"(<EDIT><TRACK id="5" groupID="9"><PLUGIN id="6"/></TRACK></EDIT>)"));
        auto n = small.root().child (0).clone();
        song::giveNewIds (*n, [] { return uint64_t (40); });
        c.check ("new ids: each different, in the order they come", n->get ("id") == "40" && n->get ("groupID") == "41" && n->child (0).get ("id") == "42");
    }

    void nameAndColourChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TRACK id="1"/><TRACK id="2" name="Bass" colour="FF8B8E94"/></EDIT>)"));
        // Counts what's asked of it, as setting what's already there would still be a step
        struct Counting final : song::Writer
        {
            explicit Counting (Tree& t) : tree (t) {}
            const Node& root() const override           { return tree.root(); }
            void apply (const Op& op, Undo) override    { ++changes; tree.apply (op); }
            Tree& tree;
            int changes = 0;
        };

        Counting w (tree);
        const int& changes = w.changes;
        auto& a = tree.root().child (0);
        auto& b = tree.root().child (1);

        song::setName (w, a, "");
        song::setName (w, b, "Bass");
        song::setColour (w, b, 0xff8b8e94);
        c.check ("names and colours: nothing written when it's already that (a track with no name has an empty one)", changes == 0);

        song::setName (w, a, std::string (70, 'x'));
        song::setName (w, b, "\xc3\xa9" + std::string (70, 'y'));
        c.check ("names and colours: the first 64 characters, not bytes",
                 a.get ("name") == std::string (64, 'x') && b.get ("name") == "\xc3\xa9" + std::string (63, 'y'));

        song::setColour (w, a, 0);
        song::setColour (w, b, 0x0a0b0c0d);
        c.check ("names and colours: hex as it's always been written, and a track with none takes even none",
                 a.get ("colour") == "0" && b.get ("colour") == "a0b0c0d" && song::colourOf (b) == 0x0a0b0c0d, std::string (a.get ("colour")) + " " + std::string (b.get ("colour")));
    }

    void clipMakingChecks (Checks& c)
    {
        // A writer with the app's settings for new clips
        struct Writer final : song::Writer
        {
            Writer (Tree& t, song::ClipDefaults d) : tree (t), defaults (d) {}
            const Node& root() const override               { return tree.root(); }
            void apply (const Op& op, Undo) override        { tree.apply (op); }
            song::ClipDefaults clipDefaults() const override { return defaults; }

            Tree& tree;
            song::ClipDefaults defaults;
        };

        auto namesOf = [] (const Node& n)
        {
            std::string names;

            for (auto& p : n.properties())
                names += (names.empty() ? "" : " ") + p.name;

            return names;
        };

        auto made = song::newClip ("MIDICLIP", "Keys", 7, { 1.5, 4.0, 0.25 });
        c.check ("clips made: a name, a place and an id, in that order, and nothing more",
                 made != nullptr && namesOf (*made) == "name start length offset id" && made->get ("length") == "2.5"
                   && made->get ("id") == "7" && made->numChildren() == 0,
                 made != nullptr ? namesOf (*made) : std::string ("none"));

        auto late = song::newClip ("MIDICLIP", "Late", 8, { song::longestSong, song::longestSong + 4.0, 0.0 });
        auto long_ = song::newClip ("MIDICLIP", "Long", 9, { song::longestSong - 2.0, song::longestSong + 4.0, 0.0 });
        c.check ("clips made: none starting at the end of the longest song; one running past it ends there",
                 late == nullptr && long_ != nullptr && song::placeOf (*long_).end == song::longestSong);

        Tree tree (Xml::read (R"(<EDIT><TRACK id="1"><PLUGIN type="volume" id="2"/></TRACK>
              <TRACK id="3"><CLIPSLOTS><CLIPSLOT id="4"><MIDICLIP id="5" name="Old"/></CLIPSLOT></CLIPSLOTS></TRACK></EDIT>)"));
        const auto& track = tree.root().child (0);
        const auto& slot = tree.root().child (1).child (0).child (0);

        Writer w (tree, {});
        auto* midi = song::insertClip (w, track, song::newClip ("MIDICLIP", "Keys", 10, { 0.0, 2.0, 0.0 }));
        c.check ("clips made: on the end of the track, keeping to bars and beats unless the app says not to",
                 midi != nullptr && track.indexOf (*midi) == 1 && midi->get ("sync") == "0" && namesOf (*midi) == "name start length offset id sync");

        Writer timed (tree, { false, false, true, true });
        auto* timedMidi = song::insertClip (timed, track, song::newClip ("MIDICLIP", "Pad", 11, { 0.0, 2.0, 0.0 }));
        auto audio = song::newClip ("AUDIOCLIP", "Take", 12, { 0.0, 2.0, 0.0 });
        auto* plainAudio = song::insertClip (timed, track, std::move (audio));
        auto stretched = song::newClip ("AUDIOCLIP", "Loop", 13, { 0.0, 2.0, 0.0 });
        stretched->set ("autoTempo", "1");
        auto* loop = song::insertClip (timed, track, std::move (stretched));
        c.check ("clips made: staying put in time as the app says; a stretched loop by its own setting; audio crossfading if the app says",
                 timedMidi != nullptr && timedMidi->get ("sync") == "1" && plainAudio != nullptr && plainAudio->get ("sync") == "1"
                   && plainAudio->get ("autoCrossfade") == "1" && loop != nullptr && loop->get ("sync") == "0");

        auto said = song::newClip ("MIDICLIP", "Said", 14, { 0.0, 1.0, 0.0 });
        said->set ("sync", "1");
        auto* kept = song::insertClip (w, track, std::move (said));
        c.check ("clips made: what a clip says already is kept", kept != nullptr && kept->get ("sync") == "1");

        auto* inSlot = song::insertClip (w, slot, song::newClip ("MIDICLIP", "New", 15, { 0.0, 1.0, 0.0 }));
        c.check ("clips made: in a clip slot, in place of the clip that was there",
                 inSlot != nullptr && slot.numChildren() == 1 && slot.child (0).get ("name") == "New");

        auto copy = track.child (1).clone();
        copy->set ("extra", "x", 0);
        song::setClipState (*copy, "Copy", 16, { 3.0, 4.0, 0.5 });
        c.check ("clips made: a copy given a name, place and id keeps where each was among its properties",
                 namesOf (*copy) == "extra name start length offset id sync" && copy->get ("start") == "3.0" && copy->get ("id") == "16",
                 namesOf (*copy));
    }

    void clipSplitChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TRACK id="1">
              <AUDIOCLIP id="2" start="2.0" length="4.0" offset="1.0">
                <AUTOMATIONCURVE><AUTOMATIONCURVEMODIFIER id="3"/></AUTOMATIONCURVE>
                <MODIFIERS><AUTOMATIONCURVEMODIFIER id="4"><X><AUTOMATIONCURVEMODIFIER id="5"/></X></AUTOMATIONCURVEMODIFIER></MODIFIERS>
              </AUDIOCLIP>
            </TRACK></EDIT>)"));

        const auto& clip = tree.root().child (0).child (0);
        uint64_t next = 10;
        auto copy = song::splitCopy (clip, [&next] { return next++; });
        const auto& modifiers = copy->child (1);
        c.check ("splits: the second half the same but for ids of its own, the clip's first, then its modifiers' (inner first), not inside a curve",
                 copy->get ("id") == "10" && copy->get ("start") == "2.0" && copy->child (0).child (0).get ("id") == "3"
                   && modifiers.child (0).child (0).child (0).get ("id") == "11" && modifiers.child (0).get ("id") == "12"
                   && clip.get ("id") == "2",
                 std::string (modifiers.child (0).child (0).child (0).get ("id")) + " " + std::string (modifiers.child (0).get ("id")));

        const song::ClipPlace p { 2.0, 6.0, 1.0 };
        c.check ("regions: cover all of a clip, a part in the middle, an end, or none of it (touching isn't overlapping, even for a clip of no length)",
                 song::covered (p, 1.0, 7.0) == song::Covered::all && song::covered (p, 2.0, 6.0) == song::Covered::all
                   && song::covered (p, 3.0, 4.0) == song::Covered::middle && song::covered (p, 1.0, 3.0) == song::Covered::end
                   && song::covered (p, 5.0, 8.0) == song::Covered::end && song::covered (p, 6.0, 8.0) == song::Covered::none
                   && song::covered (p, 0.0, 2.0) == song::Covered::none && song::covered ({ 3.0, 3.0, 0.0 }, 2.0, 4.0) == song::Covered::all
                   && song::covered ({ 2.0, 2.0, 0.0 }, 2.0, 4.0) == song::Covered::none);

        song::TreeWriter w (tree);
        song::trimAway (w, clip, 1.0, 3.0);
        auto now = song::placeOf (clip);
        const bool front = now.start == 3.0 && now.end == 6.0 && now.offset == 2.0;
        song::trimAway (w, clip, 5.0, 9.0);
        now = song::placeOf (clip);
        c.check ("regions: a clip trimmed back from one at its front (what's in it staying put), then at its end",
                 front && now.start == 3.0 && now.end == 5.0 && now.offset == 2.0);
    }

    void clipLevelChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TRACK id="1">
              <AUDIOCLIP id="2" start="0.0" length="4.0" offset="0.0"/>
              <MIDICLIP id="3" start="0.0" length="2.0" offset="0.0" speed="2.0"/>
            </TRACK></EDIT>)"));

        // Counts what's written
        struct Counting final : song::Writer
        {
            explicit Counting (Tree& t) : tree (t) {}
            const Node& root() const override           { return tree.root(); }
            void apply (const Op& op, Undo) override    { tree.apply (op); ++writes; }
            Tree& tree;
            int writes = 0;
        } w (tree);

        auto audio = [&tree] () -> const Node& { return tree.root().child (0).child (0); };
        auto midi = [&tree] () -> const Node& { return tree.root().child (0).child (1); };

        song::setClipGain (w, audio(), 0.1f);
        song::setClipGain (w, midi(), 6.0f);
        const auto writes = w.writes;
        song::setClipGain (w, audio(), 0.1f);
        c.check ("clip gains: kept as a float, an audio clip's up to +24, a MIDI clip's volume up to 0, nothing written for the same",
                 audio().get ("gain") == Values::fromDouble ((double) 0.1f) && midi().get ("volDb") == "0.0" && w.writes == writes,
                 std::string (audio().get ("gain")));

        song::setClipGain (w, audio(), 40.0f);
        song::setClipGain (w, midi(), -300.0f);
        c.check ("clip gains: limited", audio().get ("gain") == "24.0" && midi().get ("volDb") == "-100.0");

        song::setFadeIn (w, audio(), 1.0);
        song::setFadeOut (w, audio(), 1.5);
        const bool apart = audio().get ("fadeIn") == "1.0" && audio().get ("fadeOut") == "1.5";
        song::setFadeIn (w, audio(), 3.5);
        c.check ("fades: set, and scaled back together when they'd overlap", apart
                   && Values::getDouble (audio(), "fadeIn", 0) == 3.5 * 4.0 / 5.0 && Values::getDouble (audio(), "fadeOut", 0) == 1.5 * 4.0 / 5.0);

        song::setFadeOut (w, audio(), 10.0);
        const auto in = Values::getDouble (audio(), "fadeIn", 0), out = Values::getDouble (audio(), "fadeOut", 0);
        c.check ("fades: no longer than the clip (the other scaled back with it)",
                 std::abs (out - 4.0 * 4.0 / (4.0 + 2.8)) < 1.0e-12 && std::abs (in + out - 4.0) < 1.0e-12);

        song::setMidiLoop (w, midi(), -1.0, 4.0, 3.0);
        c.check ("MIDI loops: from no earlier than 0, at its own speed, its length in beats kept as it starts looping",
                 midi().get ("loopStartBeats") == "0.0" && midi().get ("loopLengthBeats") == "4.0" && midi().get ("speed") == "1.0"
                   && midi().get ("originalLength") == "3.0" && song::isLooping (midi()));

        song::setMidiLoop (w, midi(), 1.0, 2.0, 9.0);
        c.check ("MIDI loops: a clip already looping keeps its first length", midi().get ("originalLength") == "3.0" && midi().get ("loopStartBeats") == "1.0");

        song::setAudioLoop (w, audio(), 6.0, 20.0, 4.0);
        c.check ("audio loops: within the loop's beats (up to twice them), stretched to the tempo",
                 audio().get ("loopStartBeats") == "4.0" && audio().get ("loopLengthBeats") == "8.0" && audio().get ("autoTempo") == "1"
                   && song::isLooping (audio()));

        song::setAudioLoop (w, audio(), 0.0, 0.0, 4.0);
        c.check ("audio loops: none", ! song::isLooping (audio()));
    }

    void settingAndNoteChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TRACK id="1"><MIDICLIP id="2" section="1" swing="0.5">
              <SEQUENCE><NOTE p="36" b="0.0" l="0.25" v="100" c="0"/><CONTROL b="1.0" type="7" val="64"/></SEQUENCE>
            </MIDICLIP></TRACK></EDIT>)"));

        struct Counting final : song::Writer
        {
            explicit Counting (Tree& t) : inner (t) {}
            const Node& root() const override               { return inner.root(); }
            void apply (const Op& op, Undo u) override      { ++ops; undone += u == Undo::yes ? 1 : 0; inner.apply (op, u); }
            song::TreeWriter inner;
            int ops = 0, undone = 0;
        } w (tree);

        const auto& clip = tree.root().child (0).child (0);
        song::setProperty (w, clip, "swing", "0.5");
        song::setProperty (w, clip, "fills", "0.25", song::Writer::Undo::no);
        song::setProperty (w, clip, "swing", "0.75");
        c.check ("settings: set only when they differ, added on the end, undoing as asked",
                 w.ops == 2 && w.undone == 1 && clip.get ("swing") == "0.75" && clip.positionOf ("fills") == 3);

        song::removeProperty (w, clip, "section");
        song::removeProperty (w, clip, "section");
        c.check ("settings: removed only if there", w.ops == 3 && ! clip.has ("section"));

        const auto& seq = clip.child (0);
        song::replaceNotes (w, seq, { { 38, 1.5, 0.5, 90 }, { 42, 2.0, -1.0, 127, 3 } });
        c.check ("notes: a sequence cleared of everything (last first) and filled in order",
                 seq.numChildren() == 2 && w.ops == 3 + 2 + 2
                   && Xml::write (seq).find (R"(<NOTE p="38" b="1.5" l="0.5" v="90" c="0"/>)") < Xml::write (seq).find (R"(<NOTE p="42" b="2.0" l="0.0" v="127" c="3"/>)")
                   && Xml::write (seq).find (R"(c="3"/>)") != std::string::npos,
                 Xml::write (seq));
    }

    void deviceListChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TRACK id="1"><MIDICLIP id="2"/><PLUGIN type="a" id="3"/><PLUGIN type="b" id="4"/><OUTPUTDEVICES/></TRACK>
            <TRACK id="5"><MIDICLIP id="6"/></TRACK></EDIT>)"));
        song::TreeWriter w (tree);
        const auto& track = tree.root().child (0);
        const auto& empty = tree.root().child (1);

        c.check ("devices: the nth goes before the nth there now; past the last (or below 0), just after the last; with none, on the end",
                 song::deviceSlot (track, 0) == 1 && song::deviceSlot (track, 1) == 2 && song::deviceSlot (track, 2) == 3
                   && song::deviceSlot (track, -1) == 3 && song::deviceSlot (track, 9) == 3 && song::deviceSlot (empty, 0) == 1);

        auto device = std::make_shared<Node> ("PLUGIN");
        device->set ("type", "c");
        device->set ("id", "7");
        auto* in = song::insertDevice (w, track, device, 1);
        c.check ("devices: one put on where it goes", in != nullptr && in->get ("id") == "7" && track.indexOf (*in) == 2);

        // Worked out before it's taken out: second of three to the third's place lands after it
        auto* moved = song::moveDevice (w, track.child (2), track, 2);
        c.check ("devices: moved to where it went before it was taken out",
                 moved != nullptr && moved->get ("id") == "7" && track.child (2).get ("id") == "4" && track.child (3).get ("id") == "7");

        song::moveDevice (w, track.child (3), empty, 0);
        c.check ("devices: moved onto another list", empty.numChildren() == 2 && empty.child (1).get ("id") == "7" && track.numChildren() == 4);

        song::setDeviceEnabled (w, empty.child (1), true);
        const bool setWhenUnset = empty.child (1).get ("enabled") == "1";
        song::setDeviceEnabled (w, empty.child (1), false);
        c.check ("devices: turned on (set even when it was never set) and off", setWhenUnset && empty.child (1).get ("enabled") == "0");
    }

    void tempoEditChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TEMPOSEQUENCE><TEMPO startBeat="0.0" bpm="120.0" curve="1.0"/><TEMPO startBeat="8.0" bpm="90.0" curve="1.0"/>
            <TIMESIG numerator="4" denominator="4" startBeat="0.0"/></TEMPOSEQUENCE></EDIT>)"));
        song::TreeWriter w (tree);
        const auto& seq = tree.root().child (0);

        const bool same = ! song::setTempo (w, seq.child (0), 120.0, 1.0);
        song::setTempo (w, seq.child (0), 500.0, -4.0);
        c.check ("tempo edits: nothing written if nothing changes; otherwise kept within 20 to 300 and -1 to 1",
                 same && seq.child (0).get ("bpm") == "300.0" && seq.child (0).get ("curve") == "-1.0");

        auto* mid = song::insertTempo (w, seq, 4.5, 100.0, 0.25);
        auto* late = song::insertTempo (w, seq, 12.0, 140.0, 0.0);
        c.check ("tempo edits: a new tempo goes just after the one in force on its beat",
                 mid != nullptr && seq.indexOf (*mid) == 1 && mid->get ("startBeat") == "4.5" && mid->get ("bpm") == "100.0"
                   && late != nullptr && seq.indexOf (*late) == 3);

        auto* sig = song::insertTimeSignature (w, seq, 6.4);
        c.check ("tempo edits: a new time signature on the nearest beat, a copy of the one before, after it",
                 sig != nullptr && sig->get ("startBeat") == "6.0" && sig->get ("numerator") == "4" && seq.indexOf (*sig) == 5);

        song::setTimeSignature (w, *sig, 7, 8);
        auto* again = song::insertTimeSignature (w, seq, 5.6);
        auto* copied = song::insertTimeSignature (w, seq, 9.0);
        c.check ("tempo edits: none put where one starts already; set; and copied on",
                 again == &seq.child (5) && seq.child (5).get ("numerator") == "7" && seq.child (5).get ("denominator") == "8"
                   && copied != nullptr && copied->get ("numerator") == "7" && copied->get ("startBeat") == "9.0");

        Tree bare (Xml::read ("<EDIT><TEMPOSEQUENCE/></EDIT>"));
        song::TreeWriter bw (bare);
        auto* first = song::insertTimeSignature (bw, bare.root().child (0), 7.0);
        c.check ("tempo edits: with no time signature yet, a 4/4 from the start",
                 first != nullptr && first->get ("numerator") == "4" && first->get ("denominator") == "4" && first->get ("startBeat") == "0.0");
    }

    void automationPointChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><AUTOMATIONCURVE paramID="volume"><POINT t="1.0" v="0.5" c="0.0"/><POINT t="2.0" v="0.25" c="0.0"/>
            <POINT t="3.0" v="0.75" c="0.0"/></AUTOMATIONCURVE></EDIT>)"));
        song::TreeWriter w (tree);
        const auto& curve = tree.root().child (0);

        c.check ("automation: a point goes just after the last at or before its time",
                 song::pointSlot (curve, 0.5) == 0 && song::pointSlot (curve, 2.0) == 2 && song::pointSlot (curve, 9.0) == 3);

        const auto at = song::addPoint (w, curve, 2.0, 0.1f, 0.5f);
        c.check ("automation: put in where it goes", at == 2 && curve.numChildren() == 4 && curve.child (2).get ("v") == Values::fromDouble ((double) 0.1f)
                                                          && curve.child (2).get ("c") == "0.5");

        // Kept between its neighbours
        const auto kept = song::movePoint (w, curve, 1, 5.0, 0.3f, false);
        c.check ("automation: a point moved is kept between the points either side", kept == 1 && curve.child (1).get ("t") == "2.0");

        // Passing over the points between, which go
        const auto passed = song::movePoint (w, curve, 0, 2.5, 0.9f, true);
        c.check ("automation: and passing over others takes them out", passed == 0 && curve.numChildren() == 2 && curve.child (0).get ("t") == "2.5"
                                                                        && curve.child (1).get ("t") == "3.0");

        song::removePoint (w, curve, 0);
        c.check ("automation: a point taken out", curve.numChildren() == 1 && curve.child (0).get ("t") == "3.0");
    }

    void mackieDeskChecks (Checks& c)
    {
        using mackie::Desk;

        c.check ("Mackie desk: names made to fit a channel's display",
                 Desk::channelName ("Track 12", 6) == "12" && Desk::channelName ("Drums", 6) == "Drums"
                   && Desk::channelName ("A long track name", 6) == "A lng " && Desk::channelName ("Track 1", 7) == "Track 1"
                   && Desk::shortenName ("Track Seven", 7) == "Trk Svn" && Desk::shortenName ("Gr\xc3\xbcn", 7) == "Gr\xc3\xbcn");
        c.check ("Mackie desk: text cut to whole characters that fit, with room for its end",
                 Desk::fitBytes ("Gr\xc3\xbcnes", 6) == "Gr\xc3\xbcn" && Desk::fitBytes ("Gr\xc3\xbc", 4) == "Gr" && Desk::fitBytes ("Bass", 6) == "Bass");

        struct FakeMixer final : mackie::Mixer
        {
            std::vector<mackie::Channel> list;
            std::vector<mackie::Marker> markerList;
            mackie::ShownDevice device;
            mackie::Switches state;
            std::vector<std::vector<std::uint8_t>> sent;
            std::vector<mackie::Action> asked;
            bool song = true;

            bool hasSong() override                         { return song; }
            int numChannels() override                      { return (int) list.size(); }
            mackie::Channel channel (int i) override        { return list[(size_t) i]; }
            float masterFader() override                    { return 0.75f; }
            bool anySoloed() override                       { return false; }
            mackie::Switches switches() override            { return state; }
            mackie::Timecode timecode() override            { return {}; }
            std::vector<mackie::Marker> markers() override  { return markerList; }
            mackie::ShownDevice shownDevice() override      { return device; }
            mackie::Parameter parameter (int i) override    { return { "Param" + std::to_string (i), "50 %", 0.5f }; }
            void levels (int, std::vector<float>&) override {}

            void send (int, const std::uint8_t* d, std::size_t n) override   { sent.emplace_back (d, d + n); }
            void perform (const mackie::Action& a) override                    { asked.push_back (a); }
            bool canChangeSong() override               { return song; }
            bool playsInStop() override                 { return false; }
            bool isScrolling() override                 { return false; }
            bool showsBigInputMeters() override         { return false; }
            int cpuPercent() override                   { return 0; }
            float zeroDbFaderPosition() override        { return 0.75f; }
            std::string describeAuxLevel (float) override   { return "-6.0"; }
            std::uint32_t nowMs() override              { return 1000; }
            void pause (int) override                   {}
            void startTimer (mackie::Timer, int) override   {}
            void stopTimer (mackie::Timer) override     {}
            void displaysChanged() override             {}

            bool sentContains (const std::string& text) const
            {
                for (auto& m : sent)
                    if (std::string (m.begin(), m.end()).find (text) != std::string::npos)
                        return true;

                return false;
            }
        };

        FakeMixer mixer;

        for (int i = 0; i < 20; ++i)
        {
            mackie::Channel ch;
            ch.name = "Track " + std::to_string (i + 1);
            ch.fader = 0.5f;
            mixer.list.push_back (ch);
        }

        Desk desk (mixer);
        desk.start();
        auto press = [&] (std::uint8_t button)
        {
            const std::uint8_t down[] = { 0x90, button, 0x7f }, up[] = { 0x90, button, 0x00 };
            desk.receive (down, 3);
            desk.receive (up, 3);
        };

        desk.follow();      // (the timecode, the first time)
        mixer.sent.clear();
        desk.follow();
        const bool quiet = mixer.sent.empty();
        mixer.list[2].fader = 1.0f;
        desk.follow();
        c.check ("Mackie desk: following sends only what changed (a fader moved)",
                 quiet && mixer.sent.size() == 1 && mixer.sent[0] == std::vector<std::uint8_t> { 0xe2, 0x7f, 0x7f });

        press (0x2f);
        const int afterBank = desk.firstChannel();
        press (0x2f);
        const int atEnd = desk.firstChannel();
        press (0x2e);
        press (0x31);
        c.check ("Mackie desk: banks of eight, and one at a time, not past the last eight channels",
                 afterBank == 8 && atEnd == 12 && desk.firstChannel() == 5);

        mixer.asked.clear();
        const std::uint8_t fader[] = { 0xe1, 0x70, 0x7e };
        desk.receive (fader, 3);
        c.check ("Mackie desk: a fader moved is asked for on the song's channel under it",
                 mixer.asked.size() == 1 && mixer.asked[0].command == mackie::Command::fader && mixer.asked[0].channel == 6);

        mixer.list[6].lights.soloFlashing = true;
        desk.follow();
        mixer.sent.clear();
        desk.blink();
        const auto first = mixer.sent;
        mixer.sent.clear();
        desk.blink();
        auto lit = [] (const std::vector<std::vector<std::uint8_t>>& sent, bool on)
        {
            for (auto& m : sent)
                if (m == std::vector<std::uint8_t> { 0x90, 0x09, (std::uint8_t) (on ? 0x7f : 0x00) })
                    return true;

            return false;
        };
        c.check ("Mackie desk: a flashing solo light flashes", lit (first, true) != lit (mixer.sent, true) && (lit (first, false) || lit (mixer.sent, false)));

        mixer.device = { 42, "Echo", "Vox", 3 };
        desk.follow();
        mixer.sent.clear();
        press (0x2a);
        desk.surface().showDisplays();
        const bool labels = mixer.sentContains ("Param") && mixer.sentContains ("Echo");
        mixer.asked.clear();
        const std::uint8_t first2[] = { 0xb0, 0x10, 0x41 }, third[] = { 0xb0, 0x12, 0x01 };
        desk.receive (first2, 3);
        desk.receive (third, 3);
        c.check ("Mackie desk: a device's parameters on the V-Pots, after its track's and its own name",
                 labels && mixer.asked.size() == 1 && mixer.asked[0].command == mackie::Command::parameter && mixer.asked[0].channel == 0);

        mixer.markerList = { { 3, "Marker 3" }, { 4, "" } };
        mixer.sent.clear();
        press (0x2b);
        desk.surface().showDisplays();
        c.check ("Mackie desk: markers on the displays, \"marker\" shortened, one without a name by its number",
                 mixer.sentContains ("mk 3") && mixer.sentContains ("4"));

        mixer.list[(size_t) desk.firstChannel()].selected = mixer.list[(size_t) desk.firstChannel()].recording = true;
        desk.follow();
        mixer.song = false;
        mixer.sent.clear();
        desk.songChanged();
        auto sentMessage = [&] (std::vector<std::uint8_t> m) { return std::find (mixer.sent.begin(), mixer.sent.end(), m) != mixer.sent.end(); };
        c.check ("Mackie desk: with no song, the selection and record lights go out",
                 sentMessage ({ 0x90, 0x18, 0x00 }) && sentMessage ({ 0x90, 0x00, 0x00 }));
    }

    //==============================================================================
    void midiIntakeChecks (Checks& c)
    {
        using Bytes = std::vector<std::uint8_t>;
        auto msg = [] (Bytes b, double t = 0.0) { MidiMessage m; m.bytes = std::move (b); m.time = t; return m; };
        auto bytesOf = [] (const std::vector<MidiMessage>& list)
        {
            std::vector<Bytes> b;

            for (auto& m : list)
                b.push_back (m.bytes);

            return b;
        };

        MidiIntake intake;
        MidiIntake::Settings plain;
        std::vector<MidiMessage> out;

        intake.sort (msg ({ 0x80, 60, 0 }), 0.0, plain, out);
        c.check ("MIDI intake: a note let go of that wasn't held is ignored", out.empty());

        intake.sort (msg ({ 0x90, 60, 100 }, 1.5), 0.0, plain, out);
        intake.sort (msg ({ 0x90, 60, 90 }, 1.6), 0.0, plain, out);
        c.check ("MIDI intake: a note played again while held is let go of first",
                 bytesOf (out) == std::vector<Bytes> { { 0x90, 60, 100 }, { 0x80, 60, 0 }, { 0x90, 60, 90 } }
                   && out[1].time == 0.0 && out[2].time == 1.6);

        out.clear();
        intake.sort (msg ({ 0x91, 60, 0 }), 0.0, plain, out);
        intake.sort (msg ({ 0x90, 60, 0 }), 0.0, plain, out);
        intake.sort (msg ({ 0x80, 60, 0 }), 0.0, plain, out);
        intake.sort (msg ({ 0xb0, 7, 100 }), 0.0, plain, out);
        c.check ("MIDI intake: notes kept apart by channel, a note-on with no velocity lets go, and anything else goes straight on",
                 bytesOf (out) == std::vector<Bytes> { { 0x90, 60, 0 }, { 0xb0, 7, 100 } });

        // Held to the shortest length
        MidiIntake held;
        MidiIntake::Settings shortest;
        shortest.minimumLengthMs = 30.0;
        out.clear();
        held.sort (msg ({ 0x90, 64, 100 }), 1000.0, shortest, out);
        held.sort (msg ({ 0x80, 64, 0 }), 1010.0, shortest, out);
        c.check ("MIDI intake: a note let go of too soon waits", out.size() == 1 && held.anyWaiting() && held.dueBy (1029.0).empty());
        auto due = held.dueBy (1030.0);
        c.check ("MIDI intake: until it's been held long enough", due.size() == 1 && due[0].bytes == Bytes { 0x80, 64, 0 } && ! held.anyWaiting());
        out.clear();
        held.sort (due[0], 1030.5, shortest, out);
        c.check ("MIDI intake: and then goes on", bytesOf (out) == std::vector<Bytes> { { 0x80, 64, 0 } });

        out.clear();
        held.sort (msg ({ 0x90, 64, 100 }), 2000.0, shortest, out);
        held.sort (msg ({ 0x80, 64, 0 }), 2005.0, shortest, out);
        held.sort (msg ({ 0x90, 64, 80 }), 2010.0, shortest, out);
        c.check ("MIDI intake: a waiting note played again isn't let go of after all, but is before it's played again",
                 ! held.anyWaiting() && bytesOf (out) == std::vector<Bytes> { { 0x90, 64, 100 }, { 0x80, 64, 0 }, { 0x90, 64, 80 } });

        // Times kept by channel and note added together: channel 2's note 63 shares channel 1's note 64
        MidiIntake shared;
        out.clear();
        shared.sort (msg ({ 0x90, 64, 100 }), 0.0, shortest, out);
        shared.sort (msg ({ 0x91, 63, 100 }), 100.0, shortest, out);
        shared.sort (msg ({ 0x80, 64, 0 }), 110.0, shortest, out);
        c.check ("MIDI intake: a note's time shared with another channel's note, as the input always kept them", shared.anyWaiting());

        shortest.minimumLengthMs = 0.0;
        shared.sort (msg ({ 0xb0, 1, 1 }), 120.0, shortest, out);
        c.check ("MIDI intake: no shortest length any more, nothing waits", ! shared.anyWaiting());

        // Filtering and stamping
        MidiIntake::Settings s;
        s.disallowedChannels[2] = true;
        s.noteStart = 36;
        s.noteEnd = 84;
        auto m = msg ({ 0xfe });
        c.check ("MIDI intake: active sensing is dropped", ! MidiIntake::accept (m, 5.0, 0.0, true, s));
        m = msg ({ 0x92, 60, 100 });
        c.check ("MIDI intake: a channel that's not allowed is dropped", ! MidiIntake::accept (m, 5.0, 0.0, true, s));
        m = msg ({ 0x90, 35, 100 });
        auto m2 = msg ({ 0x80, 84, 0 });
        auto m3 = msg ({ 0xb0, 20, 1 });
        c.check ("MIDI intake: notes outside the range are dropped, other messages aren't",
                 ! MidiIntake::accept (m, 5.0, 0.0, true, s) && ! MidiIntake::accept (m2, 5.0, 0.0, true, s) && MidiIntake::accept (m3, 5.0, 0.0, true, s));
        m = msg ({ 0xf0, 1, 0xf7 });
        c.check ("MIDI intake: system messages have no channel to drop them by", MidiIntake::accept (m, 5.0, 0.0, true, s));

        m = msg ({ 0x90, 60, 100 }, 2.0);
        m2 = msg ({ 0x90, 60, 100 }, 0.0);
        m3 = msg ({ 0x90, 60, 100 }, 2.0);
        MidiIntake::accept (m, 5.0, 0.25, true, s);
        MidiIntake::accept (m2, 5.0, 0.25, true, s);
        MidiIntake::accept (m3, 5.0, 0.25, false, s);
        c.check ("MIDI intake: stamped with the driver's time, or now if it has none or the driver's aren't used, then moved",
                 m.time == 2.25 && m2.time == 5.25 && m3.time == 5.25);

        s.fullVelocity = true;
        m = msg ({ 0x90, 60, 3 });
        m2 = msg ({ 0x90, 60, 0 });
        MidiIntake::accept (m, 5.0, 0.0, true, s);
        MidiIntake::accept (m2, 5.0, 0.0, true, s);
        c.check ("MIDI intake: full velocity for every note played", m.bytes[2] == 127 && m2.bytes[2] == 0);
    }

    //==============================================================================
    void midiFileChecks (Checks& c)
    {
        // 120 BPM in 4/4, then 90 BPM in 3/4 from beat 8 (4 seconds in)
        TempoMap tempo ({ { 0.0, 120.0, 1.0f }, { 8.0, 90.0, 1.0f } }, { { 0.0, 4, 4 }, { 8.0, 3, 4 } });

        MidiFile::Part keys { "Keys" }, empty { "Nothing" }, bass { "Bass" };
        keys.events = { { 0.5, { 0x90, 60, 100 } }, { 1.0, { 0x80, 60, 0 } },
                        { 1.0, { 0x91, 62, 90 } },  { 1.0, { 0xb1, 64, 127 } },
                        { 4.5, { 0x91, 64, 80 } },  { 5.0, { 0xf0, 0x7e, 0x7f, 0xf7 } }, { 5.2, { 0xf8 } },
                        { 9.0, { 0x81, 64, 0 } } };
        empty.events = { { 9.5, { 0x90, 70, 100 } } };
        bass.events = { { 0.1, { 0x92, 36, 100 } }, { 0.2, { 0x82, 36, 0 } } };

        auto bytes = MidiFile::write ({ keys, empty, bass }, tempo, 0.5, 6.0, "Song");

        // Read it back: each track's events as (tick, bytes)
        struct Read { int64_t tick; std::vector<uint8_t> bytes; };
        std::vector<std::vector<Read>> tracks;
        size_t pos = 14;
        bool ok = bytes.size() > 14 && std::string (bytes.begin(), bytes.begin() + 4) == "MThd"
                  && bytes[9] == 1 && ((bytes[12] << 8) | bytes[13]) == 960;
        const int numTracks = ok ? (bytes[10] << 8) | bytes[11] : 0;

        auto varLength = [&] (size_t& i)
        {
            uint32_t v = 0;

            while (i < bytes.size())
            {
                auto b = bytes[i++];
                v = (v << 7) | (b & 0x7f);

                if ((b & 0x80) == 0)
                    break;
            }

            return v;
        };

        for (int t = 0; ok && t < numTracks; ++t)
        {
            ok = pos + 8 <= bytes.size() && std::string (bytes.begin() + (long) pos, bytes.begin() + (long) pos + 4) == "MTrk";
            const auto length = ok ? (size_t) ((bytes[pos + 4] << 24) | (bytes[pos + 5] << 16) | (bytes[pos + 6] << 8) | bytes[pos + 7]) : 0;
            auto i = pos + 8;
            const auto end = i + length;
            int64_t tick = 0;
            tracks.emplace_back();

            while (ok && i < end)
            {
                tick += varLength (i);
                const auto status = bytes[i];
                size_t size = 0;

                if (status == 0xff)
                {
                    auto j = i + 2;
                    const auto dataLength = varLength (j);
                    size = (j - i) + dataLength;
                }
                else if (status == 0xf0)
                {
                    auto j = i + 1;
                    const auto dataLength = varLength (j);
                    size = (j - i) + dataLength;
                }
                else
                {
                    size = ((status & 0xf0) == 0xc0 || (status & 0xf0) == 0xd0) ? 2 : 3;
                }

                tracks.back().push_back ({ tick, std::vector<uint8_t> (bytes.begin() + (long) i, bytes.begin() + (long) (i + size)) });
                i += size;
            }

            ok = ok && i == end;
            pos = end;
        }

        c.check ("MIDI file: a type 1 file, 960 ticks a quarter note, a track for the song and one for each part with anything in the time", ok && numTracks == 2 && pos == bytes.size());

        if (! ok || tracks.size() != 2)
            return;

        auto dump = [] (const std::vector<Read>& track)
        {
            std::string d;

            for (auto& r : track)
            {
                d += std::to_string (r.tick) + ":";

                for (auto b : r.bytes)
                {
                    char hex[4];
                    std::snprintf (hex, sizeof (hex), "%02x", b);
                    d += hex;
                }

                d += " ";
            }

            return d;
        };

        auto has = [] (const std::vector<Read>& track, int64_t tick, std::vector<uint8_t> b)
        {
            return std::any_of (track.begin(), track.end(), [&] (const Read& r) { return r.tick == tick && r.bytes == b; });
        };

        // The song: from 0.5 s (a quarter note in), 120 BPM (500000 us) and 4/4 at its start; 90 BPM in 3/4 at 4 s, 7 quarter notes later
        c.check ("MIDI file: the song's title, time signatures and tempos, counted from where it starts",
                 has (tracks[0], 0, { 0xff, 0x03, 4, 'S', 'o', 'n', 'g' }) && has (tracks[0], 0, { 0xff, 0x58, 4, 4, 2, 24, 8 })
                 && has (tracks[0], 0, { 0xff, 0x51, 3, 0x07, 0xa1, 0x20 })
                 && has (tracks[0], 7 * 960, { 0xff, 0x58, 4, 3, 2, 24, 8 }) && has (tracks[0], 7 * 960, { 0xff, 0x51, 3, 0x0a, 0x2c, 0x2b }), dump (tracks[0]));

        {
            TempoMap ramp ({ { 0.0, 100.0, 0.0f }, { 4.0, 140.0, 1.0f } }, { { 0.0, 4, 4 } });
            MidiFile::Part one { "One" };
            one.events = { { 0.0, { 0x90, 60, 100 } } };
            auto rampBytes = MidiFile::write ({ one }, ramp, 0.0, 10.0, "Ramp");
            int tempos = 0;

            for (size_t i = 0; i + 2 < rampBytes.size(); ++i)
                tempos += rampBytes[i] == 0xff && rampBytes[i + 1] == 0x51 && rampBytes[i + 2] == 3 ? 1 : 0;

            c.check ("MIDI file: a tempo that ramps is written as the steps it's played in", tempos >= 16, std::to_string (tempos));
        }

        // Keys: named; its note at 0.5 s at tick 0; 1 s is a quarter note in; 4.5 s is 7 quarter notes plus 0.5 s at 90 BPM (0.75 of one); held at 6 s, let go there
        const int64_t at45 = 7 * 960 + 720, at6 = 7 * 960 + 3 * 960;
        c.check ("MIDI file: a part's notes, controllers and system exclusive where they were played, what's held let go at the end, and nothing outside the time",
                 has (tracks[1], 0, { 0xff, 0x03, 4, 'K', 'e', 'y', 's' }) && has (tracks[1], 0, { 0x90, 60, 100 }) && has (tracks[1], 960, { 0x80, 60, 0 })
                 && has (tracks[1], 960, { 0x91, 62, 90 }) && has (tracks[1], 960, { 0xb1, 64, 127 }) && has (tracks[1], at45, { 0x91, 64, 80 })
                 && has (tracks[1], at45 + 720, { 0xf0, 3, 0x7e, 0x7f, 0xf7 }) && has (tracks[1], at6, { 0x81, 62, 0 }) && has (tracks[1], at6, { 0x81, 64, 0 })
                 && tracks[1].size() == 10 && MidiFile::countNotes ({ keys, empty, bass }, 0.5, 6.0) == 3, dump (tracks[1]));
    }

    void ditherChecks (Checks& c)
    {
        c.check ("quantise: rounded to the nearest step, held in range",
                 quantise (0.0f, 16, nullptr) == 0 && quantise (1.0f / 32768.0f, 16, nullptr) == 1
                 && quantise (1.49f / 32768.0f, 16, nullptr) == 1 && quantise (1.51f / 32768.0f, 16, nullptr) == 2
                 && quantise (-1.49f / 32768.0f, 16, nullptr) == -1 && quantise (-1.51f / 32768.0f, 16, nullptr) == -2
                 && quantise (1.0f, 16, nullptr) == 32767 && quantise (-1.0f, 16, nullptr) == -32768 && quantise (3.0f, 24, nullptr) == 8388607
                 && quantise (-3.0f, 8, nullptr) == -128 && quantise (0.5f, 24, nullptr) == 4194304);

        // Dithered: no offset, the error a step's TPDF noise plus rounding (a quarter of a step squared)
        Dither d (0);
        std::mt19937 rng (3);
        std::uniform_real_distribution<float> u (-0.01f, 0.01f);
        double sum = 0.0, squares = 0.0;
        const int n = 400000;
        bool silentStaysSilent = true;

        for (int i = 0; i < n; ++i)
        {
            const auto x = u (rng);
            const auto e = (double) quantise (x, 16, &d) - (double) x * 32768.0;
            sum += e;
            squares += e * e;
            silentStaysSilent = silentStaysSilent && quantise (0.0f, 16, &d) == 0;
        }

        const auto mean = sum / n, variance = squares / n - mean * mean;
        c.check ("dither: no offset, and as much noise as triangular dither of a step adds, no more", std::abs (mean) < 0.01 && variance > 0.24 && variance < 0.26 && silentStaysSilent,
                 std::to_string (mean) + " " + std::to_string (variance));

        // The same every time; channels apart
        Dither a (0), b (0), other (1);
        bool same = true, apart = false;

        for (int i = 0; i < 1000; ++i)
        {
            const auto x = a.next(), y = b.next(), z = other.next();
            same = same && x == y && x >= -1.0 && x <= 1.0;
            apart = apart || x != z;
        }

        c.check ("dither: the same noise every time, a different noise on each channel", same && apart);
    }

    void audioWriterChecks (Checks& c, const std::string& folder)
    {
        auto readFile = [] (const std::string& path)
        {
            std::ifstream in (path, std::ios::binary);
            return std::vector<uint8_t> ((std::istreambuf_iterator<char> (in)), std::istreambuf_iterator<char>());
        };

        auto le32 = [] (const std::vector<uint8_t>& b, size_t i) { return (uint32_t) (b[i] | (b[i + 1] << 8) | (b[i + 2] << 16) | ((uint32_t) b[i + 3] << 24)); };
        auto le16 = [] (const std::vector<uint8_t>& b, size_t i) { return (uint32_t) (b[i] | (b[i + 1] << 8)); };
        auto be32 = [] (const std::vector<uint8_t>& b, size_t i) { return (uint32_t) (((uint32_t) b[i] << 24) | (b[i + 1] << 16) | (b[i + 2] << 8) | b[i + 3]); };
        auto is = [] (const std::vector<uint8_t>& b, size_t i, const char* tag) { return i + 4 <= b.size() && std::memcmp (b.data() + i, tag, 4) == 0; };

        // Finds a chunk: its data's offset, or 0
        auto findChunk = [&] (const std::vector<uint8_t>& b, const char* tag, bool big)
        {
            for (size_t i = 12; i + 8 <= b.size();)
            {
                const auto size = big ? be32 (b, i + 4) : le32 (b, i + 4);

                if (is (b, i, tag))
                    return i + 8;

                i += 8 + size + (size & 1);
            }

            return (size_t) 0;
        };

        const float left[] { 0.0f, 0.5f, -0.25f, 1.0f, -1.0f }, right[] { 0.1f, -0.1f, 0.0f, 0.75f, 2.0f };
        const float* stereo[] { left, right };

        {
            AudioWriters::Options o;
            o.bitDepth = 16;
            o.timeReference = 48000;
            o.hasTimeReference = true;
            o.tags = { { "title", "Song" }, { "artist", "Band" }, { "trackNumber", "3" } };
            std::string error;
            const auto path = folder + "/16.wav";
            auto w = AudioWriters::wav (path, o, error);
            bool ok = w != nullptr && w->write (stereo, 3) && w->write (stereo, 0);
            const float* rest[] { left + 3, right + 3 };
            ok = ok && w->write (rest, 2);
            AudioWriter::Loudness l;
            l.integratedLufs = -14.25; l.truePeakDb = -1.0; l.rangeLu = 6.5; l.maxMomentaryLufs = -9.0; l.maxShortTermLufs = -11.0;
            w->setLoudness (l);
            ok = ok && w->close();
            auto b = readFile (path);
            const auto fmt = findChunk (b, "fmt ", false), data = findChunk (b, "data", false), bext = findChunk (b, "bext", false), list = findChunk (b, "LIST", false);

            ok = ok && is (b, 0, "RIFF") && le32 (b, 4) == b.size() - 8 && is (b, 8, "WAVE") && fmt > 0 && data > 0
                 && le16 (b, fmt) == 1 && le16 (b, fmt + 2) == 2 && le32 (b, fmt + 4) == 44100 && le16 (b, fmt + 12) == 4 && le16 (b, fmt + 14) == 16
                 && le32 (b, data - 4) == 20;

            std::vector<int16_t> samples;
            for (size_t i = 0; ok && i < 10; ++i)
                samples.push_back ((int16_t) le16 (b, data + 2 * i));

            const std::vector<int16_t> expected { 0, 3277, 16384, -3277, -8192, 0, 32767, 24576, -32768, 32767 };
            c.check ("WAV: a 16-bit file, its header and samples, rounded and held in range", ok && samples == expected);

            c.check ("WAV: a broadcast chunk with the time reference and the loudness (version 2, in hundredths)",
                     bext > 0 && le32 (b, bext + 338) == 48000 && le16 (b, bext + 346) == 2 && (int16_t) le16 (b, bext + 412) == -1425
                     && le16 (b, bext + 414) == 650 && (int16_t) le16 (b, bext + 416) == -100);

            std::string info (b.begin() + (long) list, b.begin() + (long) list + (long) le32 (b, list - 4));
            c.check ("WAV: the tags in a LIST INFO chunk",
                     list > 0 && is (b, list, "INFO") && info.find (std::string ("INAM\x05\0\0\0Song\0", 13)) != std::string::npos
                     && info.find (std::string ("IART\x05\0\0\0Band\0", 13)) != std::string::npos && info.find (std::string ("ITRK\x02\0\0\0" "3\0", 10)) != std::string::npos);
        }

        {
            AudioWriters::Options o;
            o.bitDepth = 32;
            o.numChannels = 6;
            o.channelMask = 0x3f;
            o.sampleRate = 48000.0;
            std::string error;
            const auto path = folder + "/float.wav";
            auto w = AudioWriters::wav (path, o, error);
            const float* six[] { left, right, left, right, left, right };
            bool ok = w != nullptr && w->write (six, 5) && w->close();
            auto b = readFile (path);
            const auto fmt = findChunk (b, "fmt ", false), data = findChunk (b, "data", false);
            float back = 0.0f;
            if (data > 0) { auto v = le32 (b, data + 4 * 6 * 4 + 4); std::memcpy (&back, &v, 4); }
            ok = ok && fmt > 0 && le16 (b, fmt) == 0xfffe && le16 (b, fmt + 14) == 32 && le32 (b, fmt + 20) == 0x3f && le32 (b, fmt + 24) == 3
                 && le32 (b, data - 4) == 5 * 6 * 4 && back == 2.0f && findChunk (b, "bext", false) == 0;
            c.check ("WAV: 32-bit is float, with a channel mask in an extensible header when it has a layout", ok);
        }

        {
            AudioWriters::Options o;
            o.bitDepth = 8;
            std::string error;
            auto w = AudioWriters::wav (folder + "/8.wav", o, error);
            bool ok = w != nullptr && w->write (stereo, 3) && w->close();
            auto b = readFile (folder + "/8.wav");
            const auto data = findChunk (b, "data", false);
            ok = ok && data > 0 && b[data] == 128 && b[data + 2] == 192 && b[data + 4] == 96 && le32 (b, data - 4) == 6;
            c.check ("WAV: 8-bit samples are unsigned", ok);

            std::string why;
            o.bitDepth = 12;
            c.check ("WAV: a bit depth it can't write is refused, saying so", AudioWriters::wav (folder + "/12.wav", o, why) == nullptr && ! why.empty());
        }

        {
            AudioWriters::Options o;
            o.bitDepth = 24;
            o.tags = { { "title", "Song" }, { "comment", "Odd" } };
            std::string error;
            const auto path = folder + "/24.aif";
            auto w = AudioWriters::aiff (path, o, error);
            bool ok = w != nullptr && w->write (stereo, 5) && w->close();
            auto b = readFile (path);
            const auto comm = findChunk (b, "COMM", true), ssnd = findChunk (b, "SSND", true), name = findChunk (b, "NAME", true), anno = findChunk (b, "ANNO", true);
            const uint8_t rate44100[10] { 0x40, 0x0e, 0xac, 0x44, 0, 0, 0, 0, 0, 0 };
            ok = ok && is (b, 0, "FORM") && be32 (b, 4) == b.size() - 8 && is (b, 8, "AIFF") && comm > 0 && ssnd > 0
                 && ((b[comm] << 8) | b[comm + 1]) == 2 && be32 (b, comm + 2) == 5 && ((b[comm + 6] << 8) | b[comm + 7]) == 24
                 && std::memcmp (b.data() + comm + 8, rate44100, 10) == 0 && be32 (b, ssnd - 4) == 8 + 5 * 2 * 3
                 // 0.5 on the left of the second frame: 0x400000, big-endian
                 && b[ssnd + 8 + 6] == 0x40 && b[ssnd + 8 + 7] == 0 && b[ssnd + 8 + 8] == 0
                 && name > 0 && std::string (b.begin() + (long) name, b.begin() + (long) name + 4) == "Song"
                 && anno > 0 && std::string (b.begin() + (long) anno, b.begin() + (long) anno + 3) == "Odd";
            c.check ("AIFF: a 24-bit file, its header, its rate as an 80-bit float, big-endian samples and its tags", ok);

            o.bitDepth = 32;
            auto f = AudioWriters::aiff (folder + "/32.aif", o, error);
            ok = f != nullptr && f->write (stereo, 5) && f->close();
            auto fb = readFile (folder + "/32.aif");
            const auto fcomm = findChunk (fb, "COMM", true);
            c.check ("AIFF: 32-bit is float, in an AIFF-C", ok && is (fb, 8, "AIFC") && findChunk (fb, "FVER", true) > 0 && fcomm > 0 && is (fb, fcomm + 18, "fl32"));
        }
    }

    void markerChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT>
              <MARKERTRACK id="1">
                <MARKERCLIP id="20" name="Chorus" start="5.0" length="2.0" markerID="2"/>
                <MARKERCLIP id="21" name="Verse" start="2.0" length="2.0" markerID="1"/>
              </MARKERTRACK>
              <MASTERTRACK id="2"/>
            </EDIT>)"));
        song::TreeWriter w (tree);
        auto& root = tree.root();

        auto markers = song::markersOf (root);
        c.check ("markers: read in time order, numbered and named", markers.size() == 2 && markers[0].number == 1 && markers[0].name == "Verse"
                   && markers[1].number == 2 && markers[1].start == 5.0 && markers[1].length == 2.0);
        c.check ("markers: found by number", song::markerNumbered (root, 2) == markers[1].node && song::markerNumbered (root, 3) == nullptr);
        c.check ("markers: the next and previous more than a millisecond away", song::markerAfter (root, 2.0) == markers[1].node
                   && song::markerAfter (root, 4.9995) == nullptr && song::markerBefore (root, 5.0) == markers[0].node
                   && song::markerBefore (root, 2.0005) == nullptr);
        c.check ("markers: the lowest number free", song::nextMarkerNumber (root) == 3 && song::nextMarkerNumber (root, 0) == 0);

        auto* added = song::addMarker (w, root, 3.0, 2.0, "Bridge", 3, true);
        markers = song::markersOf (root);
        c.check ("markers: one added keeps to bars and beats, in its place among the others", added != nullptr && markers.size() == 3
                   && markers[1].node == added && markers[1].number == 3 && added->get ("sync") == "0" && added->get ("name") == "Bridge"
                   && added->properties()[5].name == "markerID" && added->get ("speed") == "1.0"
                   && added->get ("id") == "22");

        auto* fixed = song::addMarker (w, root, 9.0, 2.0, "End", -1, false);
        c.check ("markers: one that stays put in time, given the lowest number free", fixed != nullptr && fixed->get ("sync") == "1"
                   && fixed->get ("markerID") == "4");

        auto* tied = song::addMarker (w, root, 2.0, 2.0, "Also verse", 9, true);
        markers = song::markersOf (root);
        c.check ("markers: two at the same time in the song's order, the next after them the first", tied != nullptr
                   && markers[0].number == 1 && markers[1].node == tied && song::markerAfter (root, 1.0) == markers[0].node);

        {
            Tree clips (Xml::read (R"(<EDIT>
                  <TRACK id="5"><MIDICLIP id="6" name="a"/><CLIPSLOTS><CLIPSLOT id="7"><AUDIOCLIP id="8" name="b"/></CLIPSLOT></CLIPSLOTS></TRACK>
                </EDIT>)"));
            auto* onTrack = song::clipWithId (clips.root(), 6);
            auto* inSlot = song::clipWithId (clips.root(), 8);
            c.check ("clips: found by id, on a track and in a slot, and not a track or slot of the same id",
                     onTrack != nullptr && onTrack->get ("name") == "a" && inSlot != nullptr && inSlot->get ("name") == "b"
                       && song::clipWithId (clips.root(), 5) == nullptr && song::clipWithId (clips.root(), 7) == nullptr);
        }

        Tree none (Xml::read ("<EDIT><MASTERTRACK id=\"2\"/></EDIT>"));
        song::TreeWriter nw (none);
        c.check ("markers: none without a marker track", song::markersOf (none.root()).empty()
                   && song::addMarker (nw, none.root(), 1.0, 2.0, "x", 1, true) == nullptr);
    }

    void laneChecks (Checks& c)
    {
        Tree tree (Xml::read (R"x(<EDIT><TRACK id="1">
              <MIDICLIP id="2" name="n" start="0" length="4">
                <SEQUENCE><NOTE p="60" b="0.0" l="1.0" v="100" c="0"/>
                  <CONTROL b="2.0" type="1" val="512"/><CONTROL b="1.0" type="1" val="256"/><CONTROL b="1.0" type="11" val="9"/><CONTROL b="1.0" type="1" val="128"/></SEQUENCE>
              </MIDICLIP>
              <AUTOMATIONCURVE paramID="volume"><POINT t="1.0" v="0.25" c="0.0"/><POINT t="3.0" v="0.75" c="0.0"/></AUTOMATIONCURVE>
            </TRACK></EDIT>)x"));
        song::TreeWriter w (tree);
        auto seq = [&] () -> const Node& { return tree.root().child (0).child (0).child (0); };

        auto mod = song::controllersOf (seq(), 1);
        c.check ("lanes: a controller's changes in order of beat, those on one beat as the song holds them", mod.size() == 3 && mod[0].value == 256
                   && mod[1].value == 128 && mod[2].beat == 2.0);

        song::setVelocity (w, seq().child (0), 300);
        c.check ("lanes: a velocity no higher than 127", seq().child (0).get ("v") == "127");

        song::addController (w, seq(), 3.5, 1, 1024);
        c.check ("lanes: a controller change added at the end", seq().numChildren() == 6 && seq().child (5).get ("b") == "3.5" && seq().child (5).get ("type") == "1"
                   && seq().child (5).get ("val") == "1024");

        song::setController (w, seq().child (5), -1.0, 2048);
        c.check ("lanes: a change moved no earlier than the start, and its value", seq().child (5).get ("b") == "0.0" && seq().child (5).get ("val") == "2048");

        song::removeControllersBetween (w, seq(), 1, 1.0, 2.0);
        c.check ("lanes: a controller's changes from one beat up to another taken out, others kept", song::controllersOf (seq(), 1).size() == 2
                   && song::controllersOf (seq(), 11).size() == 1);

        song::removeController (w, seq().child (1));
        c.check ("lanes: a change taken out", song::controllersOf (seq(), 1).size() == 1);

        auto& curve = tree.root().child (0).child (1);
        const auto a = song::automationOf (curve);
        AutomationReader reader;
        c.check ("lanes: a curve's points as the engine plays them", a.points.size() == 2 && a.points[1].time == 3.0 && std::abs (reader.valueAt (a, 2.0) - 0.5f) < 1e-6f);

        song::clearPoints (w, curve);
        c.check ("lanes: a curve cleared", curve.numChildren() == 0);
    }

    void noteEditChecks (Checks& c)
    {
        Tree tree (Xml::read (R"x(<EDIT><TRACK id="1">
              <MIDICLIP id="2" name="n" start="1" length="4" offset="0.5">
                <SEQUENCE><NOTE p="60" b="1.0" l="1.0" v="100" c="0"/><NOTE p="64" b="6.0" l="3.0" v="90" c="0"/><CONTROL b="1.0" type="7" val="64"/></SEQUENCE>
              </MIDICLIP>
              <MIDICLIP id="3" name="l" start="4" length="4" loopStartBeats="1" loopLengthBeats="2">
                <SEQUENCE><NOTE p="67" b="1.5" l="1.0" v="100" c="0"/><NOTE p="69" b="0.5" l="1.0" v="100" c="0"/></SEQUENCE>
              </MIDICLIP>
            </TRACK></EDIT>)x"));
        const TempoMap tempo;    // 120 BPM: a beat is half a second

        struct Counting final : song::Writer
        {
            explicit Counting (Tree& t) : inner (t) {}
            const Node& root() const override               { return inner.root(); }
            void apply (const Op& op, Undo u) override      { ++ops; inner.apply (op, u); }
            song::TreeWriter inner;
            int ops = 0;
        } w (tree);

        auto& clip = tree.root().child (0).child (0);
        auto seq = [&] () -> const Node& { return *song::MidiClip { tree.root().child (0).child (0) }.sequence(); };

        // The first clip plays from beat 2 to 10 of the song, what it plays starting a beat
        // before it: its notes at 1 to 2 (cut to start at 1, its start) and 6 to 9
        c.check ("note edits: where what a clip plays would start", song::beatsOf (clip, tempo).contentStart == 1.0);

        std::vector<song::PlayedNote> played;
        song::playedNotes (clip, tempo, 0.0, 0.0, 100.0, played);
        c.check ("played notes: each where it sounds, cut at the clip's ends", played.size() == 2 && played[0].start == 1.0 && played[0].length == 1.0
                   && played[1].start == 6.0 && played[1].length == 3.0 && played[1].pitch == 64);

        played.clear();
        song::playedNotes (clip, tempo, 10.0, 15.5, 100.0, played);
        c.check ("played notes: moved into another clip's beats, only those sounding in view", played.size() == 1 && played[0].start == 16.0);

        // The looped clip: beats 8 to 16 in the song, a loop of beats 1 to 3 repeating every 2
        // beats: the note at 1.5 plays each pass (the tail of the pass before sounding at the
        // start), cut at the clip's ends; the one at 0.5, outside the loop, never
        played.clear();
        song::playedNotes (tree.root().child (0).child (1), tempo, 0.0, 0.0, 100.0, played);
        c.check ("played notes: a loop's notes, once a pass, cut at the clip's ends", played.size() == 5 && played[0].start == 0.0 && played[0].length == 0.5
                   && played[1].start == 1.5 && played[4].start == 7.5 && played[4].length == 0.5 && played[2].pitch == 67);

        song::setNote (w, seq().child (0), 62, 2.0, 1.0);
        c.check ("note edits: a note moved and its pitch changed, only what changed written", w.ops == 2 && seq().child (0).get ("b") == "2.0"
                   && seq().child (0).get ("p") == "62" && seq().child (0).get ("l") == "1.0");

        song::setNote (w, seq().child (0), 200, -3.0, 0.0);
        c.check ("note edits: no earlier than the start, a tick at least, pitch 0 to 127", seq().child (0).get ("b") == "0.0"
                   && std::abs (song::Note { seq().child (0) }.lengthBeats() - 1.0 / 960.0) < 1e-12 && seq().child (0).get ("p") == "127");

        song::removeNote (w, seq().child (1));
        c.check ("note edits: a note taken out, the controller kept", seq().numChildren() == 2 && seq().child (1).hasType ("CONTROL"));
    }

    void clipBeatsChecks (Checks& c)
    {
        Tree tree (Xml::read (R"x(<EDIT>
              <TRACK id="10" name="Keys">
                <MIDICLIP id="20" name="a" start="2" length="4" offset="0.5" loopStartBeats="1" loopLengthBeats="2"/>
                <AUDIOCLIP id="21" name="b" start="1" length="3" offset="0.25" loopStart="0.5" loopLength="1"/>
                <AUDIOCLIP id="22" name="c" start="1" length="3" autoTempo="1" loopStartBeats="0.5" loopLengthBeats="3"/>
              </TRACK>
            </EDIT>)x"));
        const TempoMap tempo;    // 120 BPM: a beat is half a second
        auto& track = tree.root().child (0);
        const auto a = song::beatsOf (track.child (0), tempo), b = song::beatsOf (track.child (1), tempo), d = song::beatsOf (track.child (2), tempo);

        c.check ("clip beats: a MIDI clip where it lies, its offset and loop in beats", a.start == 4.0 && a.end == 12.0 && a.offset == 1.0 && a.loopStart == 1.0 && a.loopLength == 2.0);
        c.check ("clip beats: an audio clip that doesn't follow the tempo loops in seconds, counted in beats", b.start == 2.0 && b.end == 8.0 && b.offset == 0.5
                   && b.loopStart == 1.0 && b.loopLength == 2.0);
        c.check ("clip beats: one that follows the tempo loops in beats", d.loopStart == 0.5 && d.loopLength == 3.0);

        song::TreeWriter w (tree);
        song::setClipMuted (w, track.child (0), true);
        const bool muted = song::Clip { track.child (0) }.disabled();
        song::setClipMuted (w, track.child (0), false);
        c.check ("clip beats: a clip muted and unmuted", muted && ! song::Clip { track.child (0) }.disabled());
    }

    void trackOutputChecks (Checks& c)
    {
        Tree tree (Xml::read (R"x(<EDIT>
              <TRACK id="10" name="Drums"><OUTPUTDEVICES><DEVICE name="track 3"/></OUTPUTDEVICES></TRACK>
              <TRACK id="11" name="Bass"><OUTPUTDEVICES><DEVICE name="track 3 (Bus)"/></OUTPUTDEVICES></TRACK>
              <TRACK id="12" name="Bus"><OUTPUTDEVICES><DEVICE name="(default audio output)"/></OUTPUTDEVICES></TRACK>
              <MASTERTRACK id="2"/>
            </EDIT>)x"));
        song::TreeWriter w (tree);
        auto output = [&] (size_t i) { return std::string (tree.root().child (i).firstChild ("OUTPUTDEVICES")->firstChild ("DEVICE")->get ("name")); };

        song::insertAudioTrack (w, nullptr, nullptr, false);
        c.check ("track outputs: a track added in front, those going to the bus still go there", output (1) == "track 4" && output (2) == "track 4"
                   && output (3) == "(default audio output)");

        song::moveTrack (w, tree.root().child (3), nullptr, nullptr);
        c.check ("track outputs: the bus moved to the top, they follow it", tree.root().child (1).get ("name") == "Bus" && output (2) == "track 2" && output (3) == "track 2");

        song::deleteTrack (w, tree.root().child (1));
        c.check ("track outputs: the bus taken out, they go to the song's output", output (1).empty() && output (2).empty());
    }

    void audioFileChecks (Checks& c, const std::string& folder)
    {
        using M = std::map<std::string, std::string>;
        const double rate = 48000.0;

        // A WAV's ACID chunk: two bars of 4/4 over 4 s is 120 BPM
        {
            auto l = loopInfoFrom (FileKind::wav, M { { "acid beats", "8" }, { "acid numerator", "4" }, { "acid denominator", "4" },
                                                      { "acid root set", "1" }, { "acid root note", "62" } }, rate, 4 * 48000);
            c.check ("loop info: a WAV's ACID chunk, its beats, time and root", l.numBeats == 8.0 && l.numerator == 4 && l.denominator == 4
                       && l.rootNote == 62 && ! l.oneShot && std::abs (l.bpm - 120.0) < 1e-9 && l.isLoopable());
            c.check ("loop info: beats a second over its markers", std::abs (l.beatsPerSecond (rate, 4 * 48000) - 2.0) < 1e-12
                       && LoopInfo().beatsPerSecond (0.0, 0) == 2.0);
        }

        // A WAV's sampler chunk's unity note isn't its key (it's middle C by default); another
        // format's is
        c.check ("loop info: a WAV's sampler chunk doesn't give its key; another format's does",
                 loopInfoFrom (FileKind::wav, M { { "acid beats", "4" }, { "MidiUnityNote", "57" } }, rate, 48000).rootNote == -1
                  && loopInfoFrom (FileKind::wav, M { { "acid root set", "1" }, { "acid root note", "64" }, { "MidiUnityNote", "57" } }, rate, 48000).rootNote == 64
                  && loopInfoFrom (FileKind::flac, M { { "MidiUnityNote", "50" } }, rate, 48000).rootNote == 50);

        c.check ("loop info: a one-shot isn't loopable",
                 ! loopInfoFrom (FileKind::wav, M { { "acid beats", "4" }, { "acid numerator", "4" }, { "acid denominator", "4" }, { "acid one shot", "1" } }, rate, 48000).isLoopable());

        // An AIFF's loop chunk, and its tags
        {
            auto l = loopInfoFrom (FileKind::aiff, M { { "apple beats", "16" }, { "apple numerator", "3" }, { "apple denominator", "4" },
                                                       { "apple root set", "1" }, { "apple root note", "48" }, { "apple tag", "drums;dry" }, { "apple key", "minor" } }, rate, 8 * 48000);
            c.check ("loop info: an AIFF's loop chunk and tags", l.numBeats == 16.0 && l.numerator == 3 && l.denominator == 4 && l.rootNote == 48
                       && std::abs (l.bpm - 120.0) < 1e-9 && l.tags == std::vector<std::string> { "drums", "dry", "minor" });
        }

        // What's selected: in order, each once, told of each change (and only a change)
        {
            using K = Selection::Kind;
            struct Counter : Selection::Listener { int n = 0; void selectionChanged (const Selection&) override { ++n; } } heard;
            Selection sel;
            sel.addListener (&heard);
            const Selection::Item t1 { K::track, 1 }, t2 { K::track, 2 }, c5 { K::clip, 5 }, d9 { K::device, 9 };

            sel.selectOnly ({ c5, t1, c5, t2 });
            const bool ordered = sel.all() == std::vector<Selection::Item> { c5, t1, t2 } && heard.n == 1;
            sel.selectOnly ({ c5, t1, t2 });
            const bool sameIsQuiet = heard.n == 1;
            sel.add (d9);
            sel.add (t1);
            const bool added = sel.size() == 4 && sel.all().back() == d9 && heard.n == 2;
            const bool kinds = sel.ofKind (K::track) == std::vector<Selection::Item> { t1, t2 } && sel.first (K::clip) == c5
                                && ! sel.first (K::modulator).has_value() && sel.isSelected (d9) && ! sel.isSelected ({ K::clip, 1 });
            sel.remove (t1);
            sel.remove (t1);
            const bool removed = ! sel.isSelected (t1) && heard.n == 3;
            sel.keepOnly ([] (const Selection::Item& i) { return i.kind != K::device; });
            sel.keepOnly ([] (const Selection::Item&) { return true; });
            const bool kept = sel.all() == std::vector<Selection::Item> { c5, t2 } && heard.n == 4;
            sel.removeListener (&heard);
            sel.clear();
            const bool cleared = sel.empty() && heard.n == 4;
            c.check ("selection: in order, each once, a change heard once", ordered && sameIsQuiet && added);
            c.check ("selection: by kind, taken out, kept to what's in the song, cleared", kinds && removed && kept && cleared);
        }

        // A track without a name shows its number among those of its kind
        {
            Node song ("EDIT");
            auto& bass = song.insert (std::make_unique<Node> ("TRACK"));
            bass.set ("name", "Bass");
            auto& folder = song.insert (std::make_unique<Node> ("FOLDERTRACK"));
            auto& inFolder = folder.insert (std::make_unique<Node> ("TRACK"));
            auto& last = song.insert (std::make_unique<Node> ("TRACK"));
            auto& submix = song.insert (std::make_unique<Node> ("FOLDERTRACK"));
            submix.insert (std::make_unique<Node> ("PLUGIN")).set ("type", "volume");
            auto& vcaOnly = song.insert (std::make_unique<Node> ("FOLDERTRACK"));
            vcaOnly.insert (std::make_unique<Node> ("PLUGIN")).set ("type", "vca");
            c.check ("song: a track without a name is \"Track N\", a folder \"Folder N\" or \"Submix N\"",
                     song::Track { bass }.displayName() == "Bass" && song::Track { inFolder }.displayName() == "Track 2"
                       && song::Track { last }.displayName() == "Track 3" && song::Track { folder }.displayName() == "Folder 1"
                       && song::Track { submix }.displayName() == "Submix 2" && song::Track { vcaOnly }.displayName() == "Folder 3");
        }

        // A file name with a long run of digits (a date, a take number) has no tempo in it, and
        // mustn't stop the file being read
        c.check ("loop info: a long run of digits in a file name isn't a tempo",
                 loopInfoFrom (FileKind::wav, M {}, rate, 4 * 48000, "Take 20261210191125").bpm == 0.0
                  && loopInfoFrom (FileKind::wav, M {}, rate, 4 * 48000, "99999999999999999999_120").bpm == 120.0
                  && loopInfoFrom (FileKind::wav, M {}, rate, 4 * 48000, "beat 0120bpm").bpm == 120.0);

        // What an earlier version of the app saved in a WAV
        {
            auto l = loopInfoFrom (FileKind::wav, M { { "tracktion loop info", "<LOOPINFO numBeats=\"6\" numerator=\"6\" denominator=\"8\" rootNote=\"65\" "
                                                                             "oneShot=\"0\" bpm=\"90\" inMarker=\"10\" outMarker=\"-1\">"
                                                                             "<LOOPPOINTS><LOOPPOINT value=\"100\" type=\"1\"/></LOOPPOINTS>"
                                                                             "<TAGS><TAG name=\"major\"/></TAGS></LOOPINFO>" },
                                                      { "acid beats", "99" } }, rate, 48000);
            c.check ("loop info: saved by an earlier version, ahead of the ACID chunk", l.numBeats == 6.0 && l.numerator == 6 && l.denominator == 8
                       && l.rootNote == 65 && l.bpm == 90.0 && l.inMarker == 10 && l.outMarker == -1
                       && l.loopPoints == std::vector<LoopInfo::LoopPoint> { { 100, 1 } } && l.tags == std::vector<std::string> { "major" });
        }

        // Fixed: the system decoder's time signature the right way round, and a beat count's tempo
        {
            auto l = loopInfoFrom (FileKind::native, M { { "beat count", "8" }, { "time signature", "3/4" }, { "key signature", "F#m" } }, rate, 4 * 48000);
            c.check ("loop info: a decoded file's tags, its time signature numerator first and its tempo from a beat count",
                     l.numerator == 3 && l.denominator == 4 && l.numBeats == 8.0 && std::abs (l.bpm - 120.0) < 1e-9
                       && l.rootNote == 66 && l.tags == std::vector<std::string> { "minor" });
            auto t = loopInfoFrom (FileKind::native, M { { "tempo", "100" } }, rate, 6 * 48000);
            c.check ("loop info: a decoded file's tempo", t.bpm == 100.0 && std::abs (t.numBeats - 10.0) < 1e-9);
        }

        // Tempo from a file's name or a cue, when it makes whole bars
        {
            auto l = loopInfoFrom (FileKind::wav, {}, rate, 4 * 48000, "Funk Drums 120bpm Am");
            c.check ("loop info: a loop's tempo and key from its name", l.numBeats == 8.0 && l.numerator == 4 && l.denominator == 4
                       && std::abs (l.bpm - 120.0) < 1e-9 && l.rootNote == 57);
            c.check ("loop info: a number in its name that isn't whole bars isn't its tempo",
                     loopInfoFrom (FileKind::wav, {}, rate, 4 * 48000, "take_97").bpm == 0.0
                      && loopInfoFrom (FileKind::wav, {}, rate, 4 * 48000, "pad_090_g#").bpm == 0.0
                      && loopInfoFrom (FileKind::wav, {}, rate, 2 * 48000, "pad_120_g#").rootNote == 68);
            c.check ("loop info: a cue naming the tempo, ahead of its name",
                     std::abs (loopInfoFrom (FileKind::wav, M { { "CueLabel0Text", "Tempo: 60" } }, rate, 8 * 48000, "beat 120").bpm - 60.0) < 1e-9);
            c.check ("loop info: too short or too long to be a loop",
                     loopInfoFrom (FileKind::wav, {}, rate, 48000, "120bpm").bpm == 0.0 && loopInfoFrom (FileKind::wav, {}, rate, 64 * 48000, "120bpm").bpm == 0.0);
        }

        // The cache: read once, again when the file changes or is said to have
        {
            const auto path = folder + "/a.wav";
            int probed = 0;
            AudioFiles files ([&] (const std::string& p) -> std::optional<AudioFiles::Probe>
            {
                ++probed;
                AudioFiles::Probe r;
                r.kind = FileKind::wav;
                r.sampleRate = rate;
                r.lengthInSamples = (int64_t) AudioFiles::stampOf (p).first;
                r.numChannels = 2;
                r.bitsPerSample = 24;
                return r;
            });

            std::vector<std::string> heard;
            const auto n = files.addListener ([&] (const std::string& p) { heard.push_back (p); });

            auto write = [&] (int bytes) { std::ofstream (path, std::ios::binary) << std::string ((size_t) bytes, 'x'); };

            c.check ("audio files: a missing file isn't valid", ! files.get (path)->valid && probed == 0);
            write (100);
            auto first = files.get (path);
            auto again = files.get (path);
            c.check ("audio files: read once, then kept", first->valid && first->lengthInSamples == 100 && first == again && probed == 1
                       && first->numChannels == 2 && std::abs (first->lengthInSeconds() - 100.0 / rate) < 1e-12);
            write (250);
            c.check ("audio files: read again when it changes on disk", files.get (path)->lengthInSamples == 250 && probed == 2);
            files.changed (path);
            c.check ("audio files: read again when it's said to have changed, and whoever listens hears", files.get (path)->lengthInSamples == 250
                       && probed == 3 && heard == std::vector<std::string> { path } && first->lengthInSamples == 100);
            files.removeListener (n);
            files.changed (path);
            c.check ("audio files: a listener removed hears no more", heard.size() == 1 && files.getNumReads() == 4);
            std::filesystem::remove (path);
            c.check ("audio files: a file deleted isn't valid", ! files.get (path)->valid);
        }
    }

    void stretchPlanChecks (Checks& c)
    {
        using Segs = std::vector<Stretch::Segment>;
        const double rate = 48000.0;
        auto near = [] (double a, double b) { return std::abs (a - b) < 1e-9; };

        // At its own speed
        {
            StretchPlan::Clip k;
            k.sampleRate = rate;
            k.fileLength = 10 * 48000;
            k.start = 2.0;
            k.length = 3.0;
            k.offset = 0.5;
            const auto s = StretchPlan::segmentsFor (k, TempoMap(), {});
            c.check ("stretch plan: a clip at its own speed is one segment", s.size() == 1 && near (s[0].startSeconds, 0.0) && near (s[0].lengthSeconds, 3.0)
                       && s[0].startSample == 24000 && s[0].lengthSamples == 144000 && s[0].ratio == 1.0f && s[0].followedBySilence
                       && ! s[0].fadeIn && ! s[0].fadeOut);

            k.speedRatio = 2.0;
            const auto f = StretchPlan::segmentsFor (k, TempoMap(), {});
            c.check ("stretch plan: twice as fast plays twice as much of the file", f.size() == 1 && f[0].startSample == 48000
                       && f[0].lengthSamples == 288000 && f[0].ratio == 2.0f);
        }

        // Looped at its own speed: a pass each, crossfading
        {
            StretchPlan::Clip k;
            k.sampleRate = rate;
            k.fileLength = 48000;
            k.length = 2.5;
            k.looping = true;
            k.loopLength = 1.0;
            const auto s = StretchPlan::segmentsFor (k, TempoMap(), {});
            c.check ("stretch plan: a loop at its own speed, a pass each, crossfading into the next", s.size() == 3
                       && near (s[0].lengthSeconds, 1.012) && s[0].lengthSamples == 48576 && ! s[0].fadeIn && s[0].fadeOut && ! s[0].followedBySilence
                       && near (s[1].startSeconds, 1.0) && s[1].fadeIn && s[1].fadeOut
                       && near (s[2].startSeconds, 2.0) && near (s[2].lengthSeconds, 0.5) && s[2].lengthSamples == 24000 && s[2].fadeIn
                       && ! s[2].fadeOut && s[2].followedBySilence);
        }

        // Following the tempo: four beats at 120 over four of the song's
        {
            StretchPlan::Clip k;
            k.sampleRate = rate;
            k.fileLength = 96000;
            k.numBeats = 4.0;
            k.followsTempo = true;
            k.length = 2.0;
            k.lengthBeats = 4.0;
            const auto same = StretchPlan::segmentsFor (k, TempoMap(), {});
            c.check ("stretch plan: following the song's own tempo, its beats are one segment", same.size() == 1 && same[0].startSample == 0
                       && same[0].lengthSamples == 96000 && near (same[0].lengthSeconds, 2.0) && same[0].ratio == 1.0f && same[0].followedBySilence);

            const TempoMap slow ({ TempoChange { 0.0, 60.0, 1.0f } }, { TimeSigChange { 0.0, 4, 4, false } });
            k.length = 4.0;
            const auto s = StretchPlan::segmentsFor (k, slow, {});
            c.check ("stretch plan: following a slower tempo, stretched to it", s.size() == 1 && near (s[0].lengthSeconds, 4.0) && s[0].ratio == 0.5f);

            // A tempo change halfway: the beats either side stretched apart
            const TempoMap change ({ TempoChange { 0.0, 120.0, 1.0f }, TempoChange { 2.0, 60.0, 1.0f } }, { TimeSigChange { 0.0, 4, 4, false } });
            k.length = 3.0;
            const auto t = StretchPlan::segmentsFor (k, change, {});
            c.check ("stretch plan: a tempo change cuts it where its beats change speed", t.size() == 2 && t[0].ratio == 1.0f && t[1].ratio == 0.5f
                       && t[0].lengthSamples == 48000 + 576 && t[1].startSample == 48000 && near (t[1].startSeconds, 1.0) && t[1].fadeIn,
                     std::to_string (t.size()));

            // Looped: two beats round and round, from a file whose in marker isn't at its start
            StretchPlan::Clip l = k;
            l.inMarker = 4800;
            l.fileLength = 96000 + 4800;
            l.length = 2.0;
            l.looping = true;
            l.loopLengthBeats = 2.0;
            const auto r = StretchPlan::segmentsFor (l, TempoMap(), {});
            bool fromInMarker = r.size() >= 2;

            for (auto& seg : r)
                fromInMarker = fromInMarker && seg.startSample == 4800 && (seg.lengthSamples == 48000 + 576 || seg.lengthSamples == 48000);

            c.check ("stretch plan: a loop following the tempo repeats from its in marker every pass", fromInMarker && r.size() == 2,
                     std::to_string (r.size()));
        }

        // Following the key: from its own to the song's, the nearest way
        {
            StretchPlan::Clip k;
            k.sampleRate = rate;
            k.fileLength = 10 * 48000;
            k.length = 2.0;
            k.followsKey = true;
            k.rootNote = 57;
            const auto up = StretchPlan::segmentsFor (k, TempoMap(), { { 0.0, 60 } });
            k.rootNote = 50;
            k.transpose = 12;
            const auto down = StretchPlan::segmentsFor (k, TempoMap(), { { 0.0, 60 } });
            c.check ("stretch plan: following the key, the nearest way, and transposed on top", up.size() == 1 && up[0].semitones == 3.0f
                       && down.size() == 1 && down[0].semitones == 10.0f);

            k.transpose = 0;
            const auto changes = StretchPlan::segmentsFor (k, TempoMap(), { { 0.0, 60 }, { 1.0, 62 } });
            c.check ("stretch plan: cut where the key changes", changes.size() == 2 && changes[0].semitones == -2.0f && changes[1].semitones == 0.0f
                       && near (changes[1].startSeconds, 1.0) && changes[1].startSample == 48000 && changes[0].fadeOut && changes[1].fadeIn);
        }
    }

    void loudnessChecks (Checks& c)
    {
        const double rate = 48000.0;

        auto measure = [&] (int numChannels, uint32_t mask, std::function<float (int channel, int64_t i)> signal, double seconds)
        {
            Loudness l;
            l.prepare (rate, Loudness::weightsFor (numChannels, mask));
            const int block = 1000;
            std::vector<std::vector<float>> b ((size_t) numChannels, std::vector<float> (block));
            std::vector<const float*> p;
            for (auto& ch : b) p.push_back (ch.data());

            for (int64_t pos = 0; pos < (int64_t) (seconds * rate); pos += block)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                    for (int i = 0; i < block; ++i)
                        b[(size_t) ch][(size_t) i] = signal (ch, pos + i);

                l.process (p.data(), block);
            }

            return l.getReadings();
        };

        auto sine = [&] (double db, double hz) { return [=] (int, int64_t i) { return (float) (std::pow (10.0, db / 20.0) * std::sin (2.0 * 3.14159265358979 * hz * (double) i / rate)); }; };

        // EBU Tech 3341: a 1 kHz sine at -23 dBFS on both channels is -23 LUFS
        auto r = measure (2, 0, sine (-23.0, 1000.0), 20.0);
        c.check ("loudness: a 1 kHz sine at -23 dBFS in stereo is -23 LUFS", r.integratedValid && std::abs (r.integratedLufs + 23.0) < 0.1
                 && std::abs (r.maxMomentaryLufs + 23.0) < 0.1 && std::abs (r.maxShortTermLufs + 23.0) < 0.1 && r.rangeLu < 0.1,
                 std::to_string (r.integratedLufs) + " " + std::to_string (r.rangeLu));

        // Silence doesn't count, nor does what's more than 10 LU quieter than the rest
        auto gated = measure (2, 0, [&] (int ch, int64_t i) { return i < (int64_t) (10 * rate) ? sine (-23.0, 1000.0) (ch, i) : i < (int64_t) (20 * rate) ? 0.0f : sine (-36.0, 1000.0) (ch, i); }, 30.0);
        c.check ("loudness: silence and what's far quieter are gated out", gated.integratedValid && std::abs (gated.integratedLufs + 23.0) < 0.1, std::to_string (gated.integratedLufs));

        // EBU Tech 3342: 10 s at -20 then 10 s at -30 has a range of 10 LU
        auto range = measure (2, 0, [&] (int ch, int64_t i) { return i < (int64_t) (10 * rate) ? sine (-20.0, 1000.0) (ch, i) : sine (-30.0, 1000.0) (ch, i); }, 20.0);
        c.check ("loudness: a range of 10 LU from -20 and -30 LUFS", std::abs (range.rangeLu - 10.0) < 0.5, std::to_string (range.rangeLu));

        // Surround channels count 1.41 times, the LFE not at all
        auto onChannel = [&] (int which) { return [=] (int ch, int64_t i) { return ch == which ? sine (-20.0, 1000.0) (ch, i) : 0.0f; }; };
        auto front = measure (6, 0x3f, onChannel (0), 5.0), surround = measure (6, 0x3f, onChannel (4), 5.0), lfe = measure (6, 0x3f, onChannel (3), 5.0);
        auto quadRear = measure (4, 0x33, onChannel (2), 5.0);
        c.check ("loudness: in 5.1 a surround channel is 1.5 dB louder than a front one, the LFE isn't counted; in quad, the rear channels are surrounds",
                 std::abs (surround.integratedLufs - front.integratedLufs - 1.4925) < 0.01 && ! lfe.integratedValid
                 && std::abs (quadRear.integratedLufs - surround.integratedLufs) < 0.01,
                 std::to_string (front.integratedLufs) + " " + std::to_string (surround.integratedLufs) + " " + std::to_string (quadRear.integratedLufs));

        // A sine at a quarter of the rate, 45 degrees out: samples at 0.707 of its peak, a true peak of 1/2
        auto tp = measure (1, 0, [&] (int, int64_t i) { return (float) (0.5 * std::sin (3.14159265358979 / 2.0 * (double) i + 3.14159265358979 / 4.0)); }, 2.0);
        c.check ("loudness: the true peak is found between the samples", std::abs (tp.samplePeakDb - 20.0 * std::log10 (0.5 * 0.70710678)) < 0.01 && std::abs (tp.truePeakDb + 6.0206) < 0.15,
                 std::to_string (tp.samplePeakDb) + " " + std::to_string (tp.truePeakDb));

        Loudness empty;
        empty.prepare (rate, Loudness::weightsFor (2));
        c.check ("loudness: nothing measured is silence, not valid", ! empty.getReadings().integratedValid && empty.getReadings().truePeakDb == Loudness::silence);
    }

    void renderPlanChecks (Checks& c)
    {
        using namespace RenderPlan;

        c.check ("render plan: each format's name reads back as it", [] { for (auto f : allFormats) if (formatNamed (nameOf (f)) != f) return false; return ! formatNamed ("wave").has_value(); }());
        c.check ("render plan: formats' names and extensions", displayNameOf (Format::ogg) == "Ogg Vorbis" && extensionOf (Format::aiff) == ".aif"
                                                               && extensionOf (Format::midi) == ".mid" && hasBitDepth (Format::flac) && ! hasBitDepth (Format::mp3)
                                                               && carriesTags (Format::wav) && ! carriesTags (Format::aiff));

        // A song: a folder (10) holding 11 and 12; 13 keys a compressor on 11; 14 sends to bus 2,
        // returned on 15, which 16's compressor is keyed by; 17 and 18 share a rack; 19 and 20
        // feed each other; 21 is on a submix folder's own output
        Scene scene;
        auto track = [&] (std::uint64_t id, std::string name, bool audio = true) -> Scene::Track&
        {
            Scene::Track t;
            t.id = id;
            t.name = std::move (name);
            t.audio = audio;
            t.outputChannels = 2;
            scene.tracks.push_back (t);
            return scene.tracks.back();
        };

        track (10, "Band", false).subTracks = { 11, 12 };
        track (11, "Bass").sidechainSources = { 13 };
        track (12, "Keys");
        track (13, "Kick");
        track (14, "Vox").sendBuses = { 2 };
        track (15, "Verb").returnBuses = { 2 };
        track (16, "Pad").sidechainSources = { 15 };
        track (17, "Gtr").sharesRackWith = { 18 };
        track (18, "Gtr 2").sharesRackWith = { 17 };
        track (19, "Loop A").sidechainSources = { 20 };
        track (20, "Loop B").sidechainSources = { 19 };
        auto& sub = track (21, "Sub");
        sub.partOfSubmix = true;
        sub.outputChannels = 8;
        scene.tracks[1].deviceTails = { 2.0 };
        scene.tracks[2].deviceTails = { 40.0 };
        scene.tracks[0].deviceTails = { 1.0 };
        scene.masterDeviceTails = { 5.0 };
        scene.length = 20.0;
        scene.clips = { { 100, 11, 0.0, 8.0 }, { 101, 12, 9.0, 12.0 }, { 102, 13, 4.0, 14.0 }, { 103, 14, 16.0, 18.0 } };

        auto sorted = [] (std::vector<std::uint64_t> v) { std::sort (v.begin(), v.end()); return v; };

        c.check ("render plan: a stem keeps what keys it, and what keys that", sorted (stemSources (scene, { 16 })) == std::vector<std::uint64_t> { 14, 15 });
        c.check ("render plan: a folder's stem keeps what keys what's in it", stemSources (scene, { 10 }) == std::vector<std::uint64_t> { 13 });
        c.check ("render plan: a rack's other instances come along", stemSources (scene, { 17 }) == std::vector<std::uint64_t> { 18 });
        c.check ("render plan: tracks feeding each other don't go round for ever", stemSources (scene, { 19 }) == std::vector<std::uint64_t> { 20 });
        c.check ("render plan: a track that needs nothing needs nothing", stemSources (scene, { 12 }).empty() && stemSources (scene, { 999 }).empty());

        Spec spec;
        spec.destination = "/x/Song.wav";
        Abilities wav { true, { 44100, 48000, 96000 }, { 16, 24, 32 } };

        c.check ("render plan: a spec that's fine", check (scene, spec, wav).empty());

        auto problem = [&] (auto change, Abilities a)
        {
            auto s = spec;
            change (s);
            return check (scene, s, a);
        };

        c.check ("render plan: what isn't fine, and why",
                 problem ([] (Spec& s) { s.destination.clear(); }, wav) == "There's nowhere to write it"
                 && problem ([] (Spec& s) { s.format = Format::mp3; }, Abilities { false, {}, {} }) == "MP3 can't be written without LAME installed"
                 && problem ([] (Spec& s) { s.sampleRate = 4000.0; }, wav) == "A sample rate of 4000 Hz is out of range (8000 to 384000 Hz)"
                 && problem ([] (Spec& s) { s.sampleRate = 22050.0; }, wav) == "WAV can't be written at 22050 Hz, only at 44100, 48000 or 96000 Hz"
                 && problem ([] (Spec& s) { s.bitDepth = 20; }, wav) == "WAV can't be written in 20-bit, only in 16, 24 or 32-bit"
                 && problem ([] (Spec& s) { s.bitDepth = 20; s.format = Format::ogg; }, Abilities { true, {}, { 32 } }).empty()
                 && problem ([] (Spec& s) { s.channelLayout = "quad"; }, wav) == "There's no channel layout called \"quad\""
                 && problem ([] (Spec& s) { s.mutedTracks = { 77 }; }, wav) == "A track it asks for isn't in the song"
                 && problem ([] (Spec& s) { s.clips = { 77 }; }, wav) == "A clip it asks for isn't in the song"
                 && problem ([] (Spec& s) { s.time = std::pair { 3.0, 3.0 }; }, wav) == "There's nothing to render in that time"
                 && problem ([] (Spec& s) { s.format = Format::midi; s.channelLayout = "quad"; s.bitDepth = 20; }, Abilities { false, {}, {} }).empty());

        // Tails: up to ten seconds, not into the next clip, none if a clip plays across the end
        auto tail = [&] (std::vector<std::uint64_t> tracks, double end, std::vector<std::uint64_t> clips = {})
        {
            Spec s;
            s.tracks = std::move (tracks);
            s.clips = std::move (clips);
            return tailAllowance (scene, s, end);
        };

        c.check ("render plan: a tail runs up to the next clip of what's rendered, ten seconds at most, and not at all past a clip that plays on",
                 tail ({ 11 }, 8.0) == 10.0 && tail ({ 10 }, 8.0) == 1.0 && tail ({}, 8.0) == 0.0 && tail ({ 14 }, 15.0) == 1.0
                 && tail ({}, 3.0, { 101 }) == 6.0 && tail ({ 15 }, 2.0) == 10.0);

        // A tail wrapped round: the longest device tail of what's rendered, the song's own chain if it's used
        auto wrapped = [&] (std::vector<std::uint64_t> tracks, bool master)
        {
            Spec s;
            s.tracks = std::move (tracks);
            s.useMasterPlugins = master;
            return wrappedTail (scene, s);
        };

        c.check ("render plan: a wrapped tail is as long as the longest tail rendered, thirty seconds at most, with what's in a folder and the song's own chain",
                 wrapped ({ 11 }, false) == 2.0 && wrapped ({ 10 }, false) == 30.0 && wrapped ({ 13 }, true) == 5.0 && wrapped ({ 13 }, false) == 0.0
                 && wrapped ({}, false) == 30.0);

        // Planning
        {
            Spec s;
            s.tracks = { 16 };
            s.includeSourceTracks = true;
            s.mutedTracks = { 12 };
            s.destination = "/x/Stems/03 Pad.flac";
            s.channelLayout = "stereo";
            auto p = plan (scene, s);
            auto indexes = p.tracksToDo;
            std::sort (indexes.begin(), indexes.end());

            c.check ("render plan: a stem plays what it needs, muted, and is named after its track",
                     p.name == "Pad" && indexes == std::vector<int> { 2, 4, 5, 6 } && sorted (p.tracksToMute) == std::vector<std::uint64_t> { 12, 14, 15 }
                     && p.numChannels == 2 && ! p.mono && p.end == 20.0 && p.endAllowance == 10.0);
        }

        {
            Spec s;
            s.mutedTracks = { 13 };
            s.destination = "/x/My.Song.wav";
            s.time = std::pair { 2.0, 8.0 };
            s.trimSilence = true;
            auto p = plan (scene, s);

            c.check ("render plan: the whole song plays everything, keeping what's muted muted, named after its file",
                     p.name == "My.Song" && p.tracksToDo.empty() && p.tracksToMute == std::vector<std::uint64_t> { 13 }
                     && p.start == 2.0 && p.end == 8.0 && p.endAllowance == 0.0 && p.trimSilence);
        }

        {
            Spec s;
            s.destination = "Loop";
            s.wrapRemainder = true;
            s.trimSilence = true;
            auto p = plan (scene, s);
            c.check ("render plan: a wrapped tail isn't trimmed, and the output's as wide as the widest a track plays to (not through a submix)",
                     p.wrapRemainder && ! p.trimSilence && p.endAllowance == 30.0 && p.numChannels == 2 && p.name == "Loop");
        }

        {
            Spec s;
            s.destination = "/x/a.wav";
            s.channelLayout = "mono";
            auto mono = plan (scene, s);
            s.channelLayout = "7.1";
            auto wide = plan (scene, s);
            s.format = Format::midi;
            s.wrapRemainder = true;
            auto midi = plan (scene, s);

            c.check ("render plan: mono, 7.1, and MIDI, which leaves the sound's settings alone",
                     mono.mono && wide.numChannels == 8 && midi.midi && midi.numChannels == 0 && ! midi.wrapRemainder && midi.endAllowance == 0.0);
        }
    }

    void recordedMidiChecks (Checks& c)
    {
        // 120 BPM: two beats a second
        Tree tree (Xml::read (R"(<EDIT>
              <TRACK id="1">
                <AUDIOCLIP id="2" start="0.5" length="1" offset="0"/>
                <MIDICLIP id="3" start="2" length="2" offset="0">
                  <SEQUENCE ver="1" channelNumber="2"><NOTE p="60" b="0" l="1" v="90" c="0"/></SEQUENCE>
                </MIDICLIP>
              </TRACK>
            </EDIT>)"));
        song::TreeWriter w (tree);
        TempoMap tempo;
        auto& track = tree.root().child (0);

        auto ev = [] (double t, std::vector<uint8_t> b, double release = 0.0) { song::RecordedEvent e; e.time = t; e.bytes = std::move (b); e.releaseTime = release; return e; };

        c.check ("recorded MIDI: the MIDI clip a recording overlaps, past an audio clip in the way",
                 song::midiClipOverlapping (track, 0.6, 2.5) == &track.child (1) && song::midiClipOverlapping (track, 0.0, 0.4) == nullptr);

        // Merged a second before the clip starts: brought back to 0.9 s, what's there staying put
        song::mergeRecorded (w, tempo, track.child (1), { ev (0.0, { 0x90, 64, 100 }, 0.5), ev (0.25, { 0xb3, 7, 50 }), ev (3.5, { 0xf0, 1, 0xf7 }) }, 1.0, 0);
        auto& clip = tree.root().child (0).child (1);
        auto& seq = clip.child (0);
        const auto place = song::placeOf (clip);
        c.check ("recorded MIDI: merging brings a clip's start back, and its end on, a tenth of a second past what's merged",
                 std::abs (place.start - 0.9) < 1e-12 && std::abs (place.end - 4.6) < 1e-12 && place.offset == 0.0);
        c.check ("recorded MIDI: what's there stays where it was in the song",
                 std::abs (Values::getDouble (seq.child (0), "b", 0.0) - 2.2) < 1e-12);
        c.check ("recorded MIDI: a note as long as it was held, a controller on the clip's channel, and system exclusive",
                 seq.numChildren() == 4 && seq.child (1).hasType ("NOTE") && std::abs (Values::getDouble (seq.child (1), "b", 0.0) - 0.2) < 1e-12
                   && std::abs (Values::getDouble (seq.child (1), "l", 0.0) - 1.0) < 1e-12 && Values::getInt (seq.child (1), "v", 0) == 100
                   && seq.child (2).hasType ("CONTROL") && Values::getInt (seq.child (2), "type", 0) == 7 && Values::getInt (seq.child (2), "val", 0) == 50 << 7
                   && seq.child (3).hasType ("SYSEX") && *seq.child (3).find ("data") == "f001f7");

        // Another take: the sequence moved into takes, the new one current, on the old one's channel
        song::addRecordedTake (w, tempo, clip, { ev (1.0, { 0x95, 70, 80 }, 1.5), ev (1.2, { 0xe5, 0, 64 }) }, 3);
        auto& takes = *tree.root().child (0).child (1).firstChild ("TAKES");
        c.check ("recorded MIDI: another take, current, on the channel the last had, its messages moved to it",
                 takes.numChildren() == 2 && Values::getInt (tree.root().child (0).child (1), "currentTake", 0) == 1
                   && Values::getInt (takes.child (1), "channelNumber", 0) == 2 && takes.child (1).numChildren() == 2
                   && Values::getInt (takes.child (1).child (0), "c", 0) == 3
                   && Values::getInt (takes.child (1).child (1), "type", 0) == 0x1005 && Values::getInt (takes.child (1).child (1), "val", 0) == 64 << 7);

        song::setClipChannel (w, tree.root().child (0).child (1), 5);
        song::addClipProgram (w, tree.root().child (0).child (1), 10);
        c.check ("recorded MIDI: the clip's channel and program set on its current take",
                 Values::getInt (takes.child (1), "channelNumber", 0) == 5 && Values::getInt (takes.child (1).child (2), "type", 0) == 0x1001
                   && Values::getInt (takes.child (1).child (2), "val", 0) == 9 << 7 && Values::getInt (takes.child (0), "channelNumber", 0) == 2);

        // A take on no channel takes in channel 1, and the next take goes on channel 1 too
        song::setClipChannel (w, tree.root().child (0).child (1), 0);
        song::addRecordedTake (w, tempo, tree.root().child (0).child (1), { ev (0.5, { 0xb7, 73, 54 }) }, 3);
        auto& takes2 = *tree.root().child (0).child (1).firstChild ("TAKES");
        c.check ("recorded MIDI: a take after one on no channel goes on channel 1 and takes in what was recorded",
                 takes2.numChildren() == 3 && Values::getInt (takes2.child (2), "channelNumber", 0) == 1 && takes2.child (2).numChildren() == 1
                   && Values::getInt (takes2.child (2).child (0), "type", 0) == 73);

        // Played with expression of each note's own (MPE): two notes on member channels, each
        // with what it starts with sent before it and changes while it's held, the sustain
        // pedal on channel 1, and expression after a note's let go of
        auto up = [&ev] (double t, std::vector<uint8_t> b, double release, int lift) { auto e = ev (t, std::move (b), release); e.releaseVelocity = lift; return e; };
        const std::vector<song::RecordedEvent> played {
            ev (0.0, { 0xe1, 40, 70 }), ev (0.0, { 0xd1, 10 }), ev (0.0, { 0xb1, 74, 30 }), up (0.0, { 0x91, 60, 100 }, 1.0, 40),
            ev (0.1, { 0xb0, 64, 127 }),
            ev (0.25, { 0xe1, 96, 93 }),
            ev (0.5, { 0xd1, 64 }),
            ev (0.5, { 0xe2, 0, 64 }), ev (0.5, { 0xd2, 0 }), ev (0.5, { 0xb2, 74, 64 }), up (0.5, { 0x92, 64, 80 }, 1.5, 0),
            ev (0.75, { 0xb1, 74, 100 }),
            ev (1.0, { 0x81, 60, 40 }), ev (1.0, { 0xd1, 0 }), ev (1.0, { 0xd2, 127 }),
            ev (1.25, { 0xe2, 32, 31 }),
            ev (1.5, { 0x82, 64, 0 }) };

        c.check ("recorded MIDI: played with expression of each note's own, or not",
                 song::playedWithExpression (played)
                   && ! song::playedWithExpression ({ ev (0.0, { 0x90, 60, 100 }, 1.0), ev (0.2, { 0xe0, 0, 70 }), ev (0.5, { 0x90, 64, 100 }, 1.0) })
                   && ! song::playedWithExpression ({ ev (0.0, { 0x91, 60, 100 }, 1.0), ev (0.5, { 0x92, 64, 100 }, 1.0), ev (0.6, { 0xb3, 7, 100 }) })
                   && ! song::playedWithExpression ({ ev (0.0, { 0x91, 60, 100 }, 1.0), ev (0.5, { 0x92, 64, 100 }, 1.0), ev (0.6, { 0xe0, 0, 90 }) })
                   && ! song::playedWithExpression ({ ev (0.0, { 0x91, 60, 100 }, 1.0), ev (0.2, { 0xd1, 50 }) }));

        {
            Tree mpeTree (Xml::read (R"(<EDIT><TRACK id="1"><MIDICLIP id="2" start="0" length="4" offset="0">
                  <SEQUENCE ver="1" channelNumber="4"/></MIDICLIP></TRACK></EDIT>)"));
            song::TreeWriter mw (mpeTree);
            song::mergeRecorded (mw, tempo, mpeTree.root().child (0).child (0), played, 0.0, 0);
            auto& mpeClip = mpeTree.root().child (0).child (0);
            auto& notes = mpeClip.child (0);

            c.check ("recorded MIDI: played with expression, the clip plays each note with its own, on channel 1",
                     Values::getBool (mpeClip, "mpeMode", false) && Values::getInt (notes, "channelNumber", 0) == 1);
            c.check ("recorded MIDI: each note keeps what it started with, how it changed, and how fast it was let go of",
                     notes.numChildren() == 3 && notes.child (0).hasType ("NOTE") && notes.child (0).numChildren() == 3
                       && Values::getInt (notes.child (0), "lift", 0) == 40 && Values::getDouble (notes.child (0), "pres", 0.0) == 10.0 / 127.0
                       && notes.child (1).hasType ("NOTE") && notes.child (1).numChildren() == 2 && ! notes.child (1).has ("bend")
                       && notes.child (2).hasType ("CONTROL") && Values::getInt (notes.child (2), "type", 0) == 64);

            // Played back: the same messages, on the channels they were played on, at the same
            // times (each note let go of a moment before its end, as notes are)
            std::vector<song::MidiEvent> back;
            std::string whyNot;
            const bool ok = song::MidiClip { { mpeClip } }.playback (tempo, [] (int bank) { return bank; }, back, whyNot);
            const std::vector<song::MidiEvent> expected {
                { 0.0, { 0xe1, 40, 70 } }, { 0.0, { 0xd1, 10 } }, { 0.0, { 0xb1, 74, 30 } }, { 0.0, { 0x91, 60, 100 } },
                { 0.1, { 0xb0, 64, 127 } },
                { 0.25, { 0xe1, 96, 93 } },
                { 0.5, { 0xd1, 64 } },
                { 0.5, { 0xe2, 0, 64 } }, { 0.5, { 0xd2, 0 } }, { 0.5, { 0xb2, 74, 64 } }, { 0.5, { 0x92, 64, 80 } },
                { 0.75, { 0xb1, 74, 100 } },
                { 0.9999, { 0x81, 60, 40 } },
                { 1.0, { 0xd2, 127 } },
                { 1.25, { 0xe2, 32, 31 } },
                { 1.4999, { 0x82, 64, 0 } } };

            bool same = ok && back.size() == expected.size();
            std::ostringstream got;

            for (size_t i = 0; i < back.size(); ++i)
            {
                got << back[i].seconds << ":";
                for (auto b : back[i].bytes) got << " " << std::hex << (int) b << std::dec;
                got << "; ";

                if (same)
                    same = std::abs (back[i].seconds - expected[i].seconds) < 1.0e-9 && back[i].bytes == expected[i].bytes;
            }

            c.check ("recorded MIDI: played with expression, it plays back as it was played", same, whyNot + got.str());
        }

        {
            // Every pitch wheel position a note's bent to, recorded and played back as it was
            std::vector<song::RecordedEvent> bends { up (0.0, { 0x91, 60, 100 }, 20.0, 0), up (0.0, { 0x92, 64, 100 }, 20.0, 0) };

            for (int pos = 0; pos < 16384; ++pos)
                bends.push_back (ev (0.001 + pos * 0.001, { 0xe1, (uint8_t) (pos & 127), (uint8_t) (pos >> 7) }));

            Tree bendTree (Xml::read (R"(<EDIT><TRACK id="1"><MIDICLIP id="2" start="0" length="30" offset="0">
                  <SEQUENCE ver="1" channelNumber="1"/></MIDICLIP></TRACK></EDIT>)"));
            song::TreeWriter bw (bendTree);
            song::mergeRecorded (bw, tempo, bendTree.root().child (0).child (0), bends, 0.0, 0);

            std::vector<song::MidiEvent> back;
            std::string whyNot;
            song::MidiClip { { bendTree.root().child (0).child (0) } }.playback (tempo, [] (int bank) { return bank; }, back, whyNot);
            int next = 0, wrong = -1;

            for (auto& e : back)
                if (e.bytes.size() == 3 && e.bytes[0] == 0xe1 && e.seconds > 0.0)
                {
                    if (wrong < 0 && (e.bytes[1] | (e.bytes[2] << 7)) != next)
                        wrong = next;

                    ++next;
                }

            c.check ("recorded MIDI: every pitch wheel position a note's bent to plays back as it was played",
                     next == 16384 && wrong < 0, std::to_string (next) + " bends, first wrong at " + std::to_string (wrong));
        }
    }

    //==============================================================================
    void midiSendingChecks (Checks& c)
    {
        using Bytes = std::vector<uint8_t>;
        MidiSentNotes notes;
        auto send = [&] (Bytes b) { notes.sent (b.data(), b.size()); };

        send ({ 0x90, 60, 100 });        // channel 1
        send ({ 0x92, 64, 90 });         // channel 3
        send ({ 0x92, 67, 90 });
        send ({ 0x92, 67, 0 });          // a note-on with no velocity lets go
        send ({ 0x80, 72, 0 });          // let go of, never on: its channel's still used
        send ({ 0xb0, 64, 100 });        // the pedal down
        send ({ 0xf0, 1, 0xf7 });

        const auto off = notes.letGo (true);
        const std::vector<Bytes> want {
            { 0x82, 64, 0 }, { 0x82, 60, 0 }, { 0xb2, 64, 0 }, { 0xb2, 64, 100 }, { 0xb2, 123, 0 }, { 0xb2, 121, 0 },
            { 0x80, 64, 0 }, { 0x80, 60, 0 }, { 0xb0, 64, 0 }, { 0xb0, 64, 100 }, { 0xb0, 123, 0 }, { 0xb0, 121, 0 } };
        c.check ("MIDI sending: letting go sends a note-off for every note left on, on each channel used, highest first, "
                 "then the pedal let go of and put back, all notes off and all controllers off", off == want);

        c.check ("MIDI sending: once let go of, nothing's left to let go of", notes.letGo (true).empty() && ! notes.anyOn());

        send ({ 0x95, 40, 1 });
        const auto offNoControllers = notes.letGo (false);
        c.check ("MIDI sending: all controllers off left out when not asked for, and the pedal kept where it was",
                 offNoControllers == std::vector<Bytes> { { 0x85, 40, 0 }, { 0xb5, 64, 0 }, { 0xb5, 64, 100 }, { 0xb5, 123, 0 } });

        // The queue: in the order handed over, the first waiting sent once it's due
        auto msg = [] (double t, uint8_t n) { uint8_t b[] = { 0x90, n, 100 }; return MidiMessage (t, b, 3); };
        MidiSendQueue q;
        MidiSendQueue::Due due;
        q.add ({ msg (1.0, 1), msg (1.1, 2), msg (1.05, 3) }, false);
        q.takeDue (0.99, due);
        c.check ("MIDI sending: nothing goes out before it's due", due.messages.empty() && ! due.letGo && q.size() == 3);
        q.takeDue (1.06, due);
        c.check ("MIDI sending: what's due goes out in the order it was handed over, up to the first not yet due",
                 due.messages.size() == 1 && due.messages[0].bytes[1] == 1 && q.size() == 2);
        q.takeDue (1.1, due);
        c.check ("MIDI sending: one due behind one due earlier goes out with it",
                 due.messages.size() == 2 && due.messages[0].bytes[1] == 2 && due.messages[1].bytes[1] == 3 && q.size() == 0);

        q.add ({ msg (5.0, 4), msg (2.2, 5), msg (2.4, 6) }, true);
        q.takeDue (2.2, due);
        c.check ("MIDI sending: one more than a quarter second ahead is dropped (left from before a jump), and letting go comes first, once",
                 due.letGo && due.messages.size() == 1 && due.messages[0].bytes[1] == 5 && q.size() == 1);
        q.takeDue (2.5, due);
        c.check ("MIDI sending: letting go isn't repeated", ! due.letGo && due.messages.size() == 1 && q.size() == 0);

        // Many blocks: what's gone out is cleared away without losing what waits
        std::vector<int> got, want2;
        for (int block = 0; block < 200; ++block)
        {
            q.add ({ msg (block * 0.01, (uint8_t) (block % 64)), msg (block * 0.01 + 0.005, (uint8_t) (64 + block % 64)) }, false);
            want2.push_back (block % 64);
            want2.push_back (64 + block % 64);
            q.takeDue (block * 0.01 + 0.002, due);
            for (auto& m : due.messages)
                got.push_back (m.bytes[1]);
        }
        want2.pop_back();
        c.check ("MIDI sending: block after block, everything goes out once, in order", got == want2 && q.size() == 1);

        SongClock clock;
        clock.update (10.0, 5000.0);
        c.check ("MIDI sending: the song's clock moves on with the computer's between blocks",
                 std::abs (clock.at (5250.0) - 10.25) < 1e-12 && std::abs (clock.at (5000.0) - 10.0) < 1e-12);
    }

    //==============================================================================
    void liveMidiInputChecks (Checks& c)
    {
        using Bytes = std::vector<std::uint8_t>;
        struct Got { Bytes bytes; double time; std::uint32_t source; };

        auto list = [] (const MidiBuffer& b)
        {
            std::vector<Got> got;

            for (auto m : b)
                got.push_back ({ Bytes (m.data, m.data + m.size), m.time, m.source });

            return got;
        };

        const int a = 0, b = 0;     // two nodes, told apart by where they are
        const void* first = &a;
        const void* second = &b;

        LiveMidiInput in (1000);
        in.prepare (48000.0, 480);      // 10 ms blocks: anything waiting over 120 ms is dropped
        const std::uint8_t on[] = { 0x90, 60, 100 }, off[] = { 0x80, 60, 0 }, sysex[] = { 0xf0, 1, 2, 3, 0xf7 };

        // Nothing taken before a node has played it
        in.receive (first, on, 3, 5.0, 7);
        MidiBuffer out;
        LiveMidiInput::Block block { 0.0, 0.01, true, false, true, 1005 };
        in.process (first, out, block);
        c.check ("live MIDI input: nothing taken before a node plays it", out.empty() && in.activeNode() == first);

        // Played from the block's start, as far apart as they came in, within the block
        in.receive (first, on, 3, 5.0, 7);
        in.receive (first, off, 3, 5.004, 7);
        in.receive (first, sysex, 5, 5.5, 8);
        out.clear();
        in.process (first, out, block);
        auto got = list (out);
        c.check ("live MIDI input: played from the block's start, as far apart as they came in, within it",
                 got.size() == 3 && got[0].time == 0.0 && std::abs (got[1].time - 0.004) < 1e-12 && got[2].time == 0.01
                   && got[2].bytes == Bytes (sysex, sysex + 5) && got[0].source == 7 && got[2].source == 8);

        // A node that's been left behind is ignored, once a new one plays it
        out.clear();
        in.process (second, out, block);
        in.receive (first, on, 3, 6.0, 7);
        out.clear();
        in.process (second, out, block);
        c.check ("live MIDI input: a node left behind takes nothing", out.empty());

        // Dropped after too long without a block
        in.receive (second, on, 3, 6.0, 7);
        out.clear();
        block.nowMs = 1005 + 121;
        in.process (second, out, block);
        c.check ("live MIDI input: what waited too long for a block is dropped", out.empty());

        in.receive (second, on, 3, 6.0, 7);
        out.clear();
        block.nowMs += 120;
        in.process (second, out, block);
        c.check ("live MIDI input: not when a block comes in time", out.size() == 1);

        // At most so many waiting
        for (int i = 0; i < 300; ++i)
            in.receive (second, on, 3, 7.0, 7);

        out.clear();
        in.process (second, out, block);
        c.check ("live MIDI input: at most 256 messages wait", out.size() == LiveMidiInput::maxWaiting);

        // Moved to one channel; programs sent there each time the song jumps
        in.setChannel (3);
        in.setProgram (5);
        in.setSource (9);
        in.receive (second, on, 3, 8.0, 7);
        in.receive (second, sysex, 5, 8.0, 7);
        out.clear();
        block.contiguous = false;
        in.process (second, out, block);
        got = list (out);
        c.check ("live MIDI input: a program on its channel when the song jumps, and messages moved to that channel",
                 got.size() == 3 && got[0].bytes == Bytes { 0xc2, 4 } && got[0].source == 9
                   && got[1].bytes == Bytes { 0x92, 60, 100 } && got[2].bytes == Bytes (sysex, sysex + 5));
        out.clear();
        block.contiguous = true;
        in.process (second, out, block);
        c.check ("live MIDI input: no program while it carries straight on", out.empty());
        in.setChannel (0);
        out.clear();
        block.contiguous = false;
        in.process (second, out, block);
        c.check ("live MIDI input: no program without a channel to send it on", out.empty());
        in.setProgram (0);

        // Overdubbed round a loop: played back from the next pass, in the loop
        LiveMidiInput loop (0);
        loop.prepare (48000.0, 480);
        LiveMidiInput::Block pass { 1.0, 1.01, true, true, true, 0 };
        out.clear();
        loop.process (first, out, pass);
        LiveMidiInput::Overdub inLoop { 1.5, true, 1.0, 2.0 }, pastIt { 2.3, true, 1.0, 2.0 };
        loop.receive (first, on, 3, 0.0, 7, &inLoop);
        loop.receive (first, off, 3, 0.0, 7, &pastIt);

        pass = { 1.5, 1.51, true, true, true, 1 };
        out.clear();
        loop.process (first, out, pass);
        c.check ("live MIDI input: what's overdubbed plays as it comes in, and not again on the same pass", out.size() == 2);

        pass = { 1.0, 1.01, false, true, true, 2 };
        out.clear();
        loop.process (first, out, pass);
        got = list (out);
        c.check ("live MIDI input: played back from the next pass, what was played past the loop at its start",
                 got.size() == 1 && got[0].bytes == Bytes (off, off + 3) && got[0].time == 0.0);

        pass = { 1.495, 1.505, true, true, true, 3 };
        out.clear();
        loop.process (first, out, pass);
        got = list (out);
        c.check ("live MIDI input: and what was played in the loop where it was played",
                 got.size() == 1 && got[0].bytes == Bytes (on, on + 3) && std::abs (got[0].time - 0.005) < 1e-12);

        pass = { 1.0, 1.01, false, true, false, 4 };
        out.clear();
        loop.process (first, out, pass);
        c.check ("live MIDI input: not when the recording keeps takes or replaces", out.empty());

        pass = { 1.0, 1.01, false, false, true, 5 };
        out.clear();
        loop.process (first, out, pass);
        c.check ("live MIDI input: not when stopped", out.empty());

        loop.discardRecordings();
        pass = { 1.0, 1.01, false, true, true, 6 };
        out.clear();
        loop.process (first, out, pass);
        c.check ("live MIDI input: nor once the recording's thrown away", out.empty());

        loop.receive (first, on, 3, 0.0, 7, &inLoop);
        loop.prepare (48000.0, 480);
        pass = { 1.0, 1.01, false, true, true, 7 };
        loop.process (first, out, pass);
        pass = { 1.495, 1.505, true, true, true, 8 };
        out.clear();
        loop.process (first, out, pass);
        c.check ("live MIDI input: and forgotten when a graph's made ready to play it", out.empty());
    }

    void mackieChecks (Checks& c)
    {
        struct FakeHost final : mackie::Host
        {
            std::vector<std::vector<std::uint8_t>> sent;
            std::vector<mackie::Action> asked;
            bool waitingDisplays = false;
            std::uint32_t now = 1000;

            void send (int, const std::uint8_t* d, std::size_t n) override   { sent.emplace_back (d, d + n); }
            void perform (const mackie::Action& a) override                    { asked.push_back (a); }
            bool canChangeSong() override               { return true; }
            bool playsInStop() override                 { return false; }
            bool isScrolling() override                 { return false; }
            bool showsBigInputMeters() override         { return false; }
            int cpuPercent() override                   { return 7; }
            int firstParameter() override               { return 0; }
            float zeroDbFaderPosition() override        { return 0.75f; }
            std::string describeAuxLevel (float) override   { return "-6.0"; }
            std::uint32_t nowMs() override              { return now; }
            void pause (int) override                   {}
            void startTimer (mackie::Timer, int) override   {}
            void stopTimer (mackie::Timer) override     {}
            void displaysChanged() override             { waitingDisplays = true; }
        };

        FakeHost host;
        mackie::Surface surface (host);
        auto receive = [&] (std::initializer_list<std::uint8_t> bytes) { std::vector<std::uint8_t> v (bytes); surface.receive (0, v.data(), v.size()); };
        using mackie::Command;

        receive ({ 0xe1, 0x70, 0x7e });
        c.check ("Mackie: a fader moved is asked for, and sent back so its motor holds it",
                 host.asked.size() == 1 && host.asked[0].command == Command::fader && host.asked[0].channel == 1 && host.asked[0].value == 1.0f
                   && host.sent.size() == 1 && host.sent[0] == std::vector<std::uint8_t> { 0xe1, 0x70, 0x7e });

        host.asked.clear();
        receive ({ 0x90, 0x46, 0x7f });
        receive ({ 0x90, 0x09, 0x7f });
        receive ({ 0x90, 0x46, 0x00 });
        receive ({ 0x90, 0x10, 0x7f });
        receive ({ 0x90, 0x10, 0x00 });
        c.check ("Mackie: with Shift a solo isolates; a mute on press only",
                 host.asked.size() == 2 && host.asked[0].command == Command::soloIsolate && host.asked[0].channel == 1
                   && host.asked[1].command == Command::mute && ! host.asked[1].flag);

        host.asked.clear();
        receive ({ 0x90, 0x5b, 0x7f });
        host.now += 100;
        receive ({ 0x90, 0x5b, 0x7f });
        c.check ("Mackie: rewind pressed twice quickly goes back to the start",
                 host.asked.size() == 2 && host.asked[0].command == Command::rewind && host.asked[0].flag && host.asked[1].command == Command::home);

        host.asked.clear();
        receive ({ 0xb0, 0x12, 0x45 });
        c.check ("Mackie: a V-Pot turned left pans its channel", host.asked.size() == 1 && host.asked[0].command == Command::pan
                   && host.asked[0].channel == 2 && std::abs (host.asked[0].value + 0.1f) < 1.0e-6f);

        host.sent.clear();
        surface.timecodeChanged (12, 3, 45, 0, true, false);
        c.check ("Mackie: the timecode, a digit at a time, and its BEATS light",
                 host.sent.size() == 11 && host.sent[0] == std::vector<std::uint8_t> { 0xb0, 0x49, 0x20 } && host.sent[1] == std::vector<std::uint8_t> { 0xb0, 0x48, 0x31 }
                   && host.sent[9] == std::vector<std::uint8_t> { 0x90, 0x71, 0x00 } && host.sent[10] == std::vector<std::uint8_t> { 0x90, 0x72, 0x7f });

        host.sent.clear();
        host.waitingDisplays = false;
        surface.faderBankChanged (0, { "Drums", "Bass" });
        surface.showDisplays();
        const bool shown = host.waitingDisplays && ! host.sent.empty() && host.sent.back()[0] == 0xf0 && host.sent.back()[5] == 0x12
                             && std::string (host.sent.back().begin() + 7, host.sent.back().begin() + 13) == "Drums ";
        host.sent.clear();
        surface.showDisplays();
        c.check ("Mackie: track names on the display, and only what changed is sent", shown && host.sent.empty());

        host.sent.clear();
        surface.movePan (3, 0.5f);
        surface.moveFader (0, 0.5f);
        surface.moveFader (0, 0.5001f);
        c.check ("Mackie: a pan as its V-Pot's ring, a fader as its position, not sent again for the same place",
                 host.sent.size() == 2 && host.sent[0] == std::vector<std::uint8_t> { 0xb0, 0x33, 0x08 }
                   && host.sent[1] == std::vector<std::uint8_t> { 0xe0, 0x7f, 0x3f });

        c.check ("Mackie: what the assignment display shows", mackie::displayCode ('a') == 1 && mackie::displayCode ('P') == 0x10
                   && mackie::displayCode ('7') == 0x37 && mackie::displayCode ('-') == 0x20 && mackie::decode ("Gr\xc3\xbcn") == U"Grün");
    }

    void midiControlChecks (Checks& c)
    {
        midi::ControlParser parser;
        auto read = [&] (std::initializer_list<std::uint8_t> bytes) { std::vector<std::uint8_t> v (bytes); return parser.read (v.data(), v.size()); };

        auto cc = read ({ 0xb2, 7, 127 });
        auto pressure = read ({ 0xd0, 64 });
        c.check ("MIDI controls: a controller by its number and channel, channel pressure as one control, notes as none",
                 cc && cc->control == 0x10007 && cc->channel == 3 && cc->value == 1.0f
                   && pressure && pressure->control == 0x40000 && std::abs (pressure->value - 64.0f / 127.0f) < 1.0e-6f
                   && ! read ({ 0x90, 60, 100 }) && ! read ({ 0xb0, 7 }));

        const bool selects = ! read ({ 0xb0, 99, 1 }) && ! read ({ 0xb0, 98, 2 });
        auto nrpn = read ({ 0xb0, 6, 10 });
        const bool fine = ! read ({ 0xb0, 0x26, 5 });
        read ({ 0xb0, 101, 0 });
        read ({ 0xb0, 100, 3 });
        auto rpn = read ({ 0xb0, 6, 20 });
        c.check ("MIDI controls: NRPN and RPN numbers picked, moved by data entry, its fine value let go by",
                 selects && fine && nrpn && nrpn->control == 0x20000 + (1 << 7) + 2 && rpn && rpn->control == 0x30003);

        Tree tree (Xml::read (R"(<EDIT><TRACK id="1"/></EDIT>)"));
        song::TreeWriter w (tree);
        const auto& edit = tree.root();

        midi::edits::addMapping (w, edit, { 0x10007, 1, "Echo >> Mix", "5" });
        midi::edits::addMapping (w, edit, { 0x10007, 1, "Master volume", "9" });
        midi::edits::addMapping (w, edit, { 0x10008, 2, "Echo >> Mix", "5" });
        auto maps = midi::mappingsOf (edit);
        c.check ("MIDI mappings: kept on the end of the song; a mapped parameter moves to the new control",
                 edit.child (1).hasType ("CONTROLLERMAPPINGS") && maps.size() == 2
                   && maps[0].control == 0x10008 && maps[0].channel == 2 && maps[1].parameter == "Master volume"
                   && edit.child (1).child (0).get ("pluginID") == "5");

        c.check ("MIDI mappings: matched by name and owner, the master volume by name alone",
                 midi::isFor (maps[0], "Echo >> Mix", "5") && ! midi::isFor (maps[0], "Echo >> Mix", "6")
                   && midi::isFor (maps[1], "Master volume", "3") && midi::isFor ({ 1, 1, "x", "" }, "x", "6"));

        const bool removed = midi::edits::removeMapping (w, edit, "Echo >> Mix", "5");
        c.check ("MIDI mappings: one taken out, a missing one not", removed && midi::mappingsOf (edit).size() == 1
                   && ! midi::edits::removeMapping (w, edit, "Echo >> Mix", "5"));

        midi::edits::removeMapping (w, edit, "Master volume", "");
        c.check ("MIDI mappings: the list goes with the last", edit.numChildren() == 1 && edit.firstChild ("CONTROLLERMAPPINGS") == nullptr);
    }

    void routingEditChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TRANSPORT/><INPUTDEVICES><INPUTDEVICE name="in"/></INPUTDEVICES>
            <TRACK id="1"><PLUGIN type="a" id="5"/><MODIFIERS><LFO id="7"/><RANDOM id="8"/></MODIFIERS></TRACK>
            <TRACK id="2"><OUTPUTDEVICES><DEVICE name=""/></OUTPUTDEVICES></TRACK><FOLDERTRACK id="3"/><TRACK id="4"/></EDIT>)"));
        song::TreeWriter w (tree);
        const auto& edit = tree.root();
        const auto& first = edit.child (2);

        song::setOutputToTrack (w, edit, first, &edit.child (5));
        song::setOutputToTrack (w, edit, edit.child (3), nullptr);
        c.check ("routing edits: an output to the third track that plays clips (the folder isn't one), its parts made; to none, nothing",
                 first.firstChild ("OUTPUTDEVICES") != nullptr && first.firstChild ("OUTPUTDEVICES")->firstChild ("DEVICE")->get ("name") == "track 3"
                   && edit.child (3).child (0).child (0).get ("name") == "");

        auto& device = first.child (0);
        song::setSidechainSource (w, device, "2");
        song::addSidechainWires (w, device, 2);
        song::addSidechainWires (w, device, 2);
        auto* wires = device.firstChild ("SIDECHAINCONNECTIONS");
        c.check ("routing edits: a sidechain from a track, wired as a two-input device always was, without doubling",
                 device.get ("sidechainSourceID") == "2" && wires != nullptr && wires->numChildren() == 4
                   && wires->child (2).get ("srcChan") == "2" && wires->child (2).get ("dstChan") == "1");

        auto lfo = std::make_shared<Node> ("LFO");
        lfo->set ("id", "9");
        auto* list = first.firstChild ("MODIFIERS");
        auto* in = song::insertModulator (w, *list, lfo, 1);
        auto* last = song::insertModulator (w, *list, std::make_shared<Node> ("STEP"), -1);
        c.check ("routing edits: a modulator in before the nth, or on the end", in != nullptr && list->indexOf (*in) == 1 && last != nullptr && list->indexOf (*last) == 3
                   && song::insertModulator (w, *list, std::make_shared<Node> ("PLUGIN"), 0) == nullptr);

        const auto& input = edit.child (1).child (0);
        song::setInputTarget (w, input, "1", false, std::nullopt);
        song::setInputTarget (w, input, "2", false, 0);
        song::setInputTarget (w, input, "1", false, std::nullopt);
        song::setInputArmed (w, input, "1", true);
        const bool both = input.numChildren() == 2 && input.child (0).get ("targetID") == "2" && input.child (0).get ("targetIndex") == "0"
                            && input.child (1).get ("armed") == "1";
        song::setInputTarget (w, input, "4", true, std::nullopt);
        const bool only = input.numChildren() == 1 && input.child (0).get ("targetID") == "4";
        song::removeInputTarget (w, input, "4");
        c.check ("routing edits: an input onto targets (once each), armed, moved onto one only, and taken off", both && only && input.numChildren() == 0);

        const auto& transport = edit.child (0);
        song::setLoopRange (w, transport, -2.0, 50.0, 40.0);
        song::setPunching (w, transport, true);
        const bool punching = transport.get ("recordPunchInOut") == "1" && transport.get ("looping") == "0";
        song::setLooping (w, transport, true);
        c.check ("routing edits: the loop kept within the song, and looping and punching each turning the other off",
                 transport.get ("loopPoint1") == "0.0" && transport.get ("loopPoint2") == "40.0" && punching
                   && transport.get ("looping") == "1" && transport.get ("recordPunchInOut") == "0");
    }

    void takeChecks (Checks& c)
    {
        Tree tree (Xml::read (R"(<EDIT><TRACK id="1"><PLUGIN type="volume" id="2"/></TRACK></EDIT>)"));
        song::TreeWriter w (tree);
        const auto& track = tree.root().child (0);

        auto* first = song::addTake (w, track, "a", "Samples/Recorded/One.wav", 8.0, 4.0, 0.0);
        auto* second = song::addTake (w, track, "b", "Samples/Recorded/Two.wav", 8.0, 2.5, 0.5);
        const auto* list = song::takesOf (track);

        c.check ("takes: the list made on the first (after what the track had), numbered on, each with its file and place",
                 list != nullptr && track.indexOf (*list) == 1 && list->get ("cid") == "takes" && list->get ("next") == "3"
                   && first != nullptr && second != nullptr && list->numChildren() == 2
                   && list->child (0).get ("number") == "1" && list->child (1).get ("number") == "2"
                   && list->child (1).get ("source") == "Samples/Recorded/Two.wav" && list->child (1).get ("length") == "2.5"
                   && list->child (1).get ("offset") == "0.5" && list->child (0).get ("offset") == "0.0");

        song::removeTake (w, list->child (0));
        song::addTake (w, track, "c", "Samples/Recorded/Three.wav", 0.0, 1.0, 0.0);
        c.check ("takes: removed, and numbers never used again", list->numChildren() == 2 && list->child (0).get ("cid") == "b"
                   && list->child (1).get ("number") == "3" && list->get ("next") == "4");

        song::removeTake (w, track.child (0));
        c.check ("takes: only takes are removed as takes", track.numChildren() == 2);
    }

    void clipPlaceChecks (Checks& c)
    {
        c.check ("numbers written: whole, fractions, tiny and huge, as projects always have",
                 Values::fromDouble (3.0) == "3.0" && Values::fromDouble (0.25) == "0.25" && Values::fromDouble (-1.5) == "-1.5"
                   && Values::fromDouble (1.5e7) == "1.5e7" && Values::fromDouble (2.0e-6) == "2.0e-6" && Values::fromDouble (0.0) == "0.0"
                   && Values::fromDouble (0.1) == "0.1" && Values::fromDouble (1.0 / 3.0) == "0.3333333333333333",
                 Values::fromDouble (1.5e7) + " " + Values::fromDouble (2.0e-6) + " " + Values::fromDouble (0.0) + " " + Values::fromDouble (1.0 / 3.0));

        Tree tree (Xml::read (R"(<EDIT><TRACK id="1">
              <MIDICLIP id="2" start="1.0" length="2.0" offset="0.5"/>
              <AUDIOCLIP id="3" start="4.0" length="1.0"/>
            </TRACK></EDIT>)"));

        song::TreeWriter w (tree);
        auto clip = [&tree] (size_t i) -> const Node& { return tree.root().child (0).child (i); };
        auto placed = [&] (size_t i, double s, double e, double o)
        {
            auto p = song::placeOf (clip (i));
            return p.start == s && p.end == e && p.offset == o;
        };

        song::setClipStart (w, clip (0), 2.0, false, true);
        c.check ("clips: moved whole, its content with it", placed (0, 2.0, 4.0, 0.5) && clip (0).get ("start") == "2.0");

        song::setClipStart (w, clip (0), 3.0, true, false);
        c.check ("clips: its front moved in, what's in it staying put", placed (0, 3.0, 4.0, 1.5));

        song::setClipStart (w, clip (0), 5.0, false, false);
        c.check ("clips: a front moved past the end takes the end with it", placed (0, 5.0, 5.0, 1.5));

        song::setClipEnd (w, clip (0), 7.0, false);
        c.check ("clips: an end moved without keeping content moves what's in it (its offset never below 0)", placed (0, 5.0, 7.0, 0.0));

        song::setClipLength (w, clip (0), 1.0, true);
        song::setClipOffset (w, clip (0), -3.0);
        c.check ("clips: a length from its start; an offset never below 0", placed (0, 5.0, 6.0, 0.0));

        song::setClipStart (w, clip (0), -10.0, false, true);
        c.check ("clips: never before the song starts", placed (0, 0.0, 1.0, 0.0));

        song::setClipEnd (w, clip (0), song::longestSong + 100.0, true);
        c.check ("clips: never past the longest a song can be", song::placeOf (clip (0)).end == song::longestSong);

        song::removeClip (w, clip (1));
        c.check ("clips: taken out", tree.root().child (0).numChildren() == 1 && clip (0).get ("id") == "2");
    }

    void songChecks (Checks& c)
    {
        auto parse = [] (const std::string& xml) { return Xml::read (xml); };

        auto song = parse (R"(<EDIT>
              <TEMPOSEQUENCE><TEMPO startBeat="0" bpm="120" curve="1"/><TIMESIG numerator="4" denominator="4" startBeat="0"/></TEMPOSEQUENCE>
              <MARKERTRACK id="1"/>
              <FOLDERTRACK id="10" mute="1">
                <TRACK id="11" solo="yes" process="0"><CLIPSLOTS/><MIDICLIP id="20" start="1.0" length="-3"/><PLUGIN type="volume"/><AUDIOCLIP id="21" start="2" length="nan"/></TRACK>
              </FOLDERTRACK>
              <TRACK id="12"/>
              <MASTERTRACK id="2"/>
            </EDIT>)");

        auto tracks = song::tracksOf (*song);
        using K = song::Track::Kind;
        c.check ("song: tracks in the song's order, each folder before what's in it",
                 tracks.size() == 5 && tracks[0].kind() == K::marker && tracks[1].kind() == K::folder && tracks[2].id() == 11
                   && tracks[3].kind() == K::audio && tracks[3].id() == 12 && tracks[4].kind() == K::master);
        c.check ("song: a track's mute, solo, processing and folder read as they always have",
                 tracks[1].muted() && ! tracks[2].muted() && tracks[2].soloed() && ! tracks[2].processing() && tracks[3].processing()
                   && tracks[2].folder() == &tracks[1].node && tracks[3].folder() == nullptr);

        auto clips = tracks[2].clips();
        c.check ("song: a track's clips, and nothing else of it",
                 clips.size() == 2 && song::Clip { *clips[0] }.kind() == song::Clip::Kind::midi && song::Clip { *clips[1] }.id() == 21);
        c.check ("song: a length that can't be one is none",
                 clips.size() == 2 && song::Clip { *clips[0] }.lengthSeconds() == 0.0 && song::Clip { *clips[1] }.lengthSeconds() == 0.0
                   && song::Clip { *clips[1] }.startSeconds() == 2.0 && song::Clip { *clips[1] }.speed() == 1.0);

        // Audio clips: loops in seconds or beats, fades sharing a short clip
        {
            auto edit = parse (R"(<EDIT><TEMPOSEQUENCE><TEMPO startBeat="0" bpm="120" curve="1"/><TIMESIG numerator="4" denominator="4" startBeat="0"/></TEMPOSEQUENCE></EDIT>)");
            const auto tempo = TempoMap::fromSong (*edit);
            auto inSeconds = parse (R"(<AUDIOCLIP start="1" length="4" loopStart="0.5" loopLength="1.25" loopStartBeats="3" loopLengthBeats="2"/>)");
            auto inBeats = parse (R"(<AUDIOCLIP start="1" length="4" autoTempo="1" loopStart="0.5" loopLength="1.25" loopStartBeats="3" loopLengthBeats="2"/>)");
            auto unlooped = parse (R"(<AUDIOCLIP start="1" length="4" autoTempo="1" loopStart="0.5" loopLength="1.25"/>)");
            const song::AudioClip s { { *inSeconds } }, b { { *inBeats } }, u { { *unlooped } };
            const auto rs = s.loopRange (tempo), rb = b.loopRange (tempo), ru = u.loopRange (tempo);

            c.check ("song: an audio clip loops in seconds, or in beats at the tempo where it starts if it follows the tempo",
                     s.looping() && rs.start == 0.5 && rs.end == 1.75 && b.looping() && rb.start == 1.5 && rb.end == 2.5
                       && ! u.looping() && ru.start == 0.5 && ru.end == 1.75);

            auto faded = parse (R"(<AUDIOCLIP start="0" length="1" fadeIn="0.75" fadeOut="0.5" fadeInType="3" fadeOutType="9" fadeOutBehaviour="1"/>)");
            auto fits = parse (R"(<AUDIOCLIP start="0" length="2" fadeIn="0.75" fadeOut="0.5"/>)");
            const song::AudioClip f { { *faded } }, g { { *fits } };

            c.check ("song: an audio clip's fades share it in proportion when together they're longer, with their shapes",
                     std::abs (f.fadeInSeconds() - 0.6) < 1e-12 && std::abs (f.fadeOutSeconds() - 0.4) < 1e-12
                       && g.fadeInSeconds() == 0.75 && g.fadeOutSeconds() == 0.5
                       && f.fadeInCurve() == song::AudioClip::Curve::concave && f.fadeOutCurve() == song::AudioClip::Curve::linear
                       && f.fadeOutSlows() && ! f.fadeInSlows() && g.fadeInCurve() == song::AudioClip::Curve::linear);
        }

        // Routing: outputs by number, circles broken, submixes, mute and solo through folders
        {
            auto routed = parse (R"xml(<EDIT>
                  <TRACK id="1"><OUTPUTDEVICES><DEVICE name="track 3 (Bus)"/></OUTPUTDEVICES></TRACK>
                  <FOLDERTRACK id="2" solo="1"><PLUGIN type="vca"/><PLUGIN type="text"/>
                    <TRACK id="3" mute="1"><OUTPUTDEVICES><DEVICE name="track 1"/></OUTPUTDEVICES></TRACK>
                  </FOLDERTRACK>
                  <TRACK id="4"><OUTPUTDEVICES><DEVICE name="track 3"/></OUTPUTDEVICES></TRACK>
                  <FOLDERTRACK id="5" process="0"><PLUGIN type="volume"/>
                    <TRACK id="6"><OUTPUTDEVICES><DEVICE name="track 5"/></OUTPUTDEVICES></TRACK>
                  </FOLDERTRACK>
                  <TRACK id="7"><OUTPUTDEVICES><DEVICE name="track 6"/></OUTPUTDEVICES></TRACK>
                  <TRACK id="8"><OUTPUTDEVICES><DEVICE name="track 5"/></OUTPUTDEVICES></TRACK>
                  <TRACK id="9"><OUTPUTDEVICES><DEVICE name="track 5"/></OUTPUTDEVICES></TRACK>
                  <TRACK id="10"><OUTPUTDEVICES><DEVICE name="(default audio output)"/></OUTPUTDEVICES></TRACK>
                </EDIT>)xml");

            const song::Routing r (*routed);
            std::map<uint64_t, const Node*> byId;

            for (auto& t : r.tracks())
                byId[t.id()] = &t.node;

            auto dest = [&] (uint64_t id) -> uint64_t
            {
                auto* d = r.destination (*byId[id]);
                return d != nullptr ? song::Track { *d }.id() : 0;
            };

            c.check ("song: a track goes to the Nth that plays clips, not to itself, round a circle, or to an output that isn't a track",
                     r.audioTrackNumber (*byId[4]) == 3 && dest (1) == 4 && dest (3) == 1 && dest (4) == 0
                       && dest (7) == 0 && dest (8) == 0 && dest (9) == 7 && dest (10) == 0 && dest (2) == 0,
                     std::to_string (dest (1)) + " " + std::to_string (dest (7)) + " " + std::to_string (dest (9)));

            c.check ("song: a folder with a device of its own is a submix, going where the first track in it goes; with only "
                     "VCAs and notes it isn't",
                     ! r.isSubmix (*byId[2]) && r.isSubmix (*byId[5]) && r.isPartOfSubmix (*byId[6]) && ! r.isPartOfSubmix (*byId[3])
                       && dest (5) == 7 && dest (6) == 7);

            c.check ("song: soloing a folder solos what's in it and what that goes to; a muted track isn't heard, nor is "
                     "anything not soloed while something is; switching a folder off switches off what's in it",
                     r.anySoloed() && r.isSoloed (*byId[3], true) && ! r.isHeard (*byId[3]) && r.isSoloed (*byId[2], true)
                       && r.isHeard (*byId[2]) && ! r.isHeard (*byId[10]) && ! r.isProcessing (*byId[6])
                       && ! r.isProcessing (*byId[5]) && r.isProcessing (*byId[1]));
        }

        // Channels and notes as they've always been read
        auto channelOf = [&] (const char* xml) { auto n = parse (xml); return song::MidiClip { { *n } }.channel(); };
        c.check ("song: a MIDI clip's channel, missing or 0 the first and past 16 the last",
                 channelOf ("<MIDICLIP><SEQUENCE/></MIDICLIP>") == 1 && channelOf ("<MIDICLIP><SEQUENCE channelNumber=\"0\"/></MIDICLIP>") == 1
                   && channelOf ("<MIDICLIP><SEQUENCE channelNumber=\"10\"/></MIDICLIP>") == 10
                   && channelOf ("<MIDICLIP><SEQUENCE channelNumber=\"20\"/></MIDICLIP>") == 16
                   && channelOf ("<MIDICLIP currentTake=\"1\"><TAKES><SEQUENCE channelNumber=\"3\"/><SEQUENCE channelNumber=\"4\"/></TAKES></MIDICLIP>") == 4);

        {
            auto n = parse (R"(<NOTE p="200" b="1.5" l="-1" v="-4" lift="300" m="yes"/>)");
            const song::Note note { *n };
            c.check ("song: a note's pitch, length and velocities kept in range as they always have been",
                     note.pitch() == 127 && note.lengthBeats() == 0.0 && note.velocity() == 0 && note.releaseVelocity() == 44
                       && note.muted() && note.startBeat() == 1.5);
        }

        // What a MIDI clip plays (120 BPM: half a second a beat)
        auto playback = [&] (const std::string& clipXml, std::vector<song::MidiEvent>& events, std::string& whyNot)
        {
            auto edit = parse (R"(<EDIT><TEMPOSEQUENCE><TEMPO startBeat="0" bpm="120" curve="1"/><TIMESIG numerator="4" denominator="4" startBeat="0"/></TEMPOSEQUENCE></EDIT>)");
            auto clip = parse (clipXml);
            const auto tempo = TempoMap::fromSong (*edit);
            return song::MidiClip { { *clip } }.playback (tempo, [] (int bank) { return bank; }, events, whyNot);
        };

        auto matches = [] (const std::vector<song::MidiEvent>& events, const std::vector<song::MidiEvent>& expected, std::string& detail)
        {
            bool same = events.size() == expected.size();

            for (size_t i = 0; same && i < events.size(); ++i)
                same = std::abs (events[i].seconds - expected[i].seconds) < 1.0e-9 && events[i].bytes == expected[i].bytes;

            if (! same)
            {
                std::ostringstream s;

                for (auto& e : events)
                {
                    s << e.seconds << ":";
                    for (auto b : e.bytes) s << " " << std::hex << (int) b << std::dec;
                    s << "; ";
                }

                detail = s.str();
            }

            return same;
        };

        {
            std::vector<song::MidiEvent> events;
            std::string whyNot, detail;
            const bool played = playback (R"(<MIDICLIP start="1.0" length="2.0" offset="1.0">
                  <SEQUENCE channelNumber="2">
                    <NOTE p="60" b="2" l="1" v="100"/>
                    <NOTE p="60" b="2.5" l="1" v="90"/>
                    <NOTE p="64" b="1" l="2" v="80"/>
                    <NOTE p="62" b="3" l="1" v="80" m="1"/>
                    <NOTE p="65" b="5.8" l="1" v="70"/>
                    <NOTE p="67" b="6.2" l="1" v="70"/>
                    <CONTROL b="0" type="7" val="12800"/>
                    <CONTROL b="1" type="7" val="6400"/>
                    <CONTROL b="1" type="4101" val="8192"/>
                    <CONTROL b="4" type="4097" val="640" metadata="300"/>
                    <SYSEX time="3" data="f0 7e 7f f7"/>
                  </SEQUENCE>
                </MIDICLIP>)", events, whyNot);

            c.check ("song: a MIDI clip plays its notes from where it starts, each cut short by the next of the same pitch, "
                     "ending a tenth of a millisecond early and by the clip's end, with the controllers it starts with",
                     played && matches (events, {
                         { 0.0, { 0xb1, 7, 100 } }, { 0.0, { 0xe1, 0, 64 } }, { 0.0, { 0x91, 64, 80 } }, { 0.0, { 0x91, 60, 100 } },
                         { 0.25, { 0x81, 60, 0 } }, { 0.25, { 0x91, 60, 90 } },
                         { 0.4999, { 0x81, 64, 0 } },
                         { 0.5, { 0xf0, 0x7e, 0x7f, 0xf7 } },
                         { 0.7499, { 0x81, 60, 0 } },
                         { 1.0, { 0xb1, 0, 1 } }, { 1.0, { 0xb1, 0x20, 44 } }, { 1.0, { 0xc1, 5 } },
                         { 1.9, { 0x91, 65, 70 } }, { 1.9999, { 0x81, 65, 0 } } }, detail), detail);
        }

        {
            std::vector<song::MidiEvent> events;
            std::string whyNot, detail;
            const bool played = playback (R"(<MIDICLIP start="0" length="2.0" loopStartBeats="1" loopLengthBeats="2">
                  <SEQUENCE><NOTE p="60" b="0.5" l="1" v="100"/><NOTE p="61" b="2.5" l="1" v="100"/></SEQUENCE>
                </MIDICLIP>)", events, whyNot);

            c.check ("song: a looped MIDI clip plays its loop over and over, notes cut to it",
                     played && matches (events, {
                         { 0.0, { 0x90, 60, 100 } }, { 0.2499, { 0x80, 60, 0 } }, { 0.75, { 0x90, 61, 100 } }, { 0.9999, { 0x80, 61, 0 } },
                         { 1.0, { 0x90, 60, 100 } }, { 1.2499, { 0x80, 60, 0 } }, { 1.75, { 0x90, 61, 100 } }, { 1.9999, { 0x80, 61, 0 } } }, detail), detail);
        }

        {
            auto firstOn = [&] (const std::string& clipXml)
            {
                std::vector<song::MidiEvent> events;
                std::string whyNot;
                return playback (clipXml, events, whyNot) && ! events.empty() ? events.front().seconds : -1.0;
            };

            const auto full = firstOn (R"(<MIDICLIP start="0" length="2"><QUANTISATION type="1/4 beat"/><SEQUENCE><NOTE p="60" b="0.13" l="1" v="1"/></SEQUENCE></MIDICLIP>)");
            const auto part = firstOn (R"(<MIDICLIP start="0" length="2"><QUANTISATION type="1/4 beat" amount="0.5"/><SEQUENCE><NOTE p="60" b="0.13" l="1" v="1"/></SEQUENCE></MIDICLIP>)");
            const auto legacy = firstOn (R"(<MIDICLIP start="0" length="2" quantisation="1/2 beat"><QUANTISATION type="1/4 beat"/><SEQUENCE><NOTE p="60" b="0.13" l="1" v="1"/></SEQUENCE></MIDICLIP>)");
            const auto unknown = firstOn (R"(<MIDICLIP start="0" length="2"><QUANTISATION type="1/5 beat"/><SEQUENCE><NOTE p="60" b="0.13" l="1" v="1"/></SEQUENCE></MIDICLIP>)");

            c.check ("song: a MIDI clip quantised all the way, part way, by its old setting, and not by a kind there isn't",
                     std::abs (full - 0.125) < 1e-12 && std::abs (part - 0.095) < 1e-7 && legacy == 0.0 && std::abs (unknown - 0.065) < 1e-12,
                     std::to_string (full) + " " + std::to_string (part) + " " + std::to_string (legacy) + " " + std::to_string (unknown));
        }

        {
            auto clip = parse (R"(<MIDICLIP start="3" length="2" offset="0.5" loopStartBeats="1" loopLengthBeats="2">
                  <QUANTISATION type="1/8 beat" amount="0.75"/>
                  <SEQUENCE channelNumber="3">
                    <NOTE p="60" b="0" l="1" v="100"/><NOTE p="60" b="0.5" l="1" v="90"/><NOTE p="61" b="0.25" l="1" v="1" m="1"/>
                    <CONTROL b="2" type="7" val="1280"/><SYSEX time="1" data="f0f7"/>
                  </SEQUENCE>
                </MIDICLIP>)");

            const song::MidiClip view { { *clip } };
            std::vector<song::MidiEvent> events;
            std::string whyNot, detail;
            auto edit = parse (R"(<EDIT><TEMPOSEQUENCE><TEMPO startBeat="0" bpm="90" curve="1"/><TIMESIG numerator="6" denominator="8" startBeat="0"/></TEMPOSEQUENCE></EDIT>)");
            const auto tempo = TempoMap::fromSong (*edit);
            const auto q = view.quantise();

            c.check ("song: a MIDI clip played in beats plays everything it has at its own beat, notes cut short by the next of "
                     "the same pitch, with its quantising and its offset in quarter notes",
                     view.playbackInBeats ({}, events, whyNot)
                       && matches (events, { { 0.0, { 0x92, 60, 100 } }, { 0.5, { 0x82, 60, 0 } }, { 0.5, { 0x92, 60, 90 } },
                                             { 1.0, { 0xf0, 0xf7 } }, { 1.5, { 0x82, 60, 0 } }, { 2.0, { 0xb2, 7, 10 } } }, detail)
                       && q.enabled && q.fraction == 0.125 && q.proportion == 0.75f && view.offsetInBeats (tempo) == 0.75,
                     detail);
        }

        {
            // Notes with expression of their own: each on a channel of its own (from 2), sent
            // what it starts with (bend over 48 semitones, pressure, timbre as CC 74) before its
            // note-on, then how it changes (none past its end). A muted note takes no channel.
            std::vector<song::MidiEvent> events;
            std::string whyNot, detail;
            const bool played = playback (R"(<MIDICLIP start="0" length="4" mpeMode="1"><SEQUENCE channelNumber="1">
                  <NOTE p="60" b="0" l="2" v="100" bend="1" timb="0.25" lift="20">
                    <PITCHBEND b="0.5" v="2"/><PRESSURE b="1" v="0.5"/><TIMBRE b="3" v="1"/>
                  </NOTE>
                  <NOTE p="67" b="0.5" l="1" v="90" m="1"/>
                  <NOTE p="64" b="1" l="1" v="0"/>
                </SEQUENCE></MIDICLIP>)", events, whyNot);

            c.check ("song: an MPE clip plays each note on a channel of its own, with what it starts with, then how it changes",
                     played && matches (events, { { 0.0, { 0xe1, 42, 65 } }, { 0.0, { 0xd1, 0 } }, { 0.0, { 0xb1, 74, 32 } }, { 0.0, { 0x91, 60, 100 } },
                                                  { 0.25, { 0xe1, 85, 66 } },
                                                  { 0.5, { 0xd1, 64 } },
                                                  { 0.5, { 0xe2, 0, 64 } }, { 0.5, { 0xd2, 0 } }, { 0.5, { 0xb2, 74, 64 } }, { 0.5, { 0x92, 64, 1 } },
                                                  { 0.9999, { 0x81, 60, 20 } }, { 0.9999, { 0x82, 64, 0 } } }, detail),
                     whyNot + detail);
        }

        {
            // Looped so its note is cut by the loop's start: what it had reached by then is what
            // it starts with, and the rest of its expression keeps its place. The same note
            // again takes the channel it had.
            std::vector<song::MidiEvent> events;
            std::string whyNot, detail;
            const bool played = playback (R"(<MIDICLIP start="0" length="2" mpeMode="1" loopStartBeats="1" loopLengthBeats="2"><SEQUENCE>
                  <NOTE p="60" b="0" l="2" v="100"><PITCHBEND b="0.5" v="3"/><PITCHBEND b="1.5" v="4"/></NOTE>
                </SEQUENCE></MIDICLIP>)", events, whyNot);

            c.check ("song: an MPE note cut by its loop starts with the expression it had reached, the rest kept in place",
                     played && matches (events, { { 0.0, { 0xe1, 127, 67 } }, { 0.0, { 0xd1, 0 } }, { 0.0, { 0xb1, 74, 64 } }, { 0.0, { 0x91, 60, 100 } },
                                                  { 0.25, { 0xe1, 42, 69 } }, { 0.4999, { 0x81, 60, 0 } },
                                                  { 1.0, { 0xe1, 127, 67 } }, { 1.0, { 0xd1, 0 } }, { 1.0, { 0xb1, 74, 64 } }, { 1.0, { 0x91, 60, 100 } },
                                                  { 1.25, { 0xe1, 42, 69 } }, { 1.4999, { 0x81, 60, 0 } } }, detail),
                     whyNot + detail);
        }

        {
            // In beats, notes of the same pitch overlap (each has a channel of its own) and its
            // expression is at its own beats
            auto clip = parse (R"(<MIDICLIP mpeMode="1"><SEQUENCE><NOTE p="60" b="0" l="2" v="100"><PRESSURE b="1.5" v="1"/></NOTE>
                                   <NOTE p="60" b="1" l="2" v="80"/></SEQUENCE></MIDICLIP>)");
            std::vector<song::MidiEvent> events;
            std::string whyNot, detail;
            const bool played = song::MidiClip { { *clip } }.playbackInBeats ({}, events, whyNot);
            c.check ("song: an MPE clip played in beats keeps overlapping notes of a pitch apart, its expression at its own beats",
                     played && matches (events, { { 0.0, { 0xe1, 0, 64 } }, { 0.0, { 0xd1, 0 } }, { 0.0, { 0xb1, 74, 64 } }, { 0.0, { 0x91, 60, 100 } },
                                                  { 1.0, { 0xe2, 0, 64 } }, { 1.0, { 0xd2, 0 } }, { 1.0, { 0xb2, 74, 64 } }, { 1.0, { 0x92, 60, 80 } },
                                                  { 1.5, { 0xd1, 127 } }, { 2.0, { 0x81, 60, 0 } }, { 3.0, { 0x82, 60, 0 } } }, detail),
                     whyNot + detail);
        }

        {
            std::vector<song::MidiEvent> events;
            std::string comp, groove;
            const bool compPlayed = playback (R"(<MIDICLIP start="0" length="2" currentTake="1"><TAKES>
                                                     <SEQUENCE><NOTE p="40" b="0" l="1" v="100"/></SEQUENCE>
                                                     <SEQUENCE isComp="1"><NOTE p="62" b="0.5" l="0.5" v="100"/></SEQUENCE>
                                                   </TAKES></MIDICLIP>)", events, comp);
            c.check ("song: a comped MIDI clip plays the notes kept in its comp",
                     compPlayed && events.size() == 2 && events[0].bytes.size() == 3 && events[0].bytes[1] == 62 && std::abs (events[0].seconds - 0.25) < 1.0e-9,
                     comp);

            // The second eighth of a beat with a swing half the way to the next (0.506 of it)
            // lands at 1.253 eighths: 0.6265 of a beat, 0.31325 seconds at 120 BPM
            const bool groovePlayed = playback (R"(<MIDICLIP start="0" length="2"><GROOVE current="Swing 1/2 50%"/>
                                                     <SEQUENCE><NOTE p="60" b="0.5" l="0.25" v="100"/></SEQUENCE></MIDICLIP>)", events, groove);
            c.check ("song: a MIDI clip with a groove plays its notes where the groove moves them",
                     groovePlayed && events.size() == 2 && std::abs (events[0].seconds - 0.31325) < 1.0e-6,
                     events.empty() ? groove : std::to_string (events[0].seconds));
        }
    }

    void collaborationChecks (Checks& c)
    {
        namespace C = Collaboration;

        auto node = [] (const std::string& type, std::initializer_list<std::pair<std::string, std::string>> props = {})
        {
            auto n = std::make_unique<Node> (type);

            for (auto& [k, v] : props)
                n->set (k, v);

            return n;
        };

        auto song = node ("EDIT");
        auto& root = *song;
        auto& t1 = root.insert (node ("TRACK", { { "id", "1001" } }));
        t1.insert (node ("CLIPSLOTS"));
        t1.insert (node ("PLUGIN", { { "type", "volume" } }));
        t1.insert (node ("MODIFIERS"));
        t1.insert (node ("PLUGIN", { { "type", "level" } }));
        auto& t2 = root.insert (node ("TRACK", { { "id", "1099511627777" } }));
        t2.insert (node ("SEQUENCE"));
        auto& comments = root.insert (node ("ELSEWHERE_COMMENTS"));
        comments.insert (node ("COMMENT", { { "cid", "c-1" } }));
        auto& section = root.insert (node ("MIDICLIP", { { "id", "1003" }, { "tdSection", "1" } }));
        auto& notes = section.insert (node ("SEQUENCE"));
        auto& devices = root.insert (node ("INPUTDEVICES"));
        devices.insert (node ("INPUTDEVICE"));
        root.insert (node ("TRANSPORT"));

        // Every node found again from its path
        bool allFound = true;
        root.visit ([&] (const Node& n)
        {
            auto path = C::pathTo (n, root);
            allFound = allFound && path && C::resolve (root, *path) == &n;
        });
        c.check ("collaboration: every node found again from its path", allFound);

        auto level = C::pathTo (t1.child (3), root);
        c.check ("collaboration: an item by its id, anything else by its place among its type",
                 level && C::keyFor (*level, "volume") == "TRACK#1001/PLUGIN[1]/volume", level ? C::keyFor (*level, "volume") : "");
        auto comment = C::pathTo (comments.child (0), root);
        c.check ("collaboration: Elsewhere's own items by their cid",
                 comment && C::keyFor (*comment, "text") == "ELSEWHERE_COMMENTS[0]/COMMENT@c-1/text", comment ? C::keyFor (*comment, "text") : "");
        c.check ("collaboration: items named the same everywhere", C::itemKey (t2) == "TRACK:1099511627777" && C::itemKey (comments.child (0)) == "COMMENT:c-1"
                                                                    && C::itemKey (t1.child (0)).empty());

        // A child taken out: named from where it was, among those of its type before it
        auto taken = t1.take (3);
        auto removed = C::stepForRemoved (t1, *taken, 3);
        c.check ("collaboration: a child taken out named from where it was", removed.type == "PLUGIN" && removed.by == C::Step::By::place && removed.place == 1);
        t1.insert (std::move (taken), 3);

        c.check ("collaboration: what's per machine or worked out on each isn't shared",
                 C::isExcludedTree (devices.child (0)) && C::isExcludedTree (notes) && ! C::isExcludedTree (t2.child (0)) && ! C::isExcludedTree (t1));
        c.check ("collaboration: the loop's shared, the rest of the transport isn't",
                 C::isSharedTransportProperty (root.child (root.numChildren() - 1), "looping") && ! C::isSharedTransportProperty (root.child (root.numChildren() - 1), "position"));
        c.check ("collaboration: saved-by and window places aren't shared", C::isExcludedProperty ("lastSignificantChange") && C::isExcludedProperty ("windowX") && ! C::isExcludedProperty ("volume"));
        c.check ("collaboration: true and false as text has always been read",
                 C::isTrue ("1") && C::isTrue (" 2") && C::isTrue ("True") && C::isTrue (" yes ") && ! C::isTrue ("0") && ! C::isTrue ("") && ! C::isTrue ("no") && ! C::isTrue ("x1"));

        // Item ids
        namespace Ids = C::ItemIds;
        c.check ("item ids: read as they've always been", Ids::parse ("1001") == 1001 && Ids::parse (" 12x") == 12 && Ids::parse ("abc") == 0 && Ids::parse ("") == 0);
        c.check ("item ids: the next one past the highest", Ids::next (root) == 1099511627778ull);
        c.check ("item ids: the first is 1001", Ids::next (Node ("EDIT")) == 1001);
        c.check ("item ids: hashed by code point, times 101", Ids::hash ("abc") == 999494 && Ids::hash ("\xc3\xa9") == 233 && Ids::hash ("") == 0);

        const auto range = Ids::rangeFor ("aaaaaaaaaaaaaaaa");
        c.check ("item ids: a collaborator's range, of 2^40, past the ids anyone starts with",
                 range.end - range.first == (1ull << 40) && range.first >= (1ull << 40) && range.first % (1ull << 40) == 0);
        c.check ("item ids: a collaborator's next is the first of their range past its start", Ids::next (root, range) == range.first + 1);
        t2.set ("groupID", std::to_string (range.first + 41));
        c.check ("item ids: and one past the highest of theirs", Ids::next (root, range) == range.first + 42);
        c.check ("item ids: two people, two ranges", Ids::rangeFor ("bbbbbbbbbbbbbbbb").first != range.first);
    }

    void stretchKeyChecks (Checks& c)
    {
        Stretch::Job job;
        job.crossfadeSeconds = 0.01;
        job.lengthSeconds = 4.0;

        for (int i = 0; i < 3; ++i)
        {
            Stretch::Segment s;
            s.startSeconds = i * 1.5;
            s.lengthSeconds = 1.5;
            s.startSample = i * 60000;
            s.lengthSamples = 60000;
            s.ratio = 1.2f;
            s.fadeIn = i > 0;
            s.fadeOut = i < 2;
            job.segments.push_back (s);
        }

        const auto key = Stretch::keyOf (job);
        c.check ("stretch key: the same job, the same key", Stretch::keyOf (Stretch::Job (job)) == key);

        // Each thing that goes into the sound, changed as little as it can be
        std::vector<std::pair<std::string, std::function<void (Stretch::Job&)>>> changes {
            { "the crossfade",                [] (Stretch::Job& j) { j.crossfadeSeconds = std::nextafter (j.crossfadeSeconds, 1.0); } },
            { "the clip's length",            [] (Stretch::Job& j) { j.lengthSeconds = std::nextafter (j.lengthSeconds, 5.0); } },
            { "the lighter setting",          [] (Stretch::Job& j) { j.cheaper = true; } },
            { "a segment's start",            [] (Stretch::Job& j) { j.segments[1].startSeconds = std::nextafter (j.segments[1].startSeconds, 2.0); } },
            { "a segment's length",           [] (Stretch::Job& j) { j.segments[1].lengthSeconds = std::nextafter (j.segments[1].lengthSeconds, 2.0); } },
            { "where in the file",            [] (Stretch::Job& j) { j.segments[1].startSample += 1; } },
            { "how much of the file",         [] (Stretch::Job& j) { j.segments[1].lengthSamples += 1; } },
            { "a ratio, slightly",            [] (Stretch::Job& j) { j.segments[1].ratio = std::nextafter (j.segments[1].ratio, 2.0f); } },
            { "a transposition, slightly",    [] (Stretch::Job& j) { j.segments[1].semitones = 0.001f; } },
            { "a crossfade in",               [] (Stretch::Job& j) { j.segments[0].fadeIn = true; } },
            { "a crossfade out",              [] (Stretch::Job& j) { j.segments[2].fadeOut = true; } },
            { "playing on into the file",     [] (Stretch::Job& j) { j.segments[2].followedBySilence = true; } },
            { "a segment more",               [] (Stretch::Job& j) { j.segments.push_back (j.segments.back()); } },
            { "two segments swapped",         [] (Stretch::Job& j) { std::swap (j.segments[0], j.segments[1]); } },
        };

        std::vector<uint64_t> keys { key };

        for (auto& [name, change] : changes)
        {
            auto changed = job;
            change (changed);
            const auto k = Stretch::keyOf (changed);
            c.check ("stretch key: changes with " + name, k != key);
            keys.push_back (k);
        }

        std::sort (keys.begin(), keys.end());
        c.check ("stretch key: every change a different key", std::adjacent_find (keys.begin(), keys.end()) == keys.end());
    }

    void summaryChecks (Checks& c)
    {
        using Level = Summary::Level;

        c.check ("summary: a level's range, as whole numbers that are never the same",
                 Level::of (0.0f, 0.0f) == Level { 0, 1 } && Level::of (1.0f, 1.0f) == Level { 126, 127 }
                   && Level::of (-1.0f, 1.0f) == Level { -127, 127 } && Level::of (-2.0f, 2.0f) == Level { -128, 127 }
                   && Level::of (-0.5f, 0.25f) == Level { -64, 32 });

        // Two channels of sawtooth, the second quieter and upside down, a block and a bit long,
        // ending part way into a point
        struct Saw final : AudioReader
        {
            static float at (int channel, int64_t i)
            {
                const auto v = (float) ((i % 300) - 150) / 150.0f * (0.3f + 0.6f * (float) ((i / 1000) % 3) / 2.0f);
                return channel == 0 ? v : -0.25f * v;
            }

            int getNumChannels() const override         { return 2; }
            double getSampleRate() const override       { return 48000.0; }
            int64_t getLengthInSamples() const override { return 65536 + 1000 + 77; }

            bool read (const int* channels, float* const* dest, int num, int64_t start, int numSamples) override
            {
                for (int d = 0; d < num; ++d)
                    for (int i = 0; i < numSamples; ++i)
                        dest[d][i] = start + i < getLengthInSamples() ? at (channels[d], start + i) : 0.0f;

                return true;
            }
        };

        Saw saw;
        const auto length = saw.getLengthInSamples();
        auto truly = [&] (int channel, int64_t from, int64_t num)
        {
            float lo = 0.0f, hi = 0.0f;

            for (int64_t i = from; i < from + num; ++i)
            {
                const auto v = i < length ? Saw::at (channel, i) : 0.0f;
                lo = i == from ? v : std::min (lo, v);
                hi = i == from ? v : std::max (hi, v);
            }

            return Level::of (lo, hi);
        };

        Summary summary (2, 48000.0, length);
        const auto firstBlock = summary.addFrom (saw);
        const auto partly = summary.getNumDone() == 65536 && ! firstBlock
                              && summary.range (0, 255, 255) == truly (0, 255 * 256, 256)
                              && summary.range (0, 256, 256) == Level {};
        c.check ("summary: made a block at a time, and what's not made yet is silent", partly);

        summary.makeFrom (saw);
        const auto lastPoint = (int) (length / 256);
        bool same = summary.isDone() && summary.getNumDone() == length;

        for (int ch = 0; ch < 2; ++ch)
            for (int p = 0; same && p < lastPoint; ++p)
                same = summary.range (ch, p, p) == truly (ch, (int64_t) p * 256, 256);

        c.check ("summary: every 256 samples' range, on each channel, and the part-point at the end left silent",
                 same && summary.range (0, lastPoint, lastPoint) == Level {} && summary.range (1, lastPoint + 5, lastPoint + 9) == Level { 1, 0 }
                   && summary.range (0, -1, 3) == Level { 1, 0 } && summary.range (2, 0, 3) == Level { 1, 0 });

        float lo = 0.0f, hi = 0.0f;
        summary.approximateRange (1000.0 / 48000.0, 1500.0 / 48000.0, 0, lo, hi);
        const auto approx = summary.range (0, 3, 6);
        c.check ("summary: a range between two times, from the points they take in",
                 lo == approx.low / 128.0f && hi == approx.high / 128.0f && std::abs (summary.getApproximatePeak() - 113.0f / 127.0f) < 0.02f,
                 std::to_string (summary.getApproximatePeak()));

        // A column of pixels per two points, from the points; and per 64 samples, from the file
        Summary::Columns columns;
        const auto coarse = columns.refill (summary, nullptr, 100, 0.0, 100 * 512 / 48000.0);
        same = coarse && columns.getWidth() == 100 && columns.getNumChannels() == 2;

        for (int i = 0; same && i < 100; ++i)
            same = columns.get (1)[i] == summary.range (1, 2 * i, 2 * i + 2);

        c.check ("summary: zoomed out, each column the range of the points it takes in", same);

        const auto fine = columns.refill (summary, &saw, 400, 0.5, 0.5 + 400 * 64 / 48000.0);
        same = fine;

        for (int i = 0; same && i < 400; ++i)
            same = columns.get (0)[i] == truly (0, 24000 + i * 64, 64);

        c.check ("summary: zoomed in further than the points, each column read from the file", same);
        c.check ("summary: nothing to show over no time, or no columns",
                 ! columns.refill (summary, nullptr, 0, 0.0, 1.0) && ! columns.refill (summary, nullptr, 10, 1.0, 1.0));

        // Made in the background, and kept while they're used
        Summaries summaries;
        int opened = 0;
        auto open = [&]() -> std::shared_ptr<AudioReader> { ++opened; return std::make_shared<Saw>(); };
        auto first = summaries.get ("saw", open);
        summaries.waitUntilDone();
        const auto again = summaries.get ("saw", open);
        const auto none = summaries.get ("none", [] { return std::shared_ptr<AudioReader>(); });
        c.check ("summary: made in the background, once, and kept",
                 first != nullptr && first->isDone() && again == first && opened == 1 && none == nullptr
                   && first->range (0, 10, 10) == summary.range (0, 10, 10));

        first.reset();
        summaries.forgetUnused();
        c.check ("summary: one still used is kept, until it isn't", summaries.get ("saw", open) == again && opened == 1);
    }

    void foldDownChecks (Checks& c)
    {
        // Each channel its own ramp, so where each lands can be told apart
        struct Channels final : AudioReader
        {
            int numChannels = 6;
            int reads = 0;

            int getNumChannels() const override         { return numChannels; }
            double getSampleRate() const override       { return 48000.0; }
            int64_t getLengthInSamples() const override { return 48000; }

            static float at (int channel, int64_t i)    { return (float) (channel + 1) * 0.01f + (float) (i % 1000) * 1.0e-5f; }

            bool read (const int* channels, float* const* dest, int num, int64_t start, int numSamples) override
            {
                ++reads;

                for (int d = 0; d < num; ++d)
                    for (int i = 0; i < numSamples; ++i)
                        dest[d][i] = at (channels[d], start + i);

                return true;
            }
        };

        const auto h = 0.70710678f;
        auto file = std::make_shared<Channels>();
        auto near = [] (float a, float b) { return std::abs (a - b) < 1.0e-6f; };

        // 5.1, read across more than one of its pieces: left and right as they are, the centre
        // into both at -3 dB, the surrounds into their own sides at -3 dB, the LFE left out
        {
            FoldedReader folded (file, { 0, 1, 2, 3, 4, 5 },
                                 { Speaker::left, Speaker::right, Speaker::centre, Speaker::lfe, Speaker::leftBack, Speaker::rightBack });
            std::vector<float> l (5000), r (5000);
            float* dest[] = { l.data(), r.data() };
            const int which[] = { 0, 1 };
            const auto ok = folded.read (which, dest, 2, 100, 5000);
            bool right = ok && folded.getNumChannels() == 2;

            for (int i = 0; i < 5000 && right; ++i)
            {
                const auto t = (int64_t) (100 + i);
                right = near (l[(size_t) i], Channels::at (0, t) + h * Channels::at (2, t) + h * Channels::at (4, t))
                     && near (r[(size_t) i], Channels::at (1, t) + h * Channels::at (2, t) + h * Channels::at (5, t));
            }

            c.check ("fold down: 5.1 into stereo, the centre and surrounds at -3 dB, the LFE left out", right);

            // One side on its own, and a channel it doesn't have, silent
            std::vector<float> only (300, 1.0f), none (300, 1.0f);
            float* two[] = { only.data(), none.data() };
            const int sides[] = { 1, 7 };
            folded.read (sides, two, 2, 0, 300);
            c.check ("fold down: its right on its own, and a channel it doesn't have silent",
                     near (only[10], Channels::at (1, 10) + h * Channels::at (2, 10) + h * Channels::at (5, 10))
                       && std::all_of (none.begin(), none.end(), [] (float v) { return v == 0.0f; }));
        }

        // A sound from the left in first-order ambisonics: all of it on the left, none on the right
        {
            struct FromTheLeft final : AudioReader
            {
                int getNumChannels() const override         { return 4; }
                double getSampleRate() const override       { return 48000.0; }
                int64_t getLengthInSamples() const override { return 48000; }

                bool read (const int* channels, float* const* dest, int num, int64_t, int numSamples) override
                {
                    // W, Y, Z, X for a sound straight to the left (SN3D)
                    const float values[] = { 0.4f, 0.4f, 0.0f, 0.0f };

                    for (int d = 0; d < num; ++d)
                        std::fill (dest[d], dest[d] + numSamples, values[channels[d]]);

                    return true;
                }
            };

            FoldedReader folded (std::make_shared<FromTheLeft>(), { 0, 1, 2, 3 },
                                 { Speaker::ambisonicW, Speaker::ambisonicY, Speaker::ambisonicOther, Speaker::ambisonicOther });
            float l = 0.0f, r = 1.0f;
            float* dest[] = { &l, &r };
            const int which[] = { 0, 1 };
            folded.read (which, dest, 2, 0, 1);
            c.check ("fold down: ambisonics heard by microphones facing left and right", near (l, 0.4f) && near (r, 0.0f));
        }

        // Channels that don't say where they go: left, right, left, right
        {
            const auto folds = foldToStereo ({ Speaker::unknown, Speaker::unknown, Speaker::unknown, Speaker::unknown });
            c.check ("fold down: channels that don't say take turns, left then right",
                     folds.size() == 4 && folds[0].left == 1.0f && folds[1].right == 1.0f && folds[2].left == 1.0f && folds[3].right == 1.0f
                       && folds[0].right == 0.0f && folds[1].left == 0.0f);
        }
    }

    void automationChecks (Checks& c)
    {
        auto near = [] (float a, float b) { return std::abs (a - b) < 1.0e-5f; };

        auto make = [] (std::initializer_list<AutomationPoint> points, bool inBeats = false)
        {
            auto a = std::make_shared<Automation>();
            a->points = points;
            a->inBeats = inBeats;
            return a;
        };

        // Straight, before the first point and after the last
        {
            const auto a = make ({ { 0.0, 0.0f, 0.0f }, { 2.0, 10.0f, 0.0f } });
            AutomationReader r;
            c.check ("automation: straight between points, the first's value before it and the last's after",
                     near (r.valueAt (*a, 0.5), 2.5f) && near (r.valueAt (*a, -1.0), 0.0f) && near (r.valueAt (*a, 3.0), 10.0f)
                       && near (r.valueAt (*a, 1.0), 5.0f));
        }

        // One point holds the control at its value (Tracktion plays the control's own value instead)
        {
            const auto a = make ({ { 1.0, 7.0f, 0.0f } });
            AutomationReader r;
            c.check ("automation: a single point holds the control at its value", near (r.valueAt (*a, 0.0), 7.0f) && near (r.valueAt (*a, 5.0), 7.0f));
        }

        // A jump: two points at the same place, read going forward and coming back
        {
            const auto a = make ({ { 0.0, 0.0f, 0.0f }, { 1.0, 0.0f, 0.0f }, { 1.0, 5.0f, 0.0f }, { 2.0, 5.0f, 0.0f } });
            AutomationReader r;
            const auto before = r.valueAt (*a, 0.999), at = r.valueAt (*a, 1.0), after = r.valueAt (*a, 1.001), later = r.valueAt (*a, 1.5);
            const auto back = r.valueAt (*a, 1.0), start = r.valueAt (*a, 0.25);
            c.check ("automation: a jump where two points meet, read forward and back",
                     near (before, 0.0f) && near (at, 0.0f) && near (after, 5.0f) && near (later, 5.0f) && near (back, 0.0f) && near (start, 0.0f));
        }

        // Bent: a quadratic bezier whose control point is 30% of the way to the corner; at its
        // halfway point (x 0.575) its value is 0.425
        {
            const auto a = make ({ { 0.0, 0.0f, 0.3f }, { 1.0, 1.0f, 0.0f } });
            AutomationReader r;
            c.check ("automation: a bent curve", near (r.valueAt (*a, 0.575), 0.425f) && r.valueAt (*a, 0.25) < 0.25f);
        }

        // Held: beyond 0.5 it holds at the first value for part of the way
        {
            const auto a = make ({ { 0.0, 0.0f, 0.8f }, { 1.0, 1.0f, 0.0f } });
            AutomationReader r;
            const auto held = r.valueAt (*a, 0.3), still = r.valueAt (*a, 0.6), rising = r.valueAt (*a, 0.9), end = r.valueAt (*a, 1.0);
            c.check ("automation: a curve held at one end for part of the way",
                     near (held, 0.0f) && near (still, 0.0f) && rising > 0.0f && rising < 0.4f && near (end, 1.0f));
        }

        // In beats: at 120 BPM, a second in is beat 2
        {
            const auto a = make ({ { 0.0, 0.0f, 0.0f }, { 4.0, 8.0f, 0.0f } }, true);
            const TempoMap tempo ({ TempoChange { 0.0, 120.0, 0.0f } }, { TimeSigChange() });
            AutomationReader r;
            c.check ("automation: in beats, through the tempo map", near (r.valueAtSeconds (*a, 1.0, &tempo), 4.0f));
        }

        // Changed while it's read: the one being read is kept until it's done with
        {
            auto first = make ({ { 0.0, 1.0f, 0.0f } });
            std::weak_ptr<const Automation> firstWatch = first;
            LiveAutomation live (first);
            first.reset();

            const auto* reading = live.use();
            live.set (make ({ { 0.0, 2.0f, 0.0f } }));
            const bool keptWhileRead = ! firstWatch.expired() && reading != nullptr && reading->points[0].value == 1.0f;
            live.done();
            live.collectGarbage();
            const bool goneAfter = firstWatch.expired();

            const auto* next = live.use();
            const bool newOne = next != nullptr && next->points[0].value == 2.0f;
            live.done();

            live.set (make ({}));
            const bool none = live.use() == nullptr;
            live.done();

            c.check ("automation: changed as it plays, the one being read kept until it's read, then let go",
                     keptWhileRead && goneAfter && newOne && none);
        }

        // A control the engine automates takes that value in place of its own, until it stops
        {
            Parameter p ("x", "X", 0.5f, Parameter::Range {});
            std::atomic<float> followed { 0.25f };
            p.follow (&followed);
            const auto own = p.get();
            p.setAutomated (0.75f);
            const auto automated = p.get();
            p.stopAutomating();
            c.check ("automation: a control takes its automation's value, then its own again", own == 0.25f && automated == 0.75f && p.get() == 0.25f);
        }
    }

    /** A stand-in for a hosted plug-in: doubles what comes in on each output (silence for an
        output with no input), keeps what it's given, and plays out two notes, later first. */
    struct FakeHosted : host::Plugin
    {
        FakeHosted (uint32_t ins, uint32_t outs) : inputs (ins), outputs (outs) {}

        uint32_t getMainInputChannels() const override      { return inputs; }
        uint32_t getMainOutputChannels() const override     { return outputs; }
        bool acceptsMidi() const override                   { return true; }
        bool producesMidi() const override                  { return true; }
        bool isInstrument() const override                  { return inputs == 0; }
        bool activate (double, uint32_t) override           { return true; }
        void deactivate() override                          {}
        bool isActive() const override                      { return true; }
        void idle() override                                {}
        void reset() override                               {}

        void process (const float* const* in, uint32_t numIn, float* const* out, uint32_t numOut, uint32_t numFrames,
                      const host::MidiMessage* midi, size_t numMidi, std::vector<host::MidiMessage>& midiOut, const host::Transport& t) override
        {
            given.assign (midi, midi + numMidi);
            givenIn = numIn;
            givenOut = numOut;
            transport = t;

            for (uint32_t c = 0; c < numOut; ++c)
                for (uint32_t i = 0; i < numFrames; ++i)
                    out[c][i] = c < numIn ? in[c][i] * 2.0f : 0.0f;

            host::MidiMessage a, b;
            a.time = 5; a.size = 3; a.bytes[0] = 0x90; a.bytes[1] = 70; a.bytes[2] = 90;
            b.time = 2; b.size = 3; b.bytes[0] = 0x90; b.bytes[1] = 71; b.bytes[2] = 91;
            midiOut.push_back (a);
            midiOut.push_back (b);
        }

        void setParamValue (size_t, double) override                                    {}
        std::string paramValueToText (size_t, double) const override                    { return {}; }
        std::optional<double> paramTextToValue (size_t, const std::string&) const override  { return {}; }
        bool saveState (std::vector<uint8_t>&) override                                 { return false; }
        bool loadState (const void*, size_t) override                                   { return false; }
        uint32_t getLatency() const override                                            { return 0; }
        uint32_t getTail() const override                                               { return 0; }
        bool hasEditor() const override                                                 { return false; }
        bool editorCreate (double) override                                             { return false; }
        bool editorAttach (void*) override                                              { return false; }
        bool editorGetSize (uint32_t&, uint32_t&) const override                        { return false; }
        bool editorCanResize() const override                                           { return false; }
        bool editorSetSize (uint32_t&, uint32_t&) override                              { return false; }
        void editorDestroy() override                                                   {}
        bool isEditorOpen() const override                                              { return false; }

        uint32_t inputs, outputs, givenIn = 0, givenOut = 0;
        std::vector<host::MidiMessage> given;
        host::Transport transport;
    };

    void windowPlacementChecks (Checks& c)
    {
        namespace w = windows;
        const w::Displays one { { 0, 25, 1440, 875 } };
        const w::Displays two { { 0, 25, 1440, 875 }, { 1440, -200, 1920, 1080 } };

        c.check ("windows: opens where it was left", w::placeWindow (600, 400, w::Point { 300, 200 }, w::Point { 10, 40 }, one) == w::Point { 300, 200 });
        c.check ("windows: else below and right of the window in front", w::placeWindow (600, 400, {}, w::Point { 100, 60 }, one) == w::Point { 180, 140 });
        c.check ("windows: else a fifth of the way into the main display", w::placeWindow (600, 400, {}, {}, two) == w::Point { 288, 200 });
        c.check ("windows: on the second display, where it was left", w::placeWindow (600, 400, w::Point { 2000, 0 }, {}, two) == w::Point { 2000, 0 });

        // Left on a display that's gone: back on the nearest, as little moved as it takes
        const auto gone = w::placeWindow (600, 400, w::Point { 2000, 0 }, {}, one);
        c.check ("windows: left on a display that's gone, it comes back to the nearest edge of one",
                 gone == w::Point { 1340, 25 } && w::isReachable ({ gone.x, gone.y, 600, 400 }, one));
        const auto above = w::placeWindow (600, 400, w::Point { 300, -500 }, {}, one);
        c.check ("windows: above the top, brought down to it, across where it was", above == w::Point { 300, 25 });
        const auto offLeft = w::placeWindow (600, 400, w::Point { -560, 300 }, {}, one);
        c.check ("windows: mostly off the left, enough of it brought back to grab", offLeft == w::Point { -500, 300 } && w::isReachable ({ -500, 300, 600, 400 }, one));
        c.check ("windows: partly off the left but enough to grab, left there", w::placeWindow (600, 400, w::Point { -450, 300 }, {}, one) == w::Point { -450, 300 });
        c.check ("windows: its title under the menu bar isn't reachable", ! w::isReachable ({ 100, 10, 600, 400 }, one));
        c.check ("windows: off the bottom, brought up", w::placeWindow (600, 400, w::Point { 300, 890 }, {}, one) == w::Point { 300, 870 });
        c.check ("windows: the window in front's place used only if it's reachable",
                 w::placeWindow (600, 400, {}, w::Point { 1400, 860 }, one) == w::Point { 288, 200 });
        c.check ("windows: with no displays known, where it was left", w::placeWindow (600, 400, w::Point { -9000, 5 }, {}, {}) == w::Point { -9000, 5 });
        c.check ("windows: a narrow window needs only its width on screen",
                 w::isReachable ({ 1400, 300, 40, 40 }, one) && ! w::isReachable ({ 1420, 300, 40, 40 }, one));

        // As projects keep it
        c.check ("windows: saved position read", w::savedPosition ("120", "-40") == w::Point { 120, -40 });
        c.check ("windows: written with a fraction, rounded", w::savedPosition ("120.6", " 7") == w::Point { 121, 7 });
        c.check ("windows: nothing without both", ! w::savedPosition ("120", std::nullopt) && ! w::savedPosition ({}, "3") && ! w::savedPosition ("", "3"));
        c.check ("windows: nothing that isn't a number", ! w::savedPosition ("x", "3") && ! w::savedPosition ("99999999", "3") && ! w::savedPosition ("-", "3"));
        c.check ("windows: written back as whole numbers", w::toSaved ({ -12, 340 }) == std::pair<std::string, std::string> { "-12", "340" });
    }

    void inputRoutingChecks (Checks& c)
    {
        {
            // Recordings' WAV files
            c.check ("wav: samples rounded to the nearest step, halves to even",
                     quantise (0.5f / 32768.0f, 16, nullptr) == 0 && quantise (1.5f / 32768.0f, 16, nullptr) == 2
                      && quantise (2.5f / 32768.0f, 16, nullptr) == 2 && quantise (-1.5f / 32768.0f, 16, nullptr) == -2
                      && quantise (1.5f, 24, nullptr) == 8388607 && quantise (-3.0f, 24, nullptr) == -8388608);

            WavFile::Broadcast b;
            b.originator = "Elsewhere";
            b.date = "2026-12-09";
            b.time = "14:30:05";
            b.timeReference = 0x0102030405LL;
            const auto bext = WavFile::broadcastChunk (b);
            c.check ("wav: the broadcast extension, laid out as it's read",
                     bext.size() == 604 && std::string ((const char*) bext.data() + 256) == "Elsewhere"
                      && std::string ((const char*) bext.data() + 320, 10) == "2026-12-09"
                      && std::string ((const char*) bext.data() + 330, 8) == "14:30:05"
                      && bext[338] == 0x05 && bext[339] == 0x04 && bext[342] == 0x01 && bext[343] == 0);
            c.check ("wav: no extension when there's nothing to say", WavFile::broadcastChunk ({}).empty());

            const auto path = (std::filesystem::temp_directory_path() / "elsewhere-core-wav.wav").string();
            WavFile::Format f;
            f.numChannels = 1;
            f.bitsPerSample = 24;
            f.bext = b;

            {
                auto w = WavFile::create (path, f);
                const float block[] = { 0.25f, -0.25f, 0.5f };
                const float* chans[] = { block };
                c.check ("wav: a take's file opened and written", w != nullptr && w->write (chans, 1, 3) && w->close());
            }

            std::vector<uint8_t> bytes;

            if (auto* fp = std::fopen (path.c_str(), "rb"))
            {
                int ch;
                while ((ch = std::fgetc (fp)) != EOF)
                    bytes.push_back ((uint8_t) ch);
                std::fclose (fp);
            }

            // RIFF 12, JUNK 60, fmt 24, bext 612, data 8, then 9 bytes and one to pad
            const auto dataAt = (size_t) (12 + 60 + 24 + 612 + 8);
            c.check ("wav: header, samples and the byte padding them to an even length",
                     bytes.size() == dataAt + 10 && std::memcmp (bytes.data(), "RIFF", 4) == 0
                      && bytes[4] == (uint8_t) (bytes.size() - 8) && std::memcmp (bytes.data() + dataAt - 8, "data", 4) == 0
                      && bytes[dataAt - 4] == 9 && bytes[dataAt + 2] == 0x20 && bytes[dataAt + 9] == 0, std::to_string (bytes.size()));
            std::remove (path.c_str());

            c.check ("wav: a file that can't be opened isn't", WavFile::create ("/nowhere/at/all/take.wav", f) == nullptr);

            {
                // Where a file written earlier starts, changed by walking its chunks: found even
                // with "bext" written in its description, which a search of the bytes for the
                // word would take for the chunk
                auto g = f;
                g.bext.description = "bext bext";
                auto readAll = [&path]
                {
                    std::vector<uint8_t> out;

                    if (auto* fp = std::fopen (path.c_str(), "rb"))
                    {
                        int ch;
                        while ((ch = std::fgetc (fp)) != EOF)
                            out.push_back ((uint8_t) ch);
                        std::fclose (fp);
                    }

                    return out;
                };

                {
                    auto w = WavFile::create (path, g);
                    const float block[] = { 0.25f, -0.25f, 0.5f };
                    const float* chans[] = { block };
                    [[maybe_unused]] bool ok = w != nullptr && w->write (chans, 1, 3) && w->close();
                }

                const auto before = readAll();
                const bool set = WavFile::setTimeReference (path, 0x1122334455LL);
                const auto after = readAll();
                const size_t at = 12 + 60 + 24 + 8 + 338;
                size_t changed = 0;

                for (size_t i = 0; i < std::min (before.size(), after.size()); ++i)
                    changed += before[i] != after[i] ? 1 : 0;

                c.check ("wav: where a file starts set in its broadcast extension, and nothing else changed",
                         set && after.size() == before.size() && after.size() > at + 8
                          && after[at] == 0x55 && after[at + 1] == 0x44 && after[at + 4] == 0x11 && after[at + 5] == 0
                          && changed <= 5, std::to_string (changed) + " bytes changed");

                g.broadcast = false;
                {
                    auto w = WavFile::create (path, g);
                    const float block[] = { 0.25f };
                    const float* chans[] = { block };
                    [[maybe_unused]] bool ok = w != nullptr && w->write (chans, 1, 1) && w->close();
                }

                const auto plain = readAll();
                c.check ("wav: a file with no broadcast extension is left as it is",
                         ! WavFile::setTimeReference (path, 5) && readAll() == plain);
                std::remove (path.c_str());
                c.check ("wav: nor is there a file to change that isn't there", ! WavFile::setTimeReference (path, 5));
            }
        }

        {
            // Recordings' file names
            recordingNames::Facts f;
            f.pattern = "%projectdir%/Samples/Recorded/%track%_Take_%take%_ab12";
            f.folder = "/Songs/Night, #3";
            f.trackName = "Bass";
            c.check ("a take's file: in the song's folder, named for its track and number",
                     recordingNames::nameOf (f, 2) == "/Songs/Night, #3/Samples/Recorded/Bass_Take_2_ab12");
            f.trackName = "";
            {
                std::vector<std::string> names { "Vox Recording 1", "vox recording 2", "Vox Recording 4" };
                auto taken = [&names] (const std::string& n)
                {
                    for (auto& t : names)
                        if (t.size() == n.size() && std::equal (t.begin(), t.end(), n.begin(), [] (char a, char b) { return std::tolower ((unsigned char) a) == std::tolower ((unsigned char) b); }))
                            return true;

                    return false;
                };

                c.check ("a recorded clip's name: the track's, and the first number not taken, case aside",
                         recordingNames::clipName ("Vox", taken) == "Vox Recording 3" && recordingNames::clipName ("Bass", taken) == "Bass Recording 1");
            }

            c.check ("a track with no name: just the take", recordingNames::nameOf (f, 1) == "/Songs/Night, #3/Samples/Recorded/Take_1_ab12");
            f.trackName = "Keys/Pad #2";
            c.check ("a track's name loses what a file's name can't have, slashes too",
                     recordingNames::nameOf (f, 1) == "/Songs/Night, #3/Samples/Recorded/KeysPad 2_Take_1_ab12");
            f.pattern = "%PROJECTDIR%/%edit%_%track%";
            f.songName = "Demo";
            f.trackName = "Gtr";
            c.check ("patterns whatever their case, with the take put on the end",
                     recordingNames::nameOf (f, 3) == "/Songs/Night, #3/Demo_Gtr_3");
            int asked = 0;
            const auto free = recordingNames::firstFree (f, ".wav", [&] (const std::string&) { return ++asked < 3; });
            c.check ("the first take with no file yet", free == "/Songs/Night, #3/Demo_Gtr_3.wav" && asked == 3);
        }

        {
            // Each take's plan
            using namespace takePlan;
            Song song;
            song.playStart = 4.0;
            song.recordStart = 4.0;
            song.songEnd = 48.0 * 3600.0;
            song.loop = { 8.0, 12.0 };
            c.check ("a take keeps from where recording starts to the song's end",
                     punchOf (song) == Range { 4.0, song.songEnd });

            song.looping = true;
            song.playLoopStart = 8.0;
            c.check ("round a loop, from the loop's start", punchOf (song).start == 8.0);

            song.looping = false;
            song.punching = true;
            c.check ("punching, from just before the punch in to its out",
                     punchOf (song) == Range { 7.5, 12.0 });

            song.playStart = song.recordStart = 11.8;
            c.check ("starting right at the punch out, carrying on past it",
                     punchOf (song) == Range { 11.8, song.songEnd });

            song.playStart = song.recordStart = 4.0;
            song.countIn = true;
            song.playLoopStart = 9.0;
            c.check ("a count-in moving the loop's start, from there", punchOf (song).start == 9.0);
            song.countIn = false;

            Input in;
            in.sampleRate = 48000.0;
            in.adjustSeconds = adjustSecondsOf (10.0, 2.0, false);
            in.latencySamples = 64;
            auto t = takeOf (song, punchOf (song), in);
            c.check ("a punched take: muted from the punch in to its out, kept a little past it",
                     t.punched && t.mute == Range { 8.0, 12.0 } && t.punch == Range { 7.5, 12.8 });
            c.check ("a take's adjustment: the input's, the device's and the song's latency",
                     t.adjustSamples == 576 + 64 && t.blocks.end == 12.8 + 0.012 && t.adjustSecondsAtStart == 640.0 / 48000.0);

            in.tracksOwn = true;
            in.adjustSeconds = adjustSecondsOf (10.0, 2.0, true);
            t = takeOf (song, punchOf (song), in);
            c.check ("another track played in: its own adjustment only", t.adjustSamples == 480);

            in.triggerDb = -30.0f;
            c.check ("a take with a trigger waits for it", ! takeOf (song, punchOf (song), in).startsAtOnce);
            c.check ("adjustments are held to three seconds", adjustSecondsOf (5000.0, 0.0, false) == 3.0);
        }

        {
            // The engine's store of inputs' settings
            inputs::Store store;
            int heard = 0;
            std::string last;
            const auto w = store.watch ([&] (const std::string& k) { ++heard; last = k; });
            inputs::Settings saved;
            saved.gainDb = -3.0f;
            saved.monitor = inputs::Monitor::on;

            const auto first = store.get ("in-1", [&] { return saved; });
            c.check ("input settings start from what was saved", first == saved && heard == 0);

            auto entry = store.entry ("in-1");
            auto changed = first;
            changed.gainDb = -6.0f;
            store.set ("in-1", changed);
            c.check ("an input's changed settings are heard, and its gain read where it plays",
                     heard == 1 && last == "in-1" && entry->gainDb.load() == -6.0f && store.get ("in-1").gainDb == -6.0f);

            store.set ("in-1", changed);
            c.check ("settings set as they were aren't a change", heard == 1);

            c.check ("an input never asked for starts as an input does",
                     store.get ("in-2") == inputs::Settings() && store.has ("in-2"));

            store.unwatch (w);
            changed.monitor = inputs::Monitor::off;
            store.set ("in-1", changed);
            c.check ("a watcher that's gone hears nothing", heard == 1);
        }

        Node devices ("INPUTDEVICES");
        auto& byId = devices.insert (std::make_unique<Node> ("INPUTDEVICE"));
        byId.set ("deviceID", "in-1");
        byId.set ("name", "Input 1");
        auto& d1 = byId.insert (std::make_unique<Node> ("INPUTDEVICEDESTINATION"));
        d1.set ("targetID", "1001");
        d1.set ("armed", "0");
        auto& d2 = byId.insert (std::make_unique<Node> ("INPUTDEVICEDESTINATION"));
        d2.set ("targetID", "1002");
        d2.set ("armed", "1");
        auto& byName = devices.insert (std::make_unique<Node> ("INPUTDEVICE"));
        byName.set ("name", "Old Input");

        c.check ("input routing: an input found by its id", inputs::find (devices, "in-1", "Something Else") == &byId);
        c.check ("input routing: one saved before inputs had ids found by its name", inputs::find (devices, "new-id", "Old Input") == &byName);
        c.check ("input routing: one the song doesn't have", inputs::find (devices, "x", "y") == nullptr);
        c.check ("input routing: where it goes", inputs::goesTo (byId, "1001") && inputs::goesTo (byId, "1002") && ! inputs::goesTo (byId, "1003"));
        c.check ("input routing: armed where it's armed", ! inputs::isArmed (byId, "1001") && inputs::isArmed (byId, "1002"));
        {
            // Two destinations for one target, one armed (as undo can leave them): armed there
            Node twice ("INPUTDEVICE");
            twice.insert (std::make_unique<Node> ("INPUTDEVICEDESTINATION")).set ("targetID", "1001");
            auto& armed = twice.insert (std::make_unique<Node> ("INPUTDEVICEDESTINATION"));
            armed.set ("targetID", "1001");
            armed.set ("armed", "1");
            c.check ("input routing: armed where any of its destinations there is", inputs::isArmed (twice, "1001"));
        }

        inputs::Settings s;
        s.monitor = inputs::Monitor::automatic;
        c.check ("input routing: monitored automatically, heard where it's armed and not where it isn't",
                 inputs::heardOn (byId, "1002", s, true) && ! inputs::heardOn (byId, "1001", s, true));
        s.monitor = inputs::Monitor::on;
        c.check ("input routing: monitored always, heard wherever it goes",
                 inputs::heardOn (byId, "1001", s, true) && inputs::heardOn (byId, "1002", s, true) && ! inputs::heardOn (byId, "1003", s, true));
        s.monitor = inputs::Monitor::off;
        c.check ("input routing: not monitored, heard nowhere", ! inputs::heardOn (byId, "1002", s, true));
        s.monitor = inputs::Monitor::on;
        c.check ("input routing: not on a track that doesn't take input", ! inputs::heardOn (byId, "1001", s, false));
        s.enabled = false;
        c.check ("input routing: not when it's switched off", ! inputs::heardOn (byId, "1001", s, true));

        // Recording: onto where it's armed, if it makes recordings (byId: armed on 1002)
        inputs::Settings r;
        c.check ("input routing: records onto where it's armed, and not where it isn't",
                 inputs::recordsOnto (byId, "1002", r, false) && ! inputs::recordsOnto (byId, "1001", r, false)
                  && inputs::recordsAnywhere (byId, r, false));
        r.mergeMode = 2;
        c.check ("input routing: an audio input set to record nothing records nowhere",
                 ! inputs::recordsOnto (byId, "1002", r, false) && ! inputs::recordsAnywhere (byId, r, false)
                  && inputs::recordsOnto (byId, "1002", r, true));
        r = {};
        r.midiRecords = false;
        c.check ("input routing: nor a MIDI input switched not to",
                 ! inputs::recordsOnto (byId, "1002", r, true) && ! inputs::recordsAnywhere (byId, r, true)
                  && inputs::recordsOnto (byId, "1002", r, false));
        Node unarmed ("INPUTDEVICE");
        unarmed.insert (std::make_unique<Node> ("INPUTDEVICEDESTINATION")).set ("targetID", "1001");
        c.check ("input routing: an input armed nowhere records nowhere", ! inputs::recordsAnywhere (unarmed, inputs::Settings(), false));
    }

    void liveInputsChecks (Checks& c)
    {
        LiveInputs live;
        std::vector<float> a (64), b (64), scratch (64);
        for (int i = 0; i < 64; ++i) { a[(size_t) i] = 0.5f; b[(size_t) i] = -0.25f; }
        float* device[] = { a.data(), b.data() };
        std::vector<float> l (64, 0.0f), r (64, 0.0f);
        float* track[] = { l.data(), r.data() };

        LiveInputs::Input first ({ 0 }), pair ({ 0, 1 }), missing ({ 5 });
        c.check ("live inputs: nothing read before a block", live.addInto (first, track, 2, 64, scratch.data()) == 0 && l[0] == 0.0f);

        live.setBlock (device, 2, 64);

        // A device that hands over its inputs in the buffers its outputs go in, cleared before
        // the song plays: what was handed over is still read
        std::fill (a.begin(), a.end(), 0.0f);
        std::fill (b.begin(), b.end(), 0.0f);

        live.addInto (pair, track, 2, 64, scratch.data());
        c.check ("live inputs: a pair into a stereo track, kept from when it was handed over", l[10] == 0.5f && r[10] == -0.25f);

        std::fill (l.begin(), l.end(), 0.0f); std::fill (r.begin(), r.end(), 0.0f);
        live.addInto (first, track, 2, 64, scratch.data());
        c.check ("live inputs: one channel into a stereo track is heard in both", l[63] == 0.5f && r[63] == 0.5f);

        std::fill (l.begin(), l.end(), 0.1f);
        live.addInto (first, track, 1, 64, scratch.data());
        c.check ("live inputs: added to what's there", l[0] == 0.1f + 0.5f);

        std::fill (l.begin(), l.end(), 0.0f);
        first.gainDb = -6.0f;
        live.addInto (first, track, 1, 64, scratch.data());
        c.check ("live inputs: at its gain", l[5] == 0.5f * std::pow (10.0f, -6.0f / 20.0f));

        std::fill (l.begin(), l.end(), 0.0f);
        first.gainDb = 0.005f;
        live.addInto (first, track, 1, 64, scratch.data());
        c.check ("live inputs: within a hundredth of a decibel of none, left as it is", l[5] == 0.5f);

        std::fill (l.begin(), l.end(), 0.0f);
        c.check ("live inputs: a channel the device doesn't have is silent",
                 live.addInto (missing, track, 1, 64, scratch.data()) == 64 && l[5] == 0.0f);

        c.check ("live inputs: no more read than the block", live.addInto (pair, track, 1, 128, scratch.data()) == 64);

        // A block played in two pieces (round a loop): the second reads on from the first
        {
            std::vector<float> ramp (64);
            for (int i = 0; i < 64; ++i) ramp[(size_t) i] = (float) i;
            const float* rp[] = { ramp.data() };
            LiveInputs pieces;
            LiveInputs::Reader reader, other;
            pieces.setBlock (rp, 1, 64);
            std::vector<float> out (64, 0.0f);
            float* op[] = { out.data() };
            first.gainDb = 0.0f;
            const int at1 = pieces.pieceStart (reader);
            pieces.addInto (first, op, 1, 40, scratch.data(), at1);
            LiveInputs::pieceEnd (reader, 40);
            const int at2 = pieces.pieceStart (reader);
            float* op2[] = { out.data() + 40 };
            const int n2 = pieces.addInto (first, op2, 1, 40, scratch.data(), at2);
            LiveInputs::pieceEnd (reader, n2);
            c.check ("live inputs: a block played in pieces reads on from where the last piece left off",
                     at1 == 0 && at2 == 40 && n2 == 24 && out[39] == 39.0f && out[40] == 40.0f && out[63] == 63.0f);
            c.check ("live inputs: another reader starts the block from its start", pieces.pieceStart (other) == 0);
            pieces.setBlock (rp, 1, 64);
            c.check ("live inputs: the next block starts again", pieces.pieceStart (reader) == 0);
        }

        live.setBlock (nullptr, 0, 0);
        c.check ("live inputs: nothing read once the block's played", live.addInto (first, track, 1, 64, scratch.data()) == 0);

        // A device bigger than it made room for
        std::vector<std::vector<float>> many (12, std::vector<float> (8192, 0.25f));
        std::vector<const float*> ptrs;
        for (auto& m : many) ptrs.push_back (m.data());
        many[11][8191] = 0.75f;
        live.setBlock (ptrs.data(), 12, 8192);
        LiveInputs::Input last ({ 11 });
        std::vector<float> big (8192, 0.0f), bigScratch (8192);
        float* bigTrack[] = { big.data() };
        c.check ("live inputs: a device with more channels and longer blocks than it made room for",
                 live.addInto (last, bigTrack, 1, 8192, bigScratch.data()) == 8192 && big[8191] == 0.75f && big[0] == 0.25f);
    }

    void transportWrapChecks (Checks& c)
    {
        // A loop, or a scrub, of no length leaves the position be (Tracktion's divides by nothing)
        Transport t;
        t.setScrubbingBlockLength (0);
        t.setPosition (700);
        t.play();
        t.setUserIsDragging (true);
        t.setReferenceSampleRange ({ 300, 812 });
        c.check ("transport: a loop or scrub of no length leaves the position be",
                 Transport::linearPositionToLoopPosition (1234, { 50, 50 }) == 1234
                   && Transport::linearPositionToLoopPosition (-5, { 0, 10 }) == 5
                   && t.getPosition() == 700);
    }

    void songUpgradeChecks (Checks& c)
    {
        using namespace upgrades;
        c.check ("song upgrades: names from before the rename spelt anew", renamedFromTandem ("tandemSavedBy") == "elsewhereSavedBy"
                 && renamedFromTandem ("TANDEM_COMMENTS") == "ELSEWHERE_COMMENTS" && renamedFromTandem ("tandem") == "elsewhere"
                 && renamedFromTandem ("Tandem").empty() && renamedFromTandem ("volume").empty() && renamedFromTandem ("TANDEM").empty());

        auto song = std::make_unique<Node> ("EDIT");
        song->set ("appVersion", "1");
        song->set ("tandemSavedBy", "Ann");
        song->set ("tempoLock", "0");
        auto& comments = song->insert (std::make_unique<Node> ("TANDEM_COMMENTS"));
        comments.set ("tandemNote", "hi");
        comments.insert (std::make_unique<Node> ("COMMENT")).set ("text", "a");
        auto& track = song->insert (std::make_unique<Node> ("TRACK"));
        track.set ("id", "5");
        auto& device = track.insert (std::make_unique<Node> ("PLUGIN"));
        device.set ("type", "tandemDrums");
        device.set ("tandemKit", "808");
        device.set ("elsewhereKit", "old");
        auto& plain = track.insert (std::make_unique<Node> ("PLUGIN"));
        plain.set ("type", "volume");

        int renamed = 0;
        auto up = renameTandemNames (std::move (song), &renamed);
        const auto& upComments = up->child (0);
        const auto& upDevice = up->child (1).child (0);
        c.check ("song upgrades: a property renamed in its place, with its value", up->properties().size() == 3
                 && up->properties()[1].name == "elsewhereSavedBy" && up->properties()[1].value == "Ann", std::to_string (up->properties().size()));
        c.check ("song upgrades: a node's type renamed, its properties and children kept",
                 upComments.hasType ("ELSEWHERE_COMMENTS") && upComments.get ("elsewhereNote") == "hi"
                 && upComments.numChildren() == 1 && upComments.child (0).get ("text") == "a", upComments.type());
        c.check ("song upgrades: a device's type renamed, and an old name wins over a new one already there",
                 upDevice.get ("type") == "elsewhereDrums" && upDevice.get ("elsewhereKit") == "808" && ! upDevice.has ("tandemKit")
                 && up->child (1).child (1).get ("type") == "volume");
        c.check ("song upgrades: how many names changed is told", renamed == 5, std::to_string (renamed));

        auto root = std::make_unique<Node> ("TANDEM_PRESET");
        root->set ("name", "x");
        root->insert (std::make_unique<Node> ("PLUGIN")).set ("type", "tandemAmp");
        auto upRoot = renameTandemNames (std::move (root), &renamed);
        c.check ("song upgrades: the root itself renamed", upRoot->hasType ("ELSEWHERE_PRESET") && upRoot->get ("name") == "x"
                 && upRoot->numChildren() == 1 && upRoot->child (0).get ("type") == "elsewhereAmp" && renamed == 2, std::to_string (renamed));

        auto current = std::make_unique<Node> ("EDIT");
        current->set ("elsewhereSavedBy", "Bo");
        renameTandemNames (std::move (current), &renamed);
        c.check ("song upgrades: a song from after the rename left as it is", renamed == 0, std::to_string (renamed));

        // The old effects
        Node edit ("EDIT");
        auto& keys = edit.insert (std::make_unique<Node> ("TRACK"));
        keys.set ("name", "Keys");
        keys.insert (std::make_unique<Node> ("PLUGIN")).set ("type", "sampler");
        auto& synth = edit.insert (std::make_unique<Node> ("TRACK"));
        synth.set ("name", "Synth");
        auto& comp = synth.insert (std::make_unique<Node> ("PLUGIN"));
        comp.set ("type", "compressor");
        comp.set ("id", "1042");
        comp.set ("ratio", "0.25");
        comp.set ("windowX", "12");
        comp.set ("elsewhereMatch", "1");
        auto& curve = comp.insert (std::make_unique<Node> ("AUTOMATIONCURVE"));
        curve.set ("paramID", "attack");
        curve.insert (std::make_unique<Node> ("POINT")).set ("v", "500");
        comp.insert (std::make_unique<Node> ("AUTOMATIONCURVE")).set ("paramID", "sidechain trigger");
        auto& pitch = synth.insert (std::make_unique<Node> ("PLUGIN"));
        pitch.set ("type", "pitchShifter");
        pitch.set ("id", "1043");
        pitch.set ("semitonesUp", "-4.3");
        auto& mappings = edit.insert (std::make_unique<Node> ("CONTROLLERMAPPINGS"));
        auto& map = mappings.insert (std::make_unique<Node> ("MAP"));
        map.set ("pluginID", "1043");
        map.set ("param", "Synth >> Pitch Shifter >> Semitones");

        const auto report = upgradeOldEffects (edit);
        c.check ("song upgrades: the Sampler goes, its track named", report.quietTracks == std::vector<std::string> { "Keys" }
                 && keys.numChildren() == 0, std::to_string (keys.numChildren()));
        c.check ("song upgrades: an old effect becomes its device, keeping its id, window and Elsewhere's own settings",
                 comp.get ("type") == "elsewhereCompressor" && comp.get ("id") == "1042" && comp.get ("windowX") == "12"
                 && comp.get ("elsewhereMatch") == "1" && comp.get ("ratio") == "4.0" && ! comp.has ("outputDb"), std::string (comp.get ("ratio")));
        c.check ("song upgrades: its automation follows the control it was on, converted, and goes where there's none",
                 comp.numChildren() == 1 && comp.child (0).get ("paramID") == "attack" && comp.child (0).child (0).get ("v") == "200.0",
                 std::to_string (comp.numChildren()));
        c.check ("song upgrades: the pitch shifter becomes Pitch, its MIDI mapping renamed",
                 pitch.get ("type") == "elsewherePitch" && pitch.get ("semitones") == "-4.0" && pitch.get ("cents") == "-30.0"
                 && map.get ("param") == "Synth >> Elsewhere Pitch >> Semitones", std::string (map.get ("param")));
        c.check ("song upgrades: how many effects became devices is told", report.translated == 2, std::to_string (report.translated));
        c.check ("song upgrades: upgraded once, there's nothing left to do", ! upgradeOldEffects (edit).changedAnything());
        c.check ("song upgrades: the device each old effect becomes", deviceTypeForOldEffect ("4osc") == "elsewherePoly"
                 && deviceTypeForOldEffect ("lowpass") == "elsewhereFilter" && deviceTypeForOldEffect ("sampler").empty());

        // What another app made
        {
            Node imported ("EDIT");
            imported.set ("id", "0");
            auto& t1 = imported.insert (std::make_unique<Node> ("TRACK"));
            t1.set ("id", "10");
            t1.set ("frozen", "1");
            t1.set ("compGroup", "2");
            auto inst = [] (Node& t, const char* id, const char* enabled)
            {
                auto& p = t.insert (std::make_unique<Node> ("PLUGIN"));
                p.set ("type", "rack");
                p.set ("id", id);
                p.set ("rackType", "50");
                if (enabled != nullptr) p.set ("enabled", enabled);
            };
            inst (t1, "11", nullptr);
            auto& t2 = imported.insert (std::make_unique<Node> ("TRACK"));
            t2.set ("id", "20");
            inst (t2, "21", nullptr);
            inst (t2, "22", "0");
            auto& clip = t2.insert (std::make_unique<Node> ("AUDIOCLIP"));
            clip.set ("elastiqueMode", "6");
            clip.set ("fadeInBehaviour", "1");
            clip.set ("fadeIn", "0.5");
            clip.insert (std::make_unique<Node> ("PLUGIN")).set ("type", "volume");
            t2.insert (std::make_unique<Node> ("CONTAINERCLIP"));

            auto& racks = imported.insert (std::make_unique<Node> ("RACKS"));
            auto& rack = racks.insert (std::make_unique<Node> ("RACK"));
            rack.set ("id", "50");
            for (auto* id : { "60", "61" })
                rack.insert (std::make_unique<Node> ("PLUGININSTANCE")).insert (std::make_unique<Node> ("PLUGIN")).set ("id", id);
            auto wire = [&] (const char* src, const char* dst, const char* pin)
            {
                auto& w = rack.insert (std::make_unique<Node> ("CONNECTION"));
                w.set ("src", src); w.set ("dst", dst); w.set ("srcPin", pin); w.set ("dstPin", pin);
            };
            for (auto* pin : { "1", "2" }) { wire ("0", "60", pin); wire ("60", "61", pin); wire ("61", "0", pin); }
            imported.insert (std::make_unique<Node> ("MASTERVOLUME")).set ("fadeOut", "2.0");

            std::vector<std::string> notes;
            upgradeImportedFeatures (imported, notes);
            auto& a = imported.child (0);
            auto& b = imported.child (1);
            c.check ("song upgrades: a rack that's a plain chain becomes its devices in its place, keeping their ids the first time",
                     a.numChildren() == 2 && a.child (0).get ("id") == "60" && a.child (1).get ("id") == "61", std::to_string (a.numChildren()));
            c.check ("song upgrades: used again, its devices get new ids; switched off, it goes with nothing in its place",
                     b.numChildren() >= 2 && b.child (0).get ("id") == "62" && b.child (1).get ("id") == "63" && b.child (2).hasType ("AUDIOCLIP"),
                     std::to_string (b.numChildren()));
            c.check ("song upgrades: the racks themselves go, and frozen and comped tracks play live", imported.firstChild ("RACKS") == nullptr
                     && ! a.has ("frozen") && ! a.has ("compGroup"));
            const auto& upClip = b.child (2);
            c.check ("song upgrades: a clip's effects, its slowing fade and another stretch become Elsewhere's",
                     upClip.numChildren() == 0 && ! upClip.has ("fadeInBehaviour") && upClip.get ("elastiqueMode") == "15" && b.numChildren() == 3);
            c.check ("song upgrades: the output's fades go", ! imported.firstChild ("MASTERVOLUME")->has ("fadeOut"));
            // (the last track's found first: each node's children are gone through last first)
            const std::vector<std::string> expected { "Clips holding other clips were removed.", "Effects on clips were removed; the clips play as recorded.",
                                                      "Fades that slowed a clip down now fade its level.", "Comped tracks each play on their own now.",
                                                      "The fades on the song's output were removed." };
            std::string all;
            for (auto& n : notes) all += n + "|";
            c.check ("song upgrades: what sounds different is noted once each, in the order found", notes == expected, all);
        }

        // Audio following the song's key: fixed at the transpose where it starts
        {
            Node keyed ("EDIT");
            auto& tempo = keyed.insert (std::make_unique<Node> ("TEMPOSEQUENCE"));
            auto& bpm = tempo.insert (std::make_unique<Node> ("TEMPO"));
            bpm.set ("startBeat", "0.0");
            bpm.set ("bpm", "120.0");
            auto& pitches = keyed.insert (std::make_unique<Node> ("PITCHSEQUENCE"));
            auto pitchAt = [&] (const char* beat, const char* key) { auto& p = pitches.insert (std::make_unique<Node> ("PITCH")); p.set ("startBeat", beat); p.set ("pitch", key); };
            pitchAt ("0.0", "60");
            pitchAt ("8.0", "67");      // G from four seconds in
            auto& track = keyed.insert (std::make_unique<Node> ("TRACK"));
            auto clipAt = [&] (const char* id, const char* start, const char* root, const char* transpose, bool follows) -> Node&
            {
                auto& clip = track.insert (std::make_unique<Node> ("AUDIOCLIP"));
                clip.set ("id", id);
                clip.set ("start", start);
                clip.set ("length", "1.0");
                clip.set ("autoPitch", follows ? "1" : "0");
                if (transpose != nullptr) clip.set ("transpose", transpose);
                clip.insert (std::make_unique<Node> ("LOOPINFO")).set ("rootNote", root);
                return clip;
            };
            auto& inC = clipAt ("1", "0.0", "62", nullptr, true);          // D in C: down 2
            auto& inG = clipAt ("2", "5.0", "60", "1", true);              // C in G: up 7 is down 5, plus 1
            auto& left = clipAt ("3", "5.0", "60", "3", false);
            const int fixed = fixKeyFollowingClips (keyed);
            c.check ("song upgrades: audio following the key is fixed at the transpose where it starts, the nearest way",
                     fixed == 2 && inC.get ("transpose") == "-2" && inC.get ("autoPitch") == "0" && inG.get ("transpose") == "-4",
                     std::string (inC.get ("transpose")) + " " + std::string (inG.get ("transpose")));
            c.check ("song upgrades: audio that doesn't follow the key left as it is", left.get ("transpose") == "3" && fixKeyFollowingClips (keyed) == 0);
        }

        // Tracktion's format, as today's songs have it
        {
            Node today ("EDIT");
            today.set ("projectID", "0_1");
            today.set ("timecodeFormat", "frames");
            today.set ("fps", "25");
            auto& t = today.insert (std::make_unique<Node> ("TRACK"));
            t.set ("tags", "_drums_, \"a,b\" ,,keys_");
            auto& inner = t.insert (std::make_unique<Node> ("PLUGIN"));
            inner.set ("type", "rack");
            auto& kept = t.insert (std::make_unique<Node> ("PLUGIN"));
            kept.insert (std::make_unique<Node> ("MODIFIERASSIGNMENTS")).insert (std::make_unique<Node> ("LFO"));
            today.insert (std::make_unique<Node> ("MARKERTRACK")).set ("trackType", "0");
            today.insert (std::make_unique<Node> ("MARKERTRACK")).insert (std::make_unique<Node> ("MARKERCLIP"));
            auto& devices = today.insert (std::make_unique<Node> ("INPUTDEVICES"));
            auto& dest = devices.insert (std::make_unique<Node> ("INPUTDEVICE")).insert (std::make_unique<Node> ("INPUTDEVICEDESTINATION"));
            dest.set ("targetTrack", "1001");
            dest.set ("index", "0");

            c.check ("song upgrades: a song in today's format isn't one of Tracktion's old ones", ! isInTracktionsOldFormats (today));
            upgradeTracktionFormat (today);
            c.check ("song upgrades: tracks' tags tidied", t.get ("tags") == "drums|\"a,b\"|keys", std::string (t.get ("tags")));
            c.check ("song upgrades: every device given its list of what modulates it, one kept as it was",
                     inner.numChildren() == 1 && inner.child (0).hasType ("MODIFIERASSIGNMENTS") && kept.numChildren() == 1 && kept.child (0).numChildren() == 1);
            c.check ("song upgrades: marker tracks made one", today.child (1).hasType ("MARKERTRACK") && ! today.child (1).has ("trackType")
                     && ! today.child (2).hasType ("MARKERTRACK"));
            c.check ("song upgrades: the timecode named as today", today.get ("timecodeFormat") == "fps25" && ! today.has ("fps"));
            c.check ("song upgrades: an input's target named as today", dest.get ("targetID") == "1001" && ! dest.has ("targetTrack")
                     && dest.properties().back().name == "targetID");

            auto old = [] (auto&& make) { Node n ("EDIT"); n.set ("projectID", "0_1"); make (n); return isInTracktionsOldFormats (n); };
            c.check ("song upgrades: songs in Tracktion's oldest formats known",
                     old ([] (Node& n) { n.remove ("projectID"); })
                     && old ([] (Node& n) { n.insert (std::make_unique<Node> ("VIEWSTATE")); })
                     && old ([] (Node& n) { n.insert (std::make_unique<Node> ("TRACK")).insert (std::make_unique<Node> ("CLIP")); })
                     && old ([] (Node& n) { n.insert (std::make_unique<Node> ("TEMPOSEQUENCE")).insert (std::make_unique<Node> ("TEMPO")).set ("numerator", "4"); })
                     && old ([] (Node& n) { n.insert (std::make_unique<Node> ("TRACK")).set ("parentId", "5"); })
                     && old ([] (Node& n) { n.insert (std::make_unique<Node> ("TRACK")).set ("mediaId", "5"); })
                     && old ([] (Node& n) { n.insert (std::make_unique<Node> ("PITCHSEQUENCE")).insert (std::make_unique<Node> ("PITCH")).set ("start", "0"); })
                     && ! old ([] (Node&) {}));
        }
    }

    void transportPlanChecks (Checks& c)
    {
        using namespace TransportPlan;
        auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9; };

        // 120 bpm: two beats a second
        Song s;
        s.toBeats = [] (double t) { return t * 2.0; };
        s.toTime = [] (double b) { return b * 0.5; };

        // Playing: from the play head, on to the song's longest
        s.position = 3.0;
        auto p = play (s);
        c.check ("transport plan: plays from the play head", p.whyNot.empty() && near (p.position, 3.0) && near (p.start, 3.0) && near (p.end, longestSong));

        // In a loop: from its top when outside it, or within a tenth of a second of its end
        s.looping = true;
        s.loopStart = 4.0;
        s.loopEnd = 8.0;
        c.check ("transport plan: a loop plays from its top when the play head's before it", near (play (s).position, 4.0) && near (play (s).end, 8.0));
        s.position = 7.95;
        c.check ("transport plan: or near its end", near (play (s).position, 4.0));
        s.position = 6.0;
        c.check ("transport plan: and from the play head inside it", near (play (s).position, 6.0));
        s.loopEnd = 4.005;
        c.check ("transport plan: a loop too short to play says so", ! play (s).whyNot.empty());

        // Recording in a loop: from its top; not if it's short, or punching too
        s.loopEnd = 8.0;
        auto r = record (s);
        c.check ("transport plan: recording in a loop starts at its top", r.whyNot.empty() && near (r.start, 4.0) && near (r.position, 4.0) && ! r.click);
        s.loopEnd = 5.5;
        c.check ("transport plan: but not in a loop of 2 seconds or less", ! record (s).whyNot.empty());
        s.loopEnd = 8.0;
        s.punching = true;
        c.check ("transport plan: nor looping and punching at once", ! record (s).whyNot.empty());

        // Punching: from the play head, or a second before the punch-in once past the punch-out
        s.looping = false;
        s.position = 2.0;
        c.check ("transport plan: punching records from the play head", near (record (s).start, 2.0));
        s.position = 8.1;
        c.check ("transport plan: or, past the punch-out, a second before the punch-in", near (record (s).start, 3.0));

        // Otherwise from the play head, the very start within 5 ms of it
        s.punching = false;
        s.position = 0.004;
        c.check ("transport plan: recording near the start starts at it", near (record (s).start, 0.0));

        // A count-in of 4 beats before 3 s (beat 6): runs up from beat 1.5, clicks beats 2 to 5.5
        s.position = 3.0;
        s.countInBeats = 4.0;
        r = record (s);
        c.check ("transport plan: a count-in runs up from half a beat more than its beats before",
                 near (r.preroll, 0.75) && near (r.position, 0.75) && near (r.start, 3.0));
        c.check ("transport plan: and clicks from the first whole beat to half a beat before the start",
                 r.click.has_value() && near (r.click->first, 1.0) && near (r.click->second, 2.75));

        // Moving the play head: within the loop while playing in it; otherwise from half a
        // second before the count-in's beats before the start
        s.looping = true;
        c.check ("transport plan: moving while playing in a loop stays in it", near (moveTo (s, true, 9.0), 8.0) && near (moveTo (s, true, 1.0), 4.0));
        c.check ("transport plan: stopped, it moves anywhere in the song", near (moveTo (s, false, 9.0), 9.0));
        c.check ("transport plan: but no earlier than half a second before the count-in", near (moveTo (s, false, -10.0), -2.5));
        s.countInBeats = 0.0;
        c.check ("transport plan: or before the start, with none", near (moveTo (s, false, -10.0), -0.5) && near (moveTo (s, false, 1.0e9), longestSong));

        // When recording stops
        c.check ("transport plan: a recording thrown away goes back where it started", near (afterRecording (s, 2.0, 9.0, 5.0, true), 2.0));
        c.check ("transport plan: one in a loop stays where it is in the loop", near (afterRecording (s, 2.0, 9.0, 5.0, false), 5.0));
        s.looping = false;
        c.check ("transport plan: otherwise it stays where the recording ended", near (afterRecording (s, 2.0, 9.0, 5.0, false), 9.0));

        // Setting the play head up to start (48 kHz)
        using Stretch = PlayHeadSetUp::Stretch;
        c.check ("transport plan: samples round to the nearest, halves away from zero",
                 samplesAt (1.0, 48000.0) == 48000 && samplesAt (0.5 / 48000.0, 48000.0) == 1 && samplesAt (-0.5 / 48000.0, 48000.0) == -1
                  && samplesAt (0.49 / 48000.0, 48000.0) == 0);

        auto u = setUpToPlay (2.0, longestSong, 2.5, false, 48000.0);
        c.check ("transport plan: playing goes at once over what it plays, from where it planned",
                 u.playNow && u.stretches.size() == 1 && u.stretches[0] == Stretch { false, 96000, samplesAt (longestSong, 48000.0) }
                  && ! u.rollIn.has_value() && near (u.position, 2.5));
        u = setUpToPlay (4.0, 8.0, 4.0, true, 48000.0);
        c.check ("transport plan: playing in a loop goes round it", u.stretches[0] == Stretch { true, 192000, 384000 });

        Song rs;
        rs.loopStart = 4.0;
        rs.loopEnd = 8.0;
        u = setUpToRecord (rs, 2.0, longestSong, 2.0, 48000.0);
        c.check ("transport plan: recording waits for the go, from the pre-roll on",
                 ! u.playNow && u.stretches.size() == 1 && u.stretches[0] == Stretch { false, 96000, samplesAt (longestSong, 48000.0) }
                  && ! u.rollIn.has_value() && near (u.position, 2.0));
        rs.countInBeats = 4.0;
        u = setUpToRecord (rs, 2.0, longestSong, -0.25, 48000.0);
        c.check ("transport plan: with a count-in, it loops from the start on first",
                 u.stretches.size() == 2 && u.stretches[0] == Stretch { true, 96000, samplesAt (longestSong, 48000.0) }
                  && u.stretches[1] == Stretch { false, -12000, samplesAt (longestSong, 48000.0) } && near (u.position, -0.25));
        rs.countInBeats = 0.0;
        rs.looping = true;
        u = setUpToRecord (rs, 4.0, longestSong, 3.0, 48000.0);
        c.check ("transport plan: in a loop, the loop, run up into from the pre-roll",
                 u.stretches.size() == 1 && u.stretches[0] == Stretch { true, 192000, 384000 } && u.rollIn == std::optional<int64_t> (144000));
        rs.loopEnd = 4.0;
        u = setUpToRecord (rs, 4.0, longestSong, 4.0, 48000.0);
        c.check ("transport plan: a loop at least a millisecond long", u.stretches[0] == Stretch { true, 192000, 192048 });

        // Punching in: the clock moved on to where recording starts, by the song's tempo (s:
        // two beats a second)
        SyncPoint now;
        now.referenceSample = 1000;
        now.monotonicBeat = 10.0;
        now.unloopedTime = now.time = 1.0;
        now.beat = 2.0;
        auto in = punchIn (s, now, 3.0, 48000.0);
        c.check ("transport plan: recording punches in the samples and beats on from the clock",
                 in.referenceSample == 1000 + 96000 && near (in.monotonicBeat, 14.0) && near (in.unloopedTime, 3.0)
                  && near (in.time, 3.0) && near (in.beat, 6.0));
        in = punchIn (s, now, -0.5, 48000.0);
        c.check ("transport plan: and back, for a pre-roll before the start",
                 in.referenceSample == 1000 - 72000 && near (in.monotonicBeat, 7.0) && near (in.beat, -1.0));
        c.check ("transport plan: recording while it plays punches in where it is", punchIn (s, now, std::nullopt, 48000.0) == now);
    }

    void liveTimingChecks (Checks& c)
    {
        constexpr double rate = 48000.0;

        // Play's done as the next block starts, and the song moves on a block at a time
        Transport t;
        LiveTiming timing (t);
        timing.postPlay();
        c.check ("live timing: play waits for the next block", timing.isPlayPending() && t.isStopped());
        timing.blockStarted();
        auto b = timing.nextBlock (512);
        timing.applyPending (rate);
        c.check ("live timing: plays as the block starts", t.isPlaying() && ! timing.isPlayPending() && b.reference == SampleRange (0, 512) && b.numSamples == 512);
        timing.blockStarted();
        timing.nextBlock (512);
        c.check ("live timing: the song moves on with the blocks", t.getPosition() == 512);

        // A jump now happens as the next block starts
        timing.postPosition (2.0, std::nullopt);
        c.check ("live timing: a jump waits for the block", timing.getPendingPosition() == 2.0 && t.getPosition() == 512);
        timing.blockStarted();
        timing.nextBlock (512);
        timing.applyPending (rate);
        c.check ("live timing: and happens as it starts", t.getPosition() == 96000 && ! timing.getPendingPosition());

        // A jump when the song reaches a time waits for the block that time's in
        timing.postPosition (10.0, 96000.0 / rate + 0.02);
        int blocks = 0;

        while (timing.getPendingPosition() && blocks < 20)
        {
            timing.blockStarted();
            timing.nextBlock (256);
            timing.applyPending (rate);
            ++blocks;
        }

        c.check ("live timing: a jump at a time waits for the block it falls in", blocks == 2 && t.getPosition() == 480000, std::to_string (blocks));

        // A jump due as the loop goes round is dropped
        Transport looped;
        LiveTiming loopTiming (looped);
        looped.play ({ 0, 1000 }, true);
        loopTiming.blockStarted();
        loopTiming.nextBlock (900);
        loopTiming.applyPending (rate);
        loopTiming.postPosition (3.0, 950.0 / rate);
        loopTiming.blockStarted();
        loopTiming.nextBlock (200);
        loopTiming.applyPending (rate);
        c.check ("live timing: a jump due as the loop goes round is dropped", ! loopTiming.getPendingPosition() && looped.getPosition() == 900);

        // Rolling into the loop from before it
        Transport rolled;
        LiveTiming rollTiming (rolled);
        rolled.setLoopRange (true, { 48000, 96000 });
        rolled.play();
        rollTiming.postRollInToLoop (0.5);
        rollTiming.blockStarted();
        rollTiming.nextBlock (512);
        rollTiming.applyPending (rate);
        c.check ("live timing: rolls into the loop from before it", rolled.isRollingIntoLoop() && rolled.getPosition() == 24000);

        // Following another clock: a block a touch longer, halves rounded to even
        Transport followed;
        LiveTiming follow (followed);
        follow.setSpeedCompensation (2.0);
        const auto faster = follow.nextBlock (100);
        follow.setSpeedCompensation (0.5);
        const auto even = follow.nextBlock (100);
        follow.setSpeedCompensation (0.0);
        follow.setTempoAdjustment (0.25);
        const auto scaled = follow.nextBlock (100);
        c.check ("live timing: sped up a touch, or played faster whole", faster.numSamples == 102 && even.numSamples == 100
                                                                         && scaled.numSamples == 100 && scaled.speedRatio == 1.25
                                                                         && scaled.reference == SampleRange (202, 327));
    }

    void levelMeterChecks (Checks& c)
    {
        auto meter = std::make_shared<LevelMeter>();
        std::vector<float> left (256, 0.0f), right (256, 0.0f);
        const float* block[] = { left.data(), right.data() };

        // Nobody reading: nothing kept
        left[3] = 0.5f;
        meter->addBlock (block, 2, 256);
        LevelMeter::Reader a (meter);
        c.check ("level meter: a meter starts from silence", a.isReading() && a.takeLevel (0) == LevelMeter::silence);

        // Each channel's peak, negative or positive, in dB; taken once
        left[10] = -0.5f;
        right[200] = 0.25f;
        meter->addBlock (block, 2, 256);
        const auto l = a.takeLevel (0), r = a.takeLevel (1);
        c.check ("level meter: each channel's peak in dB", std::abs (l - 20.0f * std::log10 (0.5f)) < 1e-4f && std::abs (r - 20.0f * std::log10 (0.25f)) < 1e-4f
                                                             && a.takeLevel (0) == LevelMeter::silence && meter->getNumChannels() == 2);

        // Two meters read on their own: one taking doesn't take the other's
        LevelMeter::Reader b (meter);
        meter->addBlock (block, 2, 256);
        const auto first = a.takeLevel (1);
        c.check ("level meter: meters read on their own", first > -13.0f && b.takeLevel (1) == first && b.takeLevel (1) == LevelMeter::silence);

        // The loudest since last asked, over many blocks
        std::fill (left.begin(), left.end(), 0.0f);
        left[0] = 0.9f;
        meter->addBlock (block, 1, 256);
        left[0] = 0.1f;
        meter->addBlock (block, 1, 256);
        c.check ("level meter: the loudest since last asked", std::abs (a.takeLevel (0) - 20.0f * std::log10 (0.9f)) < 1e-4f);

        // Notes, only when it shows them
        meter->addNoteLevel (1.0f);
        const bool hidden = a.takeNoteLevel() == LevelMeter::silence;
        meter->setShowsNotes (true);
        meter->addNoteLevel (100.0f / 127.0f);
        meter->addNoteLevel (0.2f);
        c.check ("level meter: the loudest note, when it shows notes", hidden && std::abs (a.takeNoteLevel() - 20.0f * std::log10 (100.0f / 127.0f)) < 1e-4f);

        // A meter gone frees its place; more than it has room for read nothing
        std::vector<LevelMeter::Reader> many;

        for (int i = 0; i < LevelMeter::maxReaders; ++i)
            many.emplace_back (meter);

        int reading = 0;

        for (auto& m : many)
            reading += m.isReading() ? 1 : 0;

        many.clear();
        LevelMeter::Reader after (meter);
        c.check ("level meter: as many meters as it has room for, and room again when they go",
                 reading == LevelMeter::maxReaders - 2 && after.isReading(), std::to_string (reading));
    }

    void windingChecks (Checks& c)
    {
        auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9; };

        // Fast forward held a second, a step every twentieth: as fast as time, a tenth faster
        // each step, up to six times
        {
            // (the press is a step of its own, moving nowhere, so the first tick's a tenth faster)
            Winder w;
            double at = 2.0, expected = 2.0, accel = 1.1;
            bool moved = w.press (true, true, 10.0, at, {}).has_value();
            at = moved ? 2.0 : at;

            for (int i = 1; i <= 50; ++i)
            {
                if (auto to = w.tick (10.0 + i * 0.02, at, {}))
                    at = *to;

                expected += 0.02 * accel;
                accel = std::min (accel + 0.1, 6.0);
            }

            c.check ("winding: fast forward held a second goes as fast as time, a tenth faster each step, up to six times",
                     moved && near (at, expected) && w.isHeld(), std::to_string (at) + " against " + std::to_string (expected));

            w.press (true, false, 11.0, at, {});
            c.check ("winding: and let go, it stops", ! w.isHeld() && ! w.tick (11.02, at, {}).has_value());
        }

        // Rewind: back, never before the start; nothing while fast forward's held too
        {
            Winder w;
            double at = 0.05;
            w.press (false, true, 0.0, at, {});

            for (int i = 1; i <= 10; ++i)
                if (auto to = w.tick (i * 0.02, at, {}))
                    at = *to;

            c.check ("winding: rewind goes back, and no further than the start", at == 0.0, std::to_string (at));

            Winder both;
            at = 5.0;
            both.press (true, true, 0.0, at, {});
            both.press (false, true, 0.0, at, {});

            for (int i = 1; i <= 10; ++i)
                if (auto to = both.tick (i * 0.02, at, {}))
                    at = *to;

            c.check ("winding: with both held, fast forward's", at > 5.0, std::to_string (at));
        }

        // Snapping (to whole seconds here): a press jumps to the next line, then waits half a
        // second before it winds, onto the lines
        {
            const Winder::Snap toSeconds = [] (double s, bool forwards) { return forwards ? std::ceil (s - 1.0e-9) : std::floor (s + 1.0e-9); };
            Winder w;
            const auto first = w.press (true, true, 0.0, 2.3, toSeconds);
            const auto waiting = w.tick (0.2, 3.0, toSeconds);
            double at = 3.0;

            for (int i = 0; i < 40; ++i)
                if (auto to = w.tick (0.5 + i * 0.02, at, toSeconds))
                    at = *to;

            c.check ("winding: snapping, a press jumps to the next line, waits half a second, then winds onto the lines",
                     first.has_value() && near (*first, 3.0) && ! waiting.has_value() && at > 3.0 && near (at, std::round (at)),
                     std::to_string (first.value_or (-1.0)) + ", then " + std::to_string (at));

            Winder back;
            const auto r = back.press (false, true, 0.0, 3.0, toSeconds);
            c.check ("winding: snapping, rewind from a line jumps to the one before", r.has_value() && near (*r, 2.0), std::to_string (r.value_or (-1.0)));
        }

        // The jog wheel: a tenth of a second a step, onto the lines when snapping, never before
        // the start
        {
            const Winder::Snap toSeconds = [] (double s, bool forwards) { return forwards ? std::ceil (s - 1.0e-9) : std::floor (s + 1.0e-9); };
            c.check ("winding: the jog wheel moves a tenth of a second a step",
                     near (Winder::jog (1.0, 3.0, {}), 1.3) && near (Winder::jog (1.0, -2.0, {}), 0.8) && Winder::jog (0.1, -5.0, {}) == 0.0);
            c.check ("winding: and onto the lines when snapping",
                     near (Winder::jog (1.0, 3.0, toSeconds), 2.0) && near (Winder::jog (1.5, -2.0, toSeconds), 1.0));
        }
    }

    void songTransportChecks (Checks& c)
    {
        // What plays the song, pretended: it does as it's told, unless told to refuse
        struct Pretend : SongTransport::Driver, SongTransport::Song
        {
            void play() override                    { if (! refuse) playing = true; ++plays; }
            void stop (bool letGo) override         { playing = recording = false; letGoOf = letGo; }
            void record() override                  { if (! refuse) playing = recording = true; }
            void stopRecording() override           { recording = false; }
            void setPosition (double s) override    { position = s; ++moves; }
            double getPosition() const override     { return position; }
            bool isUserDragging() const override    { return false; }
            bool isPlaying() const override         { return playing; }
            bool isRecording() const override       { return recording; }

            double loopStart() const override       { return start; }
            double loopEnd() const override         { return end; }
            bool isLooping() const override         { return looping; }
            bool isPunching() const override        { return punching; }
            int preRollBars() const override        { return bars; }
            double barsBefore (double s, int n) const override { return s - 2.0 * n; }  // 2 s a bar

            bool playing = false, recording = false, refuse = false, letGoOf = false, looping = false, punching = false;
            double position = 0.0, start = 4.0, end = 8.0;
            int bars = 0, plays = 0, moves = 0;
        };

        {
            Pretend p;
            SongTransport t (p, p);
            int heard = 0;
            const int key = t.watch ([&] { ++heard; });

            p.position = 3.0;
            t.play();
            c.check ("song transport: plays from the play head, and says so", t.isPlaying() && ! t.isRecording() && t.getTimeWhenStarted() == 3.0 && heard == 1);
            t.play();
            c.check ("song transport: play while playing does nothing", p.plays == 1 && heard == 1);
            t.togglePlay();
            c.check ("song transport: the space bar stops it", ! t.isPlaying() && ! p.playing && ! p.letGoOf);
            p.position = 5.0;
            t.stopOrReturnToZero();
            c.check ("song transport: stop when stopped goes back to the start", p.position == 0.0 && ! t.isPlaying());
            t.play();
            t.stop (true);
            c.check ("song transport: stopping can let go of the audio devices", p.letGoOf);

            t.unwatch (key);
            const int before = heard;
            t.play();
            c.check ("song transport: a watcher that's stopped watching hears nothing", heard == before);
            t.stop();
        }

        {
            Pretend p;
            SongTransport t (p, p);
            p.looping = true;
            p.position = 1.0;
            t.play();
            c.check ("song transport: in a loop, playing starts at its top", t.getTimeWhenStarted() == 4.0);
            t.stop();

            p.position = 6.0;
            t.toggleRecord();
            c.check ("song transport: in a loop, recording starts at its top", t.isRecording() && t.getTimeWhenStarted() == 4.0 && t.getRecordStartTime() == 4.0);
            t.toggleRecord();
            c.check ("song transport: the record button stops recording, and playing", ! t.isRecording() && ! t.isPlaying() && ! p.playing);
        }

        {
            Pretend p;
            SongTransport t (p, p);
            p.punching = true;
            p.position = 2.0;
            t.toggleRecord();
            c.check ("song transport: punching in from before the punch-in records from the play head, counting down to the punch-in",
                     p.position == 2.0 && t.getTimeWhenStarted() == 2.0 && t.getRecordStartTime() == 4.0);
            t.stop();

            p.position = 5.0;
            t.toggleRecord();
            c.check ("song transport: punching in from past the punch-in runs from the punch-in", p.position == 4.0 && t.getTimeWhenStarted() == 4.0);
            t.stop();

            p.position = 9.0;
            p.bars = 0;
            t.toggleRecord();
            c.check ("song transport: punching in with the play head moved back to the punch-in, it starts there", t.getTimeWhenStarted() == 4.0);
            t.stop();

            p.bars = 1;
            p.position = 0.5;
            t.toggleRecord();
            c.check ("song transport: a bar of pre-roll runs from a bar before the punch-in", p.position == 2.0 && t.getTimeWhenStarted() == 2.0 && t.getRecordStartTime() == 4.0);
            t.stop();

            p.bars = 2;
            p.start = 1.0;
            t.toggleRecord();
            c.check ("song transport: pre-roll never runs from before the start", p.position == 0.0);
            t.stop();
        }

        {
            Pretend p;
            SongTransport t (p, p);
            p.position = 0.003;
            t.record();
            c.check ("song transport: recording from within 5 ms of the start starts at the start", t.getTimeWhenStarted() == 0.0);
            t.stopRecording();
            c.check ("song transport: stopping recording plays on", t.isPlaying() && ! t.isRecording());
            p.position = 7.0;
            t.record();
            c.check ("song transport: recording while playing keeps where playing started", t.isRecording() && t.getTimeWhenStarted() == 0.0);
            t.stop();
        }

        {
            Pretend p;
            SongTransport t (p, p);
            p.refuse = true;
            t.play();
            c.check ("song transport: when what plays the song doesn't start, it isn't playing", ! t.isPlaying());
            p.refuse = false;

            int heard = 0;
            t.watch ([&] { ++heard; });
            p.playing = true;
            p.position = 2.5;
            t.followed();
            c.check ("song transport: started on its own, it catches up", t.isPlaying() && t.getTimeWhenStarted() == 2.5 && heard == 1);
            p.playing = false;
            t.followed();
            c.check ("song transport: stopped on its own (the song's end), it catches up", ! t.isPlaying() && heard == 2);

            int unwatchedAt = 0, key2 = 0;
            key2 = t.watch ([&] { ++unwatchedAt; t.unwatch (key2); });
            t.followed();
            t.followed();
            c.check ("song transport: a watcher may stop watching as it hears", unwatchedAt == 1);
        }
    }

    void liveCallbackChecks (Checks& c)
    {
        // A guest that plays a level into every output, and keeps what it was told
        struct Level : LiveCallback::Guest
        {
            explicit Level (float l) : level (l) {}
            void starting (const LiveCallback::Setup& s) override   { ++starts; setup = s; }
            void stopped() override                                 { ++stops; }
            void process (const float* const* ins, int numIns, float* const* outs, int numOuts, int n, std::uint64_t) override
            {
                ++blocks;
                biggest = std::max (biggest, n);
                heard = numIns > 0 && ins[0] != nullptr ? ins[0][n - 1] : -1.0f;
                for (int ch = 0; ch < numOuts; ++ch)
                    for (int i = 0; i < n; ++i)
                        outs[ch][i] += level;
                if (slow)
                    std::this_thread::sleep_for (std::chrono::milliseconds (8));
            }
            float level, heard = 0.0f;
            int starts = 0, stops = 0, blocks = 0, biggest = 0;
            bool slow = false;
            LiveCallback::Setup setup;
        };

        LiveCallback live;
        Level song (0.5f), preview (0.25f), mic (0.125f);
        std::vector<float> left (256, 9.0f), right (256, 9.0f), inL (256, 0.0f), inR (256, 0.0f);
        for (int i = 0; i < 256; ++i) inL[(size_t) i] = (float) i;
        float* outs[] = { left.data(), right.data() };
        const float* ins[] = { inL.data(), inR.data() };

        live.setMain (&song);
        live.add (preview);
        c.check ("live callback: nobody told it's starting before the device starts", song.starts == 0 && preview.starts == 0);

        live.starting ({ 48000.0, 128, 2, 2 });
        c.check ("live callback: every guest told the device is starting, and how", song.starts == 1 && preview.starts == 1
                  && preview.setup.sampleRate == 48000.0 && preview.setup.blockSize == 128 && preview.setup.numOutputs == 2);

        live.process (ins, 2, outs, 2, 128);
        bool sum = true;
        for (int i = 0; i < 128; ++i) sum = sum && left[(size_t) i] == 0.75f && right[(size_t) i] == 0.75f;
        c.check ("live callback: the outputs cleared, then every guest's sound added together", sum);
        c.check ("live callback: each guest hears the device's inputs", song.heard == 127.0f && preview.heard == 127.0f);

        live.add (mic);
        live.add (mic);
        c.check ("live callback: a guest added while it runs is told it's starting, once", mic.starts == 1);
        live.process (ins, 2, outs, 2, 128);
        c.check ("live callback: and plays from the next block", left[0] == 0.875f && mic.blocks == 1);

        // A block longer than the device's own size (some devices ask for one): every guest
        // plays all of it, the others in pieces no longer than the device's size
        live.process (ins, 2, outs, 2, 256);
        bool whole = true;
        for (int i = 0; i < 256; ++i) whole = whole && left[(size_t) i] == 0.875f;
        c.check ("live callback: a longer block played whole, added in pieces", whole && song.biggest == 256 && preview.biggest == 128
                  && preview.heard == 255.0f);

        live.remove (preview);
        c.check ("live callback: a guest taken away while it runs is told it's stopped", preview.stops == 1 && ! live.contains (preview));
        live.process (ins, 2, outs, 2, 128);
        c.check ("live callback: and isn't heard after", left[0] == 0.625f);

        live.setMain (nullptr);
        c.check ("live callback: the song's playing taken away is told it's stopped", song.stops == 1);
        live.process (ins, 2, outs, 2, 128);
        c.check ("live callback: with no song playing, the others still play", left[0] == 0.125f);

        // Guests added and taken away from another thread while blocks play
        std::atomic<bool> done { false };
        std::thread other ([&]
        {
            for (int i = 0; i < 2000; ++i) { live.add (preview); live.remove (preview); }
            done = true;
        });
        int played = 0;
        bool sane = true;
        while (! done)
        {
            live.process (ins, 2, outs, 2, 128);
            sane = sane && (left[5] == 0.125f || left[5] == 0.375f);
            ++played;
        }
        other.join();
        c.check ("live callback: guests come and go on another thread while blocks play (" + std::to_string (played) + " blocks)", sane);

        // The load: a guest taking longer than the block lasts shows over 1, eased in
        live.starting ({ 48000.0, 128, 2, 2 });
        c.check ("live callback: no load before a block", live.getLoad() == 0.0);
        live.process (ins, 2, outs, 2, 128);
        const double quick = live.getLoad();
        mic.slow = true;     // 8 ms a block of 2.7 ms
        for (int i = 0; i < 20; ++i) live.process (ins, 2, outs, 2, 128);
        const double slowLoad = live.getLoad();
        mic.slow = false;
        live.process (ins, 2, outs, 2, 128);
        const double easing = live.getLoad();
        c.check ("live callback: the load, a block's share of its time, eased in a fifth a block (" + std::to_string (quick) + ", "
                  + std::to_string (slowLoad) + ", " + std::to_string (easing) + ")",
                  quick < 0.5 && slowLoad > 2.0 && easing < slowLoad && easing > slowLoad * 0.7);

        live.stopped();
        c.check ("live callback: every guest told the device has stopped", mic.stops == 1 && song.stops == 1 && ! live.isRunning());
    }

    void noteTransposeChecks (Checks& c)
    {
        auto msg = [] (MidiBuffer& b, uint8_t status, uint8_t note, uint8_t value, double time)
        {
            const uint8_t bytes[] = { status, note, value };
            b.add (bytes, 3, time);
        };

        auto describe = [] (const MidiBuffer& b)
        {
            std::string s;

            for (auto m : b)
            {
                char t[48];
                std::snprintf (t, sizeof (t), "%02x %d %d @%g; ", m.data[0], m.data[1], m.size > 2 ? m.data[2] : 0, m.time);
                s += t;
            }

            return s;
        };

        // Moved up, and everything else left as it is
        {
            NoteTranspose t;
            MidiBuffer b;
            msg (b, 0x90, 60, 100, 0.0);
            msg (b, 0xb0, 1, 64, 0.1);
            msg (b, 0xa0, 60, 30, 0.2);
            msg (b, 0x80, 60, 0, 0.3);
            t.process (b, 7);
            c.check ("transpose: notes, their pressure and note-offs moved, controllers left",
                     describe (b) == "90 67 100 @0; b0 1 64 @0.1; a0 67 30 @0.2; 80 67 0 @0.3; ", describe (b));
        }

        // The amount changed while a note's held: its note-off still finds it
        {
            NoteTranspose t;
            MidiBuffer a, b;
            msg (a, 0x91, 60, 100, 0.0);
            t.process (a, 12);
            msg (b, 0x91, 60, 0, 0.0);      // a note-on with no velocity is a note-off
            msg (b, 0x91, 62, 90, 0.1);
            t.process (b, -5);
            c.check ("transpose: a note-off goes where its note went, though the amount changed while it was held",
                     describe (a) + describe (b) == "91 72 100 @0; 91 72 0 @0; 91 57 90 @0.1; ", describe (a) + describe (b));
        }

        // Off either end of the keyboard: left out, with its note-off, rather than coming round
        {
            NoteTranspose t;
            MidiBuffer a, b;
            msg (a, 0x90, 120, 100, 0.0);
            msg (a, 0x90, 3, 100, 0.0);
            t.process (a, 12);
            msg (b, 0x80, 120, 0, 0.0);
            msg (b, 0x80, 3, 0, 0.0);
            t.process (b, -12);
            c.check ("transpose: a note pushed off the keyboard is left out, and so is its note-off",
                     describe (a) + "| " + describe (b) == "90 15 100 @0; | 80 15 0 @0; ", describe (a) + "| " + describe (b));
        }

        // Per channel, and forgotten after all notes off
        {
            NoteTranspose t;
            MidiBuffer a, b;
            msg (a, 0x90, 60, 100, 0.0);
            msg (a, 0x92, 60, 100, 0.0);
            t.process (a, 2);
            t.reset();
            msg (b, 0x80, 60, 0, 0.0);
            t.process (b, 4);
            c.check ("transpose: each channel's notes kept apart, and a reset forgets them",
                     describe (a) + "| " + describe (b) == "90 62 100 @0; 92 62 100 @0; | 80 64 0 @0; ", describe (a) + "| " + describe (b));
        }

        // Nothing moved: the block left alone, not rewritten
        {
            NoteTranspose t;
            MidiBuffer b;
            msg (b, 0x90, 60, 100, 0.0);
            msg (b, 0x80, 60, 0, 0.0);
            const auto before = b.changes();
            t.process (b, 0);
            c.check ("transpose: by nothing, the block isn't rewritten", b.changes() == before && b.size() == 2);
        }
    }

    void pluginListChecks (Checks& c)
    {
        namespace pl = plugins;

        auto entry = [] (std::string format, std::string file, std::string name, int32_t id, bool instrument = false, std::string vendor = "Maker")
        {
            pl::Entry e;
            e.plugin.format = std::move (format);
            e.plugin.identifier = std::move (file);
            e.plugin.name = name;
            e.plugin.descriptiveName = name;
            e.plugin.vendor = std::move (vendor);
            e.plugin.version = "1.2";
            e.plugin.category = instrument ? "Instrument|Synth" : "Fx";
            e.plugin.uniqueId = id;
            e.plugin.deprecatedUid = id ^ 0x55;
            e.plugin.numInputs = instrument ? 0 : 2;
            e.plugin.numOutputs = 2;
            e.plugin.isInstrument = instrument;
            e.fileTime = 0x18f3a2b4c5dLL;
            e.scanTime = 0x18f3a2b4c99LL;
            return e;
        };

        // Kept in the order it's saved, each plug-in once
        pl::List l;
        c.check ("plugin list: added on the end", l.add (entry ("VST3", "/p/B.vst3", "B", 2)) && l.add (entry ("VST3", "/p/A.vst3", "A", 1))
                                                    && l.entries()[0].plugin.name == "B" && l.entries()[1].plugin.name == "A");
        auto again = entry ("VST3", "/p/B.vst3", "B", 2);
        again.plugin.version = "2.0";
        c.check ("plugin list: scanned again, updated where it is", ! l.add (again) && l.entries().size() == 2 && l.entries()[0].plugin.version == "2.0");
        c.check ("plugin list: the same file with another id is another plug-in", l.add (entry ("VST3", "/p/B.vst3", "B2", 3)) && l.entries().size() == 3);
        c.check ("plugin list: the plug-ins in a file", l.inFile ("VST3", "/p/B.vst3").size() == 2 && l.inFile ("CLAP", "/p/B.vst3").empty());
        c.check ("plugin list: taken out", l.remove (entry ("VST3", "/p/B.vst3", "B2", 3).plugin) && l.entries().size() == 2
                                              && ! l.remove (entry ("VST3", "/p/B.vst3", "B2", 3).plugin));
        l.setFailed ("/p/Bad.vst3", true);
        l.setFailed ("/p/Bad.vst3", true);
        c.check ("plugin list: a failed one, once", l.failed().size() == 1 && l.hasFailed ("/p/Bad.vst3"));

        // Its saved form, as it's always been kept
        auto saved = l.toSaved();
        const auto& first = saved->child (0);
        c.check ("plugin list: saved as KNOWNPLUGINS, the plug-ins then the failed",
                 saved->hasType ("KNOWNPLUGINS") && saved->numChildren() == 3 && saved->child (2).hasType ("BLACKLISTED")
                   && saved->child (2).get ("id") == "/p/Bad.vst3");
        std::vector<std::string> names;
        for (auto& p : first.properties())
            names.push_back (p.name);
        c.check ("plugin list: each with its attributes in their order",
                 names == std::vector<std::string> { "name", "format", "category", "manufacturer", "version", "file", "uniqueId", "isInstrument",
                                                     "fileTime", "infoUpdateTime", "numInputs", "numOutputs", "isShell", "hasARAExtension", "uid" });
        c.check ("plugin list: ids in hex, times in hex, flags as 1 and 0",
                 first.get ("uniqueId") == "2" && first.get ("uid") == "57" && first.get ("fileTime") == "18f3a2b4c5d"
                   && first.get ("isInstrument") == "0" && first.get ("numInputs") == "2");
        auto negative = entry ("CLAP", "/p/N.clap", "N", -2);
        negative.plugin.descriptiveName = "N, longer";
        auto n = pl::List::toSaved (negative);
        c.check ("plugin list: a negative id as its bits, and a longer name after the name",
                 n->get ("uniqueId") == "fffffffe" && n->positionOf ("descriptiveName") == 1);
        c.check ("plugin list: read back the same", pl::List::fromSaved (*saved) == l && pl::List::entryFromSaved (*n) == negative);

        // What other forms of it hold
        {
            Node odd ("PLUGIN");
            odd.set ("name", "Odd");
            odd.set ("isInstrument", " true");
            odd.set ("uniqueId", "0x1F");
            odd.set ("numInputs", " -3 channels");
            odd.set ("fileTime", "zz10");
            auto e = pl::List::entryFromSaved (odd);
            c.check ("plugin list: read leniently, as it always has been",
                     e && e->plugin.isInstrument && e->plugin.uniqueId == 0x1f && e->plugin.numInputs == -3 && e->fileTime == 16
                       && e->plugin.descriptiveName == "Odd" && e->plugin.deprecatedUid == 0 && ! e->hasAra);
            Node other ("SOMETHING");
            c.check ("plugin list: anything else isn't a plug-in", ! pl::List::entryFromSaved (other) && pl::List::fromSaved (other).empty());
        }

        // What a scan does
        {
            pl::List known;
            auto a = entry ("VST3", "/p/A.vst3", "A", 1), b = entry ("VST3", "/p/B.vst3", "B", 2), gone = entry ("VST3", "/p/Gone.vst3", "G", 9);
            known.add (a);
            known.add (b);
            known.add (gone);
            known.add (entry ("CLAP", "/p/C.clap", "C", 4));
            known.setFailed ("/p/Bad.vst3", true);
            auto times = [&] (const std::string& id) { return id == "/p/B.vst3" ? b.fileTime + 1 : a.fileTime; };
            const std::vector<std::string> found { "/p/A.vst3", "/p/B.vst3", "/p/New.vst3", "/p/Bad.vst3", "/p/A.vst3" };

            auto plan = pl::planScan (known, "VST3", found, times);
            c.check ("plugin list: a scan takes new and changed ones, leaves the rest",
                     plan.toScan == std::vector<std::string> { "/p/B.vst3", "/p/New.vst3" } && plan.upToDate == std::vector<std::string> { "/p/A.vst3" }
                       && plan.skipped == std::vector<std::string> { "/p/Bad.vst3" } && plan.gone == std::vector<std::string> { "/p/Gone.vst3" });
            plan = pl::planScan (known, "VST3", found, times, { true, true });
            c.check ("plugin list: or all of them, and the failed tried again",
                     plan.toScan.size() == 4 && plan.upToDate.empty() && plan.skipped.empty());
            plan = pl::planScan (known, "AudioUnit", { "AudioUnit:x" }, {});
            c.check ("plugin list: a format the system lists is scanned only when it's new", plan.toScan.size() == 1 && plan.gone.empty());
            plan = pl::planScan (known, "CLAP", { "/p/C.clap" }, {});
            c.check ("plugin list: and left when it's there", plan.toScan.empty() && plan.upToDate.size() == 1);
        }

        // The menu
        {
            pl::List m;
            m.add (entry ("VST3", "/p/1", "Synth 10", 1, true, "zeta"));
            m.add (entry ("VST3", "/p/2", "Synth 2", 2, true, "Zeta"));
            m.add (entry ("CLAP", "/p/3", "Synth 2", 3, true, "Zeta"));
            m.add (entry ("VST3", "/p/4", "Echo", 4, false, ""));
            m.add (entry ("VST3", "/p/5", "Keys", 5, true, "alpha"));
            auto groups = pl::forMenu (m, true);
            c.check ("plugin list: instruments by maker, case aside", groups.size() == 2 && groups[0].vendor == "alpha" && groups[1].vendor == "zeta");
            c.check ("plugin list: names numbered by value, then by format",
                     groups.size() == 2 && groups[1].plugins.size() == 3 && groups[1].plugins[0]->plugin.format == "CLAP"
                       && groups[1].plugins[1]->plugin.name == "Synth 2" && groups[1].plugins[2]->plugin.name == "Synth 10");
            auto fx = pl::forMenu (m, false);
            c.check ("plugin list: effects without a maker under Unknown", fx.size() == 1 && fx[0].vendor == "Unknown");
            c.check ("plugin list: natural order", pl::compareNatural ("a2", "A10") < 0 && pl::compareNatural ("b", "a9") > 0
                                                      && pl::compareNatural ("x01", "x1") == 0 && pl::compareNatural ("ab", "abc") < 0);
        }
    }

    void hostedSavedFormChecks (Checks& c)
    {
        namespace hs = hosted;

        // Known values, as projects have them
        {
            const uint8_t bytes[] { 0x00, 0xff, 0x10, 0x80, 0x7f };
            std::vector<uint8_t> back;
            const auto text = hs::toBase64 (bytes, sizeof (bytes));
            const bool read = hs::fromBase64 (text, back);
            std::vector<uint8_t> none;
            const bool noCount = hs::fromBase64 ("ABCD", none);
            std::vector<uint8_t> negative { 1, 2 };
            const bool negativeRead = hs::fromBase64 ("-4.AB", negative);

            c.check ("hosted saved form: bytes as text and back, a count needed, a negative count read as nothing",
                     text.rfind ("5.", 0) == 0 && read && back == std::vector<uint8_t> (bytes, bytes + 5)
                       && ! noCount && negativeRead && negative.empty() && hs::toBase64 (nullptr, 0) == "0.",
                     text);

            c.check ("hosted saved form: hex as ids are kept", hs::toHex (0) == "0" && hs::toHex (-1) == "ffffffff" && hs::toHex (0x1a2b) == "1a2b"
                       && hs::fromHex ("0x1A") == 0x1a && hs::fromHex ("fffffffff1") == (int32_t) 0xfffffff1 && hs::fromHex ("") == 0);

            c.check ("hosted saved form: a file's hash", hs::stringHash ("") == 0 && hs::stringHash ("ab") == 31 * 'a' + 'b'
                       && hs::stringHash ("\xc3\xa9") == 0xe9);
        }

        // Controls: only the automatable, named and numbered as shown
        {
            std::vector<host::Param> params (7);
            params[0].name = "Cutoff";
            params[1].name = "Cutoff";
            params[2].name = "";
            params[3].name = "Hidden";
            params[3].hidden = true;
            params[4].name = "Unnamed";
            params[5].name = "Cutoff";
            params[6].name = "";

            std::string got;

            for (auto& ctl : hs::controlsOf (params))
                got += ctl.id + "=" + ctl.name + "; ";

            c.check ("hosted saved form: controls keyed by their parameter's number, a name used again numbered, one with no name numbered by its parameter",
                     got == "0=Cutoff; 1=Cutoff (2); 2=Unnamed 3; 4=Unnamed (2); 5=Cutoff (3); 6=Unnamed 7; ", got);
        }

        // The changed values both ways
        {
            const std::vector<std::pair<std::string, float>> values { { "dry level", 0.25f }, { "12", -1.5f } };
            const auto bytes = hs::encodeChanged (values);
            const auto back = hs::decodeChanged (bytes);
            const auto cut = hs::decodeChanged (bytes.data(), bytes.size() - 2);

            c.check ("hosted saved form: changed values both ways, one cut short read as 0",
                     bytes.size() == 10 + 4 + 3 + 4 && back == values && cut.size() == 2 && cut[1].second == 0.0f);
        }

        // Finding a project's plug-in: its file and older id first, the name in the file's format,
        // then in any, then a file named after it
        {
            auto d = [] (std::string format, std::string name, std::string file, int32_t uid, int32_t old)
            {
                host::Description h;
                h.format = format; h.name = name; h.identifier = file; h.uniqueId = uid; h.deprecatedUid = old;
                return h;
            };

            const std::vector<host::Description> known {
                d ("CLAP", "Echo", "/p/Echo.clap", 1, 2),
                d ("VST3", "Echo", "/p/Echo.vst3", 3, 4),
                d ("VST3", "Grain (64 bit)", "/p/Grain.vst3", 5, 6),
                d ("CLAP", "Other", "/p/Tape.clap", 7, 8),
            };

            auto find = [&] (std::string name, std::string file, int32_t uid, int32_t old)
            {
                const auto i = hs::findMatching ({ name, "", file, uid, old }, known);
                return i ? (int) *i : -1;
            };

            c.check ("hosted saved form: a project's plug-in found by its file and either id, its ids, its file, its name, or a file named after it",
                     find ("x", "/p/Echo.vst3", 0, 3) == 1             // file and the listed one's id
                       && find ("x", "/p/Echo.vst3", 0, 4) == 1         // file and older id
                       && find ("x", "/q/Echo.clap", 1, 0) == -1        // its id, but another file
                       && find ("x", "", 1, 0) == 0                     // its id, no file
                       && find ("x", "/q/z", 0, 8) == 3                 // older id
                       && find ("x", "/p/Tape.clap", 0, 0) == 3         // file
                       && find ("Echo", "/q/Echo.vst3", 0, 0) == 1      // name, in the file's format
                       && find ("Grain", "/q/Grain.vst3", 0, 0) == 2    // with " (64 bit)"
                       && find ("Echo", "/q/Echo.clap", 0, 0) == 0      // name, any format
                       && find ("Tape", "", 0, 0) == 3                  // a file named after it
                       && find ("Nothing", "/q/x", 9, 9) == -1);
        }
    }

    void hostedDeviceChecks (Checks& c)
    {
        constexpr int n = 8;
        constexpr double rate = 1000.0;     // a sample a millisecond, so times are easy to read

        auto describe = [] (const std::vector<host::MidiMessage>& ms)
        {
            std::string s;

            for (auto& m : ms)
                s += std::to_string (m.time) + ":" + std::to_string (m.bytes[0]) + "/" + std::to_string (m.bytes[1]) + " ";

            return s;
        };

        struct Block
        {
            std::vector<float> left = std::vector<float> (n, 0.25f), right = std::vector<float> (n, 0.75f);
            float* channels[2] { left.data(), right.data() };
            MidiBuffer midi;
            ProcessContext ctx;

            explicit Block (int numChannels)
            {
                ctx.numSamples = n;
                ctx.audio = { channels, numChannels, n };
                ctx.midi = &midi;
                ctx.playing = true;
            }
        };

        // Notes: a panic first, then in time order, a second note-on of a sounding note dropped,
        // times rounded to the nearest sample (halves to even) and kept inside the block
        {
            HostedDevice d;
            d.prepare (rate, n);
            FakeHosted p (2, 2);
            Block b (2);
            const uint8_t on[] { 0x90, 60, 100 }, again[] { 0x90, 60, 101 }, off[] { 0x80, 62, 0 }, cc[] { 0xb1, 7, 50 }, sysex[] { 0xf0, 1, 2, 3, 0xf7 };
            b.midi.add (on, 3, 0.0035);         // 3.5 rounds to 4
            b.midi.add (again, 3, 0.0040);      // dropped: still sounding
            b.midi.add (cc, 3, 0.0025);         // 2.5 rounds to 2
            b.midi.add (off, 3, 0.020);         // past the block: its last sample
            b.midi.add (sysex, 5, 0.001);       // too long: not passed on
            d.play (p, b.ctx, {}, 0.0f, 1.0f, true, 9);

            const auto& g = p.given;
            bool panicFirst = g.size() >= 32;

            for (size_t i = 0; panicFirst && i < 32; ++i)
                panicFirst = g[i].time == 0 && g[i].bytes[0] == (0xb0 | (i / 2)) && g[i].bytes[1] == (i % 2 == 0 ? 123 : 64);

            const auto rest = std::vector<host::MidiMessage> (g.begin() + std::min<std::ptrdiff_t> (32, (std::ptrdiff_t) g.size()), g.end());
            c.check ("hosted device: a panic first, then the notes in time order, rounded to the nearest sample, a note started twice passed on once",
                     panicFirst && describe (rest) == "2:177/7 4:144/60 7:128/62 ", describe (rest));

            // What it plays out, in time order, from where it says
            std::string out;

            for (auto m : *b.ctx.midi)
                out += std::to_string ((int) std::lround (m.time * rate)) + ":" + std::to_string (m.data[1]) + "@" + std::to_string (m.source) + " ";

            c.check ("hosted device: what it plays out takes the block's place, in time order", out == "2:71@9 5:70@9 ", out);

            // A jump while playing: each note still sounding let go of, with its pedals, then the new notes
            Block jump (2);
            jump.midi.allNotesOff = true;
            const uint8_t on2[] { 0x92, 40, 80 };
            jump.midi.add (on2, 3, 0.001);
            d.play (p, jump.ctx, {}, 0.0f, 1.0f, false, 9);
            c.check ("hosted device: at a jump while playing, what's sounding is let go of, with the pedals",
                     describe (p.given) == "0:128/60 0:176/66 0:176/64 1:146/40 ", describe (p.given));

            // Stopped: all notes off as well
            Block stopped (2);
            stopped.ctx.playing = false;
            stopped.midi.allNotesOff = true;
            d.play (p, stopped.ctx, {}, 0.0f, 1.0f, false, 9);
            c.check ("hosted device: and stopped, all notes off as well",
                     describe (p.given) == "0:130/40 0:178/66 0:178/64 0:178/123 ", describe (p.given));
        }

        // Channels: a mono effect on a stereo block hears the two averaged and fills both sides
        {
            HostedDevice d;
            d.prepare (rate, n);
            FakeHosted p (1, 1);
            Block b (2);
            d.play (p, b.ctx, {}, 0.0f, 1.0f, false, 0);
            c.check ("hosted device: a mono plug-in on a stereo track hears the two averaged and fills both sides",
                     p.givenIn == 1 && b.left[3] == 1.0f && b.right[3] == 1.0f,
                     std::to_string (b.left[3]) + " " + std::to_string (b.right[3]));

            // A stereo one on a mono block hears it on both sides, and the block gets the first
            FakeHosted s (2, 2);
            Block m (1);
            d.play (s, m.ctx, {}, 0.0f, 1.0f, false, 0);
            c.check ("hosted device: a stereo plug-in on a mono track hears it on both sides", s.givenIn == 2 && m.left[0] == 0.5f,
                     std::to_string (m.left[0]));

            // An instrument (no inputs) on a stereo block is played in place
            FakeHosted i (0, 2);
            Block st (2);
            d.play (i, st.ctx, {}, 0.0f, 1.0f, false, 0);
            c.check ("hosted device: an instrument makes its own sound, from nothing going in", i.givenIn == 0 && st.left[0] == 0.0f && st.right[0] == 0.0f);
        }

        // Levels: wet scaled, dry added back
        {
            HostedDevice d;
            d.prepare (rate, n);
            FakeHosted p (2, 2);
            Block b (2);
            d.play (p, b.ctx, {}, 0.5f, 0.25f, false, 0);
            c.check ("hosted device: what comes out at its wet level, with what went in added at its dry level",
                     b.left[0] == 0.25f * 0.5f + 0.25f * 0.5f && b.right[0] == 1.5f * 0.25f + 0.75f * 0.5f,
                     std::to_string (b.left[0]) + " " + std::to_string (b.right[0]));
        }

        // Silenced while its plug-in can't be played
        {
            Block b (2);
            const uint8_t on[] { 0x90, 60, 100 };
            b.midi.add (on, 3, 0.0);
            HostedDevice::silence (b.ctx);
            c.check ("hosted device: silent, with no notes, for a block it can't be played", b.left[0] == 0.0f && b.right[7] == 0.0f && b.midi.size() == 0);
        }
    }

    void modulationChecks (Checks& c)
    {
        auto near = [] (float a, float b, float tolerance = 1.0e-5f) { return std::abs (a - b) < tolerance; };

        // A control's travel, straight and skewed, there and back
        {
            const Parameter::Range straight { 0.0f, 10.0f }, skewed { 20.0f, 20000.0f, 0.0f, 0.3f }, middle { -1.0f, 1.0f, 0.0f, 0.5f, true };
            c.check ("modulation: a control's travel, straight, skewed and skewed from the middle, there and back",
                     near (toProportion (straight, 2.5f), 0.25f) && near (fromProportion (straight, 0.25f), 2.5f)
                       && near (fromProportion (skewed, toProportion (skewed, 700.0f)), 700.0f, 0.01f)
                       && near (toProportion (middle, 0.0f), 0.5f) && near (fromProportion (middle, toProportion (middle, -0.3f)), -0.3f));
        }

        // How far a modulator moves a control: straight, bent, offset, and an output below zero
        {
            const ModulationAmount straight { 0.5f }, bent { 0.5f, 0.0f, 0.25f }, offset { 0.5f, 0.1f }, down { -0.5f, 0.0f, 0.25f };
            c.check ("modulation: an output scaled to the amount, bent by the curve, moved by the offset",
                     near (straight.movement (0.5f), 0.25f) && near (straight.movement (-0.5f), -0.25f)
                       && bent.movement (0.5f) < 0.25f && near (bent.movement (1.0f), 0.5f)
                       && near (offset.movement (1.0f), 0.6f) && down.movement (0.5f) > -0.25f && near (down.movement (1.0f), -0.5f));
        }

        // A control moved along its travel and kept within it
        {
            const Parameter::Range r { 0.0f, 100.0f };
            c.check ("modulation: a control moved along its travel, kept within it",
                     near (modulatedValue (r, 40.0f, 0.25f), 65.0f) && near (modulatedValue (r, 90.0f, 0.5f), 100.0f)
                       && near (modulatedValue (r, 10.0f, -0.5f), 0.0f) && near (modulatedValue (r, 150.0f, 0.0f), 100.0f));
        }

        // An LFO in hertz, free and following the song; in bars; started again by a note
        {
            const TempoMap tempo;   // 120 BPM in 4/4
            Lfo::Settings s;
            s.rateType = Lfo::hertz;
            s.rate = 1.0f;
            s.wave = Lfo::sawUp;

            Lfo lfo;
            lfo.advance (0.0, 24000, 48000.0, tempo, s);
            const auto first = lfo.getValue();
            lfo.advance (0.5, 24000, 48000.0, tempo, s);
            const auto second = lfo.getValue();

            s.sync = Lfo::transport;
            Lfo following;
            following.advance (2.25, 512, 48000.0, tempo, s);

            Lfo::Settings bars;
            bars.sync = Lfo::transport;
            bars.rateType = Lfo::quarter;
            bars.wave = Lfo::triangle;
            Lfo inBars;
            inBars.advance (0.25, 512, 48000.0, tempo, bars);   // half a beat in: half way round
            const auto half = inBars.getValue();

            Lfo::Settings notes = s;
            notes.sync = Lfo::note;
            Lfo restarted;
            restarted.advance (0.0, 12000, 48000.0, tempo, notes);
            restarted.advance (0.25, 12000, 48000.0, tempo, notes);
            restarted.restart (0.25, notes);
            const auto atNote = restarted.getValue();
            restarted.advance (0.5, 12000, 48000.0, tempo, notes);

            c.check ("modulation: an LFO in hertz moves on by each block's length",
                     near (first, 0.0f) && near (second, 0.5f));
            c.check ("modulation: an LFO following the song is where the song is", near (following.getValue(), 0.25f));
            c.check ("modulation: an LFO in lengths of the bar, following the song", near (half, 1.0f) && near (inBars.getPhase(), 0.5f));
            c.check ("modulation: a note starts an LFO again", near (atNote, 0.0f) && near (restarted.getValue(), 0.25f));
        }

        // Depth, offset and both ways from the middle
        {
            const TempoMap tempo;
            Lfo::Settings s;
            s.rateType = Lfo::hertz;
            s.wave = Lfo::square;
            s.depth = 0.5f;
            s.offset = 0.25f;
            s.bipolar = true;
            Lfo lfo;
            lfo.advance (0.0, 512, 48000.0, tempo, s);
            c.check ("modulation: an LFO's depth and offset, both ways from the middle", near (lfo.getValue(), (0.5f + 0.25f) * 2.0f - 1.0f));
        }

        // The random waves are the same every time
        {
            const TempoMap tempo;
            Lfo::Settings s;
            s.rateType = Lfo::hertz;
            s.rate = 10.0f;
            s.wave = Lfo::random;
            Lfo a, b;
            bool same = true, changes = false;
            float last = -1.0f;

            for (int i = 0; i < 100; ++i)
            {
                a.advance (i * 0.01, 480, 48000.0, tempo, s);
                b.advance (i * 0.01, 480, 48000.0, tempo, s);
                same = same && a.getValue() == b.getValue();
                changes = changes || (last >= 0.0f && a.getValue() != last);
                last = a.getValue();
            }

            c.check ("modulation: a random LFO plays the same each time", same && changes);
        }

        // What a modulator gave out a moment ago, for a late device: straight from one block's
        // value to the next, and what's before it as it was
        {
            ModulatorOutput out;
            out.history.prepare (1000.0);
            out.history.add (10, 1.0f);
            out.history.add (10, 3.0f);
            out.value = 3.0f;
            out.time = 0.02;
            c.check ("modulation: a modulator's output a moment ago, straight between blocks",
                     near (out.valueFor (0.02), 3.0f) && near (out.valueFor (0.015), 2.0f)
                       && near (out.valueFor (0.005), 0.5f) && near (out.valueFor (0.03), 3.0f));
        }

        // An envelope follower rises with a sound, holds, and falls away after it
        {
            EnvelopeFollower f;
            f.prepare (48000.0, 256);
            EnvelopeFollower::Settings s;
            s.attackMs = 1.0f;
            s.releaseMs = 10.0f;
            std::vector<float> loud (4800, 0.5f), quiet (4800, 0.0f);
            const float* loudChannels[] = { loud.data(), loud.data() };
            const float* quietChannels[] = { quiet.data() };
            f.process (loudChannels, 2, 4800, s);
            const auto risen = f.getValue();
            f.process (quietChannels, 1, 4800, s);
            const auto fallen = f.getValue();

            s.lowPass = true;
            s.lowPassHz = 100.0f;
            EnvelopeFollower filtered;
            filtered.prepare (48000.0, 256);
            std::vector<float> high (4800);

            for (size_t i = 0; i < high.size(); ++i)
                high[i] = (i % 2 == 0) ? 0.5f : -0.5f;

            const float* highChannels[] = { high.data() };
            filtered.process (highChannels, 1, 4800, s);

            c.check ("modulation: an envelope follower rises to a sound and falls after it",
                     near (risen, 0.5f, 1.0e-3f) && fallen < 0.01f);
            c.check ("modulation: an envelope follower's filter keeps out what it shouldn't hear",
                     filtered.getValue() < 0.45f);
        }
    }
}

int run (std::ostream& log)
{
    Checks c { log };
    nodeChecks (c);
    opChecks (c);
    xmlChecks (c);
    valueChecks (c);
    tempoChecks (c);
    processorChecks (c);
    volumeAndPanChecks (c);
    recorderChecks (c);
    midiRecorderChecks (c);
    takeLayoutChecks (c);
    launcherChecks (c);
    sessionChecks (c);
    beatAudioChecks (c);
    foldDownChecks (c);
    automationChecks (c);
    modulationChecks (c);
    hostedDeviceChecks (c);
    hostedSavedFormChecks (c);
    windowPlacementChecks (c);
    pluginListChecks (c);
    noteTransposeChecks (c);
    liveCallbackChecks (c);
    transportWrapChecks (c);
    liveTimingChecks (c);
    transportPlanChecks (c);
    songUpgradeChecks (c);
    levelMeterChecks (c);
    songTransportChecks (c);
    windingChecks (c);
    liveInputsChecks (c);
    inputRoutingChecks (c);
    preparedOnceChecks (c);
    automationTakeChecks (c);
    countInChecks (c);
    transientChecks (c);
    summaryChecks (c);
    stretchKeyChecks (c);
    historyChecks (c);
    collaborationChecks (c);
    songChecks (c);
    songEditChecks (c);
    trackMoveChecks (c);
    sendChecks (c);
    newTrackChecks (c);
    duplicateAndDeleteChecks (c);
    nameAndColourChecks (c);
    clipPlaceChecks (c);
    clipMakingChecks (c);
    clipSplitChecks (c);
    clipLevelChecks (c);
    takeChecks (c);
    settingAndNoteChecks (c);
    deviceListChecks (c);
    tempoEditChecks (c);
    automationPointChecks (c);
    routingEditChecks (c);
    midiControlChecks (c);
    mackieChecks (c);
    mackieDeskChecks (c);
    liveMidiInputChecks (c);
    midiIntakeChecks (c);
    recordedMidiChecks (c);
    renderPlanChecks (c);
    midiFileChecks (c);
    ditherChecks (c);
    {
        const auto folder = std::filesystem::temp_directory_path() / "elsewhere-core-writers";
        std::filesystem::create_directories (folder);
        audioWriterChecks (c, folder.string());
        audioFileChecks (c, folder.string());
        std::filesystem::remove_all (folder);
    }
    loudnessChecks (c);
    stretchPlanChecks (c);
    markerChecks (c);
    trackOutputChecks (c);
    clipBeatsChecks (c);
    noteEditChecks (c);
    laneChecks (c);
    midiSendingChecks (c);
    return c.failures + GraphTests::run (log) + SongTests::run (log);
}

} // namespace elsewhere::engine::CoreTests
