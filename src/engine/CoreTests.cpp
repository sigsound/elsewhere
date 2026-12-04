// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "CoreTests.h"
#include "Processor.h"
#include "TempoMap.h"
#include "Tree.h"
#include "TreeXml.h"
#include "Values.h"
#include "VolumeAndPan.h"

#include <cmath>

#include <random>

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
    return c.failures + GraphTests::run (log) + SongTests::run (log);
}

} // namespace elsewhere::engine::CoreTests
