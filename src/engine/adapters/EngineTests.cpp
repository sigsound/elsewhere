// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EngineTests.h"
#include "ValueTreeMirror.h"
#include "../CoreTests.h"
#include "../HostedPluginState.h"
#include "../Processor.h"
#include "../TempoMap.h"
#include "../Transport.h"
#include "../TreeXml.h"
#include "SongFile.h"
#include "EditSelection.h"
#include "../Values.h"

#include "../../HostedFormat.h"
#include "../../Markers.h"
#include "../../MidiCapture.h"
#include "../../Mixing.h"
#include "../../TrackList.h"
#include "../../MixerView.h"
#include "../../ArrangementView.h"
#include "../../DetailView.h"
#include "../../AutomationLane.h"
#include "../../Takes.h"
#include "../../Comments.h"
#include "../../ClipList.h"
#include "../../TransportBar.h"
#include "../../PluginMenu.h"
#include "../../Project.h"
#include "../../devices/DeviceBase.h"
#include "../../devices/EqDevice.h"
#include "../../io/PretendAudio.h"
#include "../../io/adapters/DeviceLayer.h"
#include "../../devices/CompressorDevice.h"
#include "OwnEngine.h"
#include "../../Modulators.h"
#include "../../OldEffects.h"
#include "VolumeAndPanPlugin.h"
#include "SongFromEdit.h"
#include "HostedPlugin.h"
#include "StretchedClips.h"
#include "LivePlayback.h"
#include "AudioDevices.h"
#include "RenderPlanning.h"
#include "FileWriting.h"
#include "FileInfo.h"
#include "../BeatClock.h"
#include "LiveMidiInputNode.h"
#include "InputSettings.h"
#include "../WavFile.h"
#include "MidiIntakeHost.h"
#include "RecordedMidiPlacement.h"
#include "MidiSendingHost.h"
#include <tracktion_engine/playback/graph/tracktion_MidiInputDeviceNode.h>
#include "Recording.h"
#include "Launching.h"
#include "FileReader.h"
#include "TransientsOf.h"
#include "Waveform.h"
#include "RenderQueue.h"
#include "EditHistory.h"
#include "EditSongWriter.h"
#include "SongTempo.h"
#include "SongState.h"
#include "EditItemIds.h"
#include "MidiLearn.h"
#include "MackieSurface.h"
#include "../../io/adapters/DeviceLayer.h"
#include "../../PluginWindow.h"
#include "../../KnownPlugins.h"
#include "../Collaboration.h"
#include "../Song.h"
#include "../Launcher.h"
#include "../Render.h"

#include <array>
#include <random>
#include <set>
#include <sstream>

namespace elsewhere::EngineTests
{
namespace
{
    /** The same sample: the same value (0 and -0 alike, as they are in any file and to the
        ear; which a sum gives depends on whether it was summed into silence or copied), or
        both not numbers. */
    bool sameSample (float a, float b) noexcept
    {
        return a == b || (std::isnan (a) && std::isnan (b));
    }
}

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
    /** Compares the engine's tempo map with Tracktion's at many points, exactly. */
    struct TempoComparison
    {
        int points = 0, differences = 0;
        juce::String first;

        void compare (const engine::TempoMap& ours, const te::tempo::Sequence& theirs, std::mt19937& rng)
        {
            std::uniform_real_distribution<double> u (0.0, 1.0);
            const auto& last = ours.sections().back();
            const auto endSeconds = last.startSeconds + 30.0, endBeats = last.startBeat + 60.0;

            auto differ = [this] (const juce::String& what, double a, double b)
            {
                ++points;

                if (a == b || (std::isnan (a) && std::isnan (b)))
                    return;

                if (differences++ == 0)
                    first = what + ": " + juce::String (a, 17) + " here, " + juce::String (b, 17) + " in Tracktion";
            };

            std::vector<double> seconds, beats;

            for (auto& s : ours.sections())
            {
                seconds.insert (seconds.end(), { s.startSeconds, std::nextafter (s.startSeconds, -1.0e9), s.secondsOfFirstBar });
                beats.insert (beats.end(), { s.startBeat, std::nextafter (s.startBeat, -1.0e9), s.startBeat + s.beatsUntilFirstBar });
            }

            for (int i = 0; i < 300; ++i)
            {
                seconds.push_back (u (rng) * (endSeconds + 10.0) - 10.0);
                beats.push_back (u (rng) * (endBeats + 8.0) - 8.0);
            }

            for (auto t : seconds)
            {
                const auto pos = te::TimePosition::fromSeconds (t);
                const auto at = " at " + juce::String (t, 6) + " s";
                differ ("beats" + at, ours.toBeats (t), theirs.toBeats (pos).inBeats());
                differ ("BPM" + at, ours.bpmAt (t), theirs.getBpmAt (pos));
                differ ("beats per second" + at, ours.beatsPerSecondAt (t), theirs.getBeatsPerSecondAt (pos).v);

                const auto sig = ours.timeSignatureAt (t);
                const auto theirSig = theirs.getTimeSignatureAt (pos);
                differ ("time signature" + at, sig.numerator * 1000 + sig.denominator, theirSig.numerator * 1000 + theirSig.denominator);

                const auto bb = ours.toBarsAndBeats (t);
                const auto theirBb = theirs.toBarsAndBeats (pos);
                differ ("bar" + at, bb.bars, theirBb.bars);
                differ ("beat in the bar" + at, bb.beats, theirBb.beats.inBeats());
                differ ("beats in the bar" + at, bb.numerator, theirBb.numerator);

                // And back: the place in bars and beats, and a little either side of it
                for (auto nudge : { 0.0, 0.25, -0.5 })
                {
                    engine::BarsAndBeats b { bb.bars, std::max (0.0, bb.beats + nudge), bb.numerator };
                    differ ("seconds of bar " + juce::String (b.bars) + " beat " + juce::String (b.beats, 6),
                            ours.toSeconds (b), theirs.toTime (te::tempo::BarsAndBeats { b.bars, te::BeatDuration::fromBeats (b.beats), b.numerator }).inSeconds());
                }
            }

            for (auto b : beats)
                differ ("seconds at beat " + juce::String (b, 6), ours.toSeconds (b), theirs.toTime (te::BeatPosition::fromBeats (b)).inSeconds());
        }
    };

    te::tempo::Sequence tracktionSequence (const engine::TempoMap& m, std::vector<double> keyBeats)
    {
        std::vector<te::tempo::TempoChange> tempos;
        std::vector<te::tempo::TimeSigChange> sigs;
        std::vector<te::tempo::KeyChange> keys { { te::BeatPosition(), {} } };

        for (auto& t : m.tempos())
            tempos.push_back ({ te::BeatPosition::fromBeats (t.beat), t.bpm, t.curve });

        for (auto& t : m.timeSigs())
            sigs.push_back ({ te::BeatPosition::fromBeats (t.beat), t.numerator, t.denominator, t.triplets });

        std::sort (keyBeats.begin(), keyBeats.end());

        for (auto b : keyBeats)
            if (b > 0.0)
                keys.push_back ({ te::BeatPosition::fromBeats (b), {} });

        return te::tempo::Sequence (std::move (tempos), std::move (sigs), std::move (keys), te::tempo::LengthOfOneBeat::dependsOnTimeSignature);
    }

    /** Random tempo maps, with every kind of curve, jumps, changes on the same beat, between
        beats and out of order, and odd time signatures, against Tracktion's own sequence. */
    void tempoAgainstTracktion (Checks& c)
    {
        std::mt19937 rng (5150);
        std::uniform_real_distribution<double> u (0.0, 1.0);
        TempoComparison cmp;
        const int rounds = 400;

        auto curve = [&]
        {
            static const float curves[] = { 0.0f, 0.3f, -0.3f, 0.5f, -0.5f, 0.75f, -0.75f, 1.0f, -1.0f };
            return u (rng) < 0.7 ? curves[(size_t) (u (rng) * std::size (curves))] : (float) (u (rng) * 2.0 - 1.0);
        };

        auto beat = [&] (double after)
        {
            const auto r = u (rng);
            return r < 0.1 ? after : r < 0.2 ? after - 2.0 : after + (r < 0.7 ? std::floor (u (rng) * 16.0) + 1.0 : u (rng) * 12.0);
        };

        for (int round = 0; round < rounds; ++round)
        {
            std::vector<engine::TempoChange> tempos { { 0.0, 20.0 + u (rng) * 280.0, curve() } };
            std::vector<engine::TimeSigChange> sigs { { 0.0, 1 + (int) (u (rng) * 12), 1 << (1 + (int) (u (rng) * 4)), u (rng) < 0.1 } };
            std::vector<double> keys;

            for (int i = (int) (u (rng) * 8); --i >= 0;)
                tempos.push_back ({ beat (tempos.back().beat), 20.0 + u (rng) * 280.0, curve() });

            for (int i = (int) (u (rng) * 4); --i >= 0;)
                sigs.push_back ({ beat (sigs.back().beat), 1 + (int) (u (rng) * 12), 1 << (1 + (int) (u (rng) * 4)), u (rng) < 0.1 });

            for (int i = (int) (u (rng) * 3); --i >= 0;)
                keys.push_back (std::floor (u (rng) * 40.0));

            engine::TempoMap ours (tempos, sigs, keys);
            cmp.compare (ours, tracktionSequence (ours, keys), rng);
        }

        c.check ("tempo: " + juce::String (rounds) + " random tempo maps give exactly Tracktion's beats, seconds, bars, tempos and time signatures",
                 cmp.differences == 0, juce::String (cmp.differences) + " of " + juce::String (cmp.points) + " differ" + (cmp.first.isNotEmpty() ? "; first: " + cmp.first : juce::String()));
    }

    /** Launch handles: the engine's against Tracktion's, given the same launches and stops
        and the same blocks, and launch quantisation against Tracktion's on random tempo maps. */
    void launchAgainstTracktion (Checks& c)
    {
        std::mt19937 rng (1977);
        std::uniform_real_distribution<double> u (0.0, 1.0);
        int rounds = 0, blocks = 0, differing = 0, launches = 0, stops = 0, splits = 0, viaHostDiffering = 0;
        juce::String first, firstViaHost;

        auto beatsOf = [] (const std::optional<te::BeatRange>& r)
        {
            return r ? juce::String (r->getStart().inBeats(), 12) + "-" + juce::String (r->getEnd().inBeats(), 12) : juce::String ("none");
        };

        auto describe = [&] (const te::LaunchHandle::SplitStatus& s, const te::LaunchHandle& h)
        {
            auto opt = [] (const std::optional<te::BeatPosition>& b) { return b ? juce::String (b->inBeats(), 12) : juce::String ("none"); };
            const auto mono = h.getPlayedMonotonicRange();
            const auto queued = h.getQueuedStatus();
            const auto queuedAt = h.getQueuedEventPosition();

            return juce::String (s.playing1 ? "P" : "s") + (s.playing2 ? "P" : "s") + (s.isSplit ? " split " : " ")
                     + beatsOf (s.range1) + " " + beatsOf (s.range2) + " from " + opt (s.playStartTime1) + "/" + opt (s.playStartTime2)
                     + "; " + (h.getPlayingStatus() == te::LaunchHandle::PlayState::playing ? "playing" : "stopped")
                     + " queued " + (queued ? (*queued == te::LaunchHandle::QueueState::playQueued ? "play" : "stop") : "none")
                     + " at " + (queuedAt ? juce::String (queuedAt->v.inBeats(), 12) : juce::String ("-"))
                     + " played " + beatsOf (h.getPlayedRange()) + " mono " + beatsOf (mono ? std::optional (mono->v) : std::nullopt)
                     + " last " + beatsOf (h.getLastPlayedRange());
        };

        const bool wasOwn = engine::isOwn();

        for (; rounds < 300; ++rounds)
        {
            // Tracktion's own handle, and one the engine keeps (made through Tracktion's)
            engine::setOwn (false);
            te::LaunchHandle tracktion;
            engine::setOwn (true);
            te::LaunchHandle ours;
            engine::setOwn (false);

            double song = std::floor (u (rng) * 8.0), mono = 0.0;
            const auto loopStart = std::floor (u (rng) * 4.0);
            const auto loopEnd = loopStart + 1.0 + std::floor (u (rng) * 8.0);
            const bool looping = u (rng) < 0.5;

            for (int b = 0; b < 400; ++b, ++blocks)
            {
                // Between blocks: launches and stops, now or at a beat, or a loop or a nudge
                const auto r = u (rng);
                auto at = [&]() -> std::optional<te::MonotonicBeat>
                {
                    if (u (rng) < 0.2)
                        return std::nullopt;

                    return te::MonotonicBeat { te::BeatPosition::fromBeats (u (rng) < 0.3 ? mono - u (rng) : mono + u (rng) * 4.0) };
                };

                if (r < 0.06)
                {
                    const auto when = at();
                    tracktion.play (when);
                    ours.play (when);
                    ++launches;
                }
                else if (r < 0.10)
                {
                    const auto when = at();
                    tracktion.stop (when);
                    ours.stop (when);
                    ++stops;
                }
                else if (r < 0.11)
                {
                    const auto every = u (rng) < 0.5 ? std::optional (te::BeatDuration::fromBeats (0.5 + std::floor (u (rng) * 8.0) / 2.0)) : std::nullopt;
                    tracktion.setLooping (every);
                    ours.setLooping (every);
                }
                else if (r < 0.12)
                {
                    const auto by = te::BeatDuration::fromBeats ((u (rng) - 0.5) * 0.5);
                    tracktion.nudge (by);
                    ours.nudge (by);
                }
                else if (r < 0.13)
                {
                    song = std::floor (u (rng) * 12.0) + u (rng);     // the play head moved
                }

                // The block: sometimes not moving, never across the loop's end
                auto length = u (rng) < 0.05 ? 0.0 : 0.01 + u (rng) * 0.4;

                if (looping && song < loopEnd && song + length > loopEnd)
                    length = loopEnd - song;

                te::SyncRange range;
                range.start.beat = te::BeatPosition::fromBeats (song);
                range.end.beat = te::BeatPosition::fromBeats (song + length);
                range.start.monotonicBeat = { te::BeatPosition::fromBeats (mono) };
                range.end.monotonicBeat = { te::BeatPosition::fromBeats (mono + length) };

                const auto expected = tracktion.advance (range);
                const auto got = ours.advance (range);
                const auto e = describe (expected, tracktion), g = describe (got, ours);

                if (expected.isSplit)
                    ++splits;

                if (e != g)
                {
                    ++differing;

                    if (first.isEmpty())
                        first = "round " + juce::String (rounds) + " block " + juce::String (b) + ": Tracktion " + e + " against " + g;
                }

                song += length;
                mono += length;

                if (looping && song >= loopEnd && song - length < loopEnd)
                    song = loopStart;
            }
        }

        // The core on its own, given the same, comes out the same as through Tracktion's handle
        {
            engine::Launcher::LaunchHandle core;
            engine::setOwn (true);
            te::LaunchHandle viaHost;
            engine::setOwn (false);
            double mono = 0.0;

            for (int b = 0; b < 2000; ++b)
            {
                if (u (rng) < 0.05)
                {
                    const auto when = mono + u (rng) * 3.0;
                    core.play (when);
                    viaHost.play (te::MonotonicBeat { te::BeatPosition::fromBeats (when) });
                }
                else if (u (rng) < 0.04)
                {
                    core.stop (std::nullopt);
                    viaHost.stop (std::nullopt);
                }

                te::SyncRange range;
                range.start.beat = te::BeatPosition::fromBeats (mono);
                range.end.beat = te::BeatPosition::fromBeats (mono + 0.1);
                range.start.monotonicBeat = { range.start.beat };
                range.end.monotonicBeat = { range.end.beat };

                const auto a = describe (engine::Launching::fromEngine (core.advance (engine::Launching::toEngine (range))), viaHost);
                const auto bb = describe (viaHost.advance (range), viaHost);

                if (a.upToFirstOccurrenceOf (";", false, false) != bb.upToFirstOccurrenceOf (";", false, false))
                {
                    ++viaHostDiffering;

                    if (firstViaHost.isEmpty())
                        firstViaHost = a + " against " + bb;
                }

                mono += 0.1;
            }
        }

        engine::setOwn (wasOwn);

        c.check ("launching: the engine's launch handles do what Tracktion's do, " + juce::String (blocks) + " blocks, "
                   + juce::String (launches) + " launches, " + juce::String (stops) + " stops, " + juce::String (splits) + " blocks split",
                 differing == 0 && splits > 100, juce::String (differing) + " blocks differ" + (first.isNotEmpty() ? "; first: " + first : juce::String()));
        c.check ("launching: Tracktion's handles hand over to the engine's when it's on", viaHostDiffering == 0, firstViaHost);

        // Launch quantisation, on random tempo maps
        int points = 0, quantDiffering = 0;
        juce::String firstQuant;

        for (int round = 0; round < 200; ++round)
        {
            std::vector<engine::TempoChange> tempos { { 0.0, 40.0 + u (rng) * 200.0, 0.0f } };
            std::vector<engine::TimeSigChange> sigs { { 0.0, 1 + (int) (u (rng) * 12), 1 << (1 + (int) (u (rng) * 3)), false } };

            for (int i = (int) (u (rng) * 4); --i >= 0;)
                tempos.push_back ({ tempos.back().beat + 1.0 + std::floor (u (rng) * 16.0), 40.0 + u (rng) * 200.0, u (rng) < 0.5 ? 0.0f : 0.5f });

            for (int i = (int) (u (rng) * 3); --i >= 0;)
                sigs.push_back ({ sigs.back().beat + 4.0 + std::floor (u (rng) * 16.0), 1 + (int) (u (rng) * 12), 1 << (1 + (int) (u (rng) * 3)), false });

            engine::TempoMap ours (tempos, sigs, {});
            const auto theirs = tracktionSequence (ours, {});

            for (int q = 0; q <= (int) te::LaunchQType::sixtyFourthD; ++q)
            {
                const auto type = (te::LaunchQType) q;

                for (int i = 0; i < 20; ++i, ++points)
                {
                    const auto at = u (rng) < 0.2 ? std::floor (u (rng) * 64.0) : u (rng) * 64.0;
                    const auto expected = te::getNext (type, theirs, te::BeatPosition::fromBeats (at)).inBeats();
                    const auto got = engine::Launcher::nextLaunchBeat (te::toBarFraction (type), ours, at);

                    if (std::abs (expected - got) > 1.0e-9)
                    {
                        ++quantDiffering;

                        if (firstQuant.isEmpty())
                            firstQuant = te::getName (type) + " from " + juce::String (at, 9) + ": " + juce::String (expected, 9) + " against " + juce::String (got, 9);
                    }
                }
            }
        }

        c.check ("launching: the next launch point is Tracktion's, every quantisation, " + juce::String (points) + " places on random tempo maps",
                 quantDiffering == 0, juce::String (quantDiffering) + " differ" + (firstQuant.isNotEmpty() ? "; first: " + firstQuant : juce::String()));
    }

    /** Each project's tempo map, read from its file, against the one Tracktion makes of it. */
    void projectTempos (Checks& c, te::Engine& engine, const juce::Array<juce::File>& files, const juce::File& scratch)
    {
        auto edit = te::createEmptyEdit (engine, scratch.getChildFile ("tempo.tracktionedit"));
        std::mt19937 rng (1);
        TempoComparison cmp;
        int songs = 0, mismatched = 0;

        for (auto& f : files)
        {
            auto tree = juce::ValueTree::fromXml (fileText (f));

            if (! tree.hasType (te::IDs::EDIT))
                continue;

            auto tempoState = tree.getChildWithName (te::IDs::TEMPOSEQUENCE).createCopy();
            auto pitchState = tree.getChildWithName (te::IDs::PITCHSEQUENCE).createCopy();

            edit->pitchSequence.initialise (*edit, pitchState.isValid() ? pitchState : juce::ValueTree (te::IDs::PITCHSEQUENCE));
            edit->tempoSequence.setState (tempoState.isValid() ? tempoState : juce::ValueTree (te::IDs::TEMPOSEQUENCE), false);

            const auto before = cmp.differences;
            cmp.compare (engine::TempoMap::fromSong (*engine::toNode (tree)), edit->tempoSequence.getInternalSequence(), rng);
            ++songs;

            if (cmp.differences != before)
            {
                ++mismatched;
                c.note ("tempo differs: " + f.getFullPathName());
            }
        }

        c.check ("tempo: each project's tempo map is exactly the one Tracktion makes", mismatched == 0,
                 juce::String (songs - mismatched) + " of " + juce::String (songs) + " songs, " + juce::String (cmp.points) + " points"
                   + (cmp.first.isNotEmpty() ? "; first: " + cmp.first : juce::String()));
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

    /** A test recording: a few tones that move, and a little noise, different in each channel. */
    juce::File writeTone (const juce::File& f, double rate, int channels, int bits, double seconds, unsigned seed,
                          const juce::AudioChannelSet& layout = {})
    {
        f.getParentDirectory().createDirectory();
        f.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> out (f.createOutputStream().release());
        std::mt19937 rng (seed);
        std::uniform_real_distribution<float> u (-1.0f, 1.0f);
        juce::AudioBuffer<float> b (channels, (int) (rate * seconds));

        for (int c = 0; c < channels; ++c)
        {
            double phase = 0.0;

            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const auto hz = 110.0 * (c + 1) + 300.0 * std::sin ((double) i / rate * 1.3 + c);
                phase += 2.0 * juce::MathConstants<double>::pi * hz / rate;
                b.setSample (c, i, 0.3f * (float) std::sin (phase) + 0.05f * u (rng));
            }
        }

        if (out != nullptr)
            if (auto w = wav.createWriterFor (out, layout.size() == channels ? juce::AudioFormatWriterOptions{}.withSampleRate (rate).withChannelLayout (layout).withBitsPerSample (bits)
                                                                             : juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (channels).withBitsPerSample (bits)))
                w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());

        return f;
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
        step ("a marker", [&]
        {
            engine::EditSelection selection (edit);
            engine::OpenSong song (edit, selection);
            Markers::add (song, te::TimePosition::fromSeconds (3.0), "Chorus");
        }, false);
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

        edit.tempoSequence.updateTempoData();
        TempoComparison cmp;
        std::mt19937 rng (3);
        cmp.compare (engine::TempoMap::fromSong (mirror.tree().root()), edit.tempoSequence.getInternalSequence(), rng);
        c.check ("tempo: the mirror's tempo map is exactly the live edit's", cmp.differences == 0 && edit.tempoSequence.getNumTempos() == 2,
                 juce::String (cmp.differences) + " of " + juce::String (cmp.points) + " differ" + (cmp.first.isNotEmpty() ? "; first: " + cmp.first : juce::String()));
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

    //==============================================================================
    /** The engine's MIDI sorted into time order, against Tracktion's sort of the same messages:
        lots at the same time, note-ons, note-offs, note-ons with no velocity and the rest. */
    /** The engine's transport and Tracktion's play head, told the same things at random
        between blocks of random sizes, keep the same time. */
    void transportAgainstTracktion (Checks& c)
    {
        juce::Random random (9001);
        tracktion::graph::PlayHead theirs;
        engine::Transport ours;
        int64_t reference = 0;
        juce::String firstDifference;
        int splits = 0, loopsRound = 0, rollIns = 0, drags = 0;

        auto range = [&] (int64_t from, int64_t maxLength)
        {
            const auto start = from + random.nextInt64() % 200000;
            return juce::Range<int64_t> (start, start + 1 + std::abs (random.nextInt64() % maxLength));
        };

        auto to = [] (juce::Range<int64_t> r) { return engine::SampleRange { r.getStart(), r.getEnd() }; };

        for (int step = 0; step < 50000 && firstDifference.isEmpty(); ++step)
        {
            // Now and then, tell both the same thing
            if (random.nextInt (20) == 0)
            {
                const auto r = range (0, 100000);
                const auto p = random.nextInt64() % 300000;

                switch (random.nextInt (11))
                {
                    case 0:  theirs.setPosition (p);                ours.setPosition (p); break;
                    case 1:  { const bool l = random.nextBool(); theirs.play (r, l); ours.play (to (r), l); break; }
                    case 2:  theirs.play();                         ours.play(); break;
                    case 3:  theirs.playSyncedToRange (r);          ours.playSyncedToRange (to (r)); break;
                    case 4:  theirs.stop();                         ours.stop(); break;
                    case 5:  theirs.overridePosition (p);           ours.overridePosition (p); break;
                    case 6:  { const bool l = random.nextBool(), u = random.nextBool(); theirs.setLoopRange (l, r, u); ours.setLoopRange (l, to (r), u); break; }
                    case 7:  theirs.setRollInToLoop (p);            ours.setRollInToLoop (p); ++rollIns; break;
                    case 8:  { const bool d = random.nextInt (4) == 0; theirs.setUserIsDragging (d); ours.setUserIsDragging (d); drags += d ? 1 : 0; break; }
                    case 9:  { const auto n = 1 + random.nextInt (8000); theirs.setScrubbingBlockLength (n); ours.setScrubbingBlockLength (n); break; }
                    default: break;
                }
            }

            const juce::Range<int64_t> block (reference, reference + 1 + random.nextInt (1024));
            reference = block.getEnd();
            theirs.setReferenceSampleRange (block);
            ours.setReferenceSampleRange (to (block));

            const auto split = tracktion::graph::referenceSampleRangeToSplitTimelineRange (theirs, block);
            const auto mine = ours.referenceSampleRangeToSplitTimelineRange (to (block));
            const auto unlooped = theirs.referenceSampleRangeToSourceRangeUnlooped (block);
            splits += split.isSplit ? 1 : 0;
            loopsRound += theirs.isLooping() && theirs.isPlaying() ? 1 : 0;

            auto same = theirs.getPosition() == ours.getPosition()
                     && theirs.getUnloopedPosition() == ours.getUnloopedPosition()
                     && theirs.isPlaying() == ours.isPlaying()
                     && theirs.isLooping() == ours.isLooping()
                     && theirs.isRollingIntoLoop() == ours.isRollingIntoLoop()
                     && theirs.isUserDragging() == ours.isUserDragging()
                     && to (theirs.getLoopRange()) == ours.getLoopRange()
                     && theirs.getPlayoutSyncPosition() == ours.getPlayoutSyncPosition()
                     && to (unlooped) == ours.referenceSampleRangeToSourceRangeUnlooped (to (block))
                     && split.isSplit == mine.isSplit
                     && to (split.timelineRange1) == mine.first
                     && (! split.isSplit || to (split.timelineRange2) == mine.second);

            if (! same)
                firstDifference = "step " + juce::String (step) + ": at " + juce::String (theirs.getPosition())
                                    + " against " + juce::String (ours.getPosition());
        }

        c.check ("transport: keeps the same time as Tracktion's play head, through 50000 blocks told the same things at random",
                 firstDifference.isEmpty(), firstDifference);
        c.check ("transport: and that covered blocks going round loops, rolling into them and dragging",
                 splits > 100 && loopsRound > 1000 && rollIns > 10 && drags > 10,
                 juce::String (splits) + " split, " + juce::String (loopsRound) + " looping, "
                   + juce::String (rollIns) + " roll-ins, " + juce::String (drags) + " drags");
    }

    void midiSortAgainstTracktion (Checks& c)
    {
        std::mt19937 rng (12);
        std::uniform_int_distribution<int> pick (0, 7), note (0, 127), slot (0, 5);
        int differ = 0;
        const int rounds = 500;

        for (int round = 0; round < rounds; ++round)
        {
            engine::MidiBuffer ours;
            te::MidiMessageArray theirs;

            for (int i = 0, n = 1 + pick (rng) * 4; i < n; ++i)
            {
                juce::MidiMessage m;

                switch (pick (rng))
                {
                    case 0: case 1:  m = juce::MidiMessage::noteOn (1 + slot (rng), note (rng), (juce::uint8) (1 + note (rng) % 127)); break;
                    case 2: case 3:  m = juce::MidiMessage::noteOff (1 + slot (rng), note (rng)); break;
                    case 4:          m = juce::MidiMessage::noteOn (1, note (rng), (juce::uint8) 0); break;
                    case 5:          m = juce::MidiMessage::controllerEvent (1, note (rng), note (rng)); break;
                    case 6:          m = juce::MidiMessage::pitchWheel (1, note (rng) * 100); break;
                    default:         m = juce::MidiMessage::allNotesOff (1); break;
                }

                const auto time = slot (rng) / 1000.0;
                const auto source = (uint32_t) pick (rng);
                ours.add (m.getRawData(), (size_t) m.getRawDataSize(), time, source);
                theirs.addMidiMessage (m, time, source);
            }

            ours.sortByTime();
            theirs.sortByTimestamp();

            bool same = (int) ours.size() == theirs.size();

            for (int i = 0; same && i < theirs.size(); ++i)
            {
                auto& t = theirs[i];
                auto o = ours[(size_t) i];
                same = o.time == t.getTimeStamp() && o.source == t.mpeSourceID && (int) o.size == t.getRawDataSize()
                         && std::memcmp (o.data, t.getRawData(), o.size) == 0;
            }

            if (! same)
                ++differ;
        }

        c.check ("midi: " + juce::String (rounds) + " random blocks sort into the same order as Tracktion sorts them",
                 differ == 0, juce::String (differ) + " differ");
    }

    //==============================================================================
    /** A running hash of exactly what a device puts out, bit for bit. */
    struct Fingerprint
    {
        uint64_t h = 1469598103934665603ull;

        void add (const void* data, size_t size)
        {
            for (auto* b = static_cast<const uint8_t*> (data); size-- > 0; ++b)
                h = (h ^ *b) * 1099511628211ull;
        }

        template <typename T> void add (T v)    { add (&v, sizeof (v)); }
        juce::String text() const               { return juce::String::toHexString ((juce::int64) h).paddedLeft ('0', 16); }
    };

    /** Plays every one of Elsewhere's devices through the same set program and fingerprints what
        comes out: audio and MIDI, in blocks of several sizes and at an offset into the buffer,
        with notes, chords, bends, the mod wheel, sustain, an all-notes-off, playing and stopped,
        rendering and live, its parameters changed as it goes, a mono buffer, and setting it up
        again part way through. Written to devices.txt; given a file of the same from another
        build, every device has to match it exactly. */
    /** Each device's kind (engine/DeviceProcessor.h) against the list the add-device menu and
        projects make it from: the same type, an instrument or MIDI effect where the list says,
        the Compressor alone taking a key, and Tracktion told the same. */
    /** Each device's own controls, and Tracktion's parameters made to match them: the same id,
        name, default, range and text for a value, its value kept in the device's state under its
        id, and the control following a change made through Tracktion's. */
    void deviceControls (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        juce::StringArray wrong;
        int checked = 0;

        for (auto& entry : DeviceRegistry::getAll())
        {
            auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("controls.tracktionedit"));
            edit->ensureNumberOfAudioTracks (1);
            auto plugin = DeviceRegistry::create (*edit, entry.type);
            te::getAudioTracks (*edit)[0]->pluginList.insertPlugin (plugin, 0, nullptr);
            auto* d = deviceOf<ElsewhereDevice> (plugin.get());

            if (d == nullptr)
            {
                wrong.add (entry.type + " not made");
                continue;
            }

            if (d->parameters().size() != d->getNumControls())
                wrong.add (entry.type + " listed");

            for (size_t i = 0; i < d->getNumControls(); ++i)
            {
                auto& own = d->getEngineControl (i);
                auto& tp = d->getTracktionControl (i);
                const auto id = juce::String::fromUTF8 (own.getId().c_str());
                const auto& r = own.getRange();
                const auto tr = tp.getValueRange();
                const auto mid = r.start + (r.end - r.start) * 0.37f;
                const auto& name = id;

                if (d->parameters()[i] != &own)                                     wrong.add (entry.type + " " + name + " order");
                if (tp.paramID != id)                                               wrong.add (entry.type + " " + name + " id");
                if (tp.getParameterName() != juce::String::fromUTF8 (own.getName().c_str())) wrong.add (entry.type + " " + name + " name");
                if (tp.getDefaultValue().value_or (-12345.0f) != own.getDefault())  wrong.add (entry.type + " " + name + " default");
                if (tr.getStart() != r.start || tr.getEnd() != r.end)               wrong.add (entry.type + " " + name + " range");
                if (tp.valueToString (mid) != juce::String::fromUTF8 (own.toText (mid).c_str())) wrong.add (entry.type + " " + name + " text");

                const float v = tp.valueRange.snapToLegalValue (mid);
                engine::edits::setParameter (tp, v);
                if (std::abs (own.get() - tp.getCurrentValue()) > 1.0e-6f)        wrong.add (entry.type + " " + name + " follows");
                if (std::abs ((float) d->state.getProperty (juce::Identifier (id), -99999.0f) - tp.getCurrentBaseValue()) > 1.0e-6f)
                    wrong.add (entry.type + " " + name + " kept");
                ++checked;
            }
        }

        c.check ("device controls: " + juce::String (checked) + " controls, each with Tracktion's made to match (id, name, default, range, text), kept in the device's state, and followed"
                 + (wrong.isEmpty() ? juce::String() : " (" + wrong.joinIntoString (", ") + ")"),
                 wrong.isEmpty() && checked > 100);
    }

    /** Each device in the plug-in Tracktion knows it as (DevicePlugin.h): found from the plug-in
        and in its track's list, as its own type and no other, leading back to the same plug-in;
        nothing found in a plug-in that isn't one of Elsewhere's devices. */
    void deviceLookup (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        juce::StringArray wrong;
        auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("lookup.tracktionedit"));
        edit->ensureNumberOfAudioTracks (1);
        auto track = te::getAudioTracks (*edit)[0];

        for (auto& entry : DeviceRegistry::getAll())
        {
            auto plugin = DeviceRegistry::create (*edit, entry.type);
            track->pluginList.insertPlugin (plugin, 0, nullptr);
            auto* d = deviceOf (plugin);

            if (d == nullptr)                                               { wrong.add (entry.type + " not found"); continue; }
            if (&d->plugin() != plugin.get())                               wrong.add (entry.type + " plug-in");
            if (juce::String (d->kind().type) != entry.type)                wrong.add (entry.type + " type");
            if (d->state != plugin->state)                                  wrong.add (entry.type + " state");
            if (dynamic_cast<engine::Processor*> (d) == nullptr)            wrong.add (entry.type + " processor");
            plugin->deleteFromParent();
        }

        auto eq = DeviceRegistry::create (*edit, EqDevice::xmlTypeName);
        track->pluginList.insertPlugin (eq, 0, nullptr);
        const bool typed = deviceOf<EqDevice> (eq) != nullptr && deviceOf<CompressorDevice> (eq) == nullptr
                            && findDevice<EqDevice> (track->pluginList) == deviceOf<EqDevice> (eq)
                            && findDevice<CompressorDevice> (track->pluginList) == nullptr;
        const bool others = deviceOf (track->getVolumePlugin()) == nullptr && deviceOf (static_cast<te::Plugin*> (nullptr)) == nullptr;

        c.check ("device lookup: every device found in its plug-in, as its own type, leading back to it"
                 + (wrong.isEmpty() ? juce::String() : " (" + wrong.joinIntoString (", ") + ")"), wrong.isEmpty());
        c.check ("device lookup: by type, in a track's list, and none in another plug-in", typed && others);
    }

    void deviceKinds (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        juce::StringArray wrong;
        int checked = 0;

        for (auto& entry : DeviceRegistry::getAll())
        {
            auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("kinds.tracktionedit"));
            auto plugin = DeviceRegistry::create (*edit, entry.type);
            auto* d = deviceOf<ElsewhereDevice> (plugin.get());

            if (d == nullptr)
            {
                wrong.add (entry.type + " not made");
                continue;
            }

            const auto& k = d->kind();
            const bool keyed = entry.type == "elsewhereCompressor";

            if (juce::String (k.type) != entry.type)                       wrong.add (entry.type + " type " + juce::String (k.type));
            if (k.isInstrument() != entry.isInstrument)                     wrong.add (entry.type + " instrument");
            if (k.isMidiEffect() != entry.isMidiEffect)                     wrong.add (entry.type + " MIDI effect");
            if (k.keyed != keyed)                                           wrong.add (entry.type + " key");
            if (k.name.empty() || plugin->getName() != juce::String (k.name)) wrong.add (entry.type + " name");
            if (plugin->getPluginType() != entry.type)                      wrong.add (entry.type + " Tracktion's type");
            if (plugin->isSynth() != entry.isInstrument)                    wrong.add (entry.type + " Tracktion's instrument");
            if ((plugin->getBusses().inputs.size() == 2) != keyed)          wrong.add (entry.type + " Tracktion's inputs");
            ++checked;
        }

        c.check ("device kinds: each the same as the list it's made from, and as Tracktion's told (" + juce::String (checked) + ")",
                 wrong.isEmpty() && checked >= 20, wrong.joinIntoString (", "));
    }

    /** A device's host (DeviceHost.h) over Tracktion's edit: files found as the edit finds
        them, the project's file, whether it's on a drum track, and an undo step started. */
    void deviceHostChecks (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("host.tracktionedit"));
        edit->ensureNumberOfAudioTracks (1);
        auto track = te::getAudioTracks (*edit)[0];
        const auto project = outDir.getChildFile ("Host Project/song.tracktionedit");
        edit->editFileRetriever = [project] { return project; };
        edit->filePathResolver = [project] (const juce::String& p) { return project.getParentDirectory().getChildFile (p); };

        auto plugin = DeviceRegistry::create (*edit, "elsewhereDrums");
        track->pluginList.insertPlugin (plugin, 0, nullptr);
        auto* d = deviceOf<ElsewhereDevice> (plugin.get());

        if (d == nullptr)
        {
            c.check ("device host: made", false);
            return;
        }

        auto& host = d->host();
        const bool files = host.resolveFile ("Samples/kick.wav") == project.getParentDirectory().getChildFile ("Samples/kick.wav")
                            && host.projectFile() == project;
        const bool notDrums = ! host.onDrumTrack();
        track->state.setProperty ("elsewhereDrumTrack", true, nullptr);
        const bool drums = host.onDrumTrack();

        host.beginUndoStep ("Host step");
        d->setSetting ("hostCheck", 1, ElsewhereDevice::undo());
        const bool undone = edit->getUndoManager().undo() && ! d->state.hasProperty ("hostCheck");

        c.check ("device host: files found where the project has them, and the project's file", files);
        c.check ("device host: on a drum track or not", notDrums && drums);
        c.check ("device host: a setting changed in its own undo step, and undone", undone);
    }

    /** The Pitch device moving the notes played into it: a note-off finds its note though the
        amount changed while it was held, and a note pushed off the keyboard is left out with its
        note-off (where Tracktion's left the first sounding, and brought the second round to the
        other end of the keyboard). */
    void pitchDeviceNotes (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("pitch-notes.tracktionedit"));
        auto plugin = DeviceRegistry::create (*edit, "elsewherePitch");
        auto* d = deviceOf<ElsewhereDevice> (plugin.get());

        if (d == nullptr)
        {
            c.check ("pitch device: made", false);
            return;
        }

        auto param = [&] (const juce::String& id) -> te::AutomatableParameter*
        {
            for (auto* p : d->plugin().getAutomatableParameters())
                if (p->paramID == id)
                    return p;
            return nullptr;
        };

        auto* semis = param ("semitones");
        auto* notes = param ("notes");

        if (semis == nullptr || notes == nullptr)
        {
            c.check ("pitch device: has semitones and notes", false);
            return;
        }

        notes->setParameter (1.0f, juce::sendNotificationSync);
        d->plugin().initialise ({ te::TimePosition(), 48000.0, 256 });
        juce::AudioBuffer<float> buf (2, 256);

        auto play = [&] (float semitones, std::initializer_list<juce::MidiMessage> in)
        {
            semis->setParameter (semitones, juce::sendNotificationSync);
            te::MidiMessageArray midi;

            for (auto& m : in)
                midi.addMidiMessage (m, {});

            buf.clear();
            te::PluginRenderContext rc (&buf, 0, 256, &midi, 0.0, te::TimeRange (te::TimePosition(), te::TimePosition::fromSeconds (256 / 48000.0)),
                                        true, false, false, false);
            d->plugin().applyToBuffer (rc);

            juce::String out;
            for (auto& m : midi)
                out << (m.isNoteOn() ? "on " : m.isNoteOff() ? "off " : "other ") << m.getNoteNumber() << "; ";
            return out;
        };

        const auto first = play (5.0f, { juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100) });
        const auto second = play (7.0f, { juce::MidiMessage::noteOff (1, 60), juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100) });
        c.check ("pitch device: a note-off goes where its note went though the amount changed while it was held",
                 first == "on 65; " && second == "off 65; on 67; ", first + "| " + second);

        const auto high = play (7.0f, { juce::MidiMessage::noteOff (1, 60), juce::MidiMessage::noteOn (1, 124, (juce::uint8) 100) });
        const auto highOff = play (7.0f, { juce::MidiMessage::noteOff (1, 124) });
        c.check ("pitch device: a note pushed off the top of the keyboard is left out, and its note-off too",
                 high == "off 67; " && highOff.isEmpty(), high + "| " + highOff);

        d->plugin().deinitialise();
    }

    void deviceFingerprints (Checks& c, te::Engine& engine, const juce::File& outDir, const juce::File& baseline)
    {
        constexpr double sr = 48000.0;
        constexpr int maxBlock = 512, offset = 3;
        juce::StringArray lines;

        for (auto& entry : DeviceRegistry::getAll())
        {
            auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("devices.tracktionedit"));
            auto plugin = DeviceRegistry::create (*edit, entry.type);
            auto* d = deviceOf<ElsewhereDevice> (plugin.get());

            if (d == nullptr)
            {
                lines.add (entry.type + " missing");
                continue;
            }

            Fingerprint fp;
            std::mt19937 rng (7);
            std::uniform_real_distribution<float> u (0.0f, 1.0f);

            auto setUp = [&] (int blockSize)
            {
                d->plugin().initialise ({ te::TimePosition(), sr, blockSize });
                fp.add (d->plugin().getLatencySeconds());
                fp.add (d->plugin().getTailLength());
                fp.add (d->plugin().getNumOutputChannelsGivenInputs (2));
            };

            setUp (maxBlock);
            fp.add (d->plugin().isSynth());
            fp.add (d->plugin().takesMidiInput());
            fp.add (d->plugin().producesAudioWhenNoAudioInput());
            fp.add (d->plugin().noTail());

            // Some parameters are left alone: those that load files or patches, or whole presets
            const auto params = d->plugin().getAutomatableParameters();
            const int sizes[] = { 256, 100, 37, 512, 1, 64 };
            juce::AudioBuffer<float> stereo (2, maxBlock + 2 * offset), mono (1, maxBlock + 2 * offset);
            int64_t sample = 0;
            double phase = 0.0;
            float peak = 0.0f;
            int midiOut = 0;

            for (int blockIndex = 0; blockIndex < 700; ++blockIndex)
            {
                const auto n = sizes[blockIndex % 6];
                auto& buf = blockIndex >= 560 && blockIndex < 600 ? mono : stereo;
                const bool playing = blockIndex < 300 || blockIndex >= 400;
                const bool rendering = blockIndex % 50 < 25;

                if (blockIndex == 450)
                    setUp (256);

                // The input: a sine and a little noise, quiet for a while so tails show
                buf.clear();

                if (blockIndex < 200 || (blockIndex >= 260 && blockIndex < 500))
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const auto v = 0.4f * (float) std::sin (phase) + 0.05f * (u (rng) * 2.0f - 1.0f);
                        phase += juce::MathConstants<double>::twoPi * 220.0 / sr;

                        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
                            buf.setSample (ch, offset + i, ch == 0 ? v : v * 0.8f);
                    }
                }

                te::MidiMessageArray midi;
                auto at = [&] (int pos) { return std::min (pos, n - 1) / sr; };

                switch (blockIndex % 40)
                {
                    case 2:   midi.addMidiMessage (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), at (17), {});
                              midi.addMidiMessage (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 80), at (17), {}); break;
                    case 5:   midi.addMidiMessage (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 120), at (0), {});
                              midi.addMidiMessage (juce::MidiMessage::pitchWheel (1, 10000), at (n / 2), {}); break;
                    case 9:   midi.addMidiMessage (juce::MidiMessage::controllerEvent (1, 1, 90), at (5), {});
                              midi.addMidiMessage (juce::MidiMessage::controllerEvent (1, 64, 127), at (6), {}); break;
                    case 14:  midi.addMidiMessage (juce::MidiMessage::noteOff (1, 60), at (30), {});
                              midi.addMidiMessage (juce::MidiMessage::channelPressureChange (1, 70), at (31), {}); break;
                    case 20:  midi.addMidiMessage (juce::MidiMessage::controllerEvent (1, 64, 0), at (3), {});
                              midi.addMidiMessage (juce::MidiMessage::noteOff (1, 64), at (4), {});
                              midi.addMidiMessage (juce::MidiMessage::noteOff (1, 67), at (4), {});
                              midi.addMidiMessage (juce::MidiMessage::pitchWheel (1, 8192), at (9), {}); break;
                    case 24:  for (int k = 0; k < 6; ++k)
                                  midi.addMidiMessage (juce::MidiMessage::noteOn (1, 48 + k * 5, (juce::uint8) (40 + k * 15)), at (k * 7), {});
                              break;
                    case 33:  for (int k = 0; k < 6; ++k)
                                  midi.addMidiMessage (juce::MidiMessage::noteOff (1, 48 + k * 5), at (k * 3), {});
                              midi.addMidiMessage (juce::MidiMessage::controllerEvent (1, 1, 0), at (0), {}); break;
                    default:  break;
                }

                if (blockIndex == 333)
                    midi.isAllNotesOff = true;

                // Every so often, move each parameter to somewhere new in its range
                if (blockIndex % 60 == 30)
                {
                    for (auto* p : params)
                    {
                        const auto v = u (rng);
                        const auto id = p->paramID.toLowerCase();

                        if (id.contains ("preset") || id.contains ("patch") || id.contains ("kit") || id.contains ("file")
                             || id.contains ("sample") || id.contains ("model") || id.contains ("freeze"))
                            continue;

                        p->setNormalisedParameter (v, juce::sendNotificationSync);
                    }
                }

                const auto t0 = (double) sample / sr;
                te::PluginRenderContext rc (&buf, offset, n, &midi, 0.0,
                                            te::TimeRange (te::TimePosition::fromSeconds (t0), te::TimePosition::fromSeconds (t0 + n / sr)),
                                            playing, false, rendering, false);
                d->plugin().applyToBuffer (rc);

                for (int ch = 0; ch < buf.getNumChannels(); ++ch)
                {
                    fp.add (buf.getReadPointer (ch), sizeof (float) * (size_t) buf.getNumSamples());   // and nothing outside the block touched
                    peak = std::max (peak, buf.getMagnitude (ch, offset, n));
                }

                midiOut += midi.size();

                for (auto& m : midi)
                {
                    fp.add (m.getTimeStamp());
                    fp.add (m.getRawData(), (size_t) m.getRawDataSize());
                }

                fp.add (midi.size());
                sample += n;
            }

            fp.add (d->plugin().getLatencySeconds());
            fp.add (d->plugin().getTailLength());
            lines.add (entry.type + " " + fp.text() + " peak " + juce::String (peak, 4) + " midi " + juce::String (midiOut));
        }

        outDir.getChildFile ("devices.txt").replaceWithText (lines.joinIntoString ("\n") + "\n");

        if (baseline == juce::File())
            return;

        juce::StringArray expected;
        expected.addLines (baseline.loadFileAsString().trim());
        juce::StringArray differ;

        for (auto& l : expected)
            if (! lines.contains (l))
                differ.add (l.upToFirstOccurrenceOf (" ", false, false));

        c.check ("devices: each of Elsewhere's " + juce::String (expected.size()) + " devices plays bit for bit as it did in "
                   + baseline.getFullPathName(),
                 differ.isEmpty() && expected.size() > 0, differ.isEmpty() ? juce::String() : "differ: " + differ.joinIntoString (", "));
    }

    /** The engine's volume and pan (adapters/VolumeAndPanPlugin) beside Tracktion's, in two
        edits made alike: a track inside two folders working as VCAs, a volume on no track, and
        the song's output. Each is played the same blocks (one to six channels, or none, at an
        offset into the buffer, with MIDI) through random volumes, pans, pan laws, polarity,
        velocity scaling, folder levels (all the way down too), being switched off, small and
        large moves between blocks, and setting up again at other rates. Audio and MIDI must
        match bit for bit. */
    void volumeAndPanAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        struct Side
        {
            std::unique_ptr<te::Edit> edit;
            juce::ReferenceCountedObjectPtr<te::FolderTrack> outer, inner;
            juce::ReferenceCountedObjectPtr<te::AudioTrack> track;
            juce::Array<te::VolumeAndPanPlugin::Ptr> volumes;     // the track's, one on no track, the output's
            juce::Array<te::VCAPlugin*> vcas;
        };

        const bool wasOwn = engine::isOwn();

        auto makeSide = [&] (bool own)
        {
            engine::setOwn (own);
            Side s;
            s.edit = te::createEmptyEdit (engine, outDir.getChildFile (own ? "volume-own.tracktionedit" : "volume-tracktion.tracktionedit"));
            s.outer = s.edit->insertNewFolderTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr, false);
            s.inner = s.edit->insertNewFolderTrack (te::TrackInsertPoint (s.outer.get(), nullptr), nullptr, false);

            for (auto f : { s.outer, s.inner })
            {
                f->pluginList.insertPlugin (s.edit->getPluginCache().createNewPlugin (te::VCAPlugin::xmlTypeName, {}), 0, nullptr);
                s.vcas.add (f->getVCAPlugin());
            }

            s.track = s.edit->insertNewAudioTrack (te::TrackInsertPoint (s.inner.get(), nullptr), nullptr);
            s.volumes.add (s.track->getVolumePlugin());
            s.volumes.add (dynamic_cast<te::VolumeAndPanPlugin*> (s.edit->getPluginCache().createNewPlugin (te::VolumeAndPanPlugin::xmlTypeName, {}).get()));
            s.volumes.add (s.edit->getMasterVolumePlugin());
            return s;
        };

        auto theirs = makeSide (false);
        auto ours = makeSide (true);
        engine::setOwn (wasOwn);

        // Tracktion links tracks to their folders, and folders to their VCAs, once messages run
        auto foldersWork = [] (Side& s)
        {
            s.vcas[0]->setVolumeDb (-12.0f);
            s.vcas[1]->setVolumeDb (3.0f);
            const bool linked = s.track->getParentFolderTrack() == s.inner.get() && s.inner->getParentFolderTrack() == s.outer.get();
            return linked && std::abs (s.outer->getVcaDb ({}) + 12.0f) < 0.01f && std::abs (s.inner->getVcaDb ({}) - 3.0f) < 0.01f;
        };

        for (int wait = 0; wait < 50 && ! (foldersWork (theirs) && foldersWork (ours)); ++wait)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

        if (! c.check ("volume and pan: both edits have the track inside two folders working as VCAs", foldersWork (theirs) && foldersWork (ours)))
            return;

        int ownCount = 0, theirCount = 0;

        for (int k = 0; k < 3; ++k)
        {
            ownCount += dynamic_cast<VolumeAndPanPlugin*> (ours.volumes[k].get()) != nullptr ? 1 : 0;
            theirCount += theirs.volumes[k] != nullptr && dynamic_cast<VolumeAndPanPlugin*> (theirs.volumes[k].get()) == nullptr ? 1 : 0;
        }

        if (! c.check ("volume and pan: the engine's plays the track fader, a new volume and the song's output, and Tracktion's when switched back",
                       ownCount == 3 && theirCount == 3 && ours.vcas.size() == 2 && ! ours.vcas.contains (nullptr) && ! theirs.vcas.contains (nullptr),
                       "own " + juce::String (ownCount) + ", Tracktion's " + juce::String (theirCount)))
            return;

        std::mt19937 rng (41);
        std::uniform_real_distribution<float> u (0.0f, 1.0f);
        auto pick = [&] (int n) { return (int) (u (rng) * (float) n) % n; };

        constexpr int maxBlock = 512, offset = 5;
        int blocks = 0, differ = 0, midiChecked = 0;
        juce::String firstDiffer;

        for (int round = 0; round < 600 && differ == 0; ++round)
        {
            const int which = round % 3;
            auto& a = *theirs.volumes[which];
            auto& b = *ours.volumes[which];

            // Settings
            const int law = pick (6) - 1;
            const bool invert = pick (3) == 0, velocities = pick (2) == 0, ignoreFolders = pick (5) == 0, off = pick (12) == 0;

            for (auto* p : { &a, &b })
            {
                p->panLaw = law;
                p->polarity = invert;
                p->applyToMidi = velocities;
                p->ignoreVca = ignoreFolders;
                p->setEnabled (! off);
            }

            auto setFolders = [&]
            {
                for (int f = 0; f < 2; ++f)
                {
                    const float db = pick (6) == 0 ? -100.0f : pick (4) == 0 ? 0.0f : -60.0f + u (rng) * 66.0f;
                    theirs.vcas[f]->setVolumeDb (db);
                    ours.vcas[f]->setVolumeDb (db);
                }
            };

            auto move = [&] (bool small)
            {
                float pos = pick (8) == 0 ? 0.0f : pick (8) == 0 ? 1.0f : u (rng);
                float pan = pick (5) == 0 ? 0.0f : pick (6) == 0 ? (pick (2) == 0 ? -1.0f : 1.0f) : u (rng) * 2.0f - 1.0f;

                if (small)
                {
                    pos = juce::jlimit (0.0f, 1.0f, a.getSliderPos() + (u (rng) - 0.5f) * 1.0e-6f);
                    pan = a.getPan();
                }

                for (auto* p : { &a, &b })
                {
                    p->volParam->setParameter (pos, juce::dontSendNotification);
                    p->panParam->setParameter (pan, juce::dontSendNotification);
                }
            };

            setFolders();
            move (false);

            const double rates[] = { 44100.0, 48000.0, 96000.0, 22050.0 };
            const double sr = rates[pick (4)];
            const double start = u (rng) * 30.0;

            for (auto* p : { &a, &b })
                p->initialise ({ te::TimePosition::fromSeconds (start), sr, maxBlock });

            const int numChannels = pick (8) == 0 ? -1 : 1 + pick (6);     // -1 for no buffer at all
            juce::AudioBuffer<float> bufA (std::max (numChannels, 1), maxBlock + 2 * offset), bufB (bufA);
            double t = start;

            for (int block = 0; block < 24; ++block, ++blocks)
            {
                const int n = 1 + pick (maxBlock);

                if (block > 0 && pick (3) == 0)
                    move (pick (3) == 0);

                if (block > 0 && pick (6) == 0)
                    setFolders();

                for (int ch = 0; ch < bufA.getNumChannels(); ++ch)
                    for (int i = 0; i < bufA.getNumSamples(); ++i)
                        bufA.setSample (ch, i, u (rng) * 2.0f - 1.0f);

                bufB.makeCopyOf (bufA, true);

                te::MidiMessageArray midiA;

                for (int m = pick (5); --m >= 0;)
                {
                    const auto at = (double) pick (n) / sr;
                    const auto note = 30 + pick (60);
                    const auto vel = (juce::uint8) pick (128);

                    switch (pick (5))
                    {
                        case 0:  midiA.addMidiMessage (juce::MidiMessage::noteOn (1 + pick (16), note, vel), at, {}); break;
                        case 1:  midiA.addMidiMessage (juce::MidiMessage::noteOff (1 + pick (16), note, vel), at, {}); break;
                        case 2:  midiA.addMidiMessage (juce::MidiMessage::controllerEvent (1, 7, pick (128)), at, {}); break;
                        case 3:  midiA.addMidiMessage (juce::MidiMessage::aftertouchChange (1, note, pick (128)), at, {}); break;
                        default: midiA.addMidiMessage (juce::MidiMessage::noteOn (1, note, (juce::uint8) 127), at, {}); break;
                    }
                }

                te::MidiMessageArray midiB;
                midiB.mergeFrom (midiA);

                const auto range = te::TimeRange (te::TimePosition::fromSeconds (t), te::TimePosition::fromSeconds (t + n / sr));
                te::PluginRenderContext rcA (numChannels < 0 ? nullptr : &bufA, offset, n, &midiA, 0.0, range, true, false, false, false);
                te::PluginRenderContext rcB (numChannels < 0 ? nullptr : &bufB, offset, n, &midiB, 0.0, range, true, false, false, false);
                a.applyToBuffer (rcA);
                b.applyToBuffer (rcB);
                t += n / sr;

                bool same = midiA.size() == midiB.size();

                for (int ch = 0; same && ch < bufA.getNumChannels(); ++ch)
                    same = std::memcmp (bufA.getReadPointer (ch), bufB.getReadPointer (ch), sizeof (float) * (size_t) bufA.getNumSamples()) == 0;

                for (int i = 0; same && i < midiA.size(); ++i)
                {
                    auto& ma = midiA[i];
                    auto& mb = midiB[i];
                    same = ma.getRawDataSize() == mb.getRawDataSize() && ma.getTimeStamp() == mb.getTimeStamp()
                             && std::memcmp (ma.getRawData(), mb.getRawData(), (size_t) ma.getRawDataSize()) == 0;
                    ++midiChecked;
                }

                if (! same)
                {
                    ++differ;
                    firstDiffer = "round " + juce::String (round) + " block " + juce::String (block) + " (" + juce::StringArray { "track", "loose", "output" }[which]
                                    + ", " + juce::String (numChannels) + " channels, law " + juce::String (law) + (invert ? ", inverted" : "")
                                    + (velocities ? ", velocities" : "") + (ignoreFolders ? ", no folders" : "") + (off ? ", off" : "") + ")";
                    break;
                }
            }

            for (auto* p : { &a, &b })
                p->deinitialise();
        }

        c.check ("volume and pan: the engine's matches Tracktion's bit for bit over " + juce::String (blocks) + " blocks and "
                   + juce::String (midiChecked) + " MIDI messages",
                 differ == 0, firstDiffer);
    }

    /** A project made with Tracktion's EQ, compressor, reverb, delay, 4OSC and Sampler, with
        settings, automation and an LFO on them, saved and opened again: each opens as the
        Elsewhere device in its place, with the settings and automation translated and the LFO
        still on its control; the Sampler's track goes quiet and is named; it plays; and saved
        and opened once more, nothing changes. */
    void oldEffectsOpenAsDevices (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto file = outDir.getChildFile ("old-effects/old-effects.tracktionedit");
        file.getParentDirectory().createDirectory();
        juce::StringArray ids;

        // Plug-ins and parameters are let go of before their edit
        {
        auto edit = te::createEmptyEdit (engine, file);
        auto& um = edit->getUndoManager();
        edit->ensureNumberOfAudioTracks (2);

        auto synthTrack = te::getAudioTracks (*edit)[0];
        auto keysTrack = te::getAudioTracks (*edit)[1];
        synthTrack->setName ("Synth");
        keysTrack->setName ("Piano Keys");

        for (auto* t : { synthTrack, keysTrack })
            if (auto clip = t->insertMIDIClip ("notes", { te::TimePosition(), te::TimePosition::fromSeconds (4.0) }, nullptr))
                for (int n = 0; n < 6; ++n)
                    clip->getSequence().addNote (48 + n * 4, te::BeatPosition::fromBeats (n * 0.5), te::BeatDuration::fromBeats (0.5), 100, 0, &um);

        auto add = [&] (te::AudioTrack& t, const char* type) -> te::Plugin::Ptr
        {
            auto p = edit->getPluginCache().createNewPlugin (type, {});
            t.pluginList.insertPlugin (p, -1, nullptr);
            return p;
        };
        auto param = [] (te::Plugin& p, const char* id) { return p.getAutomatableParameterByID (id); };

        auto osc = add (*synthTrack, "4osc");
        osc->state.setProperty ("filterType", 1, nullptr);
        osc->state.setProperty ("filterFreq", 80.0f, nullptr);
        osc->state.setProperty ("filterResonance", 40.0f, nullptr);
        osc->state.setProperty ("ampAttack", 0.05f, nullptr);
        osc->state.setProperty ("waveShape2", 5, nullptr);
        osc->state.setProperty ("voiceMode", 0, nullptr);
        osc->state.setProperty ("legato", 120.0f, nullptr);

        auto eq = add (*synthTrack, "4bandEq");
        param (*eq, "Low-pass freq")->setParameter (120.0f, juce::sendNotificationSync);
        param (*eq, "Low-pass gain")->setParameter (6.0f, juce::sendNotificationSync);
        param (*eq, "Mid gain 1")->setParameter (-4.0f, juce::sendNotificationSync);

        auto comp = add (*synthTrack, "compressor");
        param (*comp, "ratio")->setParameter (0.25f, juce::sendNotificationSync);
        param (*comp, "threshold")->setParameter (0.25f, juce::sendNotificationSync);
        param (*comp, "attack")->setParameter (20.0f, juce::sendNotificationSync);
        param (*comp, "release")->setParameter (150.0f, juce::sendNotificationSync);
        param (*comp, "output gain")->setParameter (3.0f, juce::sendNotificationSync);

        auto rev = add (*synthTrack, "reverb");
        param (*rev, "room size")->setParameter (0.7f, juce::sendNotificationSync);
        param (*rev, "damping")->setParameter (0.2f, juce::sendNotificationSync);
        param (*rev, "wet level")->setParameter (0.5f, juce::sendNotificationSync);
        param (*rev, "dry level")->setParameter (0.4f, juce::sendNotificationSync);

        auto del = add (*synthTrack, "delay");
        param (*del, "feedback")->setParameter (-12.0f, juce::sendNotificationSync);
        param (*del, "mix proportion")->setParameter (0.4f, juce::sendNotificationSync);
        del->state.setProperty ("length", 300, nullptr);

        add (*keysTrack, "sampler");

        // Automation on the reverb's room and the EQ's low shelf; an LFO on the threshold
        auto& roomCurve = param (*rev, "room size")->getCurve();
        roomCurve.addPoint (te::TimePosition(), 0.2f, 0.0f, &um);
        roomCurve.addPoint (te::TimePosition::fromSeconds (2.0), 0.9f, 0.0f, &um);
        param (*eq, "Low-pass gain")->getCurve().addPoint (te::TimePosition::fromSeconds (1.0), -10.0f, 0.0f, &um);

        if (auto lfo = Modulators::addLFO (*synthTrack))
            param (*comp, "threshold")->addModifier (*lfo, 0.4f);

        ids = { osc->itemID.toString(), eq->itemID.toString(), comp->itemID.toString(), rev->itemID.toString(), del->itemID.toString() };
        te::EditFileOperations (*edit).save (true, true, false);
        osc = eq = comp = rev = del = nullptr;
        }

        // Opened again
        juce::StringArray quiet;
        auto opened = Project::loadEdit (engine, file, &quiet);

        if (! c.check ("old effects: the project opens", opened != nullptr))
            return;

        auto synth = te::getAudioTracks (*opened)[0];
        auto keys = te::getAudioTracks (*opened)[1];
        auto find = [&] (const char* type) -> te::Plugin*
        {
            for (auto p : synth->pluginList)
                if (p->getPluginType() == type)
                    return p;
            return nullptr;
        };

        auto* poly = find ("elsewherePoly");
        auto* newEq = find ("elsewhereEQ");
        auto* newComp = find ("elsewhereCompressor");
        auto* newRev = find ("elsewhereReverb");
        auto* echo = find ("elsewhereEcho");
        juce::StringArray newIds;

        for (auto* p : { poly, newEq, newComp, newRev, echo })
            newIds.add (p != nullptr ? p->itemID.toString() : juce::String());

        if (! c.check ("old effects: 4OSC, the EQ, compressor, reverb and delay open as Poly, EQ, Compressor, Reverb and Tape Echo, in their places with their ids",
                       newIds == ids && deviceOf<ElsewhereDevice> (newEq) != nullptr, newIds.joinIntoString (" ") + " vs " + ids.joinIntoString (" ")))
            return;

        auto near = [] (te::Plugin* p, const char* id, float expected, float tolerance = 0.01f)
        {
            return std::abs ((float) p->state[id] - expected) <= tolerance;
        };

        c.check ("old effects: the EQ's shelf and bell settings land on its bands",
                 near (newEq, "b2freq", 120.0f) && near (newEq, "b2gain", 6.0f) && near (newEq, "b4gain", -4.0f) && near (newEq, "b7freq", 17000.0f));
        c.check ("old effects: the compressor's ratio, threshold, times and output gain, with nothing automatic",
                 near (newComp, "ratio", 4.0f) && near (newComp, "threshold", -12.04f) && near (newComp, "attack", 20.0f)
                   && near (newComp, "release", 150.0f) && near (newComp, "makeup", 3.0f) && near (newComp, "autogain", 0.0f) && near (newComp, "knee", 0.0f));
        c.check ("old effects: the reverb's room, damping and levels become decay, high-frequency damping and dry/wet",
                 near (newRev, "decay", 0.4f * std::pow (25.0f, 0.7f)) && near (newRev, "damping", 20000.0f * std::pow (0.05f, 0.2f), 1.0f)
                   && near (newRev, "mix", 100.0f * 1.5f / 2.3f));
        c.check ("old effects: the delay's length, feedback and mix become one clean head's time, intensity and echo",
                 near (echo, "time", 300.0f) && near (echo, "intensity", std::pow (10.0f, -12.0f / 20.0f) / 1.25f * 100.0f)
                   && near (echo, "wow", 0.0f) && near (echo, "dry", 1.0f));
        c.check ("old effects: 4OSC becomes Poly's Quad, with its filter, square wave, envelope and mono glide",
                 near (poly, "model", 1.0f) && near (poly, "qlp", 440.0f * std::pow (2.0f, 11.0f / 12.0f), 0.5f) && near (poly, "qlpres", 4.0f)
                   && near (poly, "q2wave", 1.0f) && near (poly, "qaa", 0.05f) && near (poly, "vmode", 2.0f) && near (poly, "glide", 0.12f));

        {
        auto decay = newRev->getAutomatableParameterByID ("decay");
        auto shelf = newEq->getAutomatableParameterByID ("b2gain");
        const bool curves = decay != nullptr && decay->getCurve().getNumPoints() == 2
                              && std::abs (decay->getCurve().getPointValue (1) - 0.4f * std::pow (25.0f, 0.9f)) < 0.01f
                              && shelf != nullptr && shelf->getCurve().getNumPoints() == 1 && std::abs (shelf->getCurve().getPointValue (0) + 10.0f) < 0.01f;
        c.check ("old effects: automation follows its control, its values translated", curves);

        auto threshold = newComp->getAutomatableParameterByID ("threshold");
        c.check ("old effects: an LFO on a control is still on it", threshold != nullptr && threshold->getModifiers().size() == 1);
        }

        c.check ("old effects: the Sampler is removed and its track named as quiet, keeping its notes",
                 quiet == juce::StringArray { "Piano Keys" } && keys->pluginList.findFirstPluginOfType<te::SamplerPlugin>() == nullptr
                   && ! keys->getClips().isEmpty());

        // It plays
        auto rendered = outDir.getChildFile ("old-effects/render.wav");
        juce::BigInteger which;
        which.setBit (synth->getIndexInEditTrackList());
        te::Renderer::renderToFile ("Test", rendered, *opened, te::TimeRange (te::TimePosition(), te::TimePosition::fromSeconds (3.0)), which, true, false, {}, true);
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (rendered));
        float peak = 0.0f;
        bool finite = reader != nullptr;

        if (reader != nullptr)
        {
            juce::AudioBuffer<float> b ((int) reader->numChannels, (int) reader->lengthInSamples);
            reader->read (&b, 0, b.getNumSamples(), 0, true, true);

            for (int ch = 0; ch < b.getNumChannels(); ++ch)
                for (int i = 0; i < b.getNumSamples(); ++i)
                    finite = finite && std::isfinite (b.getSample (ch, i)), peak = std::max (peak, std::abs (b.getSample (ch, i)));
        }

        c.check ("old effects: the translated project plays (peak " + juce::String (peak, 3) + ")", finite && peak > 0.001f && peak < 8.0f);

        // Saved and opened once more, it's already Elsewhere's
        te::EditFileOperations (*opened).save (true, true, false);
        opened.reset();
        auto state = te::loadEditFromFile (engine, file, te::ProjectItemID{});
        auto again = OldEffects::upgrade (state);
        c.check ("old effects: saved and opened again, there's nothing left to translate", ! again.changedAnything() && state.isValid());
    }
    //==============================================================================
    /** A project saved by another app, using what Elsewhere can't make, opens as what it can,
        says what sounds different, and plays on the engine. */
    void importedFeaturesConvertOnOpen (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("imported");
        folder.createDirectory();
        auto file = folder.getChildFile ("imported.tracktionedit");
        auto tone = writeTone (folder.getChildFile ("tone.wav"), 48000.0, 2, 24, 4.0, 7);
        juce::String polyID, echoID;

        {
        auto edit = te::createEmptyEdit (engine, file);
        edit->ensureNumberOfAudioTracks (3);
        auto tracks = te::getAudioTracks (*edit);

        for (auto* t : tracks)
            if (auto clip = t->insertMIDIClip ("notes", { te::TimePosition(), te::TimePosition::fromSeconds (2.0) }, nullptr))
                for (int beat = 0; beat < 4; ++beat)
                    clip->getSequence().addNote (60 + beat, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.5), 100, 0, nullptr);

        // A rack that's a plain chain, an instrument into an echo, used on two tracks
        auto poly = edit->getPluginCache().createNewPlugin ("elsewherePoly", {});
        auto echo = edit->getPluginCache().createNewPlugin ("elsewhereEcho", {});
        polyID = poly->itemID.toString();
        echoID = echo->itemID.toString();
        auto arrayOf = [] (te::Plugin::Ptr a, te::Plugin::Ptr b) { te::Plugin::Array list; list.add (a); list.add (b); return list; };
        auto chain = te::RackType::createTypeToWrapPlugins (arrayOf (poly, echo), *edit);

        for (auto* t : { tracks[0], tracks[1] })
            t->pluginList.insertPlugin (edit->getPluginCache().getOrCreatePluginFor (te::RackInstance::create (*chain)), 0, nullptr);

        // One whose filter also hears the rack's input straight
        auto polyToo = edit->getPluginCache().createNewPlugin ("elsewherePoly", {});
        auto filter = edit->getPluginCache().createNewPlugin ("elsewhereFilter", {});
        auto parallel = te::RackType::createTypeToWrapPlugins (arrayOf (polyToo, filter), *edit);
        parallel->state.appendChild (juce::ValueTree (te::IDs::CONNECTION, { { te::IDs::src, "0" }, { te::IDs::srcPin, 1 },
                                                                             { te::IDs::dst, filter->itemID.toString() }, { te::IDs::dstPin, 1 } }), nullptr);
        tracks[2]->pluginList.insertPlugin (edit->getPluginCache().getOrCreatePluginFor (te::RackInstance::create (*parallel)), 0, nullptr);

        // Audio that follows the song's key: D, from a loop in C
        edit->pitchSequence.getPitch (0)->setPitch (62);

        if (auto audio = tracks[0]->insertWaveClip ("tone", tone, { { te::TimePosition(), te::TimePosition::fromSeconds (2.0) }, te::TimeDuration() }, false))
        {
            audio->getLoopInfo().setRootNote (60);
            audio->setAutoPitch (true);
        }

        te::EditFileOperations (*edit).save (true, true, false);
        }

        // What another app could add that Elsewhere has no controls for
        {
        auto state = te::loadEditFromFile (engine, file, te::ProjectItemID{});
        auto trackTrees = [&]
        {
            juce::Array<juce::ValueTree> found;

            for (auto t : state)
                if (t.hasType (te::IDs::TRACK))
                    found.add (t);

            return found;
        }();

        auto midi = trackTrees[1].getChildWithName (te::IDs::MIDICLIP);
        midi.appendChild (juce::ValueTree (te::IDs::PLUGIN, { { te::IDs::type, "elsewhereEcho" }, { te::IDs::id, "990001" } }), nullptr);
        midi.appendChild (juce::ValueTree (te::IDs::EFFECTS), nullptr);

        auto audio = trackTrees[0].getChildWithName (te::IDs::AUDIOCLIP);
        audio.setProperty (te::IDs::source, tone.getFullPathName(), nullptr);
        audio.setProperty (te::IDs::fadeIn, 0.2, nullptr);
        audio.setProperty (te::IDs::fadeInBehaviour, 1, nullptr);
        audio.setProperty (te::IDs::resamplingQuality, "sincBest", nullptr);
        audio.setProperty (te::IDs::elastiqueMode, (int) te::TimeStretcher::elastiquePro, nullptr);

        trackTrees[1].appendChild (juce::ValueTree (te::IDs::CONTAINERCLIP, { { te::IDs::id, "990002" } }), nullptr);
        trackTrees[1].appendChild (juce::ValueTree (te::IDs::PLUGIN, { { te::IDs::type, "insert" }, { te::IDs::id, "990003" } }), nullptr);
        trackTrees[1].setProperty (te::IDs::compGroup, 0, nullptr);
        trackTrees[2].setProperty (te::IDs::frozen, true, nullptr);

        // A clip edited inside a plug-in
        auto edited = audio.createCopy();
        edited.setProperty (te::IDs::id, "990004", nullptr);
        edited.setProperty (te::IDs::elastiqueMode, (int) te::TimeStretcher::ara, nullptr);
        edited.appendChild (juce::ValueTree (te::IDs::ARAPLUGIN), nullptr);
        trackTrees[2].appendChild (edited, nullptr);

        auto master = state.getOrCreateChildWithName (te::IDs::MASTERVOLUME, nullptr);
        master.setProperty (te::IDs::fadeIn, 1.0, nullptr);

        if (auto xml = state.createXml())
            xml->writeTo (file);
        }

        juce::StringArray quiet, notes;
        auto opened = Project::loadEdit (engine, file, &quiet, &notes);

        if (! c.check ("imported: the project opens", opened != nullptr))
            return;

        auto tracks = te::getAudioTracks (*opened);
        auto typesOn = [] (te::AudioTrack* t)
        {
            juce::StringArray types;

            for (auto* p : t->pluginList.getPlugins())
                if (p->getPluginType() != "volume" && p->getPluginType() != "level" && p->getPluginType() != "elsewhereMeter")
                    types.add (p->getPluginType());

            return types;
        };

        c.check ("imported: a plain chain rack becomes its devices in its place, keeping their ids",
                 typesOn (tracks[0]).joinIntoString (",").startsWith ("elsewherePoly,elsewhereEcho")
                   && tracks[0]->pluginList.getPlugins()[0]->itemID.toString() == polyID
                   && tracks[0]->pluginList.getPlugins()[1]->itemID.toString() == echoID,
                 typesOn (tracks[0]).joinIntoString (","));

        c.check ("imported: used again, its devices are copied with ids of their own",
                 typesOn (tracks[1]).joinIntoString (",").startsWith ("elsewherePoly,elsewhereEcho")
                   && tracks[1]->pluginList.getPlugins()[0]->itemID.toString() != polyID
                   && tracks[1]->pluginList.getPlugins()[1]->itemID.toString() != echoID
                   && tracks[1]->pluginList.getPlugins()[0]->itemID != tracks[1]->pluginList.getPlugins()[1]->itemID,
                 typesOn (tracks[1]).joinIntoString (","));

        c.check ("imported: a rack wired another way is removed, and racks are gone",
                 ! typesOn (tracks[2]).contains ("rack") && ! typesOn (tracks[2]).contains ("elsewhereFilter")
                   && opened->getRackList().size() == 0,
                 typesOn (tracks[2]).joinIntoString (","));

        c.check ("imported: the insert is removed", ! typesOn (tracks[1]).contains ("insert"));

        auto* audio = dynamic_cast<te::AudioClipBase*> (tracks[0]->getClips().size() > 1 ? tracks[0]->getClips()[1] : nullptr);

        if (audio == nullptr)
            for (auto* clip : tracks[0]->getClips())
                if (auto* a = dynamic_cast<te::AudioClipBase*> (clip))
                    audio = a;

        c.check ("imported: audio that followed the song's key keeps the same transpose, fixed",
                 audio != nullptr && ! audio->getAutoPitch() && audio->getTransposeSemiTones (false) == 2,
                 audio != nullptr ? juce::String (audio->getTransposeSemiTones (false)) : juce::String ("no clip"));

        c.check ("imported: its fade fades its level, resampled and stretched Elsewhere's way",
                 audio != nullptr && audio->getFadeInBehaviour() == te::AudioClipBase::gainFade
                   && audio->getResamplingQuality() == te::ResamplingQuality::lagrange
                   && audio->getTimeStretchMode() == te::TimeStretcher::signalsmithDefault);

        auto* midi = dynamic_cast<te::MidiClip*> (tracks[1]->getClips()[0]);
        c.check ("imported: effects off the clip, the clip of clips gone",
                 midi != nullptr && (midi->getPluginList() == nullptr || midi->getPluginList()->getPlugins().isEmpty())
                   && ! midi->state.getChildWithName (te::IDs::EFFECTS).isValid()
                   && tracks[1]->getClips().size() == 1);

        te::AudioClipBase* edited = nullptr;

        for (auto* clip : tracks[2]->getClips())
            if (clip->itemID.toString() == "990004")
                edited = dynamic_cast<te::AudioClipBase*> (clip);

        c.check ("imported: a clip edited inside a plug-in plays as recorded",
                 edited != nullptr && ! edited->isUsingARA() && edited->getTimeStretchMode() == te::TimeStretcher::signalsmithDefault
                   && ! edited->state.getChildWithName (te::IDs::ARAPLUGIN).isValid());

        c.check ("imported: no comp group, nothing frozen together, no fades on the output",
                 tracks[1]->getCompGroup() == -1 && ! tracks[2]->isFrozen (te::Track::groupFreeze)
                   && opened->masterFadeIn.get() == te::TimeDuration());

        const juce::StringArray expected { "Racks wired other than one device into the next were removed.",
                                           "Inserts sending to outboard gear were removed.",
                                           "Clips holding other clips were removed.",
                                           "Effects on clips were removed; the clips play as recorded.",
                                           "Fades that slowed a clip down now fade its level.",
                                           "Clips edited inside a plug-in play as recorded.",
                                           "Comped tracks each play on their own now.",
                                           "The fades on the song's output were removed." };
        bool allNoted = notes.size() == expected.size();

        for (auto& e : expected)
            allNoted = allNoted && notes.contains (e);

        c.check ("imported: what sounds different is noted, once each, and nothing that sounds the same",
                 allNoted, notes.joinIntoString (" | "));

        {
            // The song holds the project's devices, so it goes before the project does
            engine::Song song;
            engine::TempoMap tempo;
            juce::String whyNot;
            c.check ("imported: the converted project plays on the engine", engine::songFromEdit (*opened, song, tempo, whyNot), whyNot);
        }

        // Saved and opened again, there's nothing left to convert
        te::EditFileOperations (*opened).save (true, true, false);
        opened.reset();
        juce::StringArray again;
        auto reopened = Project::loadEdit (engine, file, nullptr, &again);
        c.check ("imported: saved and opened again, nothing more changes", reopened != nullptr && again.isEmpty(), again.joinIntoString (" | "));
    }

    //==============================================================================
    /** Surge XT and Surge XT Effects in each of Elsewhere's plug-in formats, where they're
        installed. */
    struct Surge
    {
        juce::String format;
        juce::PluginDescription synth, fx;
    };

    std::vector<Surge> findSurge (te::Engine& engine)
    {
        std::vector<Surge> found;

        for (auto* format : engine.getPluginManager().pluginFormatManager.getFormats())
        {
            if (! juce::StringArray { "CLAP", "VST3", "AudioUnit" }.contains (format->getName()))
                continue;

            Surge s;
            s.format = format->getName();
            bool haveSynth = false, haveFx = false;

            for (auto& f : format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true, false))
            {
                auto name = format->getNameOfPluginFromIdentifier (f);

                if (juce::File::isAbsolutePath (name))
                    name = juce::File (name).getFileNameWithoutExtension();

                if (name != "Surge XT" && name != "Surge XT Effects")
                    continue;

                juce::OwnedArray<juce::PluginDescription> types;
                format->findAllTypesForFile (types, f);

                for (auto* d : types)
                {
                    if (d->isInstrument && ! haveSynth)
                    {
                        s.synth = *d;
                        haveSynth = true;
                    }
                    else if (! d->isInstrument && (! haveFx || d->name == "Surge XT Effects"))
                    {
                        s.fx = *d;
                        haveFx = true;
                    }
                }
            }

            if (haveSynth && haveFx)
                found.push_back (s);
        }

        return found;
    }

    //==============================================================================
    /** A hosted plug-in's saved form (engine/HostedPluginState) against JUCE's encodings and
        Tracktion's hosted plug-in: the text its state is kept as, the hash and hex its ids are
        kept in, the changed values, which plug-in in the list a project's device is found as,
        and the ids and names of a real plug-in's controls in each format. */
    void hostedSavedFormAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        namespace hs = engine::hosted;
        juce::Random r (151);

        // The text state is kept as, both ways, every length up to 300 and some odd text
        {
            int differ = 0;
            juce::String first;

            for (int n = 0; n <= 300; ++n)
            {
                juce::MemoryBlock mb ((size_t) n);

                for (int i = 0; i < n; ++i)
                    static_cast<uint8_t*> (mb.getData())[i] = (uint8_t) r.nextInt (256);

                const auto ours = hs::toBase64 (mb.getData(), mb.getSize());
                std::vector<uint8_t> back;
                const auto read = hs::fromBase64 (ours, back);

                if (juce::String (ours) != mb.toBase64Encoding() || ! read || back.size() != mb.getSize()
                     || (n > 0 && std::memcmp (back.data(), mb.getData(), mb.getSize()) != 0))
                    if (differ++ == 0)
                        first = juce::String (n) + " bytes";
            }

            for (auto odd : { "12.abc!!d ef", "3.", " 7.xyzXYZ..+9", "5", "", "2.\xc3\xa9+.A", "0.", "10.ABCDEFGHIJKLMNOP" })
            {
                juce::MemoryBlock theirs;
                const auto text = juce::String::fromUTF8 (odd);
                const auto theyRead = theirs.fromBase64Encoding (text);
                std::vector<uint8_t> ours;
                const auto weRead = hs::fromBase64 (text.toStdString(), ours);

                if (theyRead != weRead
                     || (theyRead && (ours.size() != theirs.getSize() || (! ours.empty() && std::memcmp (ours.data(), theirs.getData(), ours.size()) != 0))))
                    if (differ++ == 0)
                        first = "\"" + text + "\"";
            }

            c.check ("hosted saved form: state kept as text the same as JUCE keeps it, and read back the same", differ == 0,
                     juce::String (differ) + " differ, first " + first);
        }

        // The hash and hex ids are kept in
        {
            int differ = 0;
            juce::String first;

            for (auto t : { "", "/Library/Audio/Plug-Ins/VST3/Surge XT.vst3", "AudioUnit:Effects/aufx,SrgF,VmbA",
                            "/Library/Audio/Plug-Ins/CLAP/S\xc3\xbc\xc3\x9f" "er Klang \xe2\x9c\xa8.clap",
                            "C:\\Program Files\\Common Files\\VST3\\x.vst3", "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e" })
            {
                const auto text = juce::String::fromUTF8 (t);

                if (hs::stringHash (text.toStdString()) != text.hashCode())
                    if (differ++ == 0)
                        first = text;
            }

            for (int i = 0; i < 2000; ++i)
            {
                const int fixed[] { 0, -1, 0x7fffffff, (int) 0x80000000 };
                const auto v = i < 4 ? fixed[i] : r.nextInt();
                const auto hex = juce::String::toHexString (v);

                if (juce::String (hs::toHex (v)) != hex || hs::fromHex (hex.toStdString()) != (int) hex.getHexValue64())
                    if (differ++ == 0)
                        first = hex;
            }

            for (auto t : { "0x1A", "  zz12", "fffffffff1", "-5", "AbC", "", "12 34", "\xef\xbd\x86" "1" })
            {
                const auto text = juce::String::fromUTF8 (t);

                if (hs::fromHex (text.toStdString()) != (int) text.getHexValue64())
                    if (differ++ == 0)
                        first = text;
            }

            c.check ("hosted saved form: files hashed and ids written and read as hex the same as Tracktion", differ == 0,
                     juce::String (differ) + " differ, first " + first);
        }

        // The changed values, written and read (including cut short)
        {
            int differ = 0;

            for (int trial = 0; trial < 200; ++trial)
            {
                std::vector<std::pair<std::string, float>> values;
                juce::MemoryOutputStream theirs;

                for (int i = r.nextInt (6); --i >= 0;)
                {
                    values.emplace_back (trial % 7 == 0 ? std::string ("dry level") : std::to_string (r.nextInt (900)), r.nextFloat() * 2.0f - 0.5f);
                    theirs.writeString (juce::String (values.back().first));
                    theirs.writeFloat (values.back().second);
                }

                const auto ours = hs::encodeChanged (values);
                bool same = ours.size() == theirs.getDataSize() && (ours.empty() || std::memcmp (ours.data(), theirs.getData(), ours.size()) == 0);

                // Read back, cut at any length
                const auto cut = ours.empty() ? (size_t) 0 : (size_t) r.nextInt ((int) ours.size() + 1);
                juce::MemoryInputStream in (ours.data(), cut, false);
                std::vector<std::pair<std::string, float>> read;

                while (! in.isExhausted())
                {
                    auto id = in.readString();
                    auto v = in.readFloat();
                    read.emplace_back (id.toStdString(), v);
                }

                same = same && hs::decodeChanged (ours.data(), cut) == read;
                differ += same ? 0 : 1;
            }

            c.check ("hosted saved form: changed values written and read the same as Tracktion, 200 sets", differ == 0, juce::String (differ) + " differ");
        }

        // Which plug-in a project's device is found as, against Tracktion finding it, in a list
        // with near misses: the same names in other formats, " (64 bit)" names, ids shared by
        // other files, a file named like another plug-in
        {
            auto& list = engine.getPluginManager().knownPluginList;
            const auto savedList = list.createXml();
            list.clear();

            std::vector<host::Description> known;

            auto add = [&] (juce::String format, juce::String name, juce::String file, int uid, int oldUid)
            {
                juce::PluginDescription d;
                d.pluginFormatName = format;
                d.name = name;
                d.descriptiveName = name;
                d.manufacturerName = "Maker";
                d.fileOrIdentifier = file;
                d.uniqueId = uid;
                d.deprecatedUid = oldUid;
                list.addType (d);

                host::Description h;
                h.format = format.toStdString();
                h.name = name.toStdString();
                h.vendor = "Maker";
                h.identifier = file.toStdString();
                h.uniqueId = uid;
                h.deprecatedUid = oldUid;
                known.push_back (h);
            };

            const auto dir = juce::String ("/nowhere/Plug-Ins/");
            const auto sweet = juce::String::fromUTF8 ("S\xc3\xbc\xc3\x9f");
            add ("VST3", "Echo", dir + "VST3/Echo.vst3", 0x1111, 0x2222);
            add ("CLAP", "Echo", dir + "CLAP/Echo.clap", 0x1111, 0x3333);
            add ("AudioUnit", "Echo", "AudioUnit:Effects/aufx,Echo,Mkr1", 0x4444, 0x2222);
            add ("VST3", "Grain (64 bit)", dir + "VST3/Grain.vst3", 0x5555, 0x6666);
            add ("CLAP", "Grain", dir + "CLAP/Grain.clap", 0x7777, 0x6666);
            add ("VST3", "Tape", dir + "VST3/Tape Machine.vst3", 0x8888, 0x9999);
            add ("CLAP", "Machine", dir + "CLAP/Tape.clap", 0xaaaa, 0xbbbb);
            add ("VST3", sweet, dir + "VST3/" + sweet + ".vst3", 0xcccc, 0xdddd);
            add ("VST", "Old", dir + "VST/Old.vst", 0, 0xeeee);
            add ("AudioUnit", "Ring (64-bit)", "AudioUnit:Effects/aufx,Ring,Mkr1", 0, 0);

            // The list keeps the latest added first
            std::reverse (known.begin(), known.end());

            const auto names = juce::StringArray { "Echo", "Grain", "Tape", "Machine", sweet, "Old", "Ring", "Nothing", "" };
            const auto files = juce::StringArray { dir + "VST3/Echo.vst3", dir + "CLAP/Echo.clap", "AudioUnit:Effects/aufx,Echo,Mkr1", dir + "VST3/Grain.vst3",
                                                   dir + "VST3/Tape Machine.vst3", dir + "CLAP/Tape.clap", dir + "VST/Old.vst", dir + "elsewhere/Echo.vst3",
                                                   "AudioUnit:Effects/aufx,Ring,Mkr1", dir + "x.dll", "" };
            const int ids[] { 0, 0x1111, 0x2222, 0x3333, 0x4444, 0x6666, 0x8888, 0x9999, 0xeeee, 0x1234 };

            auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("hosted-matching.tracktionedit"));
            int differ = 0, found = 0, missing = 0;
            juce::String first;

            for (int trial = 0; trial < 400; ++trial)
            {
                hs::SavedPlugin saved;
                saved.name = names[r.nextInt (names.size())].toStdString();
                saved.identifier = files[r.nextInt (files.size())].toStdString();
                saved.uniqueId = ids[r.nextInt (10)];
                saved.deprecatedUid = ids[r.nextInt (10)];

                auto state = te::createValueTree (te::IDs::PLUGIN,
                                                  te::IDs::type, te::ExternalPlugin::xmlTypeName,
                                                  te::IDs::uniqueId, juce::String (hs::toHex (saved.uniqueId)),
                                                  te::IDs::uid, juce::String (hs::toHex (saved.deprecatedUid)),
                                                  te::IDs::filename, juce::String::fromUTF8 (saved.identifier.c_str()),
                                                  te::IDs::name, juce::String::fromUTF8 (saved.name.c_str()),
                                                  te::IDs::manufacturer, "Maker");

                // Tracktion finds it as it's made (none of these can load, so nothing more happens)
                te::ExternalPlugin::Ptr theirs = new te::ExternalPlugin (te::PluginCreationInfo (*edit, state, true));
                const bool theyFound = theirs->desc.pluginFormatName.isNotEmpty();
                const auto ours = hs::findMatching (saved, known);

                const bool same = ours.has_value() == theyFound
                                    && (! theyFound || (theirs->desc.fileOrIdentifier.toStdString() == known[*ours].identifier
                                                         && theirs->desc.pluginFormatName.toStdString() == known[*ours].format
                                                         && theirs->desc.name.toStdString() == known[*ours].name));
                found += theyFound ? 1 : 0;
                missing += theyFound ? 0 : 1;

                if (! same && differ++ == 0)
                    first = juce::String::fromUTF8 (saved.name.c_str()) + " / " + juce::String::fromUTF8 (saved.identifier.c_str()) + " / "
                              + hs::toHex (saved.uniqueId) + " / " + hs::toHex (saved.deprecatedUid) + ": theirs "
                              + (theyFound ? theirs->desc.pluginFormatName + " " + theirs->desc.name : juce::String ("missing")) + ", ours "
                              + (ours ? juce::String (known[*ours].format) + " " + juce::String::fromUTF8 (known[*ours].name.c_str()) : juce::String ("missing"));
            }

            edit.reset();
            list.clear();

            // Tracktion's list put back as Elsewhere's (which the test didn't touch) has it
            juce::ignoreUnused (savedList);
            KnownPlugins::resync();

            c.check ("hosted saved form: a project's plug-in found in the list as Tracktion finds it, 400 tries ("
                       + juce::String (found) + " found, " + juce::String (missing) + " missing)",
                     differ == 0 && found > 100 && missing >= 10, juce::String (differ) + " differ, first " + first);
        }

        // A real plug-in's controls, in each format: the same ids and names as Tracktion gives them
        for (auto& surge : findSurge (engine))
        {
            for (auto* d : { &surge.fx, &surge.synth })
            {
                KnownPlugins::add (*d);
                auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("hosted-controls.tracktionedit"));
                auto plugin = edit->getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, *d);
                auto* ep = dynamic_cast<te::ExternalPlugin*> (plugin.get());
                auto* hosted = ep != nullptr ? hostedPluginOf (ep->getAudioPluginInstance()) : nullptr;
                const auto label = "hosted saved form: " + d->name + "'s controls (" + surge.format + ")";

                if (hosted == nullptr)
                {
                    c.log << "SKIP " << label << ": not hosted by Elsewhere's own hosts" << std::endl;
                    continue;
                }

                std::vector<host::Param> params;

                for (size_t i = 0; i < hosted->getNumParams(); ++i)
                    params.push_back (hosted->getParam (i));

                const auto ours = hs::controlsOf (params);
                const auto theirs = ep->getAutomatableParameters();
                bool same = theirs.size() == (int) ours.size() + 2
                              && theirs[0]->paramID == "dry level" && theirs[1]->paramID == "wet level";
                juce::String first;

                for (size_t i = 0; same && i < ours.size(); ++i)
                {
                    auto* p = theirs[(int) i + 2];
                    same = p->paramID.toStdString() == ours[i].id && p->getParameterName().toStdString() == ours[i].name
                             && ep->getHostedParameterIndexFor (*p) == (int) ours[i].index;

                    if (! same)
                        first = p->paramID + " " + p->getParameterName() + " vs " + juce::String (ours[i].id) + " " + juce::String::fromUTF8 (ours[i].name.c_str());
                }

                c.check (label + ": the same ids and names as Tracktion's, " + juce::String (ours.size()) + " controls", same && ours.size() > 10,
                         juce::String (theirs.size()) + " vs " + juce::String (ours.size() + 2) + (first.isEmpty() ? juce::String() : ", " + first));
            }
        }
    }

    //==============================================================================
    /** A hosted plug-in made as Elsewhere's own type, against Tracktion's: the same controls,
        what it saves the same as Tracktion's saves, and each opening what the other saved with
        every control where it was. */
    void hostedTypeAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        // A device's saved attributes, without its id (each edit gives its own)
        auto attributesOf = [] (const juce::ValueTree& v)
        {
            std::map<juce::String, juce::String> a;

            for (int i = 0; i < v.getNumProperties(); ++i)
                if (auto name = v.getPropertyName (i); name != te::IDs::id)
                {
                    const auto& value = v[name];
                    a[name.toString()] = value.isBinaryData() ? "binary " + juce::String::toHexString (value.getBinaryData()->getData(), (int) value.getBinaryData()->getSize())
                                                              : value.toString();
                }

            return a;
        };

        auto describeDifference = [] (const std::map<juce::String, juce::String>& a, const std::map<juce::String, juce::String>& b)
        {
            juce::StringArray d;

            for (auto& [k, v] : a)
                if (auto i = b.find (k); i == b.end() || i->second != v)
                    d.add (k + (i == b.end() ? " missing" : " differs"));

            for (auto& [k, v] : b)
                if (a.count (k) == 0)
                    d.add (k + " extra");

            return d.joinIntoString (", ");
        };

        for (auto& surge : findSurge (engine))
        {
            for (auto* d : { &surge.fx, &surge.synth })
            {
                KnownPlugins::add (*d);
                const auto label = "own-type hosted " + d->name + " (" + surge.format + ")";

                // Made, set and saved by each
                auto make = [&] (bool own, te::Edit& edit) -> te::Plugin::Ptr
                {
                    HostedPlugin::setOnForTests (own);
                    auto p = edit.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, *d);
                    HostedPlugin::setOnForTests (std::nullopt);

                    if (p == nullptr)
                        return {};

                    auto params = p->getAutomatableParameters();

                    if (params.size() > 6)
                    {
                        params[0]->setParameter (0.25f, juce::sendNotification);
                        params[1]->setParameter (0.8f, juce::sendNotification);
                        params[3]->setParameter (0.3f, juce::sendNotification);
                        params[6]->setParameter (0.65f, juce::sendNotification);
                    }

                    p->flushPluginStateToValueTree();
                    return p;
                };

                auto theirEdit = te::createEmptyEdit (engine, outDir.getChildFile ("hosted-type-tracktion.tracktionedit"));
                auto ownEdit = te::createEmptyEdit (engine, outDir.getChildFile ("hosted-type-own.tracktionedit"));
                auto theirs = make (false, *theirEdit);
                auto ours = make (true, *ownEdit);
                auto* own = dynamic_cast<HostedPlugin*> (ours.get());

                if (! c.check (label + ": made as Elsewhere's own type, and as Tracktion's when it's off",
                               own != nullptr && own->getHostedPlugin() != nullptr && dynamic_cast<te::ExternalPlugin*> (theirs.get()) != nullptr))
                    continue;

                // The same controls
                auto theirParams = theirs->getAutomatableParameters();
                auto ourParams = ours->getAutomatableParameters();
                bool sameControls = theirParams.size() == ourParams.size();

                for (int i = 0; sameControls && i < ourParams.size(); ++i)
                    sameControls = theirParams[i]->paramID == ourParams[i]->paramID && theirParams[i]->getParameterName() == ourParams[i]->getParameterName()
                                     && theirParams[i]->getCurrentValue() == ourParams[i]->getCurrentValue();

                c.check (label + ": the same controls, ids, names and values as Tracktion's (" + juce::String (ourParams.size()) + ")", sameControls);

                // What it saves
                const auto theirSaved = attributesOf (theirs->state), ourSaved = attributesOf (ours->state);
                c.check (label + ": saved the same as Tracktion's saves it (" + juce::String ((int) ourSaved.size()) + " attributes)",
                         theirSaved == ourSaved, describeDifference (theirSaved, ourSaved));

                // Each opening what the other saved, with every control where it was
                auto open = [&] (bool own, te::Edit& edit, const juce::ValueTree& saved) -> te::Plugin::Ptr
                {
                    auto copy = saved.createCopy();
                    copy.removeProperty (te::IDs::id, nullptr);
                    HostedPlugin::setOnForTests (own);
                    auto p = edit.getPluginCache().getOrCreatePluginFor (copy);
                    HostedPlugin::setOnForTests (std::nullopt);
                    return p;
                };

                // Which controls differ (none for the same)
                auto differing = [] (te::Plugin* a, te::Plugin* b) -> juce::String
                {
                    if (a == nullptr || b == nullptr)
                        return "not made";

                    auto pa = a->getAutomatableParameters(), pb = b->getAutomatableParameters();

                    if (pa.size() != pb.size())
                        return juce::String (pa.size()) + " vs " + juce::String (pb.size()) + " controls";

                    juce::StringArray d;

                    for (int i = 0; i < pa.size(); ++i)
                        if (pa[i]->getCurrentValue() != pb[i]->getCurrentValue())
                            d.add (pa[i]->paramID + " " + juce::String (pa[i]->getCurrentValue(), 4) + "/" + juce::String (pb[i]->getCurrentValue(), 4));

                    return d.size() <= 4 ? d.joinIntoString (", ") : juce::String (d.size()) + " differ, " + d[0] + ", " + d[1];
                };

                // Against what Tracktion's own type does opening its own save (a plug-in that
                // takes its controls as it plays may not have them in what it saved yet)
                auto ownOpened = open (true, *ownEdit, theirs->state);
                auto theirOpened = open (false, *theirEdit, ours->state);
                auto theirsAgain = open (false, *theirEdit, theirs->state);

                const auto ownDiff = differing (ownOpened.get(), theirsAgain.get());
                const auto theirDiff = differing (theirOpened.get(), theirsAgain.get());
                c.check (label + ": opens what Tracktion's saved with every control where Tracktion's has it",
                         dynamic_cast<HostedPlugin*> (ownOpened.get()) != nullptr && ownDiff.isEmpty(), ownDiff);
                c.check (label + ": and Tracktion's opens what it saved the same way",
                         dynamic_cast<te::ExternalPlugin*> (theirOpened.get()) != nullptr && theirDiff.isEmpty(), theirDiff);

                if (ownOpened != nullptr && theirsAgain != nullptr)
                {
                    ownOpened->flushPluginStateToValueTree();
                    theirsAgain->flushPluginStateToValueTree();
                    const auto again = attributesOf (ownOpened->state), theirAgain = attributesOf (theirsAgain->state);
                    c.check (label + ": and saves it again as Tracktion's does", again == theirAgain, describeDifference (theirAgain, again));
                }

                // Missing: kept as it was, every attribute, and saved again the same
                {
                    auto missingState = theirs->state.createCopy();
                    missingState.setProperty (te::IDs::filename, "/nowhere/Gone.vst3", nullptr);
                    missingState.setProperty (te::IDs::name, "Gone", nullptr);
                    missingState.setProperty (te::IDs::uniqueId, "7777777", nullptr);
                    missingState.setProperty (te::IDs::uid, "7777777", nullptr);
                    auto missing = open (true, *ownEdit, missingState);
                    const auto before = attributesOf (missing != nullptr ? missing->state : juce::ValueTree());

                    if (missing != nullptr)
                        missing->flushPluginStateToValueTree();

                    c.check (label + ": one that's missing is shown missing, and kept as the project has it",
                             dynamic_cast<HostedPlugin*> (missing.get()) != nullptr && missing->isMissing()
                               && attributesOf (missing->state) == before && before.count ("state") == 1);
                }
            }
        }
    }

    //==============================================================================
    /** The plug-in list as Elsewhere keeps it (engine/PluginList.h), against JUCE's: each reads
        what the other wrote, the same plug-ins with every detail, and Elsewhere's keeps its order
        across saving and opening again, where JUCE's turns it round each time. */
    void pluginListAgainstJuce (Checks& c)
    {
        juce::Random rng (1512);
        juce::StringArray names;

        for (auto* n : { "Surge XT", "Échos", "Delay (64 bit)", "シンセ", "a&b <c> \"d\"", "", "Tab\tName", "Synth 10" })
            names.add (juce::String::fromUTF8 (n));
        juce::KnownPluginList theirs;
        engine::plugins::List ours;

        for (int i = 0; i < 300; ++i)
        {
            juce::PluginDescription d;
            d.name = names[rng.nextInt (names.size())] + (rng.nextBool() ? juce::String (i) : juce::String());
            d.descriptiveName = rng.nextInt (4) == 0 ? d.name + " (longer)" : d.name;
            d.pluginFormatName = juce::StringArray { "VST3", "CLAP", "AudioUnit" }[rng.nextInt (3)];
            d.category = rng.nextBool() ? "Instrument|Synth" : "Fx|Delay";
            d.manufacturerName = rng.nextBool() ? juce::String ("Maker") : juce::String::fromUTF8 ("Fabricant ü");
            d.version = juce::String (rng.nextInt (5)) + "." + juce::String (rng.nextInt (20));
            d.fileOrIdentifier = d.pluginFormatName == "AudioUnit" ? "AudioUnit:Synths/aumu," + juce::String (i) + ",Mkr" : "/Library/Plug-Ins/" + juce::String (i % 50) + juce::String::fromUTF8 (" ü.bundle");
            d.uniqueId = rng.nextInt();
            d.deprecatedUid = rng.nextBool() ? rng.nextInt() : 0;
            d.isInstrument = rng.nextBool();
            d.lastFileModTime = juce::Time (rng.nextInt64() >> (rng.nextInt (40)));
            d.lastInfoUpdateTime = juce::Time (rng.nextBool() ? juce::Time::currentTimeMillis() : -rng.nextInt (1000));
            d.numInputChannels = rng.nextInt (20) - 2;
            d.numOutputChannels = rng.nextInt (20);
            d.hasSharedContainer = rng.nextInt (5) == 0;
            d.hasARAExtension = rng.nextInt (5) == 0;
            theirs.addType (d);
            ours.add (KnownPlugins::fromJuce (d));
        }

        for (int i = 0; i < 5; ++i)
        {
            theirs.addToBlacklist ("/Broken " + juce::String (i) + ".vst3");
            ours.setFailed (("/Broken " + juce::String (i) + ".vst3").toStdString(), true);
        }

        auto sameDescriptions = [] (const juce::Array<juce::PluginDescription>& a, const juce::Array<juce::PluginDescription>& b, bool reversed)
        {
            if (a.size() != b.size())
                return false;

            for (int i = 0; i < a.size(); ++i)
                if (! a[i].createXml()->isEquivalentTo (b[reversed ? b.size() - 1 - i : i].createXml().get(), false))
                    return false;

            return true;
        };

        // Theirs is in reverse order of adding; ours in the order added
        auto theirTypes = theirs.getTypes();

        // JUCE reading Elsewhere's
        juce::KnownPluginList readByJuce;

        if (auto xml = juce::parseXML (engine::Xml::write (*ours.toSaved())))
            readByJuce.recreateFromXml (*xml);

        juce::Array<juce::PluginDescription> oursAsJuce;

        for (auto& e : ours.entries())
            oursAsJuce.add (KnownPlugins::toJuce (e));

        c.check ("plug-in list: JUCE reads what Elsewhere saves, every plug-in and detail (" + juce::String (oursAsJuce.size()) + ")",
                 sameDescriptions (oursAsJuce, readByJuce.getTypes(), true) && readByJuce.getBlacklistedFiles().size() == 5);

        // Elsewhere reading JUCE's
        auto theirXml = theirs.createXml();
        auto node = engine::Xml::read (theirXml->toString().toStdString());
        auto readByUs = node != nullptr ? engine::plugins::List::fromSaved (*node) : engine::plugins::List();
        juce::Array<juce::PluginDescription> readAsJuce;

        for (auto& e : readByUs.entries())
            readAsJuce.add (KnownPlugins::toJuce (e));

        c.check ("plug-in list: Elsewhere reads what JUCE saves, in its order, every plug-in and detail",
                 sameDescriptions (theirTypes, readAsJuce, false) && readByUs.failed().size() == 5);

        // The same text
        {
            auto ourText = engine::Xml::write (*ours.toSaved());
            juce::KnownPluginList fromOurs;

            if (auto xml = juce::parseXML (ourText))
                fromOurs.recreateFromXml (*xml);

            // JUCE's, given ours in reverse so it holds them in our order, writes the same
            juce::KnownPluginList ordered;

            for (int i = oursAsJuce.size(); --i >= 0;)
                ordered.addType (oursAsJuce[i]);

            for (auto& id : ours.failed())
                ordered.addToBlacklist (juce::String::fromUTF8 (id.c_str()));

            auto theirsOrdered = ordered.createXml();
            c.check ("plug-in list: saved as JUCE saves the same list, element for element",
                     theirsOrdered != nullptr && juce::parseXML (ourText) != nullptr && theirsOrdered->isEquivalentTo (juce::parseXML (ourText).get(), false));
        }

        // Saved and opened again, three times
        {
            auto l = ours;

            for (int i = 0; i < 3; ++i)
                l = engine::plugins::List::fromSaved (*engine::Xml::read (engine::Xml::write (*l.toSaved())));

            juce::KnownPluginList j;
            j.recreateFromXml (*theirs.createXml());
            const auto firstOnce = j.getTypes()[0].createIdentifierString();
            j.recreateFromXml (*j.createXml());

            c.check ("plug-in list: Elsewhere's keeps its order when it's saved and opened again",
                     l == ours);
            c.check ("plug-in list: where JUCE's turns round each time (which a project's plug-in it finds could change with)",
                     j.getTypes()[0].createIdentifierString() != firstOnce);
        }
    }

    /** For what doesn't play the same twice: checks the engine's is as loud as Tracktion's, starts
        sounding at the same time and isn't silent. */
    void checkAlike (Checks& c, const juce::String& label, const std::vector<std::vector<float>>& expected,
                     const std::vector<std::vector<float>>& got, double sampleRate)
    {
        const auto length = std::min ({ expected[0].size(), expected[1].size(), got[0].size(), got[1].size() });

        auto measure = [length] (const std::vector<std::vector<float>>& x, float& peak, double& rms, int& onset)
        {
            peak = 0.0f;
            onset = -1;
            double sum = 0.0;

            for (size_t i = 0; i < length; ++i)
                for (size_t ch = 0; ch < 2; ++ch)
                {
                    const auto v = std::abs (x[ch][i]);
                    peak = std::max (peak, v);
                    sum += (double) v * v;

                    if (onset < 0 && v > 1.0e-4f)
                        onset = (int) i;
                }

            rms = std::sqrt (sum / (double) std::max<size_t> (1, length * 2));
        };

        float peakA = 0.0f, peakB = 0.0f;
        double rmsA = 0.0, rmsB = 0.0;
        int onsetA = -1, onsetB = -1;
        measure (expected, peakA, rmsA, onsetA);
        measure (got, peakB, rmsB, onsetB);

        const auto decibels = rmsA > 0.0 && rmsB > 0.0 ? 20.0 * std::log10 (rmsB / rmsA) : 100.0;
        const auto apart = std::abs (onsetA - onsetB) / sampleRate * 1000.0;

        c.check (label + ": as loud as Tracktion's, starting at the same time (peak " + juce::String (peakA, 3) + ")",
                 peakA > 0.01f && peakB > 0.01f && onsetA >= 0 && onsetB >= 0 && std::abs (decibels) < 1.0 && apart < 10.0,
                 juce::String (decibels, 2) + " dB apart, starting " + juce::String (apart, 1) + " ms apart");
    }

    /** How alike two sounds are in how loud they are when (each one's loudness every 5 ms,
        lined up as well as it can be, from -1 to 1), and how far apart they were for that:
        positive where `expected` comes earlier. A stretcher started another way keeps other
        phases, so stretched sound is compared this way rather than sample by sample. */
    double alikeInLoudness (const std::vector<std::vector<float>>& expected, const std::vector<std::vector<float>>& got,
                            double sampleRate, int& lagSamples)
    {
        const auto numChannels = std::min (expected.size(), got.size());
        size_t length = std::numeric_limits<size_t>::max();

        for (size_t ch = 0; ch < numChannels; ++ch)
            length = std::min ({ length, expected[ch].size(), got[ch].size() });

        const int window = (int) (0.005 * sampleRate);
        auto envelope = [&] (const std::vector<std::vector<float>>& x)
        {
            std::vector<double> e (numChannels == 0 ? 0 : length / (size_t) window, 0.0);

            for (size_t w = 0; w < e.size(); ++w)
            {
                double sum = 0.0;

                for (size_t ch = 0; ch < numChannels; ++ch)
                    for (size_t i = w * (size_t) window; i < (w + 1) * (size_t) window; ++i)
                        sum += (double) x[ch][i] * x[ch][i];

                e[w] = std::sqrt (sum / ((double) numChannels * window));
            }

            return e;
        };

        const auto envA = envelope (expected), envB = envelope (got);

        auto alikeAt = [&] (int lag)
        {
            double ma = 0.0, mb = 0.0;
            int n = 0;

            for (size_t i = 0; i < envB.size(); ++i)
                if (const auto j = (int64_t) i - lag; j >= 0 && j < (int64_t) envA.size())
                    ma += envA[(size_t) j], mb += envB[i], ++n;

            if (n == 0)
                return 0.0;

            ma /= n;
            mb /= n;
            double sum = 0.0, na = 0.0, nb = 0.0;

            for (size_t i = 0; i < envB.size(); ++i)
                if (const auto j = (int64_t) i - lag; j >= 0 && j < (int64_t) envA.size())
                {
                    const auto a = envA[(size_t) j] - ma, b = envB[i] - mb;
                    sum += a * b;
                    na += a * a;
                    nb += b * b;
                }

            return na > 0.0 && nb > 0.0 ? sum / std::sqrt (na * nb) : 0.0;
        };

        const auto most = (int) (0.1 * sampleRate) / window;
        int best = 0;
        double bestAlike = alikeAt (0);

        for (int lag = -most; lag <= most; ++lag)
            if (const auto a = alikeAt (lag); a > bestAlike)
                bestAlike = a, best = lag;

        lagSamples = best * window;
        return bestAlike;
    }

    /** A song with audio stretched as it plays: the engine feeds its stretcher as far ahead as
        it needs at the speed it's going, so the clip's beats land on the song's, where
        Tracktion's land early when slowed down and late when sped up, by however much each
        tempo, loop and launch has it. So it's checked as loud as Tracktion's, how alike it is
        noted; whether it's on the beat is checked against stretched files and in CoreTests. */
    void checkSameSound (Checks& c, const juce::String& label, const std::vector<std::vector<float>>& expected,
                         const std::vector<std::vector<float>>& got, double sampleRate)
    {
        double ea = 0.0, eb = 0.0;

        for (size_t ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < std::min (expected[ch].size(), got[ch].size()); ++i)
            {
                ea += (double) expected[ch][i] * expected[ch][i];
                eb += (double) got[ch][i] * got[ch][i];
            }

        int lag = 0;
        const auto alike = alikeInLoudness (expected, got, sampleRate, lag);
        const auto decibels = ea > 0.0 && eb > 0.0 ? 10.0 * std::log10 (eb / ea) : 100.0;
        c.check (label + ": as loud as Tracktion's, its audio stretched on the beat where Tracktion's isn't",
                 std::abs (decibels) < 1.0,
                 juce::String (decibels, 2) + " dB apart; " + juce::String (alike, 3) + " alike in how loud, when, lined up best with Tracktion's "
                   + juce::String (std::abs (lag) / sampleRate * 1000.0, 1) + " ms " + (lag > 0 ? "earlier" : (lag < 0 ? "later" : "")));
    }

    /** A song whose sends' levels move: the engine glides each new level in over 15 ms where
        Tracktion steps to it at the start of a block, so the two differ, but only a little. */
    void checkGlides (Checks& c, const juce::String& label, bool sameLength, int firstDifference, float largest, float peak)
    {
        c.check (label + ": close to Tracktion's, its sends gliding where Tracktion's step (peak " + juce::String (peak, 3) + ")",
                 sameLength && peak > 0.001f && firstDifference >= 0 && largest < 0.03f * peak,
                 juce::String (sameLength ? "" : "not as long; ") + (firstDifference < 0 ? "the same to the bit"
                     : "first differs at " + juce::String (firstDifference) + ", by up to " + juce::String (largest, 9)));
    }

    void makeCurvesReady (te::Edit&);

    //==============================================================================
    /** An engine with a pretend audio interface (no inputs, two outputs), pumped a buffer at a
        time, as the device layer's callback would. */
    struct LiveRig
    {
        struct Behaviour : public ElsewhereEngineBehaviour
        {
            Behaviour() : ElsewhereEngineBehaviour (false) {}
            bool addSystemAudioIODeviceTypes() override     { return false; }
            void createAudioIODeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>&) override {}
        };

        /** Runs renders (a track's freeze, say) straight through, with no progress bar. */
        struct Interface : public te::UIBehaviour
        {
            void runTaskWithProgressBar (te::ThreadPoolJobWithProgress& job) override
            {
                while (job.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
                {}
            }
        };

        LiveRig (double sampleRate, int block, int inputChannels = 0, int outputChannels = 2)
            : rate (sampleRate), blockSize (block), outputs (std::max (2, outputChannels)),
              engine ("Elsewhere Live Test", std::make_unique<Interface>(), std::make_unique<Behaviour>()),
              hosted (engine.getDeviceManager().getHostedAudioDeviceInterface())
        {
            te::HostedAudioDeviceInterface::Parameters params;
            params.sampleRate = rate;
            params.blockSize = blockSize;
            params.inputChannels = inputChannels;
            params.outputChannels = outputs;
            hosted.initialise (params);
            hosted.prepareToPlay (rate, blockSize);
            engine.getDeviceManager().dispatchPendingUpdates();
        }

        ~LiveRig()
        {
            engine.getDeviceManager().deviceManager.closeAudioDevice();
            engine.getDeviceManager().removeHostedAudioDeviceInterface();
        }

        /** What else a song played live is given. */
        struct Extras
        {
            /** Once it's connected to the devices, before it plays: inputs routed, say. */
            std::function<void (te::Edit&)> connected;

            /** Starts it, in place of playing: recording, say. */
            std::function<void (Playback&)> start;

            /** Fills each block's input (sound and MIDI) before it plays. */
            std::function<void (int block, juce::AudioBuffer<float>&, juce::MidiBuffer&)> feed;

            /** Captures what was played on the MIDI inputs once it's played, before it stops.
                (No initialiser, so the class's own default argument can make one: it starts false
                in every brace-made Extras.) */
            bool capture;
        };

        /** A note in a clip that was recorded or captured. */
        struct Note
        {
            juce::String clip;
            int pitch = 0, velocity = 0;
            double start = 0.0, length = 0.0;     ///< in beats, in the clip
        };

        static void addNotes (std::vector<Note>& notes, te::Clip& clip)
        {
            // Every take, each named with its clip and where the clip is
            if (auto* m = dynamic_cast<te::MidiClip*> (&clip))
            {
                const auto where = clip.getName() + " from " + juce::String (clip.getPosition().getStart().inSeconds(), 4)
                                     + " to " + juce::String (clip.getPosition().getEnd().inSeconds(), 4);
                const auto takes = std::max (1, m->getNumTakes (false));

                for (int take = 0; take < takes; ++take)
                    if (auto* list = takes > 1 ? m->getTakeSequence (take) : &m->getSequence())
                        for (auto* n : list->getNotes())
                            notes.push_back ({ where + (takes > 1 ? ", take " + juce::String (take + 1) : juce::String()),
                                               n->getNoteNumber(), n->getVelocity(),
                                               n->getStartBeat().inBeats(), n->getLengthBeats().inBeats() });
            }
        }

        /** A recorded clip's takes: the files, each once (Tracktion listed the recorded file
            twice when it cut a loop recording into takes), and how many times one was listed again. */
        static juce::String describeTakes (te::WaveAudioClip& w)
        {
            if (! w.hasAnyTakes())
                return ", no takes";

            juce::StringArray files;

            for (auto& ref : w.getTakes())
                files.add (te::SourceFileReference::findFileFromString (w.edit, ref.toString()).getFileName());

            const auto listed = files.size();
            files.removeDuplicates (false);
            return ", takes " + files.joinIntoString (", ")
                     + (listed > files.size() ? " (" + juce::String (listed - files.size()) + " listed again)" : juce::String());
        }

        /** Plays a song live from a place for a while, on the engine or on Tracktion, and
            returns what came out. */
        std::vector<std::vector<float>> play (const std::function<void (te::Edit&)>& make, const juce::File& file,
                                              const juce::File& audioFolder, double from, double seconds,
                                              bool onEngine, bool& playedOnEngine, juce::String& whyNot,
                                              const Extras& extras = {})
        {
            const bool wasOwn = engine::isOwn();
            engine::setOwn (onEngine);

            std::vector<std::vector<float>> out ((size_t) outputs);
            sentMidi.clear();
            file.getParentDirectory().createDirectory();
            const auto startedAt = juce::Time::getCurrentTime() - juce::RelativeTime::seconds (1.0);
            {
            auto edit = te::createEmptyEdit (engine, file);
            edit->filePathResolver = [audioFolder] (const juce::String& path)
            {
                return juce::File::isAbsolutePath (path) ? juce::File (path) : audioFolder.getChildFile (juce::File::createFileWithoutCheckingPath (path).getFileName());
            };
            make (*edit);
            makeCurvesReady (*edit);

            // Stretched clips' files made first, so both play the same thing
            for (int i = 0; i < 1200; ++i)
            {
                bool busy = false;

                for (auto t : te::getAudioTracks (*edit))
                    for (auto* c : t->getClips())
                        if (auto* a = dynamic_cast<te::AudioClipBase*> (c))
                            busy = busy || a->isGeneratingPlaybackFile();

                if (! busy)
                    break;

                juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            }

            Playback playback (*edit);
            Playback::Watch heard (*edit, nullptr);
            int heardRecordings = 0, heardClipCount = 0;
            heard.onRecordingFinished = [&] (te::EditItemID, const juce::ReferenceCountedArray<te::Clip>& clips)
            {
                ++heardRecordings;
                heardClipCount += clips.size();
            };
            playback.connect();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

            if (extras.connected)
            {
                extras.connected (*edit);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            }

            const auto blocksBefore = engine::LivePlayback::getNumBlocksPlayed();
            const auto clicksBefore = engine::LivePlayback::getNumClickBlocksPlayed();
            const auto timedBefore = engine::LivePlayback::getNumTimedBlocks();
            const auto clockedBefore = engine::LivePlayback::getNumClockedBlocks();
            const auto hostedBefore = engine::LivePlayback::getNumHostedBlocks();
            const auto clockDifferencesBefore = engine::LivePlayback::getNumClockDifferences();
            const auto takesBefore = engine::Recording::getNumTakesStarted();
            const auto midiTakesBefore = engine::Recording::getNumMidiTakesStarted();
            const auto midiKeptBefore = engine::Recording::getNumMidiMessagesKept();
            const auto laidOutBefore = engine::Recording::getNumTakesLaidOut() + engine::Recording::getNumMidiTakesLaidOut();
            const auto putInBefore = engine::Recording::getNumTakesPutIn();
            const auto launchBlocksBefore = engine::Launching::getNumBlocksAdvanced();
            const auto slotBlocksBefore = engine::Session::getNumSlotBlocks();
            std::set<te::EditItemID> clipsBefore;

            for (auto t : te::getAudioTracks (*edit))
                for (auto* clip : t->getClips())
                    clipsBefore.insert (clip->itemID);

            playback.setPosition (te::TimePosition::fromSeconds (from));

            if (extras.start)
                extras.start (playback);
            else
                playback.play();

            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

            juce::AudioBuffer<float> buffer (outputs, blockSize);
            juce::MidiBuffer midi;
            const auto numBlocks = (int) std::ceil (seconds * rate / blockSize);

            for (int b = 0; b < numBlocks; ++b)
            {
                buffer.clear();
                midi.clear();

                if (extras.feed)
                    extras.feed (b, buffer, midi);

                hosted.processBlock (buffer, midi);

                for (auto m : midi)
                    sentMidi.push_back ({ b * blockSize + m.samplePosition,
                                          std::vector<std::uint8_t> (m.data, m.data + m.numBytes) });

                for (int ch = 0; ch < outputs; ++ch)
                    out[(size_t) ch].insert (out[(size_t) ch].end(), buffer.getReadPointer (ch), buffer.getReadPointer (ch) + blockSize);
            }

            // It played on the engine if the engine both says it can and played every block
            playedOnEngine = engine::LivePlayback::playsOnEngine (*edit, &whyNot)
                              && engine::LivePlayback::getNumBlocksPlayed() - blocksBefore >= numBlocks;

            if (! playedOnEngine && whyNot.isEmpty())
                whyNot = "the engine played " + juce::String (engine::LivePlayback::getNumBlocksPlayed() - blocksBefore)
                           + " of " + juce::String (numBlocks) + " blocks";

            clickBlocks = engine::LivePlayback::getNumClickBlocksPlayed() - clicksBefore;
            workers = engine::LivePlayback::getWorkers (*edit);
            timedBlocks = engine::LivePlayback::getNumTimedBlocks() - timedBefore;
            clockedBlocks = engine::LivePlayback::getNumClockedBlocks() - clockedBefore;
            hostedBlocks = engine::LivePlayback::getNumHostedBlocks() - hostedBefore;
            whyNotWhole = engine::LivePlayback::whyNotWhole (*edit);
            clockDifferences = engine::LivePlayback::getNumClockDifferences() - clockDifferencesBefore;
            engineSyncPoint = engine::LivePlayback::syncPointOf (*edit);
            blocksPlayed = numBlocks;
            capturedNotes.clear();

            if (extras.capture)
                for (auto* clip : MidiCapture::capture (*edit))
                    addNotes (capturedNotes, *clip);

            playback.stopAndDisconnect();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

            // What was recorded: the clips it made, and the files they play
            engineTakes = engine::Recording::getNumTakesStarted() - takesBefore;
            engineMidiTakes = engine::Recording::getNumMidiTakesStarted() - midiTakesBefore;
            engineMidiKept = engine::Recording::getNumMidiMessagesKept() - midiKeptBefore;
            engineLaidOut = engine::Recording::getNumTakesLaidOut() + engine::Recording::getNumMidiTakesLaidOut() - laidOutBefore;
            enginePutIn = engine::Recording::getNumTakesPutIn() - putInBefore;
            heardFinished = heardRecordings;
            heardClips = heardClipCount;
            launchBlocks = engine::Launching::getNumBlocksAdvanced() - launchBlocksBefore;
            slotBlocks = engine::Session::getNumSlotBlocks() - slotBlocksBefore;
            recordedClips.clear();
            recordedNotes.clear();
            songNotes.clear();
            recordings.clear();
            recordingBytes.clear();

            for (auto t : te::getAudioTracks (*edit))
                for (auto* clip : t->getClips())
                    if (! extras.capture)
                        addNotes (clipsBefore.contains (clip->itemID) ? songNotes : recordedNotes, *clip);

            for (auto t : te::getAudioTracks (*edit))
                for (auto* clip : t->getClips())
                    if (auto* w = dynamic_cast<te::WaveAudioClip*> (clip))
                        if (! clipsBefore.contains (clip->itemID))
                            recordedClips.add (t->getName() + " " + clip->getName() + " from " + juce::String (clip->getPosition().getStart().inSeconds(), 6)
                                                + " to " + juce::String (clip->getPosition().getEnd().inSeconds(), 6)
                                                + " playing from " + juce::String (clip->getPosition().getOffset().inSeconds(), 6)
                                                + describeTakes (*w));

            auto files = file.getParentDirectory().findChildFiles (juce::File::findFiles, true, "*.wav");
            files.sort();
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();

            for (auto& f : files)
            {
                if (f.getLastModificationTime() < startedAt || f.isAChildOf (audioFolder))
                    continue;

                std::vector<std::vector<float>> samples;

                if (std::unique_ptr<juce::AudioFormatReader> reader { formats.createReaderFor (f) })
                {
                    juce::AudioBuffer<float> all ((int) reader->numChannels, (int) reader->lengthInSamples);
                    reader->read (&all, 0, (int) reader->lengthInSamples, 0, true, true);

                    for (int ch = 0; ch < all.getNumChannels(); ++ch)
                        samples.emplace_back (all.getReadPointer (ch), all.getReadPointer (ch) + all.getNumSamples());
                }

                recordings.push_back ({ f.getRelativePathFrom (file.getParentDirectory()), std::move (samples) });
                juce::MemoryBlock bytes;
                f.loadFileAsData (bytes);
                recordingBytes.push_back (std::move (bytes));
            }
            }

            engine::setOwn (wasOwn);
            return out;
        }

        double rate;
        int blockSize;
        int outputs;
        int64_t clickBlocks = 0;    ///< how many blocks the engine's click played, the last time
        std::vector<std::pair<int, std::vector<std::uint8_t>>> sentMidi;   ///< what the MIDI output sent, the last time: each message's sample from the start
        int64_t timedBlocks = 0;    ///< how many blocks the engine kept time for, the last time
        int64_t hostedBlocks = 0;   ///< blocks the engine played whole, in place of Tracktion's graph
        juce::String whyNotWhole;   ///< and why it didn't, if it didn't
        int64_t clockedBlocks = 0, clockDifferences = 0;   ///< blocks the engine's clock kept, and Tracktion worked out otherwise
        std::optional<engine::SyncPoint> engineSyncPoint;  ///< where the engine's clock had the song at the end
        std::pair<int, int> workers;    ///< the engine's workers, and how many ran in real time, the last time
        int64_t blocksPlayed = 0;   ///< how many blocks were played, the last time
        int engineTakes = 0;        ///< how many takes the engine recorded, the last time
        int engineMidiTakes = 0;    ///< how many MIDI takes the engine recorded, the last time
        int64_t engineMidiKept = 0; ///< how many messages the engine kept to be captured, the last time
        int engineLaidOut = 0;      ///< how many takes, audio and MIDI, the engine placed, the last time
        int enginePutIn = 0;        ///< how many audio takes the engine put in the song itself, the last time
        int heardFinished = 0, heardClips = 0;  ///< recordings the app heard had finished, and the clips they made
        int64_t launchBlocks = 0;   ///< how many blocks the engine's launch handles were moved on through Tracktion, the last time
        int64_t slotBlocks = 0;     ///< how many blocks the engine played Session clips for, the last time
        std::vector<Note> recordedNotes, capturedNotes;   ///< the notes recorded, and captured, the last time
        std::vector<Note> songNotes;    ///< the notes in the clips that were there before, the last time
        juce::StringArray recordedClips;    ///< the recorded clips, described, the last time
        std::vector<std::pair<juce::String, std::vector<std::vector<float>>>> recordings;  ///< the recorded files, the last time
        std::vector<juce::MemoryBlock> recordingBytes;     ///< and what's in them
        te::Engine engine;
        te::HostedAudioDeviceInterface& hosted;
    };

    //==============================================================================
    /** Songs rendered by Tracktion and by the engine, which should come out the same to the bit. */
    /** Curves made just now are read from once their iterators catch up, which happens a
        moment later on the message thread; a project that's open has long since done so. */
    void makeCurvesReady (te::Edit& edit)
    {
        for (auto ap : edit.getAllAutomatableParams (true))
            ap->updateStream();
    }

    void songsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("songs");
        folder.createDirectory();

        struct Case
        {
            juce::String name;
            std::function<void (te::Edit&)> make;
            double seconds = 4.0, tail = 0.0, start = 0.0;
            double sampleRate = 48000.0;
            int blockSize = 512;
            bool alike = false;   // only alike: the same loudness, starting at the same time
            bool glides = false;  // its sends' levels move: the engine glides them where Tracktion's step, so it's close, not the same
            bool stretches = false;   // audio stretched as it plays: the engine's on the beat where Tracktion's isn't, so it's the same sound, not the same to the bit
            bool mirrored = false;    // the engine reads the song from its own copy of it, as it does in the app (otherwise MIDI clips come from Tracktion's)
            bool freeRuns = false;    // an LFO runs on its own time, so live it's wherever it had got to by the time play starts: only its renders are compared
            bool ownHostedType = false;   // its hosted plug-ins made as Elsewhere's own type for the engine (Tracktion's still for Tracktion)

            /** For one Tracktion renders wrongly: what it should sound like, made for Tracktion
                to render in its place (otherwise Tracktion renders the song as it's made). */
            std::function<void (te::Edit&)> asItShouldPlay;

            /** The tracks rendered, as a bounce picks them (otherwise all of them). */
            std::function<juce::Array<te::Track*> (te::Edit&)> rendered;

            /** Played live: what's done before each block (the song edited as it plays, say). */
            std::function<void (int block)> asItPlays;
        };

        auto add = [] (te::Track& t, const char* type) -> te::Plugin::Ptr
        {
            auto p = t.edit.getPluginCache().createNewPlugin (type, {});
            t.pluginList.insertPlugin (p, -1, nullptr);
            return p;
        };

        auto addAtStart = [] (te::Track& t, const char* type) -> te::Plugin::Ptr
        {
            auto p = t.edit.getPluginCache().createNewPlugin (type, {});
            t.pluginList.insertPlugin (p, 0, nullptr);
            return p;
        };

        auto notes = [] (te::AudioTrack& t, double from, double to, int root, int seed, bool controllers = false)
        {
            auto clip = t.insertMIDIClip ("notes", { te::TimePosition::fromSeconds (from), te::TimePosition::fromSeconds (to) }, nullptr);

            if (clip == nullptr)
                return clip;

            std::mt19937 rng ((unsigned) seed);
            auto& seq = clip->getSequence();

            for (int n = 0; n < 14; ++n)
            {
                const auto beat = n * 0.5 + (double) (rng() % 4) * 0.125;
                seq.addNote (root + (int) (rng() % 12), te::BeatPosition::fromBeats (beat),
                             te::BeatDuration::fromBeats (0.25 + (double) (rng() % 5) * 0.25), 30 + (int) (rng() % 98), 0, nullptr);
            }

            // Two notes at once, and one that starts as another of the same pitch ends
            seq.addNote (root, te::BeatPosition::fromBeats (1.0), te::BeatDuration::fromBeats (1.0), 100, 0, nullptr);
            seq.addNote (root + 7, te::BeatPosition::fromBeats (1.0), te::BeatDuration::fromBeats (1.0), 90, 0, nullptr);
            seq.addNote (root, te::BeatPosition::fromBeats (2.0), te::BeatDuration::fromBeats (0.5), 80, 0, nullptr);

            if (controllers)
            {
                seq.addControllerEvent (te::BeatPosition::fromBeats (0.0), 1, 20 << 7, nullptr);
                seq.addControllerEvent (te::BeatPosition::fromBeats (1.5), 1, 100 << 7, nullptr);
                seq.addControllerEvent (te::BeatPosition::fromBeats (2.5), te::MidiControllerEvent::pitchWheelType, 0x3000, nullptr);
                seq.addControllerEvent (te::BeatPosition::fromBeats (3.0), 74, 90 << 7, nullptr);
            }

            return clip;
        };

        auto tracks = [] (te::Edit& e, int n)
        {
            e.ensureNumberOfAudioTracks (n);
            return te::getAudioTracks (e);
        };

        std::vector<Case> cases;

        cases.push_back ({ "one instrument", [&] (te::Edit& e)
        {
            auto t = tracks (e, 1)[0];
            notes (*t, 0.0, 4.0, 48, 1);
            addAtStart (*t, "elsewherePoly");
        } });

        // A track playing its Session clips, rendered: a render plays the song's Arrangement,
        // the same every time, whatever's playing or about to in the Session as it renders
        // (Tracktion's render plays whatever happens to be launched)
        {
            auto arrangement = [&] (te::Edit& e)
            {
                auto t = tracks (e, 1)[0];
                notes (*t, 0.0, 4.0, 48, 1);
                addAtStart (*t, "elsewherePoly");
                return t;
            };

            cases.push_back ({ "a track playing its Session clips, one launched and one about to, rendered: its Arrangement", [&, arrangement] (te::Edit& e)
            {
                auto t = arrangement (e);
                e.getSceneList().ensureNumberOfScenes (2);
                t->getClipSlotList().ensureNumberOfSlots (2);

                for (int i = 0; i < 2; ++i)
                    if (auto* slot = t->getClipSlotList().getClipSlots()[i])
                        if (auto clip = te::insertMIDIClip (*slot, "launched", { 0_tp, e.tempoSequence.toTime (te::BeatPosition::fromBeats (4.0)) }))
                        {
                            for (int beat = 0; beat < 4; ++beat)
                                clip->getSequence().addNote (60 + i * 5 + beat * 3, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.5), 100, 0, nullptr);

                            if (auto h = clip->getLaunchHandle())
                                h->play (i == 0 ? std::nullopt : std::optional<te::MonotonicBeat> (te::MonotonicBeat { te::BeatPosition::fromBeats (2.0) }));
                        }

                t->playSlotClips = true;
            } });

            cases.back().asItShouldPlay = [arrangement] (te::Edit& e) { arrangement (e); };
            cases.back().mirrored = true;
        }

        // A track in a submix folder that goes to another track, bounced on its own: its own
        // sound, as any track that goes to another is bounced
        {
            auto own = [&] (te::AudioTrack& t)
            {
                t.setName ("on its own");
                notes (t, 0.0, 3.0, 50, 13);
                addAtStart (t, "elsewherePoly");
                add (t, "elsewhereChorus");

                if (auto vp = t.getVolumePlugin())
                {
                    vp->setVolumeDb (-2.0f);
                    vp->setPan (0.25f);
                }
            };

            cases.push_back ({ "a track in a submix folder that goes to another track, bounced on its own", [&, own] (te::Edit& e)
            {
                auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr, true);
                auto a = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
                auto b = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), a.get()), nullptr);
                auto bus = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, sub.get()), nullptr);

                own (*a);
                notes (*b, 0.0, 3.0, 62, 14);
                addAtStart (*b, "elsewherePoly");
                add (*sub, "elsewhereReverb");
                add (*bus, "elsewhereEcho");
                a->getOutput().setOutputToTrack (bus.get());
            }, 4.0, 1.0 });

            cases.back().asItShouldPlay = [&, own] (te::Edit& e) { own (*tracks (e, 1)[0]); };
            cases.back().rendered = [] (te::Edit& e)
            {
                juce::Array<te::Track*> picked;

                for (auto* t : te::getAllTracks (e))
                    if (t->getName() == "on its own")
                        picked.add (t);

                return picked;
            };
        }

        cases.push_back ({ "instruments and their controllers, a clip starting partway in", [&] (te::Edit& e)
        {
            auto t = tracks (e, 3);
            notes (*t[0], 0.0, 4.0, 40, 2, true);
            addAtStart (*t[0], "elsewhereHaze");
            if (auto clip = notes (*t[1], 0.75, 3.5, 55, 3, true))
                clip->setOffset (te::TimeDuration::fromSeconds (0.6));
            addAtStart (*t[1], "elsewhereMono");
            notes (*t[2], 0.3, 2.2, 60, 4);
            notes (*t[2], 2.2, 4.0, 62, 5);
            addAtStart (*t[2], "elsewherePoly");
        } });

        cases.push_back ({ "effects, fader and pan", [&] (te::Edit& e)
        {
            auto t = tracks (e, 1)[0];
            notes (*t, 0.0, 3.0, 48, 6);
            addAtStart (*t, "elsewherePoly");
            add (*t, "elsewhereEQ");
            add (*t, "elsewhereCompressor");
            add (*t, "elsewhereChorus");
            add (*t, "elsewhereEcho");
            add (*t, "elsewhereReverb");

            if (auto vp = t->getVolumePlugin())
            {
                vp->setVolumeDb (-4.5f);
                vp->setPan (-0.3f);
            }
        }, 4.0, 2.0 });

        cases.push_back ({ "devices that are late: an amp, pitch and the master", [&] (te::Edit& e)
        {
            auto t = tracks (e, 2);
            notes (*t[0], 0.0, 3.0, 45, 7);
            addAtStart (*t[0], "elsewhereMono");
            add (*t[0], "elsewhereAmp");
            notes (*t[1], 0.0, 3.0, 60, 8);
            addAtStart (*t[1], "elsewherePoly");
            add (*t[1], "elsewherePitch");
            add (*t[1], "elsewhereFilter");
            add (*t[1], "elsewherePhaser");
            e.getMasterPluginList().insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereMaster", {}), -1, nullptr);
        } });

        cases.push_back ({ "a submix folder in a folder, and tracks sent to another", [&] (te::Edit& e)
        {
            auto outer = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr, false);
            auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (outer.get(), nullptr), nullptr, true);
            auto a = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
            auto b = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), a.get()), nullptr);
            auto d = e.insertNewAudioTrack (te::TrackInsertPoint (outer.get(), sub.get()), nullptr);
            auto bus = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, outer.get()), nullptr);
            auto via = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, bus.get()), nullptr);

            notes (*a, 0.0, 3.0, 48, 9);   addAtStart (*a, "elsewherePoly");
            notes (*b, 0.5, 3.0, 55, 10);  addAtStart (*b, "elsewhereHaze");
            notes (*d, 0.0, 3.0, 36, 11);  addAtStart (*d, "elsewhereMono");
            add (*sub, "elsewhereCompressor");
            add (*sub, "elsewhereReverb");

            if (auto vp = sub->getVolumePlugin())
                vp->setVolumeDb (-3.0f);

            notes (*via, 0.0, 3.0, 64, 12);
            addAtStart (*via, "elsewherePoly");
            add (*via, "elsewherePitch");
            via->getOutput().setOutputToTrack (bus.get());
            d->getOutput().setOutputToTrack (bus.get());
            add (*bus, "elsewhereEcho");
        }, 4.0, 1.0 });

        cases.push_back ({ "sends and returns", [&] (te::Edit& e)
        {
            auto t = tracks (e, 4);
            notes (*t[0], 0.0, 3.0, 50, 13);
            addAtStart (*t[0], "elsewherePoly");
            notes (*t[1], 0.0, 3.0, 62, 14);
            addAtStart (*t[1], "elsewhereHaze");
            add (*t[1], "elsewherePitch");

            for (auto [track, level] : { std::pair { t[0], -6.0f }, std::pair { t[1], -2.0f } })
                if (auto s = dynamic_cast<te::AuxSendPlugin*> (add (*track, te::AuxSendPlugin::xmlTypeName).get()))
                    s->setGainDb (level);

            // The second track also sends to a second bus, before its fader
            auto second = e.getPluginCache().createNewPlugin (te::AuxSendPlugin::xmlTypeName, {});
            t[1]->pluginList.insertPlugin (second, 1, nullptr);

            if (auto s = dynamic_cast<te::AuxSendPlugin*> (second.get()))
            {
                s->busNumber = 1;
                s->setGainDb (-9.0f);
            }

            if (auto r = dynamic_cast<te::AuxReturnPlugin*> (addAtStart (*t[2], te::AuxReturnPlugin::xmlTypeName).get()))
                r->busNumber = 0;

            add (*t[2], "elsewhereReverb");

            if (auto r = dynamic_cast<te::AuxReturnPlugin*> (addAtStart (*t[3], te::AuxReturnPlugin::xmlTypeName).get()))
                r->busNumber = 1;

            add (*t[3], "elsewhereEcho");
        }, 4.0, 1.5 });

        cases.push_back ({ "muted and soloed", [&] (te::Edit& e)
        {
            auto t = tracks (e, 4);

            for (int i = 0; i < 4; ++i)
            {
                notes (*t[i], 0.0, 3.0, 40 + i * 7, 20 + i);
                addAtStart (*t[i], i % 2 == 0 ? "elsewherePoly" : "elsewhereMono");
            }

            add (*t[1], "elsewhereAmp");
            add (*t[3], "elsewhereEcho");

            if (auto s = dynamic_cast<te::AuxSendPlugin*> (add (*t[0], te::AuxSendPlugin::xmlTypeName).get()))
                s->setGainDb (-3.0f);

            addAtStart (*t[2], te::AuxReturnPlugin::xmlTypeName);
            t[0]->setMute (true);
            t[1]->setSolo (true);
            t[2]->setSoloIsolate (true);
        }, 4.0, 1.0 });

        cases.push_back ({ "the song's own chain and fader", [&] (te::Edit& e)
        {
            auto t = tracks (e, 2);
            notes (*t[0], 0.0, 3.0, 48, 30);
            addAtStart (*t[0], "elsewherePoly");
            notes (*t[1], 0.0, 3.0, 60, 31);
            addAtStart (*t[1], "elsewhereHaze");

            for (auto type : { "elsewhereEQ", "elsewhereCompressor", "elsewhereMaster" })
                e.getMasterPluginList().insertPlugin (e.getPluginCache().createNewPlugin (type, {}), -1, nullptr);

            if (auto master = e.getMasterVolumePlugin())
            {
                master->setVolumeDb (-2.5f);
                master->setPan (0.2f);
            }
        }, 4.0, 1.0 });

        cases.push_back ({ "tempo and time signature changes, a render from partway in", [&] (te::Edit& e)
        {
            auto& tempo = e.tempoSequence;
            tempo.getTempos()[0]->setBpm (96.0);
            tempo.insertTempo (te::BeatPosition::fromBeats (3.0), 140.0, 0.0f);
            tempo.insertTempo (te::BeatPosition::fromBeats (6.0), 110.0, 0.4f);
            tempo.insertTimeSig (te::BeatPosition::fromBeats (4.0));

            auto t = tracks (e, 2);
            notes (*t[0], 0.0, 5.0, 48, 40, true);
            addAtStart (*t[0], "elsewherePoly");
            add (*t[0], "elsewhereEcho");
            notes (*t[1], 1.0, 5.0, 36, 41);
            addAtStart (*t[1], "elsewhereMono");
            add (*t[1], "elsewhereAmp");
        }, 5.5, 1.0, 1.3 });

        cases.push_back ({ "clip levels, a muted clip, another channel, a muted folder, a device switched off, a track switched out", [&] (te::Edit& e)
        {
            auto group = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr, false);
            auto inGroup = e.insertNewAudioTrack (te::TrackInsertPoint (group.get(), nullptr), nullptr);
            auto t = tracks (e, 4);
            notes (*inGroup, 0.0, 3.0, 50, 60);
            addAtStart (*inGroup, "elsewherePoly");
            group->setMute (true);

            auto quiet = notes (*t[1], 0.0, 1.5, 48, 61, true);
            auto muted = notes (*t[1], 1.5, 3.0, 55, 62);
            if (quiet != nullptr) quiet->setVolumeDb (-9.0f);
            if (muted != nullptr) muted->setMuted (true);
            addAtStart (*t[1], "elsewhereHaze");

            if (auto other = notes (*t[2], 0.0, 3.0, 43, 63, true))
                other->setMidiChannel (te::MidiChannel (5));
            addAtStart (*t[2], "elsewhereMono");
            add (*t[2], "elsewhereReverb")->setEnabled (false);
            add (*t[2], "elsewhereChorus");

            notes (*t[3], 0.0, 3.0, 60, 64);
            addAtStart (*t[3], "elsewherePoly");
            t[3]->setProcessing (false);
        }, 3.5, 0.5 });

        // Audio clips
        const auto stereo48 = writeTone (folder.getChildFile ("audio/stereo-48k-24.wav"), 48000.0, 2, 24, 6.0, 1);
        const auto mono44 = writeTone (folder.getChildFile ("audio/mono-44k-16.wav"), 44100.0, 1, 16, 6.0, 2);
        const auto float48 = writeTone (folder.getChildFile ("audio/stereo-48k-float.wav"), 48000.0, 2, 32, 6.0, 3);
        const auto stereo96 = writeTone (folder.getChildFile ("audio/stereo-96k-24.wav"), 96000.0, 2, 24, 6.0, 4);

        auto wave = [] (te::AudioTrack& t, const juce::File& f, double from, double to, double offset = 0.0) -> te::WaveAudioClip::Ptr
        {
            return t.insertWaveClip (f.getFileNameWithoutExtension(), f,
                                     { { te::TimePosition::fromSeconds (from), te::TimePosition::fromSeconds (to) }, te::TimeDuration::fromSeconds (offset) },
                                     false);
        };

        cases.push_back ({ "audio: a clip from partway into its file", [&] (te::Edit& e)
        {
            auto t = tracks (e, 1)[0];
            wave (*t, stereo48, 0.5, 3.5, 0.2);
        } });

        cases.push_back ({ "audio: mono beside stereo, overlapping, at levels and pans, one muted, one playing only its right side", [&] (te::Edit& e)
        {
            auto t = tracks (e, 3);
            wave (*t[0], stereo48, 0.0, 2.0);
            if (auto c = wave (*t[0], mono44, 1.5, 3.5, 0.7)) c->setGainDB (-4.0f);
            if (auto c = wave (*t[0], float48, 3.0, 4.0)) { c->setPan (-0.6f); c->setGainDB (2.5f); }

            if (auto c = wave (*t[1], mono44, 0.25, 3.0)) c->setPan (0.5f);   // pan does nothing to a mono clip
            if (auto c = wave (*t[1], float48, 0.5, 2.5)) c->setMuted (true);

            if (auto c = wave (*t[2], stereo48, 0.1, 3.9, 1.0)) c->state.setProperty (te::IDs::channels, "r", nullptr);
        } });

        cases.push_back ({ "audio: fades of every shape", [&] (te::Edit& e)
        {
            auto t = tracks (e, 2);
            const te::AudioFadeCurve::Type shapes[] = { te::AudioFadeCurve::linear, te::AudioFadeCurve::convex,
                                                        te::AudioFadeCurve::concave, te::AudioFadeCurve::sCurve };

            for (int i = 0; i < 4; ++i)
            {
                if (auto c = wave (*t[(size_t) i % 2], i % 2 == 0 ? stereo48 : mono44, i * 0.9, i * 0.9 + 1.3, 0.1 * i))
                {
                    c->setFadeInType (shapes[i]);
                    c->setFadeOutType (shapes[3 - i]);
                    c->setFadeIn (te::TimeDuration::fromSeconds (0.013 + 0.2 * i));
                    c->setFadeOut (te::TimeDuration::fromSeconds (0.4 - 0.05 * i));
                }
            }

            if (auto c = wave (*t[1], float48, 3.9, 4.6))
                c->setFadeIn (te::TimeDuration::fromSeconds (0.3));
        }, 5.0 });

        cases.push_back ({ "audio: a loop, other speeds, files at other rates", [&] (te::Edit& e)
        {
            auto t = tracks (e, 3);

            if (auto c = wave (*t[0], stereo48, 0.0, 4.0, 0.1))
                c->setLoopRange ({ te::TimePosition::fromSeconds (0.3), te::TimePosition::fromSeconds (0.95) });

            if (auto c = wave (*t[1], mono44, 0.2, 3.0))
            {
                c->setTimeStretchMode (te::TimeStretcher::disabled);
                c->setSpeedRatio (1.37);
            }

            if (auto c = wave (*t[2], stereo96, 0.4, 3.8, 0.25))
            {
                c->setTimeStretchMode (te::TimeStretcher::disabled);
                c->setSpeedRatio (0.8);
                c->setLoopRange ({ te::TimePosition::fromSeconds (0.5), te::TimePosition::fromSeconds (1.7) });
            }
        }, 4.5, 0.0, 0.0, 44100.0, 300 });

        cases.push_back ({ "audio: beside MIDI on a track, through effects, in a submix, sent to a return, from partway in with the tempo changing", [&] (te::Edit& e)
        {
            e.tempoSequence.getTempos()[0]->setBpm (100.0);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0), 132.0, 0.0f);

            auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr, true);
            auto a = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
            auto b = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), a.get()), nullptr);
            auto ret = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, sub.get()), nullptr);

            wave (*a, mono44, 0.0, 4.0, 0.5);
            add (*a, "elsewhereCompressor");
            add (*a, "elsewhereEcho");

            notes (*b, 0.0, 4.0, 52, 70);
            wave (*b, stereo48, 0.6, 3.2);
            addAtStart (*b, "elsewherePoly");
            add (*b, "elsewherePitch");

            if (auto s2 = dynamic_cast<te::AuxSendPlugin*> (add (*a, te::AuxSendPlugin::xmlTypeName).get()))
                s2->setGainDb (-5.0f);

            addAtStart (*ret, te::AuxReturnPlugin::xmlTypeName);
            add (*ret, "elsewhereReverb");
            add (*sub, "elsewhereEQ");
        }, 4.5, 1.0, 1.1 });

        // Frozen: played live from their frozen sound (made by whichever plays it), rendered
        // from all they're made of
        cases.push_back ({ "frozen tracks: an instrument with a track routed into it, its fader and an effect after the freeze point, and a mono clip", [&] (te::Edit& e)
        {
            auto t = tracks (e, 3);
            notes (*t[0], 0.0, 3.0, 48, 80);
            addAtStart (*t[0], "elsewherePoly");
            add (*t[0], "elsewhereEcho");

            if (auto vp = t[0]->getVolumePlugin())
                vp->setVolumeDb (-3.0f);

            notes (*t[1], 0.5, 3.0, 60, 81);
            addAtStart (*t[1], "elsewhereMono");
            t[1]->getOutput().setOutputToTrack (t[0]);

            wave (*t[2], mono44, 0.2, 2.8, 0.5);
            addAtStart (*t[2], "elsewhereCompressor");

            t[0]->setFrozen (true, te::Track::individualFreeze);
            t[2]->setFrozen (true, te::Track::individualFreeze);
        }, 4.0, 1.0 });

        // Clips played in beats (their stretched files switched off, as one moved from a slot):
        // audio stretched to the tempo as it's rendered, and MIDI
        auto inBeats = [] (te::WaveAudioClip& c, double fileBpm)
        {
            const auto position = c.getPosition();
            c.setUsesProxy (false);
            c.getLoopInfo().setBpm (fileBpm, te::AudioFile (c.edit.engine, c.getOriginalFile()).getInfo());
            c.setAutoTempo (true);
            c.setPosition (position);
        };

        cases.push_back ({ "in beats: audio stretched as it plays, looped, faded, mono beside stereo, MIDI looped and quantised, the tempo changing", [&] (te::Edit& e)
        {
            e.tempoSequence.getTempos()[0]->setBpm (110.0);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (5.0), 84.0, 0.0f);
            auto t = tracks (e, 2);

            if (auto c = wave (*t[0], stereo48, 0.2, 3.6, 0.15))
            {
                inBeats (*c, 96.0);
                c->setLoopRangeBeats ({ te::BeatPosition::fromBeats (0.5), te::BeatPosition::fromBeats (2.5) });
                c->setFadeIn (te::TimeDuration::fromSeconds (0.2));
                c->setFadeOut (te::TimeDuration::fromSeconds (0.4));
                c->setPan (-0.5f);
            }

            if (auto c = wave (*t[0], mono44, 1.1, 4.3))
            {
                inBeats (*c, 140.0);
                c->setGainDB (-4.0f);
            }

            if (auto clip = notes (*t[1], 0.3, 4.4, 50, 9, true))
            {
                clip->setUsesProxy (false);
                clip->setLoopRangeBeats ({ 0_bp, te::BeatPosition::fromBeats (3.0) });
                clip->getQuantisation().setType ("1/16 beat");
            }

            addAtStart (*t[1], "elsewherePoly");
        }, 5.0, 0.0, 0.0, 48000.0, 512, false, false, true });

        cases.push_back ({ "in beats: audio transposed as it plays, up and down, the tempo changing", [&] (te::Edit& e)
        {
            e.tempoSequence.getTempos()[0]->setBpm (104.0);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0), 126.0, 0.0f);
            auto t = tracks (e, 2);

            if (auto c = wave (*t[0], stereo48, 0.1, 3.4, 0.1))
            {
                inBeats (*c, 96.0);
                c->setPitchChange (3.0f);
            }

            if (auto c = wave (*t[1], mono44, 0.6, 3.9))
            {
                inBeats (*c, 120.0);
                c->setPitchChange (-5.5f);
                c->setLoopRangeBeats ({ te::BeatPosition::fromBeats (0.25), te::BeatPosition::fromBeats (2.25) });
            }
        }, 4.5, 0.0, 0.0, 48000.0, 512, false, false, true });

        cases.push_back ({ "in beats: audio that doesn't follow the tempo plays at its own speed, looped, at another rate, the tempo changing", [&] (te::Edit& e)
        {
            e.tempoSequence.getTempos()[0]->setBpm (93.0);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (3.0), 141.0, 0.0f);
            auto t = tracks (e, 2);

            auto ownSpeed = [] (te::WaveAudioClip& c)
            {
                const auto position = c.getPosition();
                c.setUsesProxy (false);
                c.setAutoTempo (false);
                c.setTimeStretchMode (te::TimeStretcher::disabled);
                c.setPosition (position);
            };

            if (auto c = wave (*t[0], stereo48, 0.3, 3.4, 0.25))
            {
                ownSpeed (*c);
                c->setLoopRange ({ te::TimePosition::fromSeconds (0.5), te::TimePosition::fromSeconds (1.7) });
                c->setPan (0.4f);
            }

            if (auto c = wave (*t[1], mono44, 0.9, 3.8))
                ownSpeed (*c);
        }, 4.0 });

        // A 5.1 file, heard in stereo: left and right as they are, the centre into both at -3 dB,
        // the surrounds into their own sides at -3 dB, the LFE left out (Tracktion played only
        // its first two channels). What it should play is the same file folded down here, as a
        // stereo file of floats, played by Tracktion
        {
            const auto surround = writeTone (folder.getChildFile ("audio/surround-51.wav"), 48000.0, 6, 24, 6.0, 71, juce::AudioChannelSet::create5point1());
            const auto folded = folder.getChildFile ("audio/surround-51-folded.wav");
            {
                juce::AudioFormatManager fm;
                fm.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (surround));
                const auto n = r != nullptr ? (int) r->lengthInSamples : 0;
                juce::AudioBuffer<int> raw (6, n);
                juce::AudioBuffer<float> both (2, n);
                both.clear();

                if (r != nullptr && r->read (raw.getArrayOfWritePointers(), 6, 0, n, false))
                {
                    // As the file's read for playing: each 32-bit whole number over 2^31 - 1
                    auto at = [&] (int ch, int i) { return (float) raw.getSample (ch, i) * (1.0f / (float) 0x7fffffff); };
                    const auto h = 0.70710678f;

                    for (int i = 0; i < n; ++i)
                    {
                        float l = 0.0f, rr = 0.0f;
                        l += at (0, i);
                        l += at (2, i) * h;
                        l += at (4, i) * h;
                        rr += at (1, i);
                        rr += at (2, i) * h;
                        rr += at (5, i) * h;
                        both.setSample (0, i, l);
                        both.setSample (1, i, rr);
                    }
                }

                folded.deleteFile();
                juce::WavAudioFormat w;
                std::unique_ptr<juce::OutputStream> out (folded.createOutputStream().release());

                if (out != nullptr)
                    if (auto writer = w.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32)))
                        writer->writeFromAudioSampleBuffer (both, 0, n);
            }

            auto arranged = [&] (const juce::File& f)
            {
                return [&, f] (te::Edit& e)
                {
                    auto t = tracks (e, 1)[0];

                    if (auto c = wave (*t, f, 0.25, 3.25, 0.4))
                    {
                        c->setGainDB (-3.5f);
                        c->setPan (-0.3f);
                    }
                };
            };

            cases.push_back ({ "audio: a 5.1 file, heard in stereo", arranged (surround) });
            cases.back().asItShouldPlay = arranged (folded);

            auto inBeats = [&] (const juce::File& f)
            {
                return [&, f] (te::Edit& e)
                {
                    e.tempoSequence.getTempos()[0]->setBpm (104.0);
                    auto t = tracks (e, 1)[0];

                    if (auto c = wave (*t, f, 0.5, 3.6, 0.1))
                    {
                        const auto position = c->getPosition();
                        c->setUsesProxy (false);
                        c->setAutoTempo (false);
                        c->setTimeStretchMode (te::TimeStretcher::disabled);
                        c->setPosition (position);
                        c->setLoopRange ({ te::TimePosition::fromSeconds (0.3), te::TimePosition::fromSeconds (1.4) });
                    }
                };
            };

            cases.push_back ({ "in beats: a 5.1 file, looped, heard in stereo", inBeats (surround) });
            cases.back().asItShouldPlay = inBeats (folded);
        }

        cases.push_back ({ "another rate and block size", [&] (te::Edit& e)
        {
            auto t = tracks (e, 2);
            notes (*t[0], 0.0, 3.0, 48, 50, true);
            addAtStart (*t[0], "elsewhereHaze");
            add (*t[0], "elsewhereReverb");
            notes (*t[1], 0.2, 3.0, 57, 51);
            addAtStart (*t[1], "elsewherePoly");
            add (*t[1], "elsewherePitch");
        }, 3.5, 1.0, 0.0, 44100.0, 300 });

        auto control = [] (te::Plugin& p, const char* id) -> te::AutomatableParameter::Ptr
        {
            return p.getAutomatableParameterByID (id);
        };

        auto curve = [] (te::AutomatableParameter::Ptr p, std::initializer_list<std::array<float, 3>> points)
        {
            if (p != nullptr)
                for (auto& pt : points)
                    p->getCurve().addPoint (te::TimePosition::fromSeconds (pt[0]), pt[1], pt[2], nullptr);
        };

        cases.push_back ({ "automation: an effect's controls on straight and bent curves, the fader and pan", [&] (te::Edit& e)
        {
            auto t = tracks (e, 2);
            notes (*t[0], 0.0, 4.0, 48, 80);
            addAtStart (*t[0], "elsewherePoly");
            auto filter = add (*t[0], "elsewhereFilter");
            curve (control (*filter, "frequency"), { { 0.0f, 300.0f, 0.0f }, { 1.3f, 8000.0f, 0.4f }, { 2.1f, 900.0f, -0.3f },
                                                    { 2.9f, 5000.0f, 0.8f }, { 3.6f, 400.0f, -0.9f } });
            curve (control (*filter, "resonance"), { { 0.5f, 1.0f, 0.0f }, { 3.0f, 8.0f, 0.0f } });

            if (auto vp = t[0]->getVolumePlugin())
            {
                curve (vp->volParam, { { 0.0f, 0.2f, 0.0f }, { 2.0f, 0.9f, 0.2f }, { 3.5f, 0.5f, 0.0f } });
                curve (vp->panParam, { { 0.0f, -0.8f, 0.0f }, { 3.0f, 0.7f, -0.5f } });
            }

            notes (*t[1], 0.0, 3.5, 60, 81);
            addAtStart (*t[1], "elsewhereMono");
            auto rev = add (*t[1], "elsewhereReverb");
            curve (control (*rev, "mix"), { { 0.2f, 0.0f, 0.0f }, { 1.0f, 100.0f, 0.0f }, { 3.0f, 10.0f, 0.0f } });
        }, 4.0, 1.0 });

        // A control held by a single point plays at the point's value. (Tracktion plays the
        // control's own value instead, though it shows the point's.)
        {
            auto held = [&] (bool asAPoint)
            {
                return [&, asAPoint] (te::Edit& e)
                {
                    auto t = tracks (e, 1)[0];
                    notes (*t, 0.0, 3.0, 50, 85);
                    addAtStart (*t, "elsewherePoly");
                    auto filter = add (*t, "elsewhereFilter");

                    if (auto p = control (*filter, "frequency"))
                    {
                        if (asAPoint)
                            curve (p, { { 1.0f, 700.0f, 0.0f } });
                        else
                            p->setParameter (700.0f, juce::sendNotificationSync);
                    }
                };
            };

            cases.push_back ({ "automation: a control held by a single point", held (true), 3.5, 0.5 });
            cases.back().asItShouldPlay = held (false);
        }

        // Automation changed as the song plays: a point moved and another added partway
        // through, picked up by the next block once it's handed over
        {
            // (Not kept past the edit it's in: a plain pointer, set afresh each time it's made)
            auto moved = std::make_shared<te::AutomatableParameter*>();

            cases.push_back ({ "automation changed as it plays: a point moved and one added", [&, moved] (te::Edit& e)
            {
                auto t = tracks (e, 1)[0];
                notes (*t, 0.0, 4.0, 47, 86);
                addAtStart (*t, "elsewherePoly");
                auto filter = add (*t, "elsewhereFilter");
                auto frequency = control (*filter, "frequency");
                *moved = frequency.get();
                curve (frequency, { { 0.0f, 300.0f, 0.0f }, { 2.0f, 6000.0f, 0.3f } });
            }, 4.0, 0.5 });

            cases.back().asItPlays = [moved] (int block)
            {
                if (block != 120 || *moved == nullptr)
                    return;

                (*moved)->getCurve().setPointValue (1, 1200.0f, nullptr);
                (*moved)->getCurve().addPoint (te::TimePosition::fromSeconds (3.0), 9000.0f, -0.2f, nullptr);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
            };
        }

        cases.push_back ({ "automation on a late device, on the song's output, from partway in at another rate", [&] (te::Edit& e)
        {
            auto t = tracks (e, 1)[0];
            notes (*t, 0.0, 4.0, 45, 82);
            addAtStart (*t, "elsewhereMono");
            auto amp = add (*t, "elsewhereAmp");
            auto pitch = add (*t, "elsewherePitch");
            juce::ignoreUnused (amp);

            if (pitch != nullptr && pitch->getNumAutomatableParameters() > 0)
                curve (pitch->getAutomatableParameter (0), { { 0.0f, pitch->getAutomatableParameter (0)->getValueRange().getStart(), 0.0f },
                                                             { 3.0f, pitch->getAutomatableParameter (0)->getValueRange().getEnd(), 0.0f } });

            if (auto master = e.getMasterVolumePlugin())
                curve (master->volParam, { { 0.5f, 0.8f, 0.0f }, { 2.5f, 0.4f, 0.6f } });
        }, 3.5, 0.5, 0.7, 44100.0, 300 });

        cases.push_back ({ "automation on sends: one after a late device, one on a track with no lateness, into a return", [&] (te::Edit& e)
        {
            auto t = tracks (e, 3);
            notes (*t[0], 0.0, 4.0, 45, 83);
            addAtStart (*t[0], "elsewhereMono");
            add (*t[0], "elsewhereAmp");
            notes (*t[1], 0.25, 3.5, 60, 84);
            addAtStart (*t[1], "elsewhereHaze");
            addAtStart (*t[2], te::AuxReturnPlugin::xmlTypeName);
            add (*t[2], "elsewhereReverb");

            if (auto s = dynamic_cast<te::AuxSendPlugin*> (add (*t[0], te::AuxSendPlugin::xmlTypeName).get()))
                curve (s->gain, { { 0.0f, 0.2f, 0.0f }, { 1.5f, 0.9f, 0.5f }, { 3.0f, 0.1f, -0.4f } });

            if (auto s = dynamic_cast<te::AuxSendPlugin*> (add (*t[1], te::AuxSendPlugin::xmlTypeName).get()))
                curve (s->gain, { { 0.3f, 0.0f, 0.0f }, { 1.0f, 1.0f, 0.0f }, { 2.0f, 0.5f, 0.0f }, { 3.2f, 0.95f, 0.0f } });
        }, 4.0, 1.0, 0.0, 48000.0, 512, false, true });

        auto keyedCase = [&] (bool muted)
        {
            return [&, muted] (te::Edit& e)
            {
                auto t = tracks (e, 2);
                notes (*t[0], 0.25, 3.5, 36, 85);
                addAtStart (*t[0], "elsewhereHaze");
                t[0]->setMute (muted);
                notes (*t[1], 0.0, 4.0, 60, 86);
                addAtStart (*t[1], "elsewherePoly");

                if (auto comp = add (*t[1], "elsewhereCompressor"))
                {
                    if (auto p = comp->getAutomatableParameterByID ("threshold"))
                        p->setParameter (-30.0f, juce::dontSendNotification);

                    comp->setSidechainSourceID (t[0]->itemID);
                    comp->guessSidechainRouting();
                }
            };
        };

        cases.push_back ({ "sidechains: a compressor keyed by a track", keyedCase (false), 4.0, 1.0 });
        cases.push_back ({ "sidechains: a compressor keyed by a muted track", keyedCase (true), 4.0, 1.0 });

        cases.push_back ({ "modulators: LFOs on effects' controls, an envelope follower after the devices, restarted by notes, on the song's output", [&] (te::Edit& e)
        {
            auto t = tracks (e, 2);
            notes (*t[0], 0.0, 4.0, 50, 83);
            addAtStart (*t[0], "elsewherePoly");
            auto filter = add (*t[0], "elsewhereFilter");

            if (auto lfo = Modulators::addLFO (*t[0]))
            {
                lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::quarter, juce::dontSendNotification);
                lfo->waveParam->setParameter ((float) te::LFOModifier::waveTriangle, juce::dontSendNotification);

                if (auto p = control (*filter, "frequency"))
                    p->addModifier (*lfo, 0.6f);
            }

            // One that a note restarts, after the devices, with a curve under it as well
            notes (*t[1], 0.0, 4.0, 62, 84);
            addAtStart (*t[1], "elsewhereMono");
            auto rev = add (*t[1], "elsewhereReverb");

            if (auto lfo = Modulators::addLFO (*t[1]))
            {
                lfo->syncTypeParam->setParameter ((float) te::ModifierCommon::note, juce::dontSendNotification);
                lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::hertz, juce::dontSendNotification);
                lfo->rateParam->setParameter (3.0f, juce::dontSendNotification);

                if (auto p = control (*rev, "mix"))
                {
                    p->addModifier (*lfo, 0.3f);
                    curve (p, { { 0.0f, 20.0f, 0.0f }, { 3.0f, 70.0f, 0.0f } });
                }
            }

            // And one that follows the track's sound after its devices
            if (auto* list = t[1]->getModifierList())
                if (auto follower = list->insertModifier (juce::ValueTree (te::IDs::ENVELOPEFOLLOWER), -1, nullptr))
                    if (auto p = control (*rev, "size"))
                        p->addModifier (*follower, 0.5f);

            if (auto master = e.getMasterVolumePlugin(); master != nullptr && e.getMasterTrack() != nullptr)
                if (auto lfo = Modulators::addLFO (*e.getMasterTrack()))
                    master->panParam->addModifier (*lfo, 0.5f);
        }, 4.0, 1.0 });

        // The engine's own modulators, each wave and way of keeping time: in hertz (its rate
        // automated), in lengths of the bar following the song, in lengths of the bar from the
        // tempo, started again by notes; both ways from the middle, offset and bent; one on an
        // automated control; an envelope follower with its own times and gain. At 97 BPM, then
        // 140 (no random waves: Tracktion's are different every time)
        auto everyWaveKept = [&] (bool freeRuns)
        {
          return [&, freeRuns] (te::Edit& e)
          {
            const int free = freeRuns ? te::ModifierCommon::free : te::ModifierCommon::transport;
            e.tempoSequence.getTempo (0)->setBpm (97.0);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0), 140.0, 0.0f);

            auto t = tracks (e, 3);

            auto lfoOn = [] (te::AudioTrack& track, int wave, int sync, int rateType, float rate) -> te::LFOModifier::Ptr
            {
                auto lfo = Modulators::addLFO (track);

                if (lfo != nullptr)
                {
                    lfo->waveParam->setParameter ((float) wave, juce::dontSendNotification);
                    lfo->syncTypeParam->setParameter ((float) sync, juce::dontSendNotification);
                    lfo->rateTypeParam->setParameter ((float) rateType, juce::dontSendNotification);
                    lfo->rateParam->setParameter (rate, juce::dontSendNotification);
                }

                return lfo;
            };

            notes (*t[0], 0.0, 4.0, 48, 87);
            addAtStart (*t[0], "elsewherePoly");
            auto filter = add (*t[0], "elsewhereFilter");

            if (auto lfo = lfoOn (*t[0], te::LFOModifier::waveSine, free, te::ModifierCommon::hertz, 2.5f))
            {
                lfo->depthParam->setParameter (0.8f, juce::dontSendNotification);
                lfo->bipolarParam->setParameter (1.0f, juce::dontSendNotification);
                lfo->phaseParam->setParameter (0.25f, juce::dontSendNotification);
                curve (lfo->rateParam, { { 0.0f, 1.0f, 0.0f }, { 3.0f, 6.0f, 0.2f } });

                if (auto p = control (*filter, "frequency"))
                    p->addModifier (*lfo, 0.4f, 0.0f, 0.3f);
            }

            if (auto lfo = lfoOn (*t[0], te::LFOModifier::waveSquare, te::ModifierCommon::transport, te::ModifierCommon::eighthD, 1.0f))
            {
                lfo->offsetParam->setParameter (0.1f, juce::dontSendNotification);

                if (auto p = control (*filter, "resonance"))
                    p->addModifier (*lfo, -0.3f);
            }

            notes (*t[1], 0.0, 4.0, 55, 88);
            addAtStart (*t[1], "elsewhereMono");
            auto filter2 = add (*t[1], "elsewhereFilter");
            auto rev = add (*t[1], "elsewhereReverb");

            if (auto lfo = lfoOn (*t[1], te::LFOModifier::fourStepsDown, free, te::ModifierCommon::halfT, 1.0f))
                if (auto p = control (*filter2, "frequency"))
                {
                    curve (p, { { 0.0f, 400.0f, 0.0f }, { 3.5f, 5000.0f, -0.3f } });
                    p->addModifier (*lfo, 0.5f);
                }

            if (auto lfo = lfoOn (*t[1], te::LFOModifier::eightStepsUp, te::ModifierCommon::note, te::ModifierCommon::quarter, 2.0f))
                if (auto p = control (*rev, "mix"))
                    p->addModifier (*lfo, 0.35f, 0.05f);

            if (auto lfo = lfoOn (*t[1], te::LFOModifier::waveSawDown, te::ModifierCommon::transport, te::ModifierCommon::hertz, 1.7f))
                if (auto p = control (*filter2, "drive"))
                    p->addModifier (*lfo, 0.6f);

            notes (*t[2], 0.0, 4.0, 40, 89);
            addAtStart (*t[2], "elsewherePoly");
            auto rev2 = add (*t[2], "elsewhereReverb");

            if (auto* list = t[2]->getModifierList())
                if (auto m = list->insertModifier (juce::ValueTree (te::IDs::ENVELOPEFOLLOWER), -1, nullptr))
                    if (auto* follower = dynamic_cast<te::EnvelopeFollowerModifier*> (m.get()))
                    {
                        follower->gainDbParam->setParameter (6.0f, juce::dontSendNotification);
                        follower->attackParam->setParameter (5.0f, juce::dontSendNotification);
                        follower->holdParam->setParameter (20.0f, juce::dontSendNotification);
                        follower->releaseParam->setParameter (80.0f, juce::dontSendNotification);
                        follower->depthParam->setParameter (-0.7f, juce::dontSendNotification);
                        follower->offsetParam->setParameter (0.9f, juce::dontSendNotification);

                        if (auto p = control (*rev2, "size"))
                            p->addModifier (*follower, 0.8f, 0.0f, -0.2f);
                    }
          };
        };

        cases.push_back ({ "modulators played by the engine: every wave and way of keeping time, on automated controls and not, at two tempos", everyWaveKept (true), 6.0, 1.0 });
        cases.back().freeRuns = true;
        cases.push_back ({ "modulators played by the engine, from partway in", everyWaveKept (true), 4.0, 1.0, 1.3 });
        cases.back().freeRuns = true;

        // The same with automation not being written, where the engine reads the LFO's
        // automated rate itself (while it's written, Tracktion moves it, as it does a device's)
        cases.push_back ({ "modulators played by the engine, automation not being written: every wave and way of keeping time",
                           [everyWaveKept] (te::Edit& e)
                           {
                               e.getAutomationRecordManager().setWritingAutomation (false);
                               everyWaveKept (true) (e);
                           }, 6.0, 1.0 });
        cases.back().freeRuns = true;

        // The same, with the LFOs that run on their own time kept to the song's, so they're in
        // the same place live as well
        cases.push_back ({ "modulators played by the engine: every wave, all kept to the song's time", everyWaveKept (false), 6.0, 1.0 });
        cases.push_back ({ "modulators played by the engine: every wave, all kept to the song's time, from partway in", everyWaveKept (false), 4.0, 1.0, 1.3 });

        // Faders and sends moved by the engine: a track's volume automated and its pan jumped
        // about by a square LFO, a send's level automated and moved by an LFO on top, a send
        // moved by an LFO alone, and the song's output fader moved by an LFO. The sends' LFOs
        // are gentle: the engine glides a send to each new level where Tracktion jumps, so a
        // big jump sounds different (as it should), not just a little
        cases.push_back ({ "modulators and automation on faders and sends, moved by the engine", [&] (te::Edit& e)
        {
            auto t = tracks (e, 3);
            notes (*t[0], 0.0, 4.0, 52, 91);
            addAtStart (*t[0], "elsewherePoly");
            notes (*t[1], 0.0, 4.0, 64, 92);
            addAtStart (*t[1], "elsewhereMono");
            addAtStart (*t[2], te::AuxReturnPlugin::xmlTypeName);
            add (*t[2], "elsewhereReverb");

            if (auto v = t[0]->getVolumePlugin())
            {
                curve (v->volParam, { { 0.0f, 0.5f, 0.0f }, { 2.0f, 0.85f, 0.3f }, { 3.5f, 0.6f, 0.0f } });

                if (auto lfo = Modulators::addLFO (*t[0]))
                {
                    lfo->waveParam->setParameter ((float) te::LFOModifier::waveSquare, juce::dontSendNotification);
                    lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::half, juce::dontSendNotification);
                    v->panParam->addModifier (*lfo, 0.6f);
                }
            }

            if (auto s = dynamic_cast<te::AuxSendPlugin*> (add (*t[0], te::AuxSendPlugin::xmlTypeName).get()))
            {
                curve (s->gain, { { 0.0f, 0.3f, 0.0f }, { 3.0f, 0.8f, 0.2f } });

                if (auto lfo = Modulators::addLFO (*t[0]))
                {
                    lfo->waveParam->setParameter ((float) te::LFOModifier::waveSine, juce::dontSendNotification);
                    lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::bar, juce::dontSendNotification);
                    s->gain->addModifier (*lfo, -0.1f);
                }
            }

            if (auto s = dynamic_cast<te::AuxSendPlugin*> (add (*t[1], te::AuxSendPlugin::xmlTypeName).get()))
                if (auto lfo = Modulators::addLFO (*t[1]))
                {
                    lfo->syncTypeParam->setParameter ((float) te::ModifierCommon::transport, juce::dontSendNotification);
                    lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::hertz, juce::dontSendNotification);
                    lfo->waveParam->setParameter ((float) te::LFOModifier::waveTriangle, juce::dontSendNotification);
                    lfo->rateParam->setParameter (0.5f, juce::dontSendNotification);
                    s->gain->addModifier (*lfo, 0.25f);
                }

            if (auto master = e.getMasterVolumePlugin(); master != nullptr && e.getMasterTrack() != nullptr)
                if (auto lfo = Modulators::addLFO (*e.getMasterTrack()))
                {
                    lfo->waveParam->setParameter ((float) te::LFOModifier::waveTriangle, juce::dontSendNotification);
                    master->volParam->addModifier (*lfo, -0.15f);
                }
        }, 4.0, 1.0, 0.0, 48000.0, 512, false, true });

        // How far a modulator moves a control, changed as the song plays
        {
            auto moved = std::make_shared<te::AutomatableParameter::ModifierAssignment*>();

            cases.push_back ({ "modulators: how far one moves a control, changed as it plays", [&, moved] (te::Edit& e)
            {
                auto t = tracks (e, 1)[0];
                notes (*t, 0.0, 4.0, 50, 90);
                addAtStart (*t, "elsewherePoly");
                auto filter = add (*t, "elsewhereFilter");

                if (auto lfo = Modulators::addLFO (*t))
                {
                    lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::quarter, juce::dontSendNotification);

                    if (auto p = control (*filter, "frequency"))
                        *moved = p->addModifier (*lfo, 0.2f).get();
                }
            }, 4.0, 0.5 });

            cases.back().asItPlays = [moved] (int block)
            {
                if (block != 120 || *moved == nullptr)
                    return;

                (*moved)->value = 0.7f;
                (*moved)->curve = 0.4f;
                juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
            };
        }

        // An MPE clip: each note on a channel of its own, bending, pressing and changing its
        // timbre as it plays; overlapping notes, and the same note again once the first ends.
        // Played from its start and from partway through two held notes (each started again as
        // it started, then brought to where its expression has got to)
        auto mpeNotes = [] (te::AudioTrack& t)
        {
            auto clip = t.insertMIDIClip ("mpe", { te::TimePosition(), te::TimePosition::fromSeconds (4.0) }, nullptr);

            if (clip == nullptr)
                return;

            clip->setMPEMode (true);
            auto& seq = clip->getSequence();

            struct Change { const juce::Identifier* type; double beat; float value; };

            auto note = [&] (int pitch, double beat, double length, int velocity, std::initializer_list<std::pair<juce::Identifier, float>> starts,
                             std::initializer_list<Change> changes)
            {
                auto* n = seq.addNote (pitch, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (length), velocity, 0, nullptr);

                if (n == nullptr)
                    return;

                auto state = n->state;

                for (auto& [id, v] : starts)
                    state.setProperty (id, v, nullptr);

                for (auto& c : changes)
                    te::MidiExpression::createAndAddExpressionToNote (state, *c.type, te::BeatPosition::fromBeats (c.beat), c.value, nullptr);
            };

            note (60, 0.0, 3.0, 100, { { te::IDs::bend, 0.5f }, { te::IDs::timb, 0.3f } },
                  { { &te::IDs::PRESSURE, 0.0, 0.2f }, { &te::IDs::PITCHBEND, 0.5, 2.0f }, { &te::IDs::PRESSURE, 1.0, 0.8f },
                    { &te::IDs::PITCHBEND, 1.5, -3.0f }, { &te::IDs::TIMBRE, 2.0, 0.9f } });
            note (64, 0.5, 2.5, 90, {}, { { &te::IDs::PRESSURE, 0.25, 0.6f }, { &te::IDs::PITCHBEND, 1.0, 12.0f } });
            note (67, 1.0, 1.0, 80, { { te::IDs::pres, 0.4f } }, {});
            note (60, 3.5, 2.0, 70, {}, { { &te::IDs::PITCHBEND, 0.75, 1.0f } });
            note (72, 4.0, 1.0, 110, { { te::IDs::lift, 40.0f }, { te::IDs::bend, -1.0f } }, { { &te::IDs::TIMBRE, 0.5, 0.1f } });
        };

        cases.push_back ({ "an MPE clip, each note bending and pressing on a channel of its own", [&] (te::Edit& e)
        {
            auto t = tracks (e, 1);
            mpeNotes (*t[0]);
            addAtStart (*t[0], "elsewherePoly");
        }, 4.0, 1.0 });
        cases.back().mirrored = true;

        cases.push_back ({ "an MPE clip played from partway through its held notes", [&] (te::Edit& e)
        {
            auto t = tracks (e, 1);
            mpeNotes (*t[0]);
            addAtStart (*t[0], "elsewherePoly");
        }, 4.0, 1.0, 1.1 });
        cases.back().mirrored = true;

        // And both again from Tracktion's own clips, played on the engine's players (which is
        // what the engine falls back to where it can't read a clip itself)
        cases.push_back ({ "an MPE clip, read by Tracktion", [&] (te::Edit& e)
        {
            auto t = tracks (e, 1);
            mpeNotes (*t[0]);
            addAtStart (*t[0], "elsewherePoly");
        }, 4.0, 1.0 });

        // Hosted plug-ins, in each format. Surge XT Effects after a device on a track and on the
        // song's output, with the tempo changing partway (they're told where the song is), which
        // should come out the same to the bit. And Surge XT playing notes with its controllers:
        // it doesn't play the same twice (not even on Tracktion), so it's checked more loosely
        for (auto& surge : findSurge (engine))
        {
            cases.push_back ({ "a hosted effect on a track and the song's output (" + surge.format + ")", [&, surge] (te::Edit& e)
            {
                // Known to whichever engine plays it, the live rig's included
                KnownPlugins::add (surge.fx);
                e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0), 150.0, 0.0f);
                auto t = tracks (e, 2);
                notes (*t[0], 0.0, 3.5, 48, 21, true);
                addAtStart (*t[0], "elsewherePoly");
                t[0]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, surge.fx), 1, nullptr);
                notes (*t[1], 0.5, 3.0, 60, 22);
                addAtStart (*t[1], "elsewhereMono");
                e.getMasterPluginList().insertPlugin (e.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, surge.fx), -1, nullptr);
            }, 4.0, 1.0 });

            // Its controls automated and moved by LFOs, which the engine moves: one by a curve,
            // one by an LFO following the song, one by both, at two tempos
            cases.push_back ({ "a hosted effect's controls automated and moved by modulators (" + surge.format + ")", [&, surge] (te::Edit& e)
            {
                KnownPlugins::add (surge.fx);
                e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0), 150.0, 0.0f);
                auto t = tracks (e, 1);
                notes (*t[0], 0.0, 3.5, 48, 24, true);
                addAtStart (*t[0], "elsewherePoly");
                auto fx = e.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, surge.fx);
                t[0]->pluginList.insertPlugin (fx, 1, nullptr);
                auto params = fx->getAutomatableParameters();

                if (params.size() < 12)
                    return;

                curve (params[4], { { 0.0f, 0.2f, 0.0f }, { 2.5f, 0.7f, 0.3f } });

                if (auto lfo = Modulators::addLFO (*t[0]))
                {
                    lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::quarter, juce::dontSendNotification);
                    params[5]->addModifier (*lfo, 0.4f);
                }

                curve (params[11], { { 0.0f, 0.6f, 0.0f }, { 3.0f, 0.3f, 0.0f } });

                if (auto lfo = Modulators::addLFO (*t[0]))
                {
                    lfo->waveParam->setParameter ((float) te::LFOModifier::waveSquare, juce::dontSendNotification);
                    lfo->syncTypeParam->setParameter ((float) te::ModifierCommon::transport, juce::dontSendNotification);
                    lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::hertz, juce::dontSendNotification);
                    lfo->rateParam->setParameter (2.0f, juce::dontSendNotification);
                    params[11]->addModifier (*lfo, -0.2f, 0.0f, 0.3f);
                }
            }, 4.0, 1.0 });

            Case instrument { "a hosted instrument (" + surge.format + ")", [&, surge] (te::Edit& e)
            {
                KnownPlugins::add (surge.synth);
                auto t = tracks (e, 1);
                notes (*t[0], 0.0, 3.5, 48, 23, true);
                t[0]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, surge.synth), 0, nullptr);
            }, 4.0, 1.0 };
            instrument.alike = true;
            cases.push_back (instrument);

            // Its dry and wet levels set, so some of what goes in comes through as it was
            cases.push_back ({ "a hosted effect with its dry and wet levels set (" + surge.format + ")", [&, surge] (te::Edit& e)
            {
                KnownPlugins::add (surge.fx);
                auto t = tracks (e, 1);
                notes (*t[0], 0.0, 3.5, 50, 25, true);
                addAtStart (*t[0], "elsewherePoly");
                auto fx = e.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, surge.fx);
                t[0]->pluginList.insertPlugin (fx, 1, nullptr);

                // The dry and wet levels come first, on Tracktion's type and Elsewhere's own
                if (auto levels = fx->getAutomatableParameters(); levels.size() >= 2)
                {
                    levels[0]->setParameter (0.6f, juce::sendNotification);
                    levels[1]->setParameter (0.5f, juce::sendNotification);
                }
            }, 4.0, 1.0 });

            // An instrument played from partway in, its held notes let go at the jump
            Case partway { "a hosted instrument, from partway in (" + surge.format + ")", instrument.make, 4.0, 1.0, 1.3 };
            partway.alike = true;
            cases.push_back (partway);
        }

        // Each hosted case again, with the plug-ins made as Elsewhere's own type for the engine
        // (and Tracktion's for Tracktion), which should sound the same
        for (size_t i = 0, n = cases.size(); i < n; ++i)
        {
            if (! cases[i].name.startsWith ("a hosted"))
                continue;

            auto own = cases[i];
            own.name = own.name.replace ("a hosted", "an own-type hosted");
            own.ownHostedType = true;
            cases.push_back (own);
        }

        juce::WavAudioFormat wav;

        for (size_t index = 0; index < cases.size(); ++index)
        {
            auto& k = cases[index];
            const auto label = "song " + k.name;

            if (auto* only = std::getenv ("ELSEWHERE_ENGINE_TEST_ONLY"); only != nullptr && ! k.name.contains (only))
                continue;
            const auto stem = "song-" + juce::String ((int) index + 1);

            // Tracktion's render of one copy of the song
            juce::AudioBuffer<float> expected;
            {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (stem + "-tracktion.tracktionedit"));
            edit->filePathResolver = [audio = folder.getChildFile ("audio")] (const juce::String& path)
            {
                return juce::File::isAbsolutePath (path) ? juce::File (path) : audio.getChildFile (juce::File::createFileWithoutCheckingPath (path).getFileName());
            };
            HostedPlugin::setOnForTests (false);
            (k.asItShouldPlay != nullptr ? k.asItShouldPlay : k.make) (*edit);
            HostedPlugin::setOnForTests (std::nullopt);
            makeCurvesReady (*edit);

            auto file = folder.getChildFile (stem + "-tracktion.wav");
            te::Renderer::Parameters p (*edit);
            p.destFile = file;
            p.tracksToDo = te::toBitSet (k.rendered != nullptr && k.asItShouldPlay == nullptr ? k.rendered (*edit) : te::getAllTracks (*edit));
            p.audioFormat = &wav;
            p.bitDepth = 32;
            p.blockSizeForAudio = k.blockSize;
            p.sampleRateForAudio = k.sampleRate;
            p.time = { te::TimePosition::fromSeconds (k.start), te::TimePosition::fromSeconds (k.seconds) };
            p.endAllowance = te::TimeDuration::fromSeconds (k.tail);
            p.useMasterPlugins = true;
            p.canRenderInMono = false;
            p.ditheringEnabled = false;
            p.checkNodesForAudio = false;
            file.deleteFile();

            // Tracktion's own render, with the engine switched off (otherwise the render is the engine's)
            {
                const bool wasOwn = engine::isOwn();
                engine::setOwn (false);
                te::Renderer::renderToFile ("Test", p);
                engine::setOwn (wasOwn);
            }

            juce::AudioFormatManager fm;
            fm.registerBasicFormats();

            if (std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file)); reader != nullptr)
            {
                expected.setSize ((int) reader->numChannels, (int) reader->lengthInSamples);
                reader->read (&expected, 0, expected.getNumSamples(), 0, true, true);
            }
            }

            // And the engine's, of another
            std::vector<std::vector<float>> got (2);
            juce::String whyNot;
            std::string error;
            bool rendered = false;
            {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (stem + "-engine.tracktionedit"));
            edit->filePathResolver = [audio = folder.getChildFile ("audio")] (const juce::String& path)
            {
                return juce::File::isAbsolutePath (path) ? juce::File (path) : audio.getChildFile (juce::File::createFileWithoutCheckingPath (path).getFileName());
            };
            HostedPlugin::setOnForTests (k.ownHostedType);
            k.make (*edit);
            HostedPlugin::setOnForTests (std::nullopt);

            if (k.ownHostedType)
            {
                int ownType = 0;

                for (auto* p : te::getAllPlugins (*edit, false))
                    ownType += dynamic_cast<HostedPlugin*> (p) != nullptr ? 1 : 0;

                c.check (label + ": made as Elsewhere's own type", ownType > 0);
            }

            makeCurvesReady (*edit);
            std::unique_ptr<engine::EditHistory> history;

            if (k.mirrored)
                history = std::make_unique<engine::EditHistory> (*edit);

            engine::Song song;
            engine::TempoMap tempo;
            engine::SongChoices choices;

            if (k.rendered != nullptr)
                choices.tracks = k.rendered (*edit);

            if (engine::songFromEdit (*edit, song, tempo, whyNot, choices))
            {
                engine::Render::Options o;
                o.sampleRate = k.sampleRate;
                o.blockSize = k.blockSize;
                o.startSeconds = k.start;
                o.endSeconds = k.seconds;
                o.tailSeconds = k.tail;

                // Hosted plug-ins set up for it as an export sets them up
                engine::HostedPluginsRendering hosted (song);
                engine::Render::Session session;

                if (session.prepare (song, tempo, o, error))
                {
                    hosted.flush (o.sampleRate, o.blockSize);

                    rendered = session.run ([&] (const float* const* ch, int numChannels, int n)
                    {
                        for (int i = 0; i < numChannels && i < 2; ++i)
                            got[(size_t) i].insert (got[(size_t) i].end(), ch[i], ch[i] + n);
                        return true;
                    }, error);
                }
            }
            }

            if (! c.check (label + ": the engine plays it", rendered, whyNot + juce::String (error)))
                continue;

            if (k.alike)
            {
                std::vector<std::vector<float>> tracktions (2);

                for (int ch = 0; ch < 2; ++ch)
                    if (ch < expected.getNumChannels())
                        tracktions[(size_t) ch].assign (expected.getReadPointer (ch), expected.getReadPointer (ch) + expected.getNumSamples());

                checkAlike (c, label, tracktions, got, k.sampleRate);
                continue;
            }

            const auto length = (int) got[0].size();
            int firstDifference = -1;
            float largest = 0.0f, peak = 0.0f;

            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < std::min (length, expected.getNumSamples()); ++i)
                {
                    const auto a = ch < expected.getNumChannels() ? expected.getSample (ch, i) : 0.0f;
                    const auto b = got[(size_t) ch][(size_t) i];
                    peak = std::max (peak, std::abs (a));

                    if (! sameSample (a, b))
                    {
                        if (firstDifference < 0 || i < firstDifference)
                            firstDifference = i;

                        largest = std::max (largest, std::abs (a - b));
                    }
                }

            if (k.glides)
            {
                checkGlides (c, label, length == expected.getNumSamples() && expected.getNumChannels() == 2, firstDifference, largest, peak);
                continue;
            }

            if (k.stretches)
            {
                std::vector<std::vector<float>> tracktions (2);

                for (int ch = 0; ch < 2; ++ch)
                    if (ch < expected.getNumChannels())
                        tracktions[(size_t) ch].assign (expected.getReadPointer (ch), expected.getReadPointer (ch) + expected.getNumSamples());

                checkSameSound (c, label, tracktions, got, k.sampleRate);
                continue;
            }

            const bool same = length == expected.getNumSamples() && expected.getNumChannels() == 2 && firstDifference < 0;
            c.check (label + (k.asItShouldPlay != nullptr ? ": the same to the bit as what it should play, rendered by Tracktion (peak "
                                                        : ": the same to the bit as Tracktion's (peak ") + juce::String (peak, 3) + ")",
                     same && peak > 0.001f,
                     same ? juce::String() : juce::String (length) + " vs " + juce::String (expected.getNumSamples()) + " samples, first differs at "
                                                + juce::String (firstDifference) + ", by up to " + juce::String (largest, 9));

            if (! same)
            {
                juce::AudioBuffer<float> b (2, length);

                for (int ch = 0; ch < 2; ++ch)
                    b.copyFrom (ch, 0, got[(size_t) ch].data(), length);

                auto f = folder.getChildFile (stem + "-engine.wav");
                f.deleteFile();

                std::unique_ptr<juce::OutputStream> out (f.createOutputStream());

                if (out != nullptr)
                    if (auto w = wav.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (k.sampleRate).withNumChannels (2).withBitsPerSample (32)))
                        w->writeFromAudioSampleBuffer (b, 0, length);
            }
        }

        // An automated device's MIDI lands where it makes it: an Arp with a curve that holds its
        // gate still is played in pieces, and what it plays into an instrument comes out just as
        // it does with the Arp played whole
        {
            auto renderOnEngine = [&] (bool automated, const juce::String& stem, juce::String& why)
            {
                std::vector<std::vector<float>> got (2);
                auto edit = te::createEmptyEdit (engine, folder.getChildFile (stem + ".tracktionedit"));
                auto t = tracks (*edit, 1)[0];
                notes (*t, 0.0, 4.0, 52, 87);
                addAtStart (*t, "elsewherePoly");
                auto arp = addAtStart (*t, "elsewhereArp");

                if (automated)
                    curve (control (*arp, "gate"), { { 0.0f, 60.0f, 0.0f }, { 4.0f, 60.0f, 0.0f } });

                makeCurvesReady (*edit);
                engine::Song song;
                engine::TempoMap tempo;
                std::string error;

                if (engine::songFromEdit (*edit, song, tempo, why))
                {
                    engine::Render::Options o;
                    o.sampleRate = 48000.0;
                    o.blockSize = 512;
                    o.endSeconds = 4.0;
                    o.tailSeconds = 1.0;
                    engine::Render::Session session;

                    if (! session.prepare (song, tempo, o, error)
                         || ! session.run ([&] (const float* const* ch, int numChannels, int n)
                                           {
                                               for (int i = 0; i < numChannels && i < 2; ++i)
                                                   got[(size_t) i].insert (got[(size_t) i].end(), ch[i], ch[i] + n);
                                               return true;
                                           }, error))
                        why = error;
                }

                return got;
            };

            juce::String whyWhole, whyPieces;
            const auto whole = renderOnEngine (false, "arp-whole", whyWhole);
            const auto pieces = renderOnEngine (true, "arp-pieces", whyPieces);
            float peak = 0.0f;

            for (auto& ch : whole)
                for (auto v : ch)
                    peak = std::max (peak, std::abs (v));

            c.check ("an automated device's MIDI lands where it makes it: an Arp played in pieces plays an instrument as it does whole (peak "
                       + juce::String (peak, 3) + ")",
                     whyWhole.isEmpty() && whyPieces.isEmpty() && ! whole[0].empty() && whole == pieces && peak > 0.001f,
                     whyWhole + whyPieces + (whole == pieces ? "" : " they differ"));
        }

        // An MPE clip played in beats (as a Session clip is) lands where it does played in
        // seconds, at a tempo where a beat isn't a second (Tracktion times its notes in seconds
        // there, so this is checked against the engine's own render in seconds, itself the same
        // to the bit as Tracktion's)
        {
            auto renderMpe = [&] (bool inBeats, const juce::String& stem, juce::String& why)
            {
                std::vector<std::vector<float>> got (2);
                auto edit = te::createEmptyEdit (engine, folder.getChildFile (stem + ".tracktionedit"));
                edit->tempoSequence.getTempo (0)->setBpm (93.0);
                auto t = tracks (*edit, 1)[0];
                mpeNotes (*t);
                addAtStart (*t, "elsewherePoly");

                for (auto* clip : t->getClips())
                    if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                        mc->setUsesProxy (! inBeats);

                const auto history = std::make_unique<engine::EditHistory> (*edit);
                engine::Song song;
                engine::TempoMap tempo;
                std::string error;

                if (engine::songFromEdit (*edit, song, tempo, why))
                {
                    engine::Render::Options o;
                    o.sampleRate = 48000.0;
                    o.blockSize = 512;
                    o.endSeconds = 4.0;
                    o.tailSeconds = 1.0;
                    engine::Render::Session session;

                    if (! session.prepare (song, tempo, o, error)
                         || ! session.run ([&] (const float* const* ch, int numChannels, int n)
                                           {
                                               for (int i = 0; i < numChannels && i < 2; ++i)
                                                   got[(size_t) i].insert (got[(size_t) i].end(), ch[i], ch[i] + n);
                                               return true;
                                           }, error))
                        why = error;
                }

                return got;
            };

            juce::String whySeconds, whyBeats;
            const auto inSeconds = renderMpe (false, "mpe-seconds", whySeconds);
            const auto inBeats = renderMpe (true, "mpe-beats", whyBeats);
            double energy = 0.0, difference = 0.0;

            for (size_t ch = 0; ch < 2; ++ch)
                for (size_t i = 0; i < std::min (inSeconds[ch].size(), inBeats[ch].size()); ++i)
                {
                    energy += (double) inSeconds[ch][i] * inSeconds[ch][i];
                    difference += ((double) inSeconds[ch][i] - inBeats[ch][i]) * ((double) inSeconds[ch][i] - inBeats[ch][i]);
                }

            const auto ratio = energy > 0.0 ? difference / energy : 1.0;
            c.check ("an MPE clip played in beats lands where it does in seconds, at 93 BPM (difference "
                       + juce::String (ratio, 4) + " of its energy, from note-offs a tenth of a millisecond apart)",
                     whySeconds.isEmpty() && whyBeats.isEmpty() && energy > 0.0 && ratio < 0.02,
                     whySeconds + whyBeats);
        }

        // And each played live, through a pretend interface, on Tracktion and on the engine
        for (size_t index = 0; index < cases.size(); ++index)
        {
            auto& k = cases[index];

            if (k.asItShouldPlay != nullptr || k.rendered != nullptr || k.freeRuns)
                continue;   // about what a render does

            const auto label = "live " + k.name;

            if (auto* only = std::getenv ("ELSEWHERE_ENGINE_TEST_ONLY"); only != nullptr && ! k.name.contains (only))
                continue;
            const auto stem = "live-" + juce::String ((int) index + 1);
            const auto seconds = (k.seconds - k.start) + k.tail + 0.5;
            LiveRig rig (k.sampleRate, k.blockSize);

            bool tracktionUsedEngine = false, engineUsedEngine = false;
            juce::String ignored, whyNot;
            LiveRig::Extras extras {};

            if (k.asItPlays != nullptr)
                extras.feed = [&k] (int block, juce::AudioBuffer<float>&, juce::MidiBuffer&) { k.asItPlays (block); };

            // Hosted plug-ins made as Tracktion's type for Tracktion, and for the engine as the case says
            auto makeAs = [&k] (bool ownType)
            {
                return [&k, ownType] (te::Edit& e)
                {
                    HostedPlugin::setOnForTests (ownType);
                    k.make (e);
                    HostedPlugin::setOnForTests (std::nullopt);
                };
            };

            auto expected = rig.play (makeAs (false), folder.getChildFile (stem + "-tracktion.tracktionedit"), folder.getChildFile ("audio"),
                                      k.start, seconds, false, tracktionUsedEngine, ignored, extras);
            auto got = rig.play (makeAs (k.ownHostedType), folder.getChildFile (stem + "-engine.tracktionedit"), folder.getChildFile ("audio"),
                                 k.start, seconds, true, engineUsedEngine, whyNot, extras);

            c.check (label + ": Tracktion plays it when the engine's off", ! tracktionUsedEngine);

            if (! c.check (label + ": the engine plays it", engineUsedEngine, whyNot))
                continue;

            // Elsewhere's own type played by Tracktion's playback too, as a song the engine
            // doesn't take yet is played: as Tracktion's own type plays there
            if (k.ownHostedType)
            {
                bool usedEngine = false;
                juce::String unused;
                auto byTracktion = rig.play (makeAs (true), folder.getChildFile (stem + "-own-type-tracktion.tracktionedit"), folder.getChildFile ("audio"),
                                             k.start, seconds, false, usedEngine, unused, extras);

                if (k.alike)
                {
                    checkAlike (c, label + ", by Tracktion's playback", expected, byTracktion, k.sampleRate);
                }
                else
                {
                    int first = -1;
                    float most = 0.0f;

                    for (size_t ch = 0; ch < 2; ++ch)
                        for (size_t i = 0; i < std::min (expected[ch].size(), byTracktion[ch].size()); ++i)
                            if (! sameSample (expected[ch][i], byTracktion[ch][i]))
                            {
                                if (first < 0 || (int) i < first)
                                    first = (int) i;

                                most = std::max (most, std::abs (expected[ch][i] - byTracktion[ch][i]));
                            }

                    c.check (label + ": by Tracktion's playback, the same to the bit as Tracktion's own type",
                             ! usedEngine && first < 0 && expected[0].size() == byTracktion[0].size(),
                             first < 0 ? juce::String() : "first differs at " + juce::String (first) + ", by up to " + juce::String (most, 9));
                }
            }

            if (k.alike)
            {
                checkAlike (c, label + ", live", expected, got, k.sampleRate);
                continue;
            }

            int firstDifference = -1;
            float largest = 0.0f, peak = 0.0f;

            for (size_t ch = 0; ch < 2; ++ch)
                for (size_t i = 0; i < std::min (expected[ch].size(), got[ch].size()); ++i)
                {
                    const auto a = expected[ch][i], b = got[ch][i];
                    peak = std::max (peak, std::abs (a));

                    if (! sameSample (a, b))
                    {
                        if (firstDifference < 0 || (int) i < firstDifference)
                            firstDifference = (int) i;

                        largest = std::max (largest, std::abs (a - b));
                    }
                }

            if (k.glides)
            {
                checkGlides (c, label + ", live", expected[0].size() == got[0].size(), firstDifference, largest, peak);
                continue;
            }

            if (k.stretches)
            {
                checkSameSound (c, label + ", live", expected, got, k.sampleRate);
                continue;
            }

            c.check (label + ": the same to the bit as Tracktion's, live (peak " + juce::String (peak, 3) + ")",
                     firstDifference < 0 && peak > 0.001f,
                     firstDifference < 0 ? juce::String() : "first differs at " + juce::String (firstDifference)
                                                              + ", by up to " + juce::String (largest, 9));
        }

        // Tracks sent to another output, played live through a pretend interface with two pairs
        // of outputs: a late track on the main output through the song's chain, and two tracks
        // on the other, each output the same to the bit as Tracktion plays it
        {
            const juce::String label = "live tracks sent to another output";
            LiveRig rig (48000.0, 512, 0, 4);
            auto& dm = rig.engine.getDeviceManager();

            if (c.check (label + ": the pretend interface has two outputs", dm.getNumWaveOutDevices() >= 2,
                         juce::String (dm.getNumWaveOutDevices()) + " outputs"))
            {
                const auto otherID = dm.getWaveOutDevice (0)->getDeviceID() == dm.getDefaultWaveOutDeviceID()
                                       ? dm.getWaveOutDevice (1)->getDeviceID() : dm.getWaveOutDevice (0)->getDeviceID();

                auto make = [&] (te::Edit& e)
                {
                    auto t = tracks (e, 3);
                    notes (*t[0], 0.0, 3.0, 45, 40);
                    addAtStart (*t[0], "elsewhereMono");
                    add (*t[0], "elsewhereAmp");
                    notes (*t[1], 0.0, 3.0, 60, 41);
                    addAtStart (*t[1], "elsewherePoly");
                    add (*t[1], "elsewhereReverb");
                    notes (*t[2], 0.5, 3.0, 52, 42);
                    addAtStart (*t[2], "elsewhereHaze");
                    e.getMasterPluginList().insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereMaster", {}), -1, nullptr);

                    if (auto master = e.getMasterVolumePlugin())
                        master->setVolumeDb (-3.0f);

                    t[1]->getOutput().setOutputToDeviceID (otherID);
                    t[2]->getOutput().setOutputToDeviceID (otherID);
                };

                bool tracktionUsedEngine = false, engineUsedEngine = false;
                juce::String ignored, whyNot;
                auto expected = rig.play (make, folder.getChildFile ("live-outputs-tracktion.tracktionedit"), folder.getChildFile ("audio"),
                                          0.0, 4.0, false, tracktionUsedEngine, ignored);
                auto got = rig.play (make, folder.getChildFile ("live-outputs-engine.tracktionedit"), folder.getChildFile ("audio"),
                                     0.0, 4.0, true, engineUsedEngine, whyNot);

                c.check (label + ": Tracktion plays it when the engine's off", ! tracktionUsedEngine);

                if (c.check (label + ": the engine plays it", engineUsedEngine, whyNot))
                {
                    c.check (label + ": the engine plays every block whole, in place of Tracktion's graph",
                             rig.hostedBlocks >= rig.blocksPlayed && rig.blocksPlayed > 0,
                             juce::String (rig.hostedBlocks) + " of " + juce::String (rig.blocksPlayed) + " " + rig.whyNotWhole);
                    int firstDifference = -1, differingChannel = -1;
                    float peaks[4] = {};

                    for (size_t ch = 0; ch < 4 && ch < expected.size() && ch < got.size(); ++ch)
                        for (size_t i = 0; i < std::min (expected[ch].size(), got[ch].size()); ++i)
                        {
                            peaks[ch] = std::max (peaks[ch], std::abs (expected[ch][i]));

                            if (std::memcmp (&expected[ch][i], &got[ch][i], sizeof (float)) != 0 && (firstDifference < 0 || (int) i < firstDifference))
                            {
                                firstDifference = (int) i;
                                differingChannel = (int) ch;
                            }
                        }

                    c.check (label + ": each output the same to the bit as Tracktion's (peaks " + juce::String (peaks[0], 3) + ", "
                               + juce::String (peaks[2], 3) + ")",
                             expected.size() == 4 && got.size() == 4 && firstDifference < 0 && peaks[0] > 0.001f && peaks[2] > 0.001f,
                             firstDifference < 0 ? juce::String() : "first differs at " + juce::String (firstDifference)
                                                                      + " on channel " + juce::String (differingChannel + 1));
                }

                // Rendered, every track goes through the song's output, wherever it's sent
                juce::AudioBuffer<float> theirs;
                std::vector<std::vector<float>> ours (2);
                {
                    auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("render-outputs-tracktion.tracktionedit"));
                    make (*edit);
                    makeCurvesReady (*edit);
                    auto file = folder.getChildFile ("render-outputs-tracktion.wav");
                    te::Renderer::Parameters p (*edit);
                    p.destFile = file;
                    p.tracksToDo = te::toBitSet (te::getAllTracks (*edit));
                    p.audioFormat = &wav;
                    p.bitDepth = 32;
                    p.blockSizeForAudio = 512;
                    p.sampleRateForAudio = 48000.0;
                    p.time = { te::TimePosition(), te::TimePosition::fromSeconds (4.0) };
                    p.useMasterPlugins = true;
                    p.canRenderInMono = false;
                    p.ditheringEnabled = false;
                    p.checkNodesForAudio = false;
                    file.deleteFile();

                    // With the engine switched off, so the render is Tracktion's own
                    const bool wasOwn = engine::isOwn();
                    engine::setOwn (false);
                    te::Renderer::renderToFile ("Test", p);
                    engine::setOwn (wasOwn);

                    juce::AudioFormatManager fm;
                    fm.registerBasicFormats();

                    if (std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file)); reader != nullptr)
                    {
                        theirs.setSize ((int) reader->numChannels, (int) reader->lengthInSamples);
                        reader->read (&theirs, 0, theirs.getNumSamples(), 0, true, true);
                    }
                }
                {
                    auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("render-outputs-engine.tracktionedit"));
                    make (*edit);
                    makeCurvesReady (*edit);
                    engine::Song song;
                    engine::TempoMap tempo;
                    juce::String why;
                    std::string error;

                    if (engine::songFromEdit (*edit, song, tempo, why))
                    {
                        engine::Render::Options o;
                        o.sampleRate = 48000.0;
                        o.blockSize = 512;
                        o.endSeconds = 4.0;
                        engine::Render::render (song, tempo, o, [&] (const float* const* ch, int numChannels, int n)
                        {
                            for (int i = 0; i < numChannels && i < 2; ++i)
                                ours[(size_t) i].insert (ours[(size_t) i].end(), ch[i], ch[i] + n);
                            return true;
                        }, error);
                    }
                }

                bool sameRender = theirs.getNumChannels() == 2 && (int) ours[0].size() == theirs.getNumSamples() && ! ours[0].empty();

                for (int ch = 0; ch < 2 && sameRender; ++ch)
                    sameRender = std::memcmp (theirs.getReadPointer (ch), ours[(size_t) ch].data(), sizeof (float) * ours[0].size()) == 0;

                c.check ("render tracks sent to another output: every track through the song's output, the same to the bit as Tracktion's",
                         sameRender, juce::String ((int) ours[0].size()) + " vs " + juce::String (theirs.getNumSamples()) + " samples");
            }
        }

        // A track sent to a MIDI output, played live: the notes go out of the pretend interface's
        // MIDI output as Tracktion sends them, while another track plays on the main output
        [&]
        {
            const juce::String label = "live track sent to a MIDI output";
            LiveRig rig (48000.0, 512);
            auto& dm = rig.engine.getDeviceManager();
            dm.rescanMidiDeviceList();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            te::MidiOutputDevice* midiOut = nullptr;

            // (the pretend interface's own, never a real one plugged in)
            for (int i = 0; i < dm.getNumMidiOutDevices() && midiOut == nullptr; ++i)
                if (auto d = dm.getMidiOutDevice (i); d != nullptr && d->getName() == TRANS("MIDI Output"))
                    midiOut = d;

            if (midiOut != nullptr && ! midiOut->isEnabled())
                midiOut->setEnabled (true);

            if (! c.check (label + ": the pretend interface has a MIDI output", midiOut != nullptr,
                           juce::String (dm.getNumMidiOutDevices()) + " MIDI outputs"))
                return;

            const auto outID = midiOut->getDeviceID();

            auto make = [&] (te::Edit& e)
            {
                auto t = tracks (e, 2);
                notes (*t[0], 0.0, 3.0, 45, 40);
                addAtStart (*t[0], "elsewhereMono");
                notes (*t[1], 0.25, 3.0, 60, 41);
                notes (*t[1], 1.0, 2.5, 67, 42);
                t[1]->getOutput().setOutputToDeviceID (outID);
            };

            bool tracktionUsedEngine = false, engineUsedEngine = false;
            juce::String ignored, whyNot;
            auto expected = rig.play (make, folder.getChildFile ("live-midi-out-tracktion.tracktionedit"), folder.getChildFile ("audio"),
                                      0.0, 4.0, false, tracktionUsedEngine, ignored);
            const auto expectedMidi = rig.sentMidi;
            auto got = rig.play (make, folder.getChildFile ("live-midi-out-engine.tracktionedit"), folder.getChildFile ("audio"),
                                 0.0, 4.0, true, engineUsedEngine, whyNot);
            const auto gotMidi = rig.sentMidi;

            c.check (label + ": Tracktion plays it when the engine's off", ! tracktionUsedEngine);

            if (! c.check (label + ": the engine plays it", engineUsedEngine, whyNot))
                return;

            c.check (label + ": the engine plays every block whole, in place of Tracktion's graph",
                     rig.hostedBlocks >= rig.blocksPlayed && rig.blocksPlayed > 0,
                     juce::String (rig.hostedBlocks) + " of " + juce::String (rig.blocksPlayed) + " " + rig.whyNotWhole);

            int firstDifference = -1;
            float peak = 0.0f;

            for (size_t ch = 0; ch < 2 && ch < expected.size() && ch < got.size(); ++ch)
                for (size_t i = 0; i < std::min (expected[ch].size(), got[ch].size()); ++i)
                {
                    peak = std::max (peak, std::abs (expected[ch][i]));

                    if (std::memcmp (&expected[ch][i], &got[ch][i], sizeof (float)) != 0 && (firstDifference < 0 || (int) i < firstDifference))
                        firstDifference = (int) i;
                }

            c.check (label + ": the main output the same to the bit as Tracktion's (peak " + juce::String (peak, 3) + ")",
                     firstDifference < 0 && peak > 0.001f,
                     firstDifference < 0 ? juce::String() : "first differs at " + juce::String (firstDifference));

            int noteOns = 0;

            for (auto& m : expectedMidi)
                if (m.second.size() == 3 && (m.second[0] & 0xf0) == 0x90 && m.second[2] > 0)
                    ++noteOns;

            juce::String apart;

            for (size_t i = 0; i < std::max (expectedMidi.size(), gotMidi.size()) && apart.isEmpty(); ++i)
                if (i >= expectedMidi.size() || i >= gotMidi.size() || expectedMidi[i] != gotMidi[i])
                {
                    auto show = [] (const std::vector<std::pair<int, std::vector<std::uint8_t>>>& v, size_t at)
                    {
                        if (at >= v.size())
                            return juce::String ("nothing");

                        return juce::String::toHexString (v[at].second.data(), (int) v[at].second.size()) + " at " + juce::String (v[at].first);
                    };

                    apart = "message " + juce::String ((int) i + 1) + ": Tracktion sent " + show (expectedMidi, i) + ", the engine " + show (gotMidi, i);
                }

            c.check (label + ": the same MIDI at the same samples as Tracktion sends (" + juce::String ((int) expectedMidi.size())
                       + " messages, " + juce::String (noteOns) + " notes on)",
                     apart.isEmpty() && noteOns >= 2, apart);
        }();

        // Tracks played into other tracks, live: a synth's sound into a track with its own
        // notes and devices, notes into a track with only an instrument, and a track played
        // in but not monitored; the same to the bit as Tracktion plays them
        [&]
        {
            const juce::String label = "live tracks played into other tracks";
            LiveRig rig (48000.0, 512);

            auto make = [&] (te::Edit& e)
            {
                auto t = tracks (e, 5);
                notes (*t[0], 0.0, 3.0, 45, 50);
                addAtStart (*t[0], "elsewhereHaze");    // (a source that isn't late: see the docs)
                add (*t[0], "elsewhereReverb");
                notes (*t[1], 0.0, 3.0, 60, 51);
                addAtStart (*t[1], "elsewherePoly");
                add (*t[1], "elsewhereAmp");
                notes (*t[2], 0.25, 3.0, 64, 52);
                addAtStart (*t[3], "elsewhereHaze");
                notes (*t[4], 0.5, 3.0, 52, 53);
                addAtStart (*t[4], "elsewhereHaze");
            };

            LiveRig::Extras extras;
            extras.capture = false;
            extras.connected = [] (te::Edit& e)
            {
                auto t = te::getAudioTracks (e);

                auto playInto = [] (te::AudioTrack& from, te::AudioTrack& to, te::InputDevice::DeviceType type, te::InputDevice::MonitorMode mode)
                {
                    auto& device = type == te::InputDevice::trackMidiDevice ? static_cast<te::InputDevice&> (from.getMidiInputDevice())
                                                                            : static_cast<te::InputDevice&> (from.getWaveInputDevice());
                    device.setEnabled (true);
                    engine::setInputMonitor (device, engine::monitorOf (mode));
                    te::assignTrackAsInput (to, from, type);
                };

                playInto (*t[0], *t[1], te::InputDevice::trackWaveDevice, te::InputDevice::MonitorMode::on);
                playInto (*t[2], *t[3], te::InputDevice::trackMidiDevice, te::InputDevice::MonitorMode::on);
                playInto (*t[4], *t[1], te::InputDevice::trackWaveDevice, te::InputDevice::MonitorMode::off);
                e.restartPlayback();
            };

            bool tracktionUsedEngine = false, engineUsedEngine = false;
            juce::String ignored, whyNot;
            auto expected = rig.play (make, folder.getChildFile ("live-track-inputs-tracktion.tracktionedit"), folder.getChildFile ("audio"),
                                      0.0, 4.0, false, tracktionUsedEngine, ignored, extras);
            auto got = rig.play (make, folder.getChildFile ("live-track-inputs-engine.tracktionedit"), folder.getChildFile ("audio"),
                                 0.0, 4.0, true, engineUsedEngine, whyNot, extras);

            c.check (label + ": Tracktion plays it when the engine's off", ! tracktionUsedEngine);

            if (! c.check (label + ": the engine plays it", engineUsedEngine, whyNot))
                return;

            int firstDifference = -1;
            float peak = 0.0f;

            for (size_t ch = 0; ch < 2 && ch < expected.size() && ch < got.size(); ++ch)
                for (size_t i = 0; i < std::min (expected[ch].size(), got[ch].size()); ++i)
                {
                    peak = std::max (peak, std::abs (expected[ch][i]));

                    if (std::memcmp (&expected[ch][i], &got[ch][i], sizeof (float)) != 0 && (firstDifference < 0 || (int) i < firstDifference))
                        firstDifference = (int) i;
                }

            c.check (label + ": the same to the bit as Tracktion's (peak " + juce::String (peak, 3) + ")",
                     firstDifference < 0 && peak > 0.001f,
                     firstDifference < 0 ? juce::String() : "first differs at " + juce::String (firstDifference));
        }();
    }

    //==============================================================================
    /** Changes while a song plays live: muting a track and turning it back on (the engine
        builds a new graph without stopping), and Tracktion taking over partway through. */
    //==============================================================================
    /** Live inputs, the click and the count-in, played live on Tracktion and on the engine,
        which should come out the same to the bit. */
    //==============================================================================
    /** An engine on Elsewhere's own device layer with the pretend audio device (io/PretendAudio.h),
        which runs in real time on its own thread: a song played on it goes the whole of the
        real path, from the device through the engine's callback (engine/LiveCallback.h) and
        JUCE's and Tracktion's device managers, to the engine's graph. */
    struct DeviceRig
    {
        struct Behaviour : public ElsewhereEngineBehaviour
        {
            Behaviour() : ElsewhereEngineBehaviour (false) {}
            bool addSystemAudioIODeviceTypes() override     { return false; }
            void createAudioIODeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types) override
            {
                DeviceLayer::addPretendAudioDeviceType (types);
            }
        };

        DeviceRig (double sampleRate, int block)
            : rate (sampleRate),
              engine ("Elsewhere Device Test", std::make_unique<LiveRig::Interface>(), std::make_unique<Behaviour>())
        {
            engine.getDeviceManager().initialise (2, 2);
            auto& dm = devices();
            dm.setCurrentAudioDeviceType ("Pretend", true);
            auto setup = dm.getAudioDeviceSetup();
            setup.outputDeviceName = setup.inputDeviceName = "Pretend Device";
            setup.sampleRate = rate;
            setup.bufferSize = block;
            setup.useDefaultInputChannels = setup.useDefaultOutputChannels = true;
            error = dm.setAudioDeviceSetup (setup, true);
            engine.getDeviceManager().dispatchPendingUpdates();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        }

        ~DeviceRig()
        {
            devices().closeAudioDevice();
        }

        juce::AudioDeviceManager& devices()     { return engine.getDeviceManager().deviceManager; }

        juce::String describe()
        {
            juce::StringArray types;
            for (auto* t : devices().getAvailableDeviceTypes())
                types.add (t->getTypeName() + ": " + t->getDeviceNames().joinIntoString ("|"));
            auto* d = devices().getCurrentAudioDevice();
            return error + "; types " + types.joinIntoString (", ") + "; current " + (d == nullptr ? juce::String ("none")
                     : d->getTypeName() + " " + d->getName() + (d->isPlaying() ? " playing" : " not playing"));
        }

        bool isOpen()
        {
            auto* d = devices().getCurrentAudioDevice();
            return error.isEmpty() && d != nullptr && d->isPlaying() && d->getTypeName() == "Pretend";
        }

        /** Plays a song from the start for a while, on the engine or on Tracktion, and returns
            what came out of the device, from the block where it started. */
        std::vector<std::vector<float>> play (const std::function<void (te::Edit&)>& make, const juce::File& file,
                                              double seconds, bool onEngine, bool& playedOnEngine)
        {
            const bool wasOwn = engine::isOwn();
            engine::setOwn (onEngine);
            std::vector<std::vector<float>> out;

            {
                auto edit = te::createEmptyEdit (engine, file);
                const auto audioFolder = file.getParentDirectory();
                edit->filePathResolver = [audioFolder] (const juce::String& path)
                {
                    return juce::File::isAbsolutePath (path) ? juce::File (path) : audioFolder.getChildFile (juce::File::createFileWithoutCheckingPath (path).getFileName());
                };
                make (*edit);

                // Clips' sound made ready first, as the hosted rig does
                for (int i = 0; i < 1200; ++i)
                {
                    bool busy = false;

                    for (auto t : te::getAudioTracks (*edit))
                        for (auto* clip : t->getClips())
                            if (auto* a = dynamic_cast<te::AudioClipBase*> (clip))
                                busy = busy || a->isGeneratingPlaybackFile();

                    if (! busy)
                        break;

                    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
                }

                Playback playback (*edit);
                playback.connect();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                const auto blocksBefore = engine::LivePlayback::getNumBlocksPlayed();
                io::PretendAudio::keep (seconds + 1.0);
                playback.setPosition (te::TimePosition());
                playback.play();
                juce::MessageManager::getInstance()->runDispatchLoopUntil ((int) (seconds * 1000.0) + 300);
                playback.stop();
                out = io::PretendAudio::kept();
                juce::String why;
                const bool says = engine::LivePlayback::playsOnEngine (*edit, &why);
                float peak = 0.0f;
                for (auto& ch : out) for (auto x : ch) peak = std::max (peak, std::abs (x));
                auto* wo = engine.getDeviceManager().getDefaultWaveOutDevice();
                details = "kept " + juce::String (out.empty() ? 0 : (int) out[0].size()) + " samples, peak " + juce::String (peak, 4)
                            + ", blocks " + juce::String (engine::LivePlayback::getNumBlocksPlayed() - blocksBefore)
                            + ", engine says " + (says ? "yes" : "no: " + why)
                            + ", default out " + (wo == nullptr ? juce::String ("none") : wo->getName() + (wo->isEnabled() ? " on" : " off"))
                            + ", wave outs " + juce::String (engine.getDeviceManager().getNumWaveOutDevices())
                            + ", playing " + (playback.isPlaying() ? "yes" : "no");
                playedOnEngine = engine::LivePlayback::playsOnEngine (*edit)
                                  && engine::LivePlayback::getNumBlocksPlayed() - blocksBefore > (int64_t) (seconds * rate / 512.0 / 2.0);
                playback.stopAndDisconnect();
            }

            engine::setOwn (wasOwn);
            return out;
        }

        double rate;
        te::Engine engine;
        juce::String error, details;
    };

    /** Where sound first starts in a channel; -1 for none. */
    static int onsetOf (const std::vector<float>& channel)
    {
        for (size_t i = 0; i < channel.size(); ++i)
            if (std::abs (channel[i]) > 1.0e-6f)
                return (int) i;

        return -1;
    }

    /** Two recordings of the same song played live compared from where each one's sound starts:
        the first sample that differs (-1 for none) over the given length. */
    static int firstDifferenceFromOnset (const std::vector<std::vector<float>>& a, const std::vector<std::vector<float>>& b,
                                         int length, float& largest)
    {
        largest = 0.0f;
        int first = -1;

        for (size_t ch = 0; ch < std::min (a.size(), b.size()); ++ch)
        {
            const int oa = onsetOf (a[ch]), ob = onsetOf (b[ch]);

            if (oa < 0 || ob < 0 || oa + length > (int) a[ch].size() || ob + length > (int) b[ch].size())
                return 0;

            for (int i = 0; i < length; ++i)
            {
                const auto d = std::abs (a[ch][(size_t) (oa + i)] - b[ch][(size_t) (ob + i)]);

                if (d > 0.0f && first < 0)
                    first = i;

                largest = std::max (largest, d);
            }
        }

        return first;
    }

    /** Songs played live through the device layer and the pretend device (the whole real path)
        against the same played through Tracktion's hosted interface, on the engine and on
        Tracktion; and what else plays through the device beside the song. */
    void liveThroughDeviceLayer (Checks& c, const juce::File& outDir)
    {
        if (! DeviceLayer::isOwn())
            return;

        const double rate = 48000.0;
        const int block = 512;
        auto folder = outDir.getChildFile ("device-layer");
        folder.createDirectory();

        // A tone that starts half a second in and changes as it goes, so any slip shows
        auto tone = folder.getChildFile ("tone.wav");
        {
            tone.deleteFile();
            juce::AudioBuffer<float> b (2, (int) (1.0 * rate));

            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                b.setSample (0, i, 0.3f * std::sin ((float) i * 0.031f) * (1.0f - (float) i / (float) b.getNumSamples()));
                b.setSample (1, i, 0.2f * std::sin ((float) i * 0.0173f + 0.5f));
            }

            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (tone);
            juce::WavAudioFormat wav;

            if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (32)))
                writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }

        auto make = [tone] (te::Edit& edit)
        {
            edit.ensureNumberOfAudioTracks (1);
            te::getAudioTracks (edit)[0]->insertWaveClip ("tone", tone, { { te::TimePosition::fromSeconds (0.5), te::TimePosition::fromSeconds (1.5) },
                                                                           te::TimeDuration() }, false);
        };

        io::PretendAudio::Settings settings;
        settings.sampleRate = rate;
        settings.bufferSize = block;
        io::PretendAudio::enable (settings);

        for (const bool onEngine : { true, false })
        {
            const juce::String who = onEngine ? "on the engine" : "on Tracktion";
            std::vector<std::vector<float>> hostedOut, deviceOut;
            bool hostedUsed = false, deviceUsed = false;
            juce::String details;

            {
                LiveRig rig (rate, block);
                juce::String why;
                hostedOut = rig.play (make, folder.getChildFile (juce::String ("hosted-") + (onEngine ? "engine" : "tracktion") + ".tracktionedit"),
                                      folder, 0.0, 1.8, onEngine, hostedUsed, why);
            }

            {
                DeviceRig rig (rate, block);

                if (! c.check ("live through the device layer " + who + ": the pretend device opens", rig.isOpen(), rig.describe()))
                    continue;

                const auto guestBefore = engine::LivePlayback::getNumSongGuestBlocks();
                deviceOut = rig.play (make, folder.getChildFile (juce::String ("device-") + (onEngine ? "engine" : "tracktion") + ".tracktionedit"),
                                      1.8, onEngine, deviceUsed);
                details = rig.details;
                const auto guestBlocks = engine::LivePlayback::getNumSongGuestBlocks() - guestBefore;
                c.check ("live through the device layer " + who + ": " + (onEngine ? "the engine's own guest hands each block to the song, in place of JUCE's device manager"
                                                                                   : "JUCE's device manager plays the song"),
                         onEngine ? guestBlocks > 0 : guestBlocks == 0, juce::String (guestBlocks) + " blocks");
            }

            float largest = 0.0f;
            const int length = (int) (0.9 * rate);
            const int first = firstDifferenceFromOnset (hostedOut, deviceOut, length, largest);
            const int onset = deviceOut.empty() ? -1 : onsetOf (deviceOut[0]);

            c.check ("live through the device layer " + who + ": played by " + (onEngine ? "the engine" : "Tracktion"),
                     onEngine ? (deviceUsed && hostedUsed) : (! deviceUsed && ! hostedUsed), details);
            c.check ("live through the device layer " + who + ": the song came out of the device, the same to the bit as through Tracktion's hosted interface",
                     onset >= 0 && first < 0,
                     onset < 0 ? juce::String ("nothing came out") : "first differs at " + juce::String (first) + " after the onset, by up to " + juce::String (largest, 9));
        }

        // Something else played through the device beside the song: added and taken away while
        // the device runs, heard added to whatever else plays, and the load measured
        {
            struct Level : juce::AudioIODeviceCallback
            {
                void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outs, int numOuts, int n,
                                                       const juce::AudioIODeviceCallbackContext&) override
                {
                    for (int ch = 0; ch < numOuts; ++ch)
                        for (int i = 0; i < n; ++i)
                            outs[ch][i] = 0.125f;
                    ++blocks;
                }
                void audioDeviceAboutToStart (juce::AudioIODevice* d) override  { told = d != nullptr && d->getTypeName() == "Pretend"; }
                void audioDeviceStopped() override                              { ++stops; }
                std::atomic<int> blocks { 0 }, stops { 0 };
                bool told = false;
            };

            DeviceRig rig (rate, block);
            Level level;
            io::PretendAudio::keep (0.5);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
            const auto before = io::PretendAudio::kept();

            DeviceLayer::addAudioCallback (rig.devices(), &level);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            io::PretendAudio::keep (0.1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
            const auto during = io::PretendAudio::kept();
            const auto load = DeviceLayer::getLoad (rig.devices());
            DeviceLayer::removeAudioCallback (rig.devices(), &level);
            const int blocksThen = level.blocks;
            io::PretendAudio::keep (0.1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
            const auto after = io::PretendAudio::kept();

            auto all = [] (const std::vector<std::vector<float>>& k, float v)
            {
                bool same = ! k.empty() && ! k[0].empty();
                for (auto& ch : k) for (auto x : ch) same = same && x == v;
                return same;
            };

            c.check ("live through the device layer: silence with nothing playing", all (before, 0.0f));
            c.check ("live through the device layer: something else added while it runs is told it's starting, and heard",
                     level.told && all (during, 0.125f) && blocksThen > 0);
            c.check ("live through the device layer: taken away, it's told it's stopped and isn't heard",
                     level.stops == 1 && level.blocks == blocksThen && all (after, 0.0f));
            c.check ("live through the device layer: the load measured (" + juce::String (load, 4) + ")", load > 0.0 && load < 1.0);
        }

        // A block that runs late: the next one goes silent so the device catches up, unless
        // every sample's to be kept (recording)
        {
            DeviceRig rig (rate, block);
            const bool wasOwn = engine::isOwn();
            engine::setOwn (true);
            const auto blockMicroseconds = (int) (1.0e6 * block / rate);

            auto run = [&] (bool mute, int stall)
            {
                engine::LivePlayback::muteWhenLate (mute);
                engine::LivePlayback::stallBlocksForTests (stall);
                const auto blocks0 = engine::LivePlayback::getNumSongGuestBlocks();
                const auto muted0 = engine::LivePlayback::getNumSongGuestMutedBlocks();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (400);
                engine::LivePlayback::stallBlocksForTests (0);
                return std::pair { engine::LivePlayback::getNumSongGuestBlocks() - blocks0,
                                   engine::LivePlayback::getNumSongGuestMutedBlocks() - muted0 };
            };

            const auto onTime = run (true, 0);
            const auto late = run (true, blockMicroseconds + blockMicroseconds / 4);
            const auto kept = run (false, blockMicroseconds + blockMicroseconds / 4);
            engine::LivePlayback::muteWhenLate (true);
            engine::setOwn (wasOwn);

            c.check ("live through the device layer: blocks on time are all played", onTime.first > 0 && onTime.second == 0,
                     juce::String (onTime.first) + " played, " + juce::String (onTime.second) + " silent");
            c.check ("live through the device layer: after a block that ran late, the next goes silent to catch up",
                     late.second > 0 && late.first > 0 && late.second <= late.first + 1,
                     juce::String (late.first) + " played, " + juce::String (late.second) + " silent");
            c.check ("live through the device layer: while every sample's kept (recording), none goes silent",
                     kept.first > 0 && kept.second == 0, juce::String (kept.first) + " played, " + juce::String (kept.second) + " silent");
        }

        io::PretendAudio::disable();
    }

    /** An input monitored through the device layer and the pretend device (the whole real
        path), on the engine: heard every block, in order, at its gain. */
    /** Recording stopped while playing on: what was played right up to where it stopped is
        kept. Tracktion stopped such a take at once, losing the last of it (the input's delay,
        here 20 ms, and the block on the way); the engine's take goes on until it has it all,
        and its clip ends where recording stopped. */
    void recordingStoppedPlayingOn (Checks& c, const juce::File& outDir)
    {
        if (! DeviceLayer::isOwn())
            return;

        io::PretendAudio::Settings settings;
        io::PretendAudio::enable (settings);
        io::PretendAudio::setInput ([] (int channel, float* dest, int n, std::uint64_t)
        {
            for (int i = 0; i < n; ++i)
                dest[i] = channel == 0 ? 0.5f : 0.0f;
        });

        {
            DeviceRig rig (settings.sampleRate, settings.bufferSize);

            if (rig.isOpen())
            {
                const bool wasOwn = engine::isOwn();

                for (const bool own : { true, false })
                {
                    engine::setOwn (own);
                    const juce::String who = own ? "the engine" : "Tracktion";
                    const int stoppedBefore = engine::Recording::getNumTakesStoppedByEngine();
                    auto folder = outDir.getChildFile (own ? "stopped-playing-on-engine" : "stopped-playing-on-tracktion");
                    folder.deleteRecursively();
                    folder.createDirectory();
                    double keptSeconds = 0.0, shouldBe = 0.0;
                    bool recorded = false;
                    juce::File keptFile;
                    double clipEndsShort = 0.0;
                    juce::String clipName;

                    {
                        auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("song.tracktionedit"));
                        edit->ensureNumberOfAudioTracks (1);
                        auto track = te::getAudioTracks (*edit)[0];

                        // A clip in one of the track's Session slots with the name a recording
                        // would have had
                        edit->getSceneList().ensureNumberOfScenes (1);

                        if (auto* slot = track->getClipSlotList().getClipSlots()[0])
                            engine::edits::insertMIDIClip (*slot, track->getName() + " Recording 1",
                                                           { te::TimePosition(), te::TimePosition::fromSeconds (1.0) });

                        Playback playback (*edit);
                        playback.connect();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
                        te::WaveInputDevice* used = nullptr;
                        engine::inputs::Settings before;

                        for (auto* in : edit->getAllInputDevices())
                            if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&in->getInputDevice()))
                                if (! wave->isTrackDevice() && wave->getChannels().getNumChannels() == 1
                                     && (*wave->getChannels().begin()).indexInDevice == 0 && used == nullptr)
                                {
                                    used = wave;
                                    before = engine::inputSettingsOf (*wave);
                                    auto s = before;
                                    s.adjustSeconds = 0.02;
                                    s.monitor = engine::inputs::Monitor::off;
                                    engine::setInputSettings (*wave, s);
                                    [[maybe_unused]] auto r = in->setTarget (track->itemID, true, nullptr, 0);
                                    in->setRecordingEnabled (track->itemID, true);
                                }

                        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
                        playback.play();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (400);
                        playback.record();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (1000);

                        // Where it really stopped, as the transport tells it
                        struct StopTime : te::TransportControl::Listener
                        {
                            double at = -1.0;
                            void recordingStopped (te::SyncPoint p, bool) override  { at = p.unloopedTime.inSeconds(); }
                        } stop;

                        edit->getTransport().addListener (&stop);
                        playback.stopRecording();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (800);
                        edit->getTransport().removeListener (&stop);
                        playback.stopAndDisconnect();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                        if (auto* clip = track->getClips().isEmpty() ? nullptr : dynamic_cast<te::WaveAudioClip*> (track->getClips()[0]))
                        {
                            recorded = true;
                            clipName = clip->getName();
                            // (Without a project the clip's reference resolves elsewhere; the take's in the song's folder)
                            keptFile = folder.getChildFile ("Samples/Recorded").getChildFile (clip->getSourceFileReference().getFile().getFileName());
                            shouldBe = stop.at - clip->getPosition().getStart().inSeconds();
                            clipEndsShort = stop.at - clip->getPosition().getEnd().inSeconds();
                        }

                        if (used != nullptr)
                            engine::setInputSettings (*used, before);
                    }

                    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);

                    {
                        if (std::unique_ptr<juce::AudioFormatReader> reader { rig.engine.getAudioFileFormatManager().readFormatManager.createReaderFor (keptFile) })
                            keptSeconds = (double) reader->lengthInSamples / reader->sampleRate;
                    }

                    const auto shortBy = (shouldBe - keptSeconds) * settings.sampleRate;

                    const auto clipShortBy = clipEndsShort * settings.sampleRate;

                    if (own)
                    {
                        c.check ("recording stopped, playing on: " + who + " keeps what was played up to where it stopped ("
                                   + juce::String (keptSeconds, 3) + " s kept)",
                                 // (its file may run on to the end of the block it stopped in; the clip ends where it stopped)
                                 recorded && shortBy <= 1.0 && shortBy > -(double) settings.bufferSize, juce::String (shortBy, 1) + " samples short");
                        c.check ("and its clip ends where it stopped", recorded && std::abs (clipShortBy) <= 1.0,
                                 juce::String (clipShortBy, 1) + " samples short");
                        c.check ("and its clip's named after the clips on its track, those in its Session slots too ("
                                   + clipName + ")", clipName.endsWith ("Recording 2"));
                        c.check ("and the take stopped once the engine said it had all it would keep",
                                 engine::Recording::getNumTakesStoppedByEngine() == stoppedBefore + 1);
                    }
                    else
                        c.check ("recording stopped, playing on: Tracktion lost the end of it, the input's delay ("
                                   + juce::String (shortBy, 0) + " samples), as it always has",
                                 recorded && shortBy > 0.015 * settings.sampleRate && clipShortBy > 0.015 * settings.sampleRate,
                                 juce::String (shortBy, 1) + " samples short, the clip " + juce::String (clipShortBy, 1));
                }

                engine::setOwn (wasOwn);
            }
        }

        io::PretendAudio::setInput (nullptr);
        io::PretendAudio::disable();
    }

    /** An MPE controller recorded as the app does it, through the pretend interface in real
        time: two notes played on member channels of a virtual MIDI input armed on a track,
        each with what it starts with and how it changes while held. The clip plays each note
        with its own expression, which each note keeps; a keyboard played on one channel
        records as it always has. */
    void mpeRecorded (Checks& c, const juce::File& outDir)
    {
        if (! DeviceLayer::isOwn())
            return;

        io::PretendAudio::Settings settings;
        io::PretendAudio::enable (settings);

        {
            DeviceRig rig (settings.sampleRate, settings.bufferSize);

            if (rig.isOpen())
            {
                const bool wasOwn = engine::isOwn();
                engine::setOwn (true);
                engine::AudioDevices::addVirtualMidiInput (rig.engine, "Test MPE Keys");
                juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                for (const bool expressive : { true, false })
                {
                    const juce::String what = expressive ? "MPE recorded" : "one channel recorded";
                    auto folder = outDir.getChildFile (expressive ? "mpe-recorded" : "one-channel-recorded");
                    folder.deleteRecursively();
                    folder.createDirectory();

                    auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("song.tracktionedit"));
                    edit->ensureNumberOfAudioTracks (1);
                    auto track = te::getAudioTracks (*edit)[0];
                    track->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
                    Playback playback (*edit);
                    playback.connect();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                    te::InputDeviceInstance* input = nullptr;
                    te::VirtualMidiInputDevice* keys = nullptr;

                    for (auto* in : edit->getAllInputDevices())
                        if (auto* v = dynamic_cast<te::VirtualMidiInputDevice*> (&in->getInputDevice()); v != nullptr && v->getName() == "Test MPE Keys")
                        {
                            input = in;
                            keys = v;
                        }

                    if (! c.check (what + ": there's an input to record", input != nullptr))
                        continue;

                    [[maybe_unused]] auto r = input->setTarget (track->itemID, true, nullptr, 0);
                    input->setRecordingEnabled (track->itemID, true);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
                    playback.play();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
                    playback.record();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);

                    auto send = [&] (const juce::MidiMessage& m, int ms)
                    {
                        keys->handleIncomingMidiMessage (m.withTimeStamp (juce::Time::getMillisecondCounterHiRes() * 0.001), keys->getMPESourceID());

                        if (ms > 0)
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
                    };

                    const int a = expressive ? 2 : 1, b = expressive ? 3 : 1;
                    send (juce::MidiMessage::pitchWheel (a, 9000), 0);
                    send (juce::MidiMessage::channelPressureChange (a, 10), 0);
                    send (juce::MidiMessage::controllerEvent (a, 74, 30), 0);
                    send (juce::MidiMessage::noteOn (a, 60, (juce::uint8) 100), 100);
                    send (juce::MidiMessage::pitchWheel (a, 12000), 100);
                    send (juce::MidiMessage::channelPressureChange (a, 64), 0);
                    send (juce::MidiMessage::pitchWheel (b, 8192), 0);
                    send (juce::MidiMessage::channelPressureChange (b, 0), 0);
                    send (juce::MidiMessage::controllerEvent (b, 74, 64), 0);
                    send (juce::MidiMessage::noteOn (b, 64, (juce::uint8) 80), 100);
                    send (juce::MidiMessage::controllerEvent (a, 74, 100), 100);
                    send (juce::MidiMessage::noteOff (a, 60, (juce::uint8) 40), 0);
                    send (juce::MidiMessage::channelPressureChange (b, 127), 100);
                    send (juce::MidiMessage::pitchWheel (b, 4000), 100);
                    send (juce::MidiMessage::noteOff (b, 64, (juce::uint8) 0), 200);

                    playback.stopRecording();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (800);
                    playback.stopAndDisconnect();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                    te::MidiClip* clip = nullptr;

                    for (auto* cl : track->getClips())
                        if (auto* mc = dynamic_cast<te::MidiClip*> (cl))
                            clip = mc;

                    if (! c.check (what + ": a MIDI clip recorded", clip != nullptr))
                        continue;

                    auto notes = clip->getSequence().getNotes();
                    juce::String detail;

                    for (auto* n : notes)
                    {
                        detail << n->getNoteNumber() << " (";

                        for (int i = 0; i < n->state.getNumProperties(); ++i)
                            detail << n->state.getPropertyName (i).toString() << "=" << n->state[n->state.getPropertyName (i)].toString() << " ";

                        for (auto child : n->state)
                            detail << child.getType().toString() << "@" << child["b"].toString() << "=" << child["v"].toString() << " ";

                        detail << ") ";
                    }

                    if (! expressive)
                    {
                        c.check (what + ": a keyboard played on one channel records as it always has, its notes on one channel, no expression of their own",
                                 ! clip->getMPEMode() && notes.size() == 2 && notes[0]->state.getNumChildren() == 0 && notes[1]->state.getNumChildren() == 0,
                                 detail);
                        continue;
                    }

                    auto count = [] (const juce::ValueTree& note, const juce::Identifier& type)
                    {
                        int n = 0;

                        for (auto child : note)
                            n += child.hasType (type) ? 1 : 0;

                        return n;
                    };

                    auto lastValue = [] (const juce::ValueTree& note, const juce::Identifier& type)
                    {
                        double v = -1.0;

                        for (auto child : note)
                            if (child.hasType (type))
                                v = child["v"];

                        return v;
                    };

                    c.check (what + ": the clip plays each note with its own expression, on channel 1",
                             clip->getMPEMode() && clip->getMidiChannel().getChannelNumber() == 1, detail);

                    const bool shapes = notes.size() == 2
                        && notes[0]->getNoteNumber() == 60 && notes[0]->getVelocity() == 100 && (int) notes[0]->state["lift"] == 40
                        && std::abs ((double) notes[0]->state["pres"] - 10.0 / 127.0) < 1.0e-9
                        && std::abs ((double) notes[0]->state["timb"] - 30.0 / 127.0) < 1.0e-9
                        && (double) notes[0]->state["bend"] > 4.7 && (double) notes[0]->state["bend"] < 4.8
                        && count (notes[0]->state, "PITCHBEND") == 1 && count (notes[0]->state, "PRESSURE") == 1 && count (notes[0]->state, "TIMBRE") == 1
                        && std::abs (lastValue (notes[0]->state, "TIMBRE") - 100.0 / 127.0) < 1.0e-9
                        && notes[1]->getNoteNumber() == 64 && notes[1]->getVelocity() == 80 && ! notes[1]->state.hasProperty ("bend")
                        && std::abs (lastValue (notes[1]->state, "PRESSURE") - 1.0) < 1.0e-9
                        && lastValue (notes[1]->state, "PITCHBEND") < -24.0;

                    c.check (what + ": each note keeps what it started with, how it changed while held, and how fast it was let go of", shapes, detail);
                }

                engine::setOwn (wasOwn);
            }
        }

        io::PretendAudio::disable();
    }

    /** Recording into a clip slot as the app does it, through the pretend interface in real
        time: an audio input, then a virtual MIDI input, each armed on its track. */
    void recordingIntoSlot (Checks& c, const juce::File& outDir)
    {
        if (! DeviceLayer::isOwn())
            return;

        io::PretendAudio::Settings settings;
        io::PretendAudio::enable (settings);
        io::PretendAudio::setInput ([] (int channel, float* dest, int n, std::uint64_t)
        {
            for (int i = 0; i < n; ++i)
                dest[i] = channel == 0 ? 0.5f : 0.0f;
        });

        {
            DeviceRig rig (settings.sampleRate, settings.bufferSize);

            if (rig.isOpen())
            {
                const bool wasOwn = engine::isOwn();
                engine::setOwn (true);
                auto& dm = rig.engine.getDeviceManager();
                [[maybe_unused]] auto made = dm.createVirtualMidiDevice ("Test Slot Keys");
                dm.rescanMidiDeviceList();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                for (const bool midi : { false, true })
                {
                    const juce::String what = midi ? "MIDI" : "audio";
                    auto folder = outDir.getChildFile (midi ? "slot-recording-midi" : "slot-recording-audio");
                    folder.deleteRecursively();
                    folder.createDirectory();

                    auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("song.tracktionedit"));
                    edit->ensureNumberOfAudioTracks (1);
                    auto track = te::getAudioTracks (*edit)[0];
                    edit->getSceneList().ensureNumberOfScenes (2);

                    if (midi)
                        track->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);

                    Playback playback (*edit);
                    playback.connect();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                    te::InputDeviceInstance* input = nullptr;
                    te::WaveInputDevice* wave = nullptr;
                    te::VirtualMidiInputDevice* keys = nullptr;
                    engine::inputs::Settings before;

                    for (auto* in : edit->getAllInputDevices())
                    {
                        if (input != nullptr)
                            break;

                        if (auto* w = dynamic_cast<te::WaveInputDevice*> (&in->getInputDevice()); w != nullptr && ! midi)
                        {
                            if (! w->isTrackDevice() && w->getChannels().getNumChannels() == 1 && (*w->getChannels().begin()).indexInDevice == 0)
                            {
                                input = in;
                                wave = w;
                                before = engine::inputSettingsOf (*w);
                                auto s2 = before;
                                s2.monitor = engine::inputs::Monitor::off;
                                engine::setInputSettings (*w, s2);
                            }
                        }
                        else if (auto* v = dynamic_cast<te::VirtualMidiInputDevice*> (&in->getInputDevice()); v != nullptr && midi
                                   && v->getName() == "Test Slot Keys")
                        {
                            input = in;
                            keys = v;
                        }
                    }

                    if (! c.check ("recording into a slot (" + what + "): there's an input to record", input != nullptr))
                        continue;

                    [[maybe_unused]] auto r = input->setTarget (track->itemID, true, nullptr, 0);
                    input->setRecordingEnabled (track->itemID, true);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
                    playback.play();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (400);

                    const int takesBefore = engine::Recording::getNumSlotTakesStarted();
                    auto* slot = track->getClipSlotList().getClipSlots()[1];
                    juce::String why;
                    const bool started = slot != nullptr && engine::Recording::recordIntoSlot (*track, *slot, &why);
                    c.check ("recording into a slot (" + what + "): the engine starts it", started, why);
                    c.check ("and says which slot's recording",
                             slot != nullptr && engine::Recording::slotRecordingOf (*edit) == std::optional (slot->itemID));

                    // Played: six notes, or the interface's steady input
                    if (keys != nullptr)
                    {
                        for (int i = 0; i < 6; ++i)
                        {
                            auto now = [] { return juce::Time::getMillisecondCounterHiRes() * 0.001; };
                            keys->handleIncomingMidiMessage (juce::MidiMessage::noteOn (1, 60 + i, 0.8f).withTimeStamp (now()), keys->getMPESourceID());
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
                            keys->handleIncomingMidiMessage (juce::MidiMessage::noteOff (1, 60 + i).withTimeStamp (now()), keys->getMPESourceID());
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
                        }
                    }
                    else
                    {
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (1500);
                    }

                    engine::Recording::stopSlotRecording (*edit);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);

                    auto* clip = slot != nullptr ? slot->getClip() : nullptr;
                    c.check ("and the take's in the slot once it stops", clip != nullptr);
                    c.check ("and the slot's no longer recording", ! engine::Recording::slotRecordingOf (*edit));
                    c.check ("and the take was the engine's", engine::Recording::getNumSlotTakesStarted() == takesBefore + 1);

                    if (clip != nullptr)
                    {
                        const auto loop = clip->getLoopLengthBeats().inBeats();
                        c.check ("and it loops in whole bars (" + juce::String (loop) + " beats)",
                                 clip->isLooping() && loop >= 4.0 && std::abs (loop / 4.0 - std::round (loop / 4.0)) < 1.0e-9);

                        const auto status = engine::Launching::statusOf (*clip);
                        c.check ("and it's launched", status.playing || status.queued);

                        if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                            c.check ("and it has the notes played (" + juce::String (mc->getSequence().getNumNotes()) + ")",
                                     mc->getSequence().getNumNotes() == 6);

                        if (auto* wc = dynamic_cast<te::WaveAudioClip*> (clip))
                        {
                            float peak = 0.0f;
                            const auto file = folder.getChildFile ("Samples/Recorded").getChildFile (wc->getSourceFileReference().getFile().getFileName());

                            if (std::unique_ptr<juce::AudioFormatReader> reader { rig.engine.getAudioFileFormatManager().readFormatManager.createReaderFor (file) })
                            {
                                juce::AudioBuffer<float> b ((int) reader->numChannels, (int) reader->lengthInSamples);
                                reader->read (&b, 0, (int) reader->lengthInSamples, 0, true, true);
                                peak = b.getMagnitude (0, b.getNumSamples());
                            }

                            c.check ("and it has what was played (peak " + juce::String (peak, 3) + ")", std::abs (peak - 0.5f) < 0.01f);
                        }
                    }

                    // Its input left as it was: still the track's, armed, and the track not recorded too
                    bool targetsSlot = false;

                    for (auto t : input->getTargets())
                        targetsSlot = targetsSlot || (slot != nullptr && t == slot->itemID);

                    c.check ("and the input's still the track's and armed, never the slot's",
                             input->isRecordingEnabled (track->itemID) && te::isOnTargetTrack (*input, *track, 0) && ! targetsSlot);
                    c.check ("and the track didn't record it as well", track->getClips().isEmpty(),
                             juce::String (track->getClips().size()) + " clips");

                    playback.stopAndDisconnect();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                    if (wave != nullptr)
                        engine::setInputSettings (*wave, before);
                }

                for (auto& d : dm.getMidiInDevices())
                    if (auto* v = dynamic_cast<te::VirtualMidiInputDevice*> (d.get()); v != nullptr && v->getName() == "Test Slot Keys")
                    {
                        dm.deleteVirtualMidiDevice (*v);
                        break;
                    }

                dm.rescanMidiDeviceList();
                engine::setOwn (wasOwn);
            }
        }

        io::PretendAudio::setInput (nullptr);
        io::PretendAudio::disable();
    }

    void inputThroughDeviceLayer (Checks& c, const juce::File& outDir)
    {
        {
            // Input settings are the engine's, and saved through Tracktion's input as it records
            DeviceRig settingsRig (48000.0, 512);

            auto waves = settingsRig.engine.getDeviceManager().getWaveInputDevices();

            if (settingsRig.isOpen() && ! waves.empty())
                if (auto* wave = waves.front())
                {
                    const auto before = engine::inputSettingsOf (*wave);
                    auto s = before;
                    s.gainDb = -4.5f;
                    s.monitor = engine::inputs::Monitor::on;
                    s.adjustSeconds = 0.012;
                    s.triggerDb = -40.0f;
                    engine::setInputSettings (*wave, s);

                    c.check ("input settings changed through the engine are its own",
                             engine::inputSettingsOf (*wave).gainDb == -4.5f
                              && engine::inputSettingsEntryOf (*wave)->gainDb.load() == -4.5f);
                    c.check ("and Tracktion's input, which records, has them too",
                             wave->getInputGainDb() == -4.5f && wave->getMonitorMode() == te::InputDevice::MonitorMode::on
                              && std::abs (wave->getRecordAdjustmentMs() - 12.0) < 1.0e-9 && wave->getRecordTriggerDb() == -40.0f);

                    engine::setInputSettings (*wave, before);
                    c.check ("and back as they were", wave->getInputGainDb() == before.gainDb
                                                       && engine::monitorOf (wave->getMonitorMode()) == before.monitor);
                }
        }

        if (! DeviceLayer::isOwn())
            return;

        // A level that changes every block of the device's, so a block heard late or lost shows
        const int block = 512;
        auto levelAt = [block] (std::uint64_t position) { return 0.01f * (float) (1 + (position / (std::uint64_t) block) % 7); };

        io::PretendAudio::Settings settings;
        settings.bufferSize = block;
        io::PretendAudio::enable (settings);
        io::PretendAudio::setInput ([levelAt] (int channel, float* dest, int n, std::uint64_t position)
        {
            for (int i = 0; i < n; ++i)
                dest[i] = channel == 0 ? levelAt (position + (std::uint64_t) i) : 0.0f;
        });

        {
            DeviceRig rig (settings.sampleRate, block);

            if (c.check ("input through the device layer: the pretend device opens", rig.isOpen(), rig.describe()))
            {
                const bool wasOwn = engine::isOwn();
                std::vector<float> gains;
                engine::setOwn (true);
                auto folder = outDir.getChildFile ("device-input");
                folder.createDirectory();

                for (const float gainDb : { 0.0f, -6.0f })
                {
                    const juce::String at = gainDb == 0.0f ? juce::String() : " at -6 dB";
                    std::vector<std::vector<float>> out;
                    bool onEngine = false;

                    {
                        auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("input.tracktionedit"));
                        edit->ensureNumberOfAudioTracks (1);
                        auto track = te::getAudioTracks (*edit)[0];
                        Playback playback (*edit);
                        playback.connect();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                        // The device's first channel alone into the track, always heard
                        for (auto* in : edit->getAllInputDevices())
                            if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&in->getInputDevice()))
                            {
                                const auto chans = wave->getChannels();
                                const bool first = ! wave->isTrackDevice() && chans.getNumChannels() == 1
                                                    && (*chans.begin()).indexInDevice == 0;

                                if (! first)
                                    continue;

                                engine::setInputMonitor (*wave, engine::inputs::Monitor::on);
                                engine::setInputGainDb (*wave, gainDb);
                                [[maybe_unused]] auto r = in->setTarget (track->itemID, false, nullptr);
                            }

                        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
                        io::PretendAudio::keep (1.5);
                        playback.play();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (1000);
                        out = io::PretendAudio::kept();
                        onEngine = engine::LivePlayback::playsOnEngine (*edit);
                        playback.stopAndDisconnect();

                        for (auto* in : edit->getAllInputDevices())
                            if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&in->getInputDevice()))
                                engine::setInputGainDb (*wave, 0.0f);
                    }

                    // Each block of what came out: one level, and from one block to the next the
                    // levels went in at (the kept blocks are the device's)
                    std::vector<float> levels;
                    bool flat = ! out.empty();

                    for (size_t b = 0; ! out.empty() && (b + 1) * (size_t) block <= out[0].size(); ++b)
                    {
                        const auto v = out[0][b * (size_t) block];

                        for (size_t i = 0; i < (size_t) block; ++i)
                            flat = flat && out[0][b * (size_t) block + i] == v;

                        if (v != 0.0f)
                            levels.push_back (v);
                    }

                    // Heard from some block on, one after another: the ratios between them those of
                    // the levels that went in, one block apart, from one of the seven to start
                    bool inStep = false;
                    float gain = 0.0f;

                    for (int start = 0; start < 7 && ! inStep && levels.size() > 10; ++start)
                    {
                        const float g = levels[0] / (0.01f * (float) (1 + start));
                        bool all = true;

                        for (size_t k = 0; k < levels.size() && all; ++k)
                            all = std::abs (levels[k] - g * 0.01f * (float) (1 + (start + (int) k) % 7)) < 1.0e-6f;

                        if (all)
                        {
                            inStep = true;
                            gain = g;
                        }
                    }

                    c.check ("input through the device layer" + at + ": played by the engine", onEngine);
                    c.check ("input through the device layer" + at + ": heard every block, in order, none lost or repeated",
                             flat && inStep, juce::String ((int) levels.size()) + " blocks heard");
                    gains.push_back (gain);
                }

                // Heard, or not, as the song (where it goes, armed or not) and how it's monitored say
                struct Mode { const char* name; te::InputDevice::MonitorMode mode; bool armed, heard; };

                for (auto m : { Mode { "monitored always", te::InputDevice::MonitorMode::on, false, true },
                                Mode { "monitored automatically, not armed", te::InputDevice::MonitorMode::automatic, false, false },
                                Mode { "monitored automatically, armed", te::InputDevice::MonitorMode::automatic, true, true },
                                Mode { "not monitored, armed", te::InputDevice::MonitorMode::off, true, false } })
                {
                    float peak = 0.0f;

                    {
                        auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("monitor.tracktionedit"));
                        edit->ensureNumberOfAudioTracks (1);
                        auto track = te::getAudioTracks (*edit)[0];
                        Playback playback (*edit);
                        playback.connect();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

                        for (auto* in : edit->getAllInputDevices())
                            if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&in->getInputDevice()))
                                if (! wave->isTrackDevice() && wave->getChannels().getNumChannels() == 1
                                     && (*wave->getChannels().begin()).indexInDevice == 0)
                                {
                                    engine::setInputMonitor (*wave, engine::monitorOf (m.mode));
                                    [[maybe_unused]] auto r = in->setTarget (track->itemID, false, nullptr);
                                    in->setRecordingEnabled (track->itemID, m.armed);
                                }

                        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
                        io::PretendAudio::keep (1.0);
                        playback.play();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
                        const auto out = io::PretendAudio::kept();
                        playback.stopAndDisconnect();

                        for (auto& ch : out)
                            for (auto x : ch)
                                peak = std::max (peak, std::abs (x));

                        for (auto* in : edit->getAllInputDevices())
                        {
                            in->setRecordingEnabled (track->itemID, false);
                            engine::setInputMonitor (in->getInputDevice(), engine::inputs::Monitor::automatic);
                        }
                    }

                    c.check (juce::String ("input through the device layer, ") + m.name + (m.heard ? ": heard" : ": not heard"),
                             m.heard ? peak > 0.0f : peak == 0.0f, "peak " + juce::String (peak, 4));
                }

                // Monitoring switched on and off as it plays: heard from when it's on to when it's
                // off, the engine building its graph anew each time, without Tracktion building one
                {
                    float peakOff = 0.0f, peakOn = 0.0f, peakOffAgain = 0.0f;
                    int64_t fromTracktion = -1, rebuilds = -1;
                    bool stillOnEngine = false;

                    {
                        auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("monitor-changed.tracktionedit"));
                        edit->ensureNumberOfAudioTracks (1);
                        auto track = te::getAudioTracks (*edit)[0];
                        Playback playback (*edit);
                        playback.connect();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
                        te::WaveInputDevice* first = nullptr;

                        for (auto* in : edit->getAllInputDevices())
                            if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&in->getInputDevice()))
                                if (! wave->isTrackDevice() && wave->getChannels().getNumChannels() == 1
                                     && (*wave->getChannels().begin()).indexInDevice == 0)
                                {
                                    first = wave;
                                    engine::setInputMonitor (*wave, engine::inputs::Monitor::off);
                                    [[maybe_unused]] auto r = in->setTarget (track->itemID, false, nullptr);
                                }

                        auto peakOver = [] (int ms)
                        {
                            io::PretendAudio::keep (0.001 * ms);
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (ms + 100);
                            float peak = 0.0f;

                            for (auto& ch : io::PretendAudio::kept())
                                for (auto x : ch)
                                    peak = std::max (peak, std::abs (x));

                            return peak;
                        };

                        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
                        playback.play();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);

                        if (first != nullptr)
                        {
                            const auto graphs0 = engine::LivePlayback::getNumSongGraphsFromTracktion();
                            const auto rebuilds0 = engine::LivePlayback::getNumInputRebuilds();
                            peakOff = peakOver (300);
                            engine::setInputMonitor (*first, engine::inputs::Monitor::on);
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
                            peakOn = peakOver (300);
                            engine::setInputMonitor (*first, engine::inputs::Monitor::off);
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
                            peakOffAgain = peakOver (300);
                            fromTracktion = engine::LivePlayback::getNumSongGraphsFromTracktion() - graphs0;
                            rebuilds = engine::LivePlayback::getNumInputRebuilds() - rebuilds0;
                            stillOnEngine = engine::LivePlayback::playsOnEngine (*edit);
                        }

                        playback.stopAndDisconnect();

                        for (auto* in : edit->getAllInputDevices())
                            engine::setInputMonitor (in->getInputDevice(), engine::inputs::Monitor::automatic);
                    }

                    c.check ("input through the device layer, monitoring switched on as it plays: heard from then, and not before",
                             peakOff == 0.0f && peakOn > 0.0f, "peaks " + juce::String (peakOff, 4) + ", " + juce::String (peakOn, 4));
                    c.check ("input through the device layer, monitoring switched off as it plays: not heard from then",
                             peakOffAgain == 0.0f, "peak " + juce::String (peakOffAgain, 4));
                    c.check ("input through the device layer, monitoring switched as it plays: the engine builds its graph anew alone, Tracktion builds none",
                             stillOnEngine && rebuilds == 2 && fromTracktion == 0,
                             juce::String (rebuilds) + " rebuilt by the engine, " + juce::String (fromTracktion) + " by Tracktion");
                }

                c.check ("input through the device layer: heard at its gain",
                         gains.size() == 2 && gains[0] > 0.0f
                           && std::abs (gains[1] / gains[0] - std::pow (10.0f, -6.0f / 20.0f)) < 1.0e-5f,
                         gains.size() == 2 ? juce::String (gains[1] / gains[0], 6) : juce::String());
                engine::setOwn (wasOwn);
            }
        }

        io::PretendAudio::setInput (nullptr);
        io::PretendAudio::disable();
    }

    /** The song's transport (engine/SongTransport.h) against Tracktion's own, telling it what to
        do through the device layer and the pretend device: where playing and recording start,
        and whether it's playing and recording, the same; and when Tracktion's starts or stops
        on its own, the song's transport catches up and says so. */
    void transportThroughDeviceLayer (Checks& c, const juce::File& outDir)
    {
        if (! DeviceLayer::isOwn())
            return;

        io::PretendAudio::Settings settings;
        io::PretendAudio::enable (settings);

        {
            DeviceRig rig (settings.sampleRate, settings.bufferSize);

            if (c.check ("song transport: the pretend device opens", rig.isOpen(), rig.describe()))
            {
                auto folder = outDir.getChildFile ("song-transport");
                folder.createDirectory();
                auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("transport.tracktionedit"));
                edit->ensureNumberOfAudioTracks (1);
                Playback playback (*edit);
                playback.connect();
                auto& theirs = edit->getTransport();
                auto wait = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };
                int heard = 0;
                Playback::Watch watch (*edit, [&] { ++heard; });
                wait (100);

                auto same = [&] (const juce::String& what)
                {
                    const auto ours = playback.getTimeWhenStarted().inSeconds(), tracktions = theirs.getTimeWhenStarted().inSeconds();
                    c.check ("song transport: " + what + ", the same as Tracktion's",
                             std::abs (ours - tracktions) < 1.0e-9
                               && playback.isPlaying() == theirs.isPlaying() && playback.isRecording() == theirs.isRecording(),
                             "started at " + juce::String (ours, 4) + " against " + juce::String (tracktions, 4)
                               + (playback.isPlaying() ? ", playing" : ", stopped") + (theirs.isPlaying() ? " against playing" : " against stopped")
                               + (playback.isRecording() ? ", recording" : "") + (theirs.isRecording() ? " against recording" : ""));
                };

                auto run = [&] (const juce::String& what, double from, std::function<void()> go)
                {
                    playback.stop();
                    wait (50);
                    playback.setPosition (te::TimePosition::fromSeconds (from));
                    wait (50);
                    go();
                    wait (150);
                    same (what);
                    playback.stop();
                    wait (100);
                    same (what + ", then stopped");
                };

                run ("playing from the play head", 1.5, [&] { playback.play(); });

                playback.setLoopRange ({ te::TimePosition::fromSeconds (2.0), te::TimePosition::fromSeconds (6.0) });
                playback.setLooping (true);
                run ("playing a loop from before it", 0.5, [&] { playback.play(); });
                run ("playing a loop from inside it", 3.0, [&] { playback.play(); });
                run ("recording a loop", 3.0, [&] { playback.record(); });
                playback.setLooping (false);

                playback.setPunching (true);
                run ("recording with punching, from past the punch-out", 8.0, [&] { playback.record(); });
                run ("recording with punching, from before the punch-in", 1.0, [&] { playback.record(); });
                playback.setPunching (false);

                run ("recording from just after the start", 0.003, [&] { playback.record(); });
                run ("recording while playing", 1.0, [&] { playback.play(); wait (100); playback.record(); });
                run ("stopping recording, playing on", 1.0, [&] { playback.record(); wait (100); playback.stopRecording(); });

                // Tracktion's started and stopped on its own: the song's caught up and said so
                auto waitUntil = [&] (std::function<bool()> f)
                {
                    for (int i = 0; i < 100 && ! f(); ++i)
                        wait (20);
                    return f();
                };

                // After the recordings, while what they made settles into the song (Tracktion
                // rebuilds what plays, which can stop it)
                wait (1000);

                int toldStarted = 0, toldStopped = 0;
                auto& song = engine::transportOf (*edit);
                const int key = song.watch ([&] { ++(song.isPlaying() ? toldStarted : toldStopped); });
                playback.setPosition (te::TimePosition::fromSeconds (0.75));
                wait (50);
                theirs.play (false);
                waitUntil ([&] { return playback.isPlaying(); });
                same ("started on its own");
                c.check ("song transport: started on its own, its watchers are told", toldStarted > 0);

                wait (300);
                theirs.stop (false, false);
                waitUntil ([&] { return ! playback.isPlaying(); });
                same ("stopped on its own");
                c.check ("song transport: stopped on its own, its watchers are told", toldStopped > 0);
                song.unwatch (key);

                waitUntil ([&] { return heard > 0; });
                c.check ("song transport: what watches the song hears it change", heard > 0);

                playback.stopAndDisconnect();
                c.check ("song transport: stopped, letting go of the audio devices", ! playback.isPlaying() && ! theirs.isPlaying());
            }
        }

        io::PretendAudio::disable();
    }

    /** A WAV file without the sampler chunk Tracktion's writer puts in every take (saying,
        for no reason, that it's a sample of middle C), and its RIFF size to match: what the
        engine writes, which leaves it out. */
    static juce::MemoryBlock withoutSamplerChunk (const juce::MemoryBlock& file)
    {
        auto* d = static_cast<const uint8_t*> (file.getData());
        const auto size = file.getSize();

        if (size < 12)
            return file;

        for (size_t at = 12; at + 8 <= size;)
        {
            const auto chunkSize = (size_t) d[at + 4] | ((size_t) d[at + 5] << 8) | ((size_t) d[at + 6] << 16) | ((size_t) d[at + 7] << 24);

            if (std::memcmp (d + at, "data", 4) == 0)
                break;

            if (std::memcmp (d + at, "smpl", 4) == 0)
            {
                const auto cut = 8 + chunkSize + (chunkSize & 1);
                juce::MemoryBlock out (d, at);
                out.append (d + at + cut, size - at - cut);

                if (std::memcmp (d, "RIFF", 4) == 0)
                {
                    auto riff = (uint32_t) (d[4] | (d[5] << 8) | (d[6] << 16) | ((uint32_t) d[7] << 24)) - (uint32_t) cut;

                    for (int i = 0; i < 4; ++i)
                        out[(size_t) (4 + i)] = (char) (riff >> (8 * i));
                }

                return out;
            }

            at += 8 + chunkSize + (chunkSize & 1);
        }

        return file;
    }

    /** Where two WAV files differ, apart from the broadcast extension's originator, date and
        time; empty if they don't. */
    /** Where a WAV file's own chunks differ from Tracktion's writing of the same, but for who
        wrote it and when, and its samples, each of which is Tracktion's or a step above it:
        Tracktion rounded each sample down, the engine to the nearest. Nothing if they're the
        same that way. Counts the samples a step above. */
    static juce::String differentBytes (const juce::MemoryBlock& ours, const juce::MemoryBlock& theirsAsWritten, int* stepsAbove = nullptr)
    {
        const auto theirs = withoutSamplerChunk (theirsAsWritten);

        if (ours.getSize() != theirs.getSize())
            return juce::String ((juce::int64) ours.getSize()) + " bytes, not " + juce::String ((juce::int64) theirs.getSize());

        auto* a = static_cast<const uint8_t*> (ours.getData());
        auto* b = static_cast<const uint8_t*> (theirs.getData());
        const auto size = ours.getSize();
        size_t bext = size, data = size;
        int bits = 0;
        bool floating = false;

        // Its chunks, walked
        for (size_t i = 12; i + 8 <= size;)
        {
            const auto chunkSize = (size_t) (a[i + 4] | (a[i + 5] << 8) | (a[i + 6] << 16) | ((uint32_t) a[i + 7] << 24));

            if (std::memcmp (a + i, "bext", 4) == 0)
                bext = i + 8;

            if (std::memcmp (a + i, "fmt ", 4) == 0 && i + 8 + 16 <= size)
            {
                bits = a[i + 8 + 14] | (a[i + 8 + 15] << 8);
                const auto tag = a[i + 8] | (a[i + 8 + 1] << 8);
                floating = tag == 3 || (tag == 0xfffe && i + 8 + 25 <= size && a[i + 8 + 24] == 3);
            }

            if (std::memcmp (a + i, "data", 4) == 0)
            {
                data = i + 8;
                break;
            }

            i += 8 + chunkSize + (chunkSize & 1);
        }

        for (size_t i = 0; i < std::min (data, size); ++i)
        {
            const bool whoOrWhen = bext < size && i >= bext + 256 && i < bext + 288        // originator
                                    || bext < size && i >= bext + 320 && i < bext + 338;   // date and time

            if (a[i] != b[i] && ! whoOrWhen)
                return "byte " + juce::String ((juce::int64) i) + " differs";
        }

        const auto bytes = (size_t) bits / 8;
        int above = 0;

        for (size_t i = data; i < size; i += std::max ((size_t) 1, bytes))
        {
            if (floating || bytes < 2 || bytes > 3 || i + bytes > size)
            {
                if (std::memcmp (a + i, b + i, std::min (std::max ((size_t) 1, bytes), size - i)) != 0)
                    return "byte " + juce::String ((juce::int64) i) + " differs";

                continue;
            }

            auto value = [bytes] (const uint8_t* p)
            {
                int32_t v = 0;

                for (size_t k = 0; k < bytes; ++k)
                    v |= (int32_t) p[k] << (8 * k);

                return (v << (32 - 8 * (int) bytes)) >> (32 - 8 * (int) bytes);
            };

            const auto d = value (a + i) - value (b + i);

            if (d != 0 && d != 1)
                return "the sample at byte " + juce::String ((juce::int64) i) + " is " + juce::String (d) + " steps from Tracktion's";

            above += d;
        }

        if (stepsAbove != nullptr)
            *stepsAbove = above;

        return {};
    }

    /** What the engine knows of audio files, against Tracktion's file info: the same, loops and
        a file named for its tempo, and read again when a file changes. */
    static void audioFilesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("audio files");
        folder.deleteRecursively();
        folder.createDirectory();
        const double rate = 44100.0;

        auto write = [&] (const juce::File& f, juce::AudioFormat& format, int channels, int bits, int numSamples, std::map<juce::String, juce::String> metadata)
        {
            f.deleteFile();
            juce::AudioBuffer<float> audio (channels, numSamples);

            for (int ch = 0; ch < channels; ++ch)
                for (int i = 0; i < numSamples; ++i)
                    audio.setSample (ch, i, 0.3f * std::sin ((float) i * 0.05f * (float) (ch + 1)));

            std::unordered_map<juce::String, juce::String> values (metadata.begin(), metadata.end());
            auto options = juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (channels).withBitsPerSample (bits).withMetadataValues (values);
            std::unique_ptr<juce::OutputStream> out (std::make_unique<juce::FileOutputStream> (f));

            if (auto w = format.createWriterFor (out, options))
                w->writeFromAudioSampleBuffer (audio, 0, numSamples);
        };

        juce::WavAudioFormat wav;
        juce::AiffAudioFormat aiff;
        juce::FlacAudioFormat flac;
        juce::OggVorbisAudioFormat ogg;

        struct Case { juce::String name; juce::AudioFormat* format; int channels, bits, samples; std::map<juce::String, juce::String> metadata; };
        const Case cases[] = {
            { "plain.wav", &wav, 2, 24, 44100, {} },
            { "acid loop.wav", &wav, 2, 16, 4 * 44100, { { "acid beats", "8" }, { "acid numerator", "4" }, { "acid denominator", "4" },
                                                         { "acid root set", "1" }, { "acid root note", "62" }, { "acid stretch", "1" } } },
            { "acid one shot.wav", &wav, 1, 24, 44100, { { "acid one shot", "1" }, { "acid beats", "2" } } },
            { "sampler root.wav", &wav, 1, 24, 44100, { { "acid beats", "2" }, { "acid numerator", "4" }, { "acid denominator", "4" },
                                                       { "MidiUnityNote", "57" }, { "NumSampleLoops", "0" } } },
            { "Funk Drums 120bpm Am.wav", &wav, 2, 24, 4 * 44100, {} },
            { "pad_90.wav", &wav, 2, 24, 3 * 44100, {} },
            { "saved loop.wav", &wav, 2, 32, 2 * 44100, { { "tracktion loop info", "<LOOPINFO numBeats=\"4.0\" numerator=\"4\" denominator=\"4\" rootNote=\"65\" "
                                                                                    "oneShot=\"0\" bpm=\"120.0\" inMarker=\"10\" outMarker=\"-1\"/>" } } },
            { "plain.aiff", &aiff, 2, 24, 22050, {} },
            { "plain 100bpm.flac", &flac, 2, 24, 48 * 44100 / 10, {} },
            { "plain.ogg", &ogg, 2, 16, 44100, {} },
        };

        juce::String apart;

        for (auto& k : cases)
        {
            auto f = folder.getChildFile (k.name);
            write (f, *k.format, k.channels, k.bits, k.samples, k.metadata);

            const auto ours = engine::FileInfo::of (engine, f);
            const te::AudioFile af (engine, f);
            const auto theirs = af.getInfo();
            const auto& l = ours->loopInfo;
            const auto& t = theirs.loopInfo;

            const bool sameFile = ours->valid == af.isValid() && ours->sampleRate == theirs.sampleRate && ours->lengthInSamples == theirs.lengthInSamples
                                   && ours->numChannels == theirs.numChannels && ours->bitsPerSample == theirs.bitsPerSample
                                   && ours->floatingPoint == theirs.isFloatingPoint && ours->metadata.size() == (size_t) theirs.metadata.size();
            const bool sameLoop = l.numBeats == t.getNumBeats() && l.numerator == t.getNumerator() && l.denominator == t.getDenominator()
                                   && l.oneShot == t.isOneShot() && std::abs (l.bpm - (double) t.state.getProperty (te::IDs::bpm)) < 1e-6
                                   && l.inMarker == t.getInMarker() && l.outMarker == t.getOutMarker() && l.isLoopable() == t.isLoopable();
            const bool sameRoot = l.rootNote == t.getRootNote();

            if (! sameFile || ! sameLoop || ! sameRoot)
                apart << " " << k.name << " (" << (ours->valid ? "" : "not valid, ") << ours->lengthInSamples << " samples, " << l.numBeats << " beats "
                      << l.numerator << "/" << l.denominator << " root " << l.rootNote << " at " << l.bpm << " BPM; Tracktion's "
                      << theirs.lengthInSamples << ", " << t.getNumBeats() << " beats " << t.getNumerator() << "/" << t.getDenominator()
                      << " root " << t.getRootNote() << ")";

        }

        c.check ("audio files: what the engine knows of " + juce::String ((int) std::size (cases)) + " files, the same as Tracktion's file info, "
                   "and their loops' beats, time and tempo", apart.isEmpty(), apart);

        // A file that isn't audio, or isn't there
        auto text = folder.getChildFile ("notes.wav");
        text.replaceWithText ("not audio");
        c.check ("audio files: a file that isn't audio, or isn't there, isn't valid",
                 ! engine::FileInfo::of (engine, text)->valid && ! engine::FileInfo::of (engine, folder.getChildFile ("nowhere.wav"))->valid
                  && ! te::AudioFile (engine, text).isValid());

        // Read once; again when it's rewritten
        {
            auto f = folder.getChildFile ("plain.wav");
            const auto reads = engine::FileInfo::files (engine).getNumReads();
            const auto first = engine::FileInfo::of (engine, f);
            const bool kept = engine::FileInfo::of (engine, f) == first && engine::FileInfo::files (engine).getNumReads() == reads;
            write (f, wav, 2, 24, 3000, {});
            engine::FileInfo::changed (engine, f);
            const auto after = engine::FileInfo::of (engine, f);
            c.check ("audio files: read once, and again when it's written", kept && after->lengthInSamples == 3000
                       && te::AudioFile (engine, f).getLengthInSamples() == 3000, juce::String (after->lengthInSamples));
        }
    }

    /** Takes written by the engine's own WAV file, against the same written by Tracktion's
        writer: every byte the same, in every format a take's written in. */
    static void takeFilesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        struct Case { const char* name; int channels, bits; juce::AudioChannelSet layout; int seconds, odd; };
        const Case cases[] = { { "mono, 24-bit", 1, 24, juce::AudioChannelSet::mono(), 2, 1 },
                               { "stereo, 24-bit, longer than the header's kept up to date", 2, 24, juce::AudioChannelSet::stereo(), 13, 0 },
                               { "stereo, 16-bit", 2, 16, juce::AudioChannelSet::stereo(), 2, 3 },
                               { "stereo, 32-bit floating point", 2, 32, juce::AudioChannelSet::stereo(), 2, 0 },
                               { "5.1, 24-bit, its speakers named", 6, 24, juce::AudioChannelSet::create5point1(), 1, 0 },
                               { "three numbered channels, 24-bit", 3, 24, juce::AudioChannelSet::discreteChannels (3), 1, 7 },
                               { "an empty take", 2, 24, juce::AudioChannelSet::stereo(), 0, 0 } };

        auto folder = outDir.getChildFile ("take files");
        folder.deleteRecursively();
        folder.createDirectory();
        juce::Random random (1234);
        const double rate = 48000.0;

        for (auto& k : cases)
        {
            const auto numSamples = (int) (k.seconds * rate) + k.odd;
            juce::AudioBuffer<float> audio (k.channels, std::max (1, numSamples));

            for (int ch = 0; ch < k.channels; ++ch)
                for (int i = 0; i < numSamples; ++i)
                {
                    // Quiet and loud, past full scale, and exactly halfway between two steps
                    const auto r = random.nextFloat();
                    audio.setSample (ch, i, r < 0.02f ? (random.nextBool() ? 1.3f : -1.0f)
                                          : r < 0.04f ? (float) ((random.nextInt (2000) - 1000) + 0.5) / 8388608.0f
                                                      : random.nextFloat() * 2.0f - 1.0f);
                }

            juce::StringPairArray metadata;
            metadata.addArray (juce::WavAudioFormat::createBWAVMetadata ({}, "Elsewhere", {}, juce::Time (2026, 11, 9, 14, 30, 5), 123456789, {}));

            const auto theirsFile = folder.getChildFile (juce::String (k.name).replace (",", "") + " tracktion.wav");
            const auto oursFile = folder.getChildFile (juce::String (k.name).replace (",", "") + " engine.wav");

            engine::WavFile::Format f;
            f.sampleRate = rate;
            f.numChannels = k.channels;
            f.bitsPerSample = k.bits;
            f.channelMask = engine::Recording::channelMaskOf (k.layout);
            f.bext.originator = "Elsewhere";
            f.bext.date = "2026-12-09";
            f.bext.time = "14:30:05";
            f.bext.timeReference = 123456789;

            {
                juce::WavAudioFormat wav;
                te::AudioFileWriter theirs (te::AudioFile (engine, theirsFile), &wav, k.channels, rate, k.bits, metadata, 0, k.layout);
                auto ours = engine::WavFile::create (oursFile.getFullPathName().toStdString(), f);

                // In blocks of all sizes, as an input brings them
                for (int at = 0; at < numSamples;)
                {
                    const int n = std::min (numSamples - at, 1 + random.nextInt (700));
                    juce::AudioBuffer<float> block (audio.getArrayOfWritePointers(), k.channels, at, n);
                    theirs.appendBuffer (block, n);
                    ours->write (block.getArrayOfReadPointers(), k.channels, n);
                    at += n;
                }

                theirs.closeForWriting();
                ours->close();
            }

            juce::MemoryBlock a, written;
            oursFile.loadFileAsData (a);
            theirsFile.loadFileAsData (written);
            int above = 0;
            const auto why = differentBytes (a, written, &above);

            // A rounded-down sample is a step below the nearest more often than not
            c.check ("take files: " + juce::String (k.name) + ", written by the engine as Tracktion writes it, but for its samples rounded to the nearest step"
                       + (k.bits == 32 ? " (none: it's float)" : "") + " and without its sampler chunk (" + juce::String ((juce::int64) a.getSize()) + " bytes)",
                     a.getSize() > 0 && why.isEmpty() && (k.bits == 32 || numSamples == 0 ? above == 0 : above > numSamples * k.channels / 4),
                     why + " " + juce::String (above) + " a step above");
        }

        // Takes in other formats, written by the engine's writers: each sample the nearest step
        for (auto* format : { (juce::AudioFormat*) engine.getAudioFileFormatManager().getAiffFormat(), (juce::AudioFormat*) engine.getAudioFileFormatManager().getFlacFormat() })
        {
            const int numSamples = 30000, bits = 24;
            juce::AudioBuffer<float> audio (2, numSamples);

            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < numSamples; ++i)
                    audio.setSample (ch, i, random.nextFloat() * 1.6f - 0.8f);

            engine::FileWriting::Request request;
            request.format = format;
            request.file = folder.getChildFile ("take." + format->getFileExtensions()[0].trimCharactersAtStart ("."));
            request.numChannels = 2;
            request.sampleRate = rate;
            request.bitDepth = bits;
            juce::String error;

            if (auto w = engine::FileWriting::open (engine, request, error))
            {
                for (int at = 0; at < numSamples;)
                {
                    const int n = std::min (numSamples - at, 1 + random.nextInt (700));
                    juce::AudioBuffer<float> block (audio.getArrayOfWritePointers(), 2, at, n);
                    w->write (block.getArrayOfReadPointers(), n);
                    at += n;
                }

                w->close();
            }

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (request.file));
            bool nearest = reader != nullptr && reader->lengthInSamples == numSamples && (int) reader->bitsPerSample == bits;

            if (nearest)
            {
                juce::AudioBuffer<float> back (2, numSamples);
                reader->read (&back, 0, numSamples, 0, true, true);

                for (int ch = 0; nearest && ch < 2; ++ch)
                    for (int i = 0; nearest && i < numSamples; ++i)
                        nearest = (int) std::lround (back.getSample (ch, i) * 8388608.0) == (int) std::nearbyint (audio.getSample (ch, i) * 8388608.0);
            }

            c.check ("take files: a " + format->getFormatName() + " take, written by the engine's writers, each sample the nearest 24-bit step", nearest, error);
        }
    }

    static void takePlansAgainstTracktion (Checks& c, int madeBefore, int differingBefore, int namedBefore, int namesDifferingBefore)
    {
        const auto made = engine::Recording::getNumTakePlansMade() - madeBefore;
        const auto differing = engine::Recording::getNumTakePlansDiffering() - differingBefore;
        c.check ("recording: every take planned by the engine, the same as Tracktion's plan, " + juce::String (made) + " takes",
                 made > 10 && differing == 0,
                 juce::String (differing) + " differ; last: " + engine::Recording::getLastTakePlanDifference());

        const auto named = engine::Recording::getNumRecordingsNamed() - namedBefore;
        const auto namesDiffering = engine::Recording::getNumRecordingNamesDiffering() - namesDifferingBefore;
        c.check ("recording: every take's file named by the engine, as Tracktion names it, " + juce::String (named) + " files",
                 named > 10 && namesDiffering == 0,
                 juce::String (namesDiffering) + " differ; last: " + engine::Recording::getLastRecordingNameDifference());
    }

    /** Where the engine names a recording better than Tracktion: a song in a folder with a
        character a name can't have, and a track with a slash in its name. */
    static void recordingNamesDoneBetter (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("Song #2, again");
        folder.createDirectory();
        auto edit = te::createEmptyEdit (engine, folder.getChildFile ("song.tracktionedit"));
        edit->ensureNumberOfAudioTracks (1);
        auto* track = te::getAudioTracks (*edit).getFirst();
        track->setName ("Vox/Lead: take?");

        const juce::String pattern ("%projectdir%/Samples/Recorded/%track%_Take_%take%");
        const juce::File theirs ("/tracktion's");
        const auto ours = te::WaveInputDevice::hostNamesRecording (*edit, track, ".wav", pattern, theirs);
        const auto expected = folder.getChildFile ("Samples/Recorded/VoxLead take_Take_1.wav");
        c.check ("recording: a song in a folder with a character a name can't have records there, "
                 "and a track named with a slash records beside the others",
                 ours == expected, ours.getFullPathName());

        expected.create();
        c.check ("recording: the next take's file is the next that's free",
                 te::WaveInputDevice::hostNamesRecording (*edit, track, ".wav", pattern, theirs)
                   == folder.getChildFile ("Samples/Recorded/VoxLead take_Take_2.wav"));
    }

    void liveInputsAndClick (Checks& c, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("live-inputs");
        folder.createDirectory();

        LiveRig rig (48000.0, 512, 2);
        auto& dm = rig.engine.getDeviceManager();
        [[maybe_unused]] auto made = dm.createVirtualMidiDevice ("Test Phone");   // a virtual MIDI input, as the phone's is
        dm.rescanMidiDeviceList();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

        const auto sine = folder.getChildFile ("audio/sine.wav");
        writeSine (sine, 8.0);

        for (auto* in : dm.getWaveInputDevices())
        {
            in->setEnabled (true);
            engine::setInputMonitor (*in, engine::inputs::Monitor::on);
        }

        for (auto& in : dm.getMidiInDevices())
        {
            in->setEnabled (true);
            engine::setInputMonitor (*in, engine::inputs::Monitor::on);
        }

        dm.dispatchPendingUpdates();

        // Chords on the beats, so there's something else playing
        auto chords = [] (te::AudioTrack& t, int root, double length)
        {
            if (auto clip = t.insertMIDIClip ("chords", { 0_tp, te::TimePosition::fromSeconds (20.0) }, nullptr))
                for (int beat = 0; beat < 40; ++beat)
                    for (int n : { root, root + 7 })
                        clip->getSequence().addNote (n, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (length),
                                                     90, 0, nullptr);
        };

        // Each input (audio, MIDI or both) into the first track, monitored, and armed or not
        // The first track takes the inputs chosen, armed to record if asked; notes recorded
        // over its clips take their place rather than being merged in, so its clips go
        // silent while they're recorded over
        auto route = [] (bool audio, bool midi, bool armed)
        {
            return [=] (te::Edit& e)
            {
                auto t = te::getAudioTracks (e)[0];

                for (auto* in : e.getAllInputDevices())
                {
                    auto& device = in->getInputDevice();

                    if (device.isTrackDevice() || device.getName() == "Test Phone")
                        continue;

                    const bool isMidi = dynamic_cast<te::MidiInputDevice*> (&device) != nullptr;

                    if (isMidi ? ! midi : ! audio)
                        continue;

                    if (auto* m = dynamic_cast<te::MidiInputDevice*> (&device))
                    {
                        m->mergeRecordings = ! armed;
                        m->replaceExistingClips = false;
                        m->quantisation.setType ("(none)");
                    }

                    if (dynamic_cast<te::WaveInputDevice*> (&device) != nullptr)
                    {
                        // Recording takes (through the engine's settings, as the app sets it)
                        auto s = engine::inputSettingsOf (device);
                        s.mergeMode = 0;
                        engine::setInputSettings (device, s);
                    }

                    [[maybe_unused]] auto r = in->setTarget (t->itemID, false, nullptr);
                    in->setRecordingEnabled (t->itemID, armed);
                }
            };
        };

        // A sound into the inputs, and notes played on the MIDI input. The sound starts in the
        // second block: Tracktion's input throws away the block it's handed when it hasn't
        // played for a while, which it hasn't when playing starts, so it never hears the
        // first; the engine does (checked through the device layer, with the pretend device)
        auto sound = [&rig] (int block, juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
        {
            if (block == 0)
                return;

            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const auto n = (double) (block * rig.blockSize + i);
                buffer.setSample (0, i, (float) (0.3 * std::sin (n * 2.0 * juce::MathConstants<double>::pi * 220.0 / rig.rate)));
                buffer.setSample (1, i, (float) (0.2 * std::sin (n * 2.0 * juce::MathConstants<double>::pi * 331.0 / rig.rate)));
            }
        };

        auto notes = [] (int block, juce::AudioBuffer<float>&, juce::MidiBuffer& midi)
        {
            const int pitches[] = { 60, 64, 67, 72, 65 };

            if (block % 6 == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, pitches[(block / 6) % 5], (juce::uint8) 100), block % 12 == 0 ? 0 : 256);

            if (block % 6 == 3)
                midi.addEvent (juce::MidiMessage::noteOff (1, pitches[(block / 6) % 5]), 0);
        };

        struct Case
        {
            juce::String name;
            std::function<void (te::Edit&)> make;
            LiveRig::Extras extras;
            bool click = false;
            bool loops = false;     ///< the transport loops, so the engine's time-keeping is what's checked
            bool recordsOver = false;   ///< what's recorded takes the place of the track's clips as it records
            bool byTheClock = false;    ///< its MIDI is stamped by the computer's clock, which the test runs faster than
            bool mergesIn = false;      ///< what it records is merged into the clips already there
            bool session = false;       ///< it plays Session clips, launched as it plays
            bool stretches = false;     ///< audio stretched as it plays: the same sound as Tracktion's, on the beat where Tracktion's isn't

            /** What it should play, for one Tracktion plays wrongly: checked against this
                instead of against Tracktion (given what the engine played). */
            std::function<std::vector<std::vector<float>> (const std::vector<std::vector<float>>&)> shouldBe;
        };

        std::vector<Case> cases;

        cases.push_back ({ "an input monitored through a track's devices, beside its clips", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (2);
            auto t = te::getAudioTracks (e);
            t[0]->insertWaveClip ("sine", sine, { { 0_tp, te::TimePosition::fromSeconds (8.0) }, te::TimeDuration() }, false);
            t[0]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);
            chords (*t[1], 55, 0.3);
            t[1]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereMono", {}), 0, nullptr);
        }, { route (true, false, false), {}, sound } });

        cases.push_back ({ "an instrument played live, beside its clips", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 36, 0.45);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereReverb", {}), 1, nullptr);
        }, { route (false, true, false), {}, notes } });

        cases.push_back ({ "the click, bars emphasised, with the tempo changing", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (6.0), 150.0, 0.0f);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 48, 0.45);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            e.clickTrackEnabled = true;
            e.clickTrackEmphasiseBars = true;
        }, {}, true });

        cases.push_back ({ "recording with a count-in, played on as it records over its clips", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 48, 0.45);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            e.setCountInMode (te::Edit::CountIn::oneBar);
        }, { route (false, true, true), [] (Playback& p) { p.record(); }, notes }, true, false, true });

        // Going round a loop, with the click: the engine keeps time, and the click and clips
        // follow it round
        auto loopFrom = [] (double start, double end, bool recording)
        {
            return [=] (Playback& p)
            {
                p.setLoopRange ({ te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) });
                p.setLooping (true);

                if (recording)
                    p.record();
                else
                    p.play();
            };
        };

        // (with a hosted effect after the instrument, if there is one, told where the song is
        // as it goes round)
        const auto surges = findSurge (rig.engine);

        cases.push_back ({ "going round a loop, with the click", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 50, 0.3);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);

            if (! surges.empty())
            {
                KnownPlugins::add (surges.front().fx);
                t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, surges.front().fx), 1, nullptr);
            }

            e.clickTrackEnabled = true;
        }, { {}, loopFrom (1.25, 2.6, false), {} }, true, true });

        // Recording round a loop (which must be over 2 seconds long), with a bar's count-in: it
        // rolls into the loop from before it
        cases.push_back ({ "recording round a loop after a count-in", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 45, 0.6);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            e.setCountInMode (te::Edit::CountIn::oneBar);
        }, { route (false, true, true), loopFrom (2.0, 4.5, true), notes }, true, true });

        // Recording an audio input: the engine keeps and writes what comes in. With a bar's
        // count-in, so it starts after the song does, and beside a track playing chords
        auto besideChords = [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (2);
            auto t = te::getAudioTracks (e);
            chords (*t[1], 52, 0.4);
            t[1]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
        };

        cases.push_back ({ "recording an audio input after a count-in", [&] (te::Edit& e)
        {
            besideChords (e);
            e.setCountInMode (te::Edit::CountIn::oneBar);
        }, { route (true, false, true), [] (Playback& p) { p.record(); }, sound }, true });

        // Between punch markers, over a clip already there
        cases.push_back ({ "recording an audio input between punch markers", [&] (te::Edit& e)
        {
            besideChords (e);
            te::getAudioTracks (e)[0]->insertWaveClip ("sine", sine, { { 0_tp, te::TimePosition::fromSeconds (8.0) }, te::TimeDuration() }, false);
        }, { route (true, false, true), [] (Playback& p)
        {
            p.setLoopRange ({ te::TimePosition::fromSeconds (2.0), te::TimePosition::fromSeconds (3.5) });
            p.setPunching (true);
            p.record();
        }, sound } });

        // Round a loop, one take for each time round
        cases.push_back ({ "recording an audio input round a loop", [&] (te::Edit& e)
        {
            besideChords (e);
        }, { route (true, false, true), loopFrom (2.0, 4.25, true), sound }, false, true });

        // How what's recorded is kept: merged into what's there, replacing it, or as takes
        auto routeKeeping = [route] (bool audio, std::function<void (te::InputDevice&)> keep)
        {
            return [=] (te::Edit& e)
            {
                route (audio, ! audio, true) (e);

                for (auto* in : e.getAllInputDevices())
                    if (! in->getInputDevice().isTrackDevice() && in->getInputDevice().getName() != "Test Phone")
                        keep (in->getInputDevice());
            };
        };

        auto punchFrom = [] (double start, double end)
        {
            return [=] (Playback& p)
            {
                p.setLoopRange ({ te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) });
                p.setPunching (true);
                p.record();
            };
        };

        cases.push_back ({ "recording MIDI between punch markers, over its clips", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 45, 0.5);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
        }, { route (false, true, true), punchFrom (2.1, 3.7), notes } });

        cases.push_back ({ "recording MIDI quantised to 16ths, as it's put in", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
        }, { routeKeeping (false, [] (te::InputDevice& d)
        {
            if (auto* m = dynamic_cast<te::MidiInputDevice*> (&d))
                m->quantisation.setType ("1/4 beat");
        }), [] (Playback& p) { p.record(); }, notes } });

        cases.push_back ({ "recording MIDI round a loop, merged into its clips", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 47, 0.5);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
        }, { routeKeeping (false, [] (te::InputDevice& d)
        {
            if (auto* m = dynamic_cast<te::MidiInputDevice*> (&d))
                m->mergeRecordings = true;
        }), loopFrom (0.5, 2.75, true), notes }, false, true, false, false, true });

        cases.push_back ({ "recording MIDI round a loop, replacing its clips", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 43, 0.5);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
        }, { routeKeeping (false, [] (te::InputDevice& d)
        {
            if (auto* m = dynamic_cast<te::MidiInputDevice*> (&d))
                m->replaceExistingClips = true;
        }), loopFrom (0.5, 2.75, true), notes }, false, true });

        cases.push_back ({ "recording an audio input between punch markers, replacing the clip there", [&] (te::Edit& e)
        {
            besideChords (e);
            te::getAudioTracks (e)[0]->insertWaveClip ("sine", sine, { { 0_tp, te::TimePosition::fromSeconds (8.0) }, te::TimeDuration() }, false);
        }, { routeKeeping (true, [] (te::InputDevice& d)
        {
            if (dynamic_cast<te::WaveInputDevice*> (&d) != nullptr)
            {
                // Replacing what's there (through the engine's settings, as the app sets it)
                auto s = engine::inputSettingsOf (d);
                s.mergeMode = 1;
                engine::setInputSettings (d, s);
            }
        }), punchFrom (1.6, 4.1), sound } });

        cases.push_back ({ "recording an audio input round a loop, starting partway round", [&] (te::Edit& e)
        {
            besideChords (e);
        }, { route (true, false, true), loopFrom (0.5, 2.75, true), sound }, false, true });

        // Session clips, launched and stopped partway through blocks (at a block, so many beats
        // after its start: play, or stop), played by the engine as Tracktion plays them
        /** A launch (or stop) at a block: at so many beats past the sync point, or, as the app
            launches, through the engine's launching (`app`) or a whole row of slots (`scene`). */
        struct Launch { int block = 0; double beats = 0.0; bool play = true; size_t slot = 0; bool app = false; int scene = -1; };
        struct Launches { te::Edit* edit = nullptr; std::vector<te::Clip*> clips; std::vector<Launch> launches; juce::String name; };

        auto sessionClip = [] (te::AudioTrack& t, size_t slotIndex, int root, double length, double loopBeats,
                               std::function<void (te::MidiClip&)> also = {}) -> te::Clip*
        {
            auto& e = t.edit;
            e.getSceneList().ensureNumberOfScenes ((int) slotIndex + 1);
            t.getClipSlotList().ensureNumberOfSlots ((int) slotIndex + 1);

            if (auto* slot = t.getClipSlotList().getClipSlots()[(int) slotIndex])
                if (auto clip = te::insertMIDIClip (*slot, "launched", { 0_tp, e.tempoSequence.toTime (te::BeatPosition::fromBeats (4.0)) }))
                {
                    for (int beat = 0; beat < 4; ++beat)
                        clip->getSequence().addNote (root + beat * 3, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (length), 100, 0, nullptr);

                    if (loopBeats > 0.0)
                        clip->setLoopRangeBeats ({ 0_bp, te::BeatPosition::fromBeats (loopBeats) });

                    if (also)
                        also (*clip);

                    return clip.get();
                }

            return nullptr;
        };

        auto launching = [&c] (std::shared_ptr<Launches> session)
        {
            return [session, &c] (int block, juce::AudioBuffer<float>&, juce::MidiBuffer&)
            {
                if (session->edit == nullptr)
                    return;

                // As the app launches: where it starts is where Tracktion would have it, and
                // the engine's handles take it while the engine's on
                for (auto& l : session->launches)
                {
                    if (l.block != block || ! (l.app || l.scene >= 0))
                        continue;

                    auto& e = *session->edit;
                    auto* clip = l.slot < session->clips.size() ? session->clips[l.slot] : nullptr;
                    const auto own = engine::isOwn();
                    const auto launchesBefore = engine::Launching::getNumEngineLaunches();

                    if (clip != nullptr)
                    {
                        auto& lq = clip->usesGlobalLaunchQuatisation() || clip->getLaunchQuantisation() == nullptr
                                     ? e.getLaunchQuantisation() : *clip->getLaunchQuantisation();
                        const auto sync = e.getCurrentPlaybackContext() != nullptr ? e.getCurrentPlaybackContext()->getSyncPoint() : std::nullopt;
                        const auto got = engine::Launching::launchBeatOf (*clip);

                        if (sync)
                        {
                            const auto expected = sync->monotonicBeat.v.inBeats() + (lq.getNext (sync->beat) - sync->beat).inBeats();
                            c.check ("live " + session->name + ": launched where Tracktion would have it (block " + juce::String (block) + ")",
                                     got && std::abs (*got - expected) < 1.0e-9,
                                     juce::String (got.value_or (-1.0), 6) + " for " + juce::String (expected, 6));
                        }
                    }

                    if (l.scene >= 0)
                        engine::Launching::launchScene (e, l.scene);
                    else if (clip != nullptr && l.play)
                        engine::Launching::launch (*clip);
                    else if (clip != nullptr)
                        engine::Launching::stop (*clip);

                    c.check ("live " + session->name + ": launched through " + juce::String (own ? "the engine's handles" : "Tracktion's") + " (block " + juce::String (block) + ")",
                             (engine::Launching::getNumEngineLaunches() > launchesBefore) == own);
                }

                for (auto& l : session->launches)
                    if (! l.app && l.scene < 0 && l.block == block && l.slot < session->clips.size() && session->clips[l.slot] != nullptr)
                        if (auto* epc = session->edit->getCurrentPlaybackContext())
                            if (auto sync = epc->getSyncPoint())
                                if (auto lh = session->clips[l.slot]->getLaunchHandle())
                                {
                                    const auto at = te::MonotonicBeat { sync->monotonicBeat.v + te::BeatDuration::fromBeats (l.beats) };

                                    if (l.play)
                                        lh->play (at);
                                    else
                                        lh->stop (at);
                                }
            };
        };

        auto sessionCase = [&] (juce::String name, std::vector<Launch> launches, std::function<void (te::Edit&, Launches&)> make, bool stretches = false)
        {
            auto session = std::make_shared<Launches>();
            session->launches = std::move (launches);
            session->name = name;

            Case k { name, [session, make] (te::Edit& e)
            {
                session->edit = &e;
                session->clips.clear();
                make (e, *session);
            }, { {}, {}, launching (session) } };
            k.session = true;
            k.stretches = stretches;
            cases.push_back (k);
        };

        sessionCase ("a Session clip launched and stopped between beats", { { 10, 0.37, true }, { 300, 0.61, false } }, [&] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            s.clips.push_back (sessionClip (*t, 0, 60, 0.6, 4.0));
            t->playSlotClips = true;
        });

        sessionCase ("a Session clip launched again as it plays, its notes held over its loop's end", { { 5, 0.0, true }, { 140, 0.25, true }, { 330, 0.5, false } }, [&] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            s.clips.push_back (sessionClip (*t, 0, 55, 1.4, 3.0, [] (te::MidiClip& c)
            {
                c.getSequence().addControllerEvent (te::BeatPosition::fromBeats (0.5), 1, 90, nullptr);
                c.getSequence().addControllerEvent (te::BeatPosition::fromBeats (1.5), 64, 127, nullptr);
            }));
            t->playSlotClips = true;
        });

        sessionCase ("Session clips launched over the Arrangement, which plays until they start", { { 40, 0.5, true }, { 90, 0.75, true, 1 }, { 250, 0.3, false } }, [&] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (2);
            auto t = te::getAudioTracks (e);
            chords (*t[0], 43, 0.45);
            t[0]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            s.clips.push_back (sessionClip (*t[0], 0, 67, 0.3, 2.0));
            chords (*t[1], 50, 0.3);
            t[1]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            s.clips.push_back (sessionClip (*t[1], 0, 62, 0.5, 0.0));
        });

        sessionCase ("a Session clip quantised and offset, with an Arrangement it cuts off", { { 20, 0.1, true }, { 260, 0.9, false } }, [&] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            chords (*t, 48, 0.9);
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            s.clips.push_back (sessionClip (*t, 0, 64, 0.35, 4.0, [] (te::MidiClip& c)
            {
                c.getSequence().addNote (70, te::BeatPosition::fromBeats (1.13), te::BeatDuration::fromBeats (0.2), 80, 0, nullptr);
                c.getQuantisation().setType ("1/8 beat");
                c.setOffset (te::TimeDuration::fromSeconds (0.3));
            }));
        });

        sessionCase ("Session clips launched and stopped as the app does, on their launch quantisation, then a scene",
                     { { 15, 0.0, true, 0, true }, { 120, 0.0, true, 1, true }, { 230, 0.0, false, 1, true }, { 300, 0.0, true, 0, false, 1 } },
                     [&] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (2);
            auto t = te::getAudioTracks (e);

            for (auto* track : t)
            {
                track->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
                track->playSlotClips = true;
            }

            // The song's every half bar; the second clip its own, a quarter-note triplet
            e.getLaunchQuantisation().type = te::LaunchQType::half;
            s.clips.push_back (sessionClip (*t[0], 0, 60, 0.6, 4.0));
            s.clips.push_back (sessionClip (*t[1], 0, 67, 0.4, 2.0, [] (te::MidiClip& c)
            {
                c.setUsesGlobalLaunchQuatisation (false);

                if (auto* lq = c.getLaunchQuantisation())
                    lq->type = te::LaunchQType::quarterT;
            }));
            sessionClip (*t[0], 1, 55, 0.5, 4.0);   // the scene: the first track's second clip, the second track stopped
        });

        sessionCase ("a Session clip played with a swing, quantised first", { { 20, 0.1, true }, { 260, 0.9, false } }, [&] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            s.clips.push_back (sessionClip (*t, 0, 60, 0.4, 4.0, [] (te::MidiClip& c)
            {
                for (int i = 0; i < 16; ++i)
                    c.getSequence().addNote (60 + (i % 5), te::BeatPosition::fromBeats (i * 0.25 + 0.02), te::BeatDuration::fromBeats (0.2), 90, 0, nullptr);

                c.getQuantisation().setType ("1/16 beat");
                c.setGrooveTemplate ("Basic 8th Swing");
                c.setGrooveStrength (0.7f);
            }));
        });

        // Session audio clips: played in beats, stretched to the song's tempo as they play
        const auto loopStereo = writeTone (folder.getChildFile ("audio/loop-stereo48.wav"), 48000.0, 2, 24, 6.0, 41);
        const auto loopMono = writeTone (folder.getChildFile ("audio/loop-mono44.wav"), 44100.0, 1, 16, 6.0, 42);

        auto sessionAudio = [] (te::AudioTrack& t, size_t slotIndex, const juce::File& file, double fileBpm,
                                std::function<void (te::WaveAudioClip&)> also = {}) -> te::Clip*
        {
            auto& e = t.edit;
            e.getSceneList().ensureNumberOfScenes ((int) slotIndex + 1);
            t.getClipSlotList().ensureNumberOfSlots ((int) slotIndex + 1);

            if (auto* slot = t.getClipSlotList().getClipSlots()[(int) slotIndex])
            {
                const te::AudioFile af (e.engine, file);

                if (auto clip = te::insertWaveClip (*slot, file.getFileNameWithoutExtension(), file,
                                                    { { 0_tp, te::TimeDuration::fromSeconds (af.getLength()) } },
                                                    te::DeleteExistingClips::yes))
                {
                    // Tracktion reads files through its cache without waiting while it plays,
                    // so a file it hasn't read yet starts out silent: read it once first
                    if (auto r = e.engine.getAudioFileManager().cache.createReader (af))
                    {
                        const auto channels = clip->getActiveChannelConfiguration();
                        juce::AudioBuffer<float> buffer (channels.getNumChannels(), 4096);
                        r->setReadPosition (0);

                        for (int64_t at = 0; at < af.getLengthInSamples(); at += 4096)
                            r->readSamples (4096, buffer, te::ChannelConfiguration::discreteChannels (channels.getNumChannels()),
                                            0, channels, 5000);
                    }

                    clip->getLoopInfo().setBpm (fileBpm, af.getInfo());
                    clip->setAutoTempo (true);
                    clip->setLoopRangeBeats ({ 0_bp, te::BeatPosition::fromBeats (4.0) });

                    if (also)
                        also (*clip);

                    return clip.get();
                }
            }

            return nullptr;
        };

        sessionCase ("a Session audio clip launched and stopped between beats, stretched to the tempo",
                     { { 10, 0.37, true }, { 300, 0.61, false } }, [&, loopStereo] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            s.clips.push_back (sessionAudio (*t, 0, loopStereo, 100.0));
            t->playSlotClips = true;
        }, true);

        // One that doesn't follow the tempo plays its file at its own speed from where it's
        // launched. Tracktion plays it from where the song started instead, so it's launched
        // at the start here, where the two agree (CoreTests.cpp checks one launched later)
        sessionCase ("a Session audio clip that doesn't follow the tempo, at its own speed", { { 40, 0.5, true } },
                     [&, loopStereo] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            e.tempoSequence.getTempo (0)->setBpm (87.0);
            auto t = te::getAudioTracks (e)[0];
            s.clips.push_back (sessionAudio (*t, 0, loopStereo, 100.0, [] (te::WaveAudioClip& c)
            {
                c.setAutoTempo (false);
                c.setTimeStretchMode (te::TimeStretcher::disabled);
                c.setLoopRange ({ te::TimePosition::fromSeconds (0.25), te::TimePosition::fromSeconds (1.5) });
            }));
            t->playSlotClips = true;
        });

        // Tracktion plays it from where the song started (or not at all): what it should play
        // is the file, from its loop's start where it's launched, round its loop, sample for
        // sample, at any tempo
        cases.back().shouldBe = [loopStereo] (const std::vector<std::vector<float>>& got)
        {
            const auto length = got[0].size();
            std::vector<std::vector<float>> want (2, std::vector<float> (length, 0.0f));
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (loopStereo));

            if (reader == nullptr)
                return want;

            juce::AudioBuffer<float> file (2, (int) reader->lengthInSamples);
            reader->read (&file, 0, file.getNumSamples(), 0, true, true);

            // From where it was launched (that it's launched on time is checked in CoreTests.cpp),
            // the file from its loop's start, round its loop, at the track's level (-3 dB in the
            // middle), declicked over its first 10 samples as it starts partway into its file.
            // The declick's first sample is silent, so it was launched a sample before the first
            // sound. The level's taken from what's played well after the declick (and each
            // sample's allowed the rounding of a different order of multiplying by it)
            size_t launched = 0;

            while (launched < length && got[0][launched] == 0.0f && got[1][launched] == 0.0f)
                ++launched;

            if (launched == 0 || launched + 100 >= length)
                return want;

            --launched;
            const int loopStart = 12000, loopLength = 60000;
            const auto fileAt = [&] (int ch, size_t i) { return file.getSample (ch, loopStart + (int) ((i - launched) % (size_t) loopLength)); };
            float level[2] {};

            for (int ch = 0; ch < 2; ++ch)
                for (size_t i = launched + 50; i < launched + 100 && level[ch] == 0.0f; ++i)
                    if (std::abs (fileAt (ch, i)) > 0.05f)
                        level[ch] = got[(size_t) ch][i] / fileAt (ch, i);

            for (size_t i = launched; i < length; ++i)
                for (int ch = 0; ch < 2; ++ch)
                {
                    const auto declick = std::min (1.0f, (float) (i - launched) / 10.0f);
                    const auto should = fileAt (ch, i) * level[ch] * declick;
                    const auto g = got[(size_t) ch][i];
                    want[(size_t) ch][i] = std::abs (g - should) <= 1.0e-6f ? g : should;
                }

            return want;
        };

        sessionCase ("a mono Session audio clip at another rate, launched again round its loop",
                     { { 5, 0.0, true }, { 150, 0.25, true }, { 320, 0.5, false } }, [&, loopMono] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            e.tempoSequence.getTempo (0)->setBpm (96.0);
            auto t = te::getAudioTracks (e)[0];
            s.clips.push_back (sessionAudio (*t, 0, loopMono, 132.0, [] (te::WaveAudioClip& c)
            {
                c.setLoopRangeBeats ({ te::BeatPosition::fromBeats (1.0), te::BeatPosition::fromBeats (3.0) });
            }));
            t->playSlotClips = true;
        }, true);

        sessionCase ("a Session audio clip launched over the Arrangement, quieter and panned", { { 60, 0.5, true }, { 280, 0.2, false } },
                     [&, loopStereo] (te::Edit& e, Launches& s)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            t->insertWaveClip ("sine", sine, { { 0_tp, te::TimePosition::fromSeconds (8.0) }, te::TimeDuration() }, false);
            s.clips.push_back (sessionAudio (*t, 0, loopStereo, 140.0, [] (te::WaveAudioClip& c)
            {
                c.setGainDB (-6.0f);
                c.setPan (-0.4f);
            }));
        }, true);

        // Clips in the Arrangement played in beats (their stretched files switched off, as a clip
        // moved there from a slot has): audio stretched to the tempo as it plays, and MIDI
        auto arrangementAudio = [] (te::AudioTrack& t, const juce::File& file, double fileBpm, double startBeat, double lengthBeats,
                                    std::function<void (te::WaveAudioClip&)> also = {}) -> te::WaveAudioClip*
        {
            auto& e = t.edit;
            const te::AudioFile af (e.engine, file);
            const auto start = e.tempoSequence.toTime (te::BeatPosition::fromBeats (startBeat));
            const auto end = e.tempoSequence.toTime (te::BeatPosition::fromBeats (startBeat + lengthBeats));

            auto clip = t.insertWaveClip (file.getFileNameWithoutExtension(), file, { { start, end }, te::TimeDuration() }, false);

            if (clip == nullptr)
                return nullptr;

            // Read through Tracktion's cache first, as for Session clips
            if (auto r = e.engine.getAudioFileManager().cache.createReader (af))
            {
                const auto channels = clip->getActiveChannelConfiguration();
                juce::AudioBuffer<float> buffer (channels.getNumChannels(), 4096);
                r->setReadPosition (0);

                for (int64_t at = 0; at < af.getLengthInSamples(); at += 4096)
                    r->readSamples (4096, buffer, te::ChannelConfiguration::discreteChannels (channels.getNumChannels()),
                                    0, channels, 5000);
            }

            clip->setUsesProxy (false);
            clip->getLoopInfo().setBpm (fileBpm, af.getInfo());
            clip->setAutoTempo (true);
            clip->setPosition ({ { start, end }, te::TimeDuration() });

            if (also)
                also (*clip);

            return clip.get();
        };

        cases.push_back ({ "an Arrangement audio clip stretched to the tempo as it plays, offset and faded", [&, loopStereo] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            arrangementAudio (*t, loopStereo, 100.0, 1.3, 9.0, [] (te::WaveAudioClip& c)
            {
                c.setOffset (te::TimeDuration::fromSeconds (0.4));
                c.setFadeIn (te::TimeDuration::fromSeconds (0.3));
                c.setFadeOut (te::TimeDuration::fromSeconds (0.5));
                c.setGainDB (-3.0f);
                c.setPan (0.3f);
            });
        }, {}, false, false, false, false, false, false, true });

        cases.push_back ({ "a mono Arrangement audio clip round its loop, beside a stereo one, the tempo changing", [&, loopMono] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            e.tempoSequence.getTempo (0)->setBpm (96.0);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0), 128.0, 0.0f);
            auto t = te::getAudioTracks (e)[0];
            t->insertWaveClip ("sine", sine, { { 0_tp, te::TimePosition::fromSeconds (1.0) }, te::TimeDuration() }, false);
            arrangementAudio (*t, loopMono, 132.0, 0.5, 12.0, [] (te::WaveAudioClip& c)
            {
                c.setLoopRangeBeats ({ te::BeatPosition::fromBeats (1.0), te::BeatPosition::fromBeats (3.0) });
            });
        }, {}, false, false, false, false, false, false, true });

        cases.push_back ({ "an Arrangement audio clip stretched to the tempo as it plays, warped", [&, loopStereo] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            arrangementAudio (*t, loopStereo, 110.0, 0.5, 10.0, [] (te::WaveAudioClip& c)
            {
                // Its first second slowed to fill a second and a half, the next half second sped
                // up to fill a quarter
                auto& warp = c.getWarpTimeManager();
                warp.insertMarker (te::WarpMarker (te::TimePosition::fromSeconds (1.0), te::TimePosition::fromSeconds (1.5)));
                warp.insertMarker (te::WarpMarker (te::TimePosition::fromSeconds (1.5), te::TimePosition::fromSeconds (1.75)));
                c.setWarpTime (true);
            });
        }, {}, false, false, false, false, false, false, true });

        cases.push_back ({ "an Arrangement audio clip in beats, the transport going round a loop", [&, loopStereo] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            arrangementAudio (*t, loopStereo, 140.0, 0.0, 16.0, [] (te::WaveAudioClip& c)
            {
                c.setLoopRangeBeats ({ 0_bp, te::BeatPosition::fromBeats (4.0) });
            });
        }, { {}, loopFrom (0.7, 2.35, false), {} }, false, true, false, false, false, false, true });

        auto arrangementMidi = [] (te::AudioTrack& t, int root, double startBeat, double lengthBeats, std::function<void (te::MidiClip&)> also = {})
        {
            auto& e = t.edit;
            const auto start = e.tempoSequence.toTime (te::BeatPosition::fromBeats (startBeat));
            const auto end = e.tempoSequence.toTime (te::BeatPosition::fromBeats (startBeat + lengthBeats));

            if (auto clip = t.insertMIDIClip ("in beats", { start, end }, nullptr))
            {
                clip->setUsesProxy (false);

                for (int beat = 0; beat < 8; ++beat)
                    clip->getSequence().addNote (root + (beat % 4) * 3, te::BeatPosition::fromBeats (beat * 0.5 + 0.1), te::BeatDuration::fromBeats (0.7),
                                                 90 + beat, 0, nullptr);

                clip->getSequence().addControllerEvent (te::BeatPosition::fromBeats (0.3), 1, 70, nullptr);

                if (also)
                    also (*clip);
            }
        };

        cases.push_back ({ "an Arrangement MIDI clip played in beats, looped, offset and quantised", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (3.0), 90.0, 0.0f);
            auto t = te::getAudioTracks (e)[0];
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            arrangementMidi (*t, 52, 0.75, 10.0, [] (te::MidiClip& c)
            {
                c.setLoopRangeBeats ({ 0_bp, te::BeatPosition::fromBeats (3.0) });
                c.setOffset (te::TimeDuration::fromSeconds (0.2));
                c.getQuantisation().setType ("1/8 beat");
            });
            arrangementMidi (*t, 64, 1.5, 2.0);
        }, {} });

        cases.push_back ({ "an Arrangement MIDI clip in beats, the transport going round a loop", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (e)[0];
            t->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            arrangementMidi (*t, 48, 0.0, 12.0, [] (te::MidiClip& c)
            {
                c.setLoopRangeBeats ({ 0_bp, te::BeatPosition::fromBeats (4.0) });
            });
        }, { {}, loopFrom (0.6, 2.2, false), {} }, false, true });

        // Notes played on a virtual MIDI input (as the phone's is) with nothing recording, then
        // captured. Only real and virtual inputs keep what was played; the pretend interface's
        // own doesn't
        auto phone = [&dm]() -> te::VirtualMidiInputDevice*
        {
            for (auto& d : dm.getMidiInDevices())
                if (d->getName() == "Test Phone")
                    return dynamic_cast<te::VirtualMidiInputDevice*> (d.get());

            return nullptr;
        };

        cases.push_back ({ "notes played on a virtual MIDI input, as the phone's, then captured", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            te::getAudioTracks (e)[0]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
        }, { [&] (te::Edit& e)
        {
            auto t = te::getAudioTracks (e)[0];

            for (auto* in : e.getAllInputDevices())
                if (&in->getInputDevice() == phone())
                    [[maybe_unused]] auto r = in->setTarget (t->itemID, false, nullptr);
        }, {}, [&] (int block, juce::AudioBuffer<float>& b, juce::MidiBuffer&)
        {
            juce::MidiBuffer played;
            notes (block, b, played);

            if (auto* p = phone())
                for (auto meta : played)
                    p->handleIncomingMidiMessage (meta.getMessage(), p->getMPESourceID());
        }, true } });

        // Recording what's played on it, armed, as the phone's input is
        cases.push_back ({ "recording a virtual MIDI input, as the phone's", [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (1);
            te::getAudioTracks (e)[0]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
        }, { [&] (te::Edit& e)
        {
            auto t = te::getAudioTracks (e)[0];

            for (auto* in : e.getAllInputDevices())
                if (&in->getInputDevice() == phone())
                {
                    [[maybe_unused]] auto r = in->setTarget (t->itemID, false, nullptr);
                    in->setRecordingEnabled (t->itemID, true);
                }
        }, [] (Playback& p) { p.record(); }, [&] (int block, juce::AudioBuffer<float>& b, juce::MidiBuffer&)
        {
            juce::MidiBuffer played;
            notes (block, b, played);

            if (auto* p = phone())
                for (auto meta : played)
                    p->handleIncomingMidiMessage (meta.getMessage(), p->getMPESourceID());
        } }, false, false, false, true });

        for (size_t index = 0; index < cases.size(); ++index)
        {
            auto& k = cases[index];
            const auto label = "live " + k.name;
            const auto stem = "inputs-" + juce::String ((int) index + 1);

            bool tracktionUsedEngine = false, engineUsedEngine = false;
            juce::String ignored, whyNot;
            folder.getChildFile (stem).deleteRecursively();
            auto expected = rig.play (k.make, folder.getChildFile (stem).getChildFile ("tracktion").getChildFile ("song.tracktionedit"),
                                      folder.getChildFile ("audio"), 1.0, 5.0, false, tracktionUsedEngine, ignored, k.extras);
            c.check (label + ": Tracktion keeps its own time when the engine's off", rig.timedBlocks == 0, juce::String (rig.timedBlocks));
            c.check (label + ": and its own beats", rig.clockedBlocks == 0 && ! rig.engineSyncPoint.has_value(), juce::String (rig.clockedBlocks));
            c.check (label + ": and plays its own blocks", rig.hostedBlocks == 0, juce::String (rig.hostedBlocks));
            c.check (label + ": Tracktion keeps its own launch handles when the engine's off", rig.launchBlocks == 0, juce::String ((int) rig.launchBlocks));
            c.check (label + ": Tracktion records its own takes when the engine's off", rig.engineTakes == 0, juce::String (rig.engineTakes));
            c.check (label + ": Tracktion places its own takes when the engine's off", rig.engineLaidOut == 0, juce::String (rig.engineLaidOut));
            c.check (label + ": and puts them in itself", rig.enginePutIn == 0, juce::String (rig.enginePutIn));
            const auto expectedHeard = rig.heardFinished;
            const auto expectedHeardClips = rig.heardClips;
            const auto expectedClips = rig.recordedClips;
            const auto expectedRecordings = rig.recordings;
            const auto expectedBytes = rig.recordingBytes;
            const auto expectedNotes = k.mergesIn ? rig.songNotes : rig.recordedNotes;
            const auto expectedCaptured = rig.capturedNotes;

            if (k.extras.start || k.extras.capture)
                c.check (label + ": Tracktion keeps what's played on MIDI inputs when the engine's off",
                         rig.engineMidiTakes == 0 && rig.engineMidiKept == 0,
                         juce::String (rig.engineMidiTakes) + " takes, " + juce::String (rig.engineMidiKept) + " kept");
            const auto midiPlayerBlocksBefore = engine::getNumLiveMidiInputBlocksPlayed();
            const auto takeBlocksBefore = engine::Recording::getNumTakeBlocksFed();
            auto got = rig.play (k.make, folder.getChildFile (stem).getChildFile ("engine").getChildFile ("song.tracktionedit"),
                                 folder.getChildFile ("audio"), 1.0, 5.0, true, engineUsedEngine, whyNot, k.extras);

            // A virtual MIDI input (as the phone's) is played by the engine's own player for it
            if (k.name.contains ("virtual MIDI input"))
                c.check (label + ": the engine plays the MIDI input itself",
                         engine::getNumLiveMidiInputBlocksPlayed() > midiPlayerBlocksBefore);
            const auto clickBlocks = rig.clickBlocks;
            const auto timedBlocks = rig.timedBlocks;
            const auto workers = rig.workers;

            if (k.shouldBe)
                expected = k.shouldBe (got);

            if (! c.check (label + ": the engine plays it", engineUsedEngine, whyNot))
                continue;

            if (k.session)
                c.check (label + ": the engine plays its Session clips", rig.slotBlocks > 0, juce::String ((int) rig.slotBlocks) + " blocks");

            if (rig.engineTakes + rig.engineMidiTakes > 0)
                c.check (label + ": the engine placed the takes", rig.engineLaidOut > 0, juce::String (rig.engineLaidOut));

            if (rig.engineTakes > 0)
                c.check (label + ": the engine put its audio takes in the song itself", rig.enginePutIn > 0, juce::String (rig.enginePutIn));

            c.check (label + ": the app heard of the same recordings finishing, with the same clips, as from Tracktion ("
                       + juce::String (expectedHeard) + ", " + juce::String (expectedHeardClips) + " clips)",
                     rig.heardFinished == expectedHeard && rig.heardClips == expectedHeardClips,
                     juce::String (rig.heardFinished) + ", " + juce::String (rig.heardClips) + " clips");

            c.check (label + ": the engine keeps time", timedBlocks >= rig.blocksPlayed, juce::String (timedBlocks));
            c.check (label + ": and the song's beats, as its clock has them", rig.clockedBlocks >= rig.blocksPlayed && rig.engineSyncPoint.has_value()
                       && rig.engineSyncPoint->monotonicBeat > 0.0,
                     juce::String (rig.clockedBlocks) + " blocks, at beat " + juce::String (rig.engineSyncPoint ? rig.engineSyncPoint->monotonicBeat : -1.0));
            // Played whole by the engine, in place of Tracktion's graph; only an input Tracktion
            // still plays (the pretend interface's own MIDI input) keeps the graph
            if (rig.whyNotWhole.isEmpty())
                c.check (label + ": the engine plays every block whole, in place of Tracktion's graph",
                         rig.hostedBlocks >= rig.blocksPlayed, juce::String (rig.hostedBlocks) + " of " + juce::String (rig.blocksPlayed));
            else
                c.check (label + ": Tracktion's graph plays the blocks only for an input it plays",
                         rig.whyNotWhole == "an input Tracktion plays" && rig.hostedBlocks == 0, rig.whyNotWhole);
            c.check (label + ": counted as Tracktion counts them", rig.clockDifferences == 0,
                     juce::String (rig.clockDifferences) + " of " + juce::String (rig.clockedBlocks) + " blocks apart");
            c.check (label + ": with workers helping, all run as real-time audio work",
                     workers.first > 0 && workers.second == workers.first,
                     juce::String (workers.second) + " of " + juce::String (workers.first));

            if (k.click)
                c.check (label + ": the engine plays the click", clickBlocks > 0, juce::String (clickBlocks));

            int firstDifference = -1;
            float largest = 0.0f, peak = 0.0f;

            for (size_t ch = 0; ch < 2; ++ch)
                for (size_t i = 0; i < std::min (expected[ch].size(), got[ch].size()); ++i)
                {
                    const auto a = expected[ch][i], b = got[ch][i];
                    peak = std::max (peak, std::abs (a));

                    if (! sameSample (a, b))
                    {
                        if (firstDifference < 0 || (int) i < firstDifference)
                            firstDifference = (int) i;

                        largest = std::max (largest, std::abs (a - b));
                    }
                }

            // Where they part, what each played around it (Tracktion's, then the engine's)
            juce::String around;

            if (firstDifference >= 0)
                for (auto i = (size_t) firstDifference; i < std::min ((size_t) firstDifference + 4, std::min (expected[0].size(), got[0].size())); ++i)
                    around << " " << expected[0][i] << "/" << got[0][i];

            if (k.stretches)
                checkSameSound (c, label, expected, got, 48000.0);
            else
                c.check (label + (k.shouldBe ? ": what it should play, to the bit, where Tracktion goes wrong (peak " : ": the same to the bit as Tracktion's (peak ")
                           + juce::String (peak, 3) + ")",
                     firstDifference < 0 && peak > 0.001f,
                     firstDifference < 0 ? juce::String() : "first differs at " + juce::String (firstDifference) + ", by up to " + juce::String (largest, 9)
                                                              + "; from there:" + around);

            // An audio input recorded: the engine wrote the takes, the same files to the sample
            // as Tracktion's, and they became the same clips
            if (k.extras.start && rig.recordings.size() + expectedRecordings.size() > 0)
            {
                c.check (label + ": the engine recorded the takes", rig.engineTakes > 0, juce::String (rig.engineTakes));
                c.check (label + ": its takes read what came in from the engine's own reading of the inputs",
                         engine::Recording::getNumTakeBlocksFed() > takeBlocksBefore,
                         juce::String (engine::Recording::getNumTakeBlocksFed() - takeBlocksBefore) + " blocks");
                // The same, but for Tracktion listing a loop recording's file twice among its takes
                auto withoutRepeats = [] (juce::StringArray clips)
                {
                    for (auto& clip : clips)
                        clip = clip.upToFirstOccurrenceOf (" (", false, false);

                    return clips;
                };

                c.check (label + ": the same clips as Tracktion's (" + expectedClips.joinIntoString ("; ") + ")",
                         ! expectedClips.isEmpty() && withoutRepeats (rig.recordedClips) == withoutRepeats (expectedClips),
                         rig.recordedClips.joinIntoString ("; "));

                if (k.loops)
                    c.check (label + ": each take listed once", ! rig.recordedClips.joinIntoString (";").contains ("listed again"),
                             rig.recordedClips.joinIntoString ("; "));

                juce::String differences;
                double longest = 0.0;
                float loudest = 0.0f;

                if (rig.recordings.size() != expectedRecordings.size())
                    differences << (int) rig.recordings.size() << " files, not " << (int) expectedRecordings.size();

                for (size_t f = 0; f < std::min (rig.recordings.size(), expectedRecordings.size()); ++f)
                {
                    const auto& [name, samples] = rig.recordings[f];
                    const auto& [expectedName, expectedSamples] = expectedRecordings[f];

                    if (name != expectedName || samples.size() != expectedSamples.size())
                    {
                        differences << " " << name << " (" << (int) samples.size() << " channels) against " << expectedName;
                        continue;
                    }

                    for (size_t ch = 0; ch < samples.size(); ++ch)
                    {
                        longest = std::max (longest, (double) samples[ch].size() / rig.rate);

                        for (auto v : samples[ch])
                            loudest = std::max (loudest, std::abs (v));

                        // Each the same, or a 16- or 24-bit step above, where Tracktion's rounded down
                        auto withinAStep = [] (float ours, float theirs)
                        {
                            const auto d = (double) ours - (double) theirs;
                            return d == 0.0 || std::abs (d - 1.0 / 8388608.0) < 1.0e-9 || std::abs (d - 1.0 / 32768.0) < 1.0e-9;
                        };

                        if (samples[ch].size() != expectedSamples[ch].size()
                             || ! std::equal (samples[ch].begin(), samples[ch].end(), expectedSamples[ch].begin(), withinAStep))
                        {
                            size_t at = 0;

                            while (at < std::min (samples[ch].size(), expectedSamples[ch].size()) && withinAStep (samples[ch][at], expectedSamples[ch][at]))
                                ++at;

                            differences << " " << name << " channel " << (int) ch << ": " << (int) samples[ch].size() << " samples, not "
                                        << (int) expectedSamples[ch].size() << ", first differs at " << (int) at;
                        }
                    }
                }

                c.check (label + ": the same " + juce::String ((int) expectedRecordings.size()) + " files as Tracktion's, to the sample but for rounding to the nearest step (longest "
                           + juce::String (longest, 2) + " s, peak " + juce::String (loudest, 3) + ")",
                         differences.isEmpty() && loudest > 0.1f, differences);

                // Written by the engine's own files: the same, byte for byte, but for who wrote
                // them and when, in the broadcast extension
                juce::String byteDifferences;

                for (size_t f = 0; f < std::min (rig.recordingBytes.size(), expectedBytes.size()); ++f)
                    if (auto why = differentBytes (rig.recordingBytes[f], expectedBytes[f]); why.isNotEmpty())
                        byteDifferences << " " << rig.recordings[f].first << ": " << why;

                c.check (label + ": the same files as Tracktion's, byte for byte, but for who wrote them and when, its sampler chunk, and samples rounded to the nearest step",
                         rig.recordingBytes.size() == expectedBytes.size() && byteDifferences.isEmpty(), byteDifferences);
            }

            // MIDI recorded: the engine kept what was played, and the same notes landed in the
            // same clips (MIDI that comes in is stamped by the computer's clock, so to within a
            // thousandth of a beat)
            juce::String whereApart;

            auto compareNotes = [&whereApart] (const std::vector<LiveRig::Note>& a, const std::vector<LiveRig::Note>& b, bool timed, double& worst)
            {
                worst = 0.0;
                whereApart = {};

                if (a.size() != b.size())
                    return false;

                auto show = [] (const LiveRig::Note& n)
                {
                    return n.clip + " " + juce::String (n.pitch) + " at " + juce::String (n.start, 4) + " for " + juce::String (n.length, 4);
                };

                for (size_t i = 0; i < a.size(); ++i)
                {
                    const auto apart = timed ? std::max (std::abs (a[i].start - b[i].start), std::abs (a[i].length - b[i].length)) : 0.0;

                    if (whereApart.isEmpty() && (a[i].clip != b[i].clip || a[i].pitch != b[i].pitch || a[i].velocity != b[i].velocity || apart >= 0.001))
                        whereApart = "; note " + juce::String ((int) i) + ": " + show (a[i]) + " against " + show (b[i]);

                    if (a[i].clip != b[i].clip || a[i].pitch != b[i].pitch || a[i].velocity != b[i].velocity)
                        return false;

                    worst = std::max (worst, apart);
                }

                return worst < 0.001;
            };

            if (k.extras.start && ! expectedNotes.empty())
            {
                double worst = 0.0;
                c.check (label + ": the engine kept the MIDI takes", rig.engineMidiTakes > 0, juce::String (rig.engineMidiTakes));
                // Both lists written out beside the songs, to see where they part
                auto writeNotes = [] (const std::vector<LiveRig::Note>& notes, const juce::File& to)
                {
                    juce::String text;

                    for (auto& n : notes)
                        text << n.clip << " " << n.pitch << " " << n.velocity << " at " << juce::String (n.start, 6)
                             << " for " << juce::String (n.length, 6) << "\n";

                    to.replaceWithText (text);
                };

                writeNotes (expectedNotes, folder.getChildFile (stem).getChildFile ("tracktion-notes.txt"));
                writeNotes (k.mergesIn ? rig.songNotes : rig.recordedNotes, folder.getChildFile (stem).getChildFile ("engine-notes.txt"));

                c.check (label + ": the same " + juce::String ((int) expectedNotes.size()) + " notes recorded as Tracktion's"
                           + (k.byTheClock ? juce::String (", played by the clock") : juce::String()),
                         compareNotes (expectedNotes, k.mergesIn ? rig.songNotes : rig.recordedNotes, ! k.byTheClock, worst),
                         juce::String ((int) (k.mergesIn ? rig.songNotes : rig.recordedNotes).size()) + " notes, apart by up to "
                           + juce::String (worst, 6) + " beats" + whereApart);
            }

            // MIDI captured after it was played: the engine kept what each input played lately,
            // and the same notes came back (where it lands goes by the computer's clock, which
            // this test runs faster than)
            if (k.extras.capture)
            {
                // Where the clip starts goes by the clock too, so a note at its very start may fall
                // either side of it: the same notes, give or take that one
                auto shorter = expectedCaptured, longer = rig.capturedNotes;

                if (shorter.size() > longer.size())
                    std::swap (shorter, longer);

                double worst = 0.0;
                const bool oneAtMost = longer.size() - shorter.size() <= 1;
                const std::vector<LiveRig::Note> end (longer.end() - (std::ptrdiff_t) shorter.size(), longer.end());

                c.check (label + ": the engine kept what was played", rig.engineMidiKept > 0, juce::String ((int) rig.engineMidiKept));
                c.check (label + ": the same " + juce::String ((int) expectedCaptured.size()) + " notes captured as Tracktion's, give or take one at the start",
                         shorter.size() > 10 && oneAtMost && compareNotes (end, shorter, false, worst),
                         juce::String ((int) rig.capturedNotes.size()) + " notes");
            }

            // And what's played in is heard: without it, it comes out differently
            if (k.extras.feed || k.extras.start)
            {
                auto plain = k.extras;
                plain.feed = {};
                plain.start = {};
                bool used = false;
                juce::String why;
                auto without = rig.play (k.make, folder.getChildFile (stem + "-plain.tracktionedit"), folder.getChildFile ("audio"),
                                         1.0, 5.0, true, used, why, plain);

                float apart = 0.0f;

                for (size_t ch = 0; ch < 2; ++ch)
                    for (size_t i = 0; i < std::min (without[ch].size(), got[ch].size()); ++i)
                        apart = std::max (apart, std::abs (without[ch][i] - got[ch][i]));

                c.check (label + ": " + (k.session ? "launching" : k.loops ? "looping" : k.extras.start ? "recording" : "what comes in") + " changes what's heard",
                         apart > 0.01f, juce::String (apart, 3));
            }

            // Recording over its clips with nothing played in, only the count-in is heard
            if (k.recordsOver)
            {
                auto quiet = k.extras;
                quiet.feed = {};
                float latest[2] = {};

                for (int side = 0; side < 2; ++side)
                {
                    bool used = false;
                    juce::String why;
                    auto out = rig.play (k.make, folder.getChildFile (stem + "-quiet.tracktionedit"), folder.getChildFile ("audio"),
                                         1.0, 5.0, side == 1, used, why, quiet);

                    // The last two seconds, well past the count-in
                    for (size_t ch = 0; ch < 2; ++ch)
                        for (size_t i = out[ch].size() - (size_t) (2.0 * rig.rate); i < out[ch].size(); ++i)
                            latest[side] = std::max (latest[side], std::abs (out[ch][i]));
                }

                c.check (label + ": its clips are silent while it records over them, on both",
                         latest[0] == 0.0f && latest[1] == 0.0f, juce::String (latest[0]) + ", " + juce::String (latest[1]));
            }
        }
    }

    void liveChanges (Checks& c, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("live");
        folder.createDirectory();

        const bool wasOwn = engine::isOwn();
        engine::setOwn (true);
        {
        LiveRig rig (48000.0, 512);
        auto edit = te::createEmptyEdit (rig.engine, folder.getChildFile ("changes.tracktionedit"));
        edit->ensureNumberOfAudioTracks (1);
        auto track = te::getAudioTracks (*edit)[0];

        // A chord on every beat, held almost to the next, so there's always sound unless it's
        // muted (a muted instrument lets go of its notes, and starts again with the next ones)
        if (auto clip = track->insertMIDIClip ("chords", { 0_tp, te::TimePosition::fromSeconds (20.0) }, nullptr))
            for (int beat = 0; beat < 40; ++beat)
                for (int n : { 48, 55, 60 })
                    clip->getSequence().addNote (n, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.9), 100, 0, nullptr);

        track->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);

        Playback playback (*edit);
        playback.connect();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        playback.setPosition (0_tp);
        playback.play();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

        juce::AudioBuffer<float> buffer (2, rig.blockSize);
        juce::MidiBuffer midi;

        // The loudest sample over the last half of a stretch of blocks
        auto pump = [&] (int numBlocks)
        {
            float loudest = 0.0f;

            for (int b = 0; b < numBlocks; ++b)
            {
                buffer.clear();
                rig.hosted.processBlock (buffer, midi);

                if (b >= numBlocks / 2)
                    loudest = std::max (loudest, buffer.getMagnitude (0, rig.blockSize));
            }

            return loudest;
        };

        auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (100); };

        // The track's level meter, as the mixer reads it
        te::LevelMeasurer::Client meter;
        auto* meterPlugin = track->getLevelMeterPlugin();

        if (meterPlugin != nullptr)
            meterPlugin->measurer.addClient (meter);

        // The song's master levels, as Tracktion's context keeps them
        te::LevelMeasurer::Client masterMeter;
        auto* liveContext = edit->getCurrentPlaybackContext();

        if (liveContext != nullptr)
            liveContext->masterLevels.addClient (masterMeter);

        const auto blocks0 = engine::LivePlayback::getNumBlocksPlayed();
        const auto hosted0 = engine::LivePlayback::getNumHostedBlocks();
        const auto playing = pump (40);
        c.check ("live changes: the engine plays the whole block", engine::LivePlayback::getNumHostedBlocks() - hosted0 >= 40,
                 engine::LivePlayback::whyNotWhole (*edit));
        const auto masterDb = masterMeter.getAndClearAudioLevel (0).dB;
        c.check ("live changes: and the master levels move with it", liveContext != nullptr && masterDb > -40.0f, juce::String (masterDb, 1) + " dB");

        if (liveContext != nullptr)
            liveContext->masterLevels.removeClient (masterMeter);
        c.check ("live changes: plays on the engine", engine::LivePlayback::getNumBlocksPlayed() - blocks0 >= 40
                                                        && playing > 0.01f, juce::String (playing));

        const auto meterDb = meter.getAndClearAudioLevel (0).dB;
        c.check ("live changes: the track's level meter moves", meterPlugin != nullptr && meterDb > -40.0f, juce::String (meterDb, 1) + " dB");

        if (meterPlugin != nullptr)
            meterPlugin->measurer.removeClient (meter);

        track->setMute (true);
        settle();
        const auto muted = pump (40);
        c.check ("live changes: muting a track silences it as it plays", muted == 0.0f, juce::String (muted));

        track->setMute (false);
        settle();
        const auto unmuted = pump (40);
        c.check ("live changes: unmuting brings it back", unmuted > 0.01f, juce::String (unmuted));

        // Switched over to Tracktion as it plays: the sound carries on, from Tracktion
        engine::setOwn (false);
        edit->restartPlayback();
        settle();
        pump (10);
        const auto blocks1 = engine::LivePlayback::getNumBlocksPlayed();
        const auto onTracktion = pump (40);
        c.check ("live changes: Tracktion takes over as it plays", engine::LivePlayback::getNumBlocksPlayed() == blocks1
                                                                     && onTracktion > 0.01f, juce::String (onTracktion));

        // And back again
        engine::setOwn (true);
        edit->restartPlayback();
        settle();
        pump (10);
        const auto blocks2 = engine::LivePlayback::getNumBlocksPlayed();
        const auto backOnEngine = pump (40);
        c.check ("live changes: and the engine takes it back", engine::LivePlayback::getNumBlocksPlayed() - blocks2 >= 40
                                                                 && backOnEngine > 0.01f, juce::String (backOnEngine));
        playback.stopAndDisconnect();
        }

        engine::setOwn (wasOwn);
    }

    //==============================================================================
    /** Each kind of stretched clip's file, made by Tracktion and by the engine, compared. */
    /** A test recording of hits: bursts of noise that die away, at uneven times, some too
        close together to keep, one just across where a chunk of 32768 samples ends, and
        quiet between. */
    juce::File writeHits (const juce::File& f, double rate, int channels, int bits, double seconds, unsigned seed)
    {
        f.getParentDirectory().createDirectory();
        f.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> out (f.createOutputStream().release());
        std::mt19937 rng (seed);
        std::uniform_real_distribution<float> u (-1.0f, 1.0f);
        juce::AudioBuffer<float> b (channels, (int) (rate * seconds));
        b.clear();

        std::vector<double> at { 0.0, 0.31, 0.37, 0.52, 32760.0 / rate, 0.94, 1.21, 1.26, 1.29, 1.7, 2.05, 2.4 };

        for (double t = 2.7; t < seconds - 0.3; t += 0.13 + 0.2 * (double) (rng() % 100) / 100.0)
            at.push_back (t);

        for (auto t : at)
        {
            const auto loudness = 0.2f + 0.7f * (float) (rng() % 100) / 100.0f;
            const auto start = (int) (t * rate);

            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < (int) (0.25 * rate) && start + i < b.getNumSamples(); ++i)
                    b.addSample (c, start + i, loudness * u (rng) * std::exp (-(float) i / (float) (0.03 * rate)));
        }

        // A little hiss under it all
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.addSample (c, i, 0.002f * u (rng));

        if (out != nullptr)
            if (auto w = wav.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (channels).withBitsPerSample (bits)))
                w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());

        return f;
    }

    /** A clip in beats stretched as it plays lands where the same clip stretched into a file
        does (its stretched file, lined up with its source): slowed down and sped up. */
    void stretchedOnTheBeat (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("stretched-on-the-beat");
        folder.createDirectory();
        const auto hits = writeHits (folder.getChildFile ("hits.wav"), 48000.0, 2, 24, 6.0, 61);
        juce::WavAudioFormat wav;
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();

        for (auto bpm : { 80.0, 150.0 })
        {
            const auto label = "a clip stretched as it plays, the song at " + juce::String (bpm, 0) + " BPM from 120";
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (juce::String (bpm, 0) + ".tracktionedit"));
            edit->filePathResolver = [folder] (const juce::String& path)
            {
                return juce::File::isAbsolutePath (path) ? juce::File (path) : folder.getChildFile (juce::File::createFileWithoutCheckingPath (path).getFileName());
            };
            edit->tempoSequence.getTempo (0)->setBpm (bpm);
            edit->ensureNumberOfAudioTracks (1);
            auto track = te::getAudioTracks (*edit).getFirst();
            const auto seconds = 4.0 * 120.0 / bpm;
            auto clip = track->insertWaveClip ("hits", hits, { { te::TimePosition(), te::TimePosition::fromSeconds (seconds) }, te::TimeDuration() }, false);

            if (! c.check (label + ": made", clip != nullptr))
                continue;

            clip->getLoopInfo().setBpm (120.0, te::AudioFile (engine, hits).getInfo());
            clip->setAutoTempo (true);

            // Its stretched file, as the engine stretches it for the Arrangement
            std::vector<std::vector<float>> expected (2), got (2);
            const auto stretchedFile = folder.getChildFile (juce::String (bpm, 0) + "-stretched.wav");
            stretchedFile.deleteFile();

            const bool stretchedProxy = clip->usesTimeStretchedProxy();
            juce::String renderedFile = "no info";

            if (auto info = clip->createProxyRenderingInfo(); info != nullptr && stretchedProxy)
            {
                const te::AudioFile source (engine, hits);
                std::atomic<float> progress { 0.0f };
                juce::ThreadPoolJob* noJob = nullptr;
                te::AudioFileWriter writer (te::AudioFile (engine, stretchedFile), &wav, 2, 48000.0, 32, {}, 0);

                renderedFile = writer.isOpen() ? (engine::StretchedClips::render (engine, *info, source, writer, noJob, progress) ? "rendered" : "not rendered")
                                               : "not opened";
                renderedFile << " (mode " << (int) info->mode << ", " << (info->audioSegmentList != nullptr ? info->audioSegmentList->getSegments().size() : -1)
                             << " segments, source " << (source.isValid() ? "valid" : "not valid") << ")";
            }

            if (std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (stretchedFile)); r != nullptr)
            {
                juce::AudioBuffer<float> b ((int) r->numChannels, (int) r->lengthInSamples);
                r->read (&b, 0, b.getNumSamples(), 0, true, true);

                for (int ch = 0; ch < 2 && ch < b.getNumChannels(); ++ch)
                    expected[(size_t) ch].assign (b.getReadPointer (ch), b.getReadPointer (ch) + b.getNumSamples());
            }

            // And stretched as it plays, rendered by the engine
            clip->setUsesProxy (false);
            engine::Song song;
            engine::TempoMap tempo;
            juce::String whyNot;
            std::string error;

            if (engine::songFromEdit (*edit, song, tempo, whyNot))
            {
                engine::Render::Options o;
                o.sampleRate = 48000.0;
                o.blockSize = 512;
                o.endSeconds = seconds;
                engine::Render::Session session;

                if (session.prepare (song, tempo, o, error))
                    session.run ([&] (const float* const* ch, int numChannels, int n)
                    {
                        for (int i = 0; i < numChannels && i < 2; ++i)
                            got[(size_t) i].insert (got[(size_t) i].end(), ch[i], ch[i] + n);
                        return true;
                    }, error);
            }

            if (! c.check (label + ": stretched both ways", ! expected[0].empty() && ! got[0].empty(),
                           juce::String ((int) expected[0].size()) + " samples stretched into a file (" + (stretchedProxy ? "" : "not ") + "stretched there, "
                             + renderedFile + ", " + juce::String (stretchedFile.getSize()) + " bytes), "
                             + juce::String ((int) got[0].size()) + " as it plays; " + whyNot + juce::String (error)))
                continue;

            float loudest = 0.0f;

            for (auto v : got[0])
                loudest = std::max (loudest, std::abs (v));

            int lag = 0;
            const auto alike = alikeInLoudness (expected, got, 48000.0, lag);
            c.check (label + ": lands where its stretched file does, on the beat",
                     std::abs (lag) <= 240 && alike > 0.95 && loudest > 0.1f,
                     juce::String (alike, 3) + " alike, " + juce::String (lag / 48.0, 1) + " ms apart, peak " + juce::String (loudest, 3));
        }
    }

    void transientsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("transients");
        folder.createDirectory();

        const juce::Array<juce::File> files {
            writeHits (folder.getChildFile ("hits-stereo48.wav"), 48000.0, 2, 24, 6.0, 51),
            writeHits (folder.getChildFile ("hits-mono44.wav"), 44100.0, 1, 16, 5.0, 52),
            writeHits (folder.getChildFile ("hits-float96.wav"), 96000.0, 2, 32, 4.0, 53),
            writeTone (folder.getChildFile ("tone48.wav"), 48000.0, 2, 24, 3.0, 54)
        };

        const auto editFile = folder.getChildFile ("transients.tracktionedit");
        auto edit = te::createEmptyEdit (engine, editFile);
        // So the clips' files are found where they are
        edit->editFileRetriever = [editFile] { return editFile; };
        edit->filePathResolver = [editFile] (const juce::String& path) { return editFile.getChildFile (path); };
        edit->ensureNumberOfAudioTracks (1);
        auto track = te::getAudioTracks (*edit)[0];

        for (auto& file : files)
        {
            const auto name = file.getFileNameWithoutExtension();
            const te::AudioFile af (engine, file);

            auto clip = track->insertWaveClip (name, file, { { 0_tp, te::TimeDuration::fromSeconds (af.getLength()) }, te::TimeDuration() }, true);

            if (clip == nullptr)
            {
                c.check ("transients: " + name + ": a clip to find them in", false);
                continue;
            }

            // Tracktion's, found in the background
            auto& wtm = clip->getWarpTimeManager();

            for (int i = 0; i < 400 && ! wtm.getTransientTimes().first; ++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

            const auto [ready, theirs] = wtm.getTransientTimes();

            // The engine's, straight, and through its finder
            std::vector<double> ours;

            if (auto reader = engine::FileReader::open (engine, file))
                ours = engine::Transients::find (*reader);

            std::optional<std::vector<double>> found;

            for (int i = 0; i < 400 && ! (found = engine::transientsOf (engine, file)); ++i)
                engine::transientFinder().waitUntilDone();

            bool same = ready && (size_t) theirs.size() == ours.size();
            juce::String apart;

            for (size_t i = 0; same && i < ours.size(); ++i)
                if (theirs[(int) i].inSeconds() != ours[i])
                {
                    same = false;
                    apart = ", first apart: " + juce::String (theirs[(int) i].inSeconds(), 6) + " against " + juce::String (ours[i], 6);
                }

            c.check ("transients: " + name + ": the same " + juce::String ((int) ours.size()) + " hits as Tracktion finds, to the sample",
                     same && (name.startsWith ("tone") || ours.size() > 10),
                     juce::String (ready ? "" : "Tracktion never finished; ") + juce::String (theirs.size()) + " against "
                       + juce::String ((int) ours.size()) + apart);
            c.check ("transients: " + name + ": the same found in the background", found.has_value() && *found == ours);

            // And for the clip, as the app asks: the engine's when it's on
            auto forClip = engine::transientsOf (*clip);
            bool clipSame = forClip.has_value() && (size_t) forClip->size() == ours.size();

            for (size_t i = 0; clipSame && i < ours.size(); ++i)
                clipSame = (*forClip)[(int) i].inSeconds() == ours[i];

            c.check ("transients: " + name + ": the same for its clip", clipSame);
        }
    }

    void waveformsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("waveforms");
        folder.createDirectory();

        const juce::Array<juce::File> files {
            writeHits (folder.getChildFile ("hits-stereo48.wav"), 48000.0, 2, 24, 6.0, 61),
            writeHits (folder.getChildFile ("hits-mono44.wav"), 44100.0, 1, 16, 5.0, 62),       // not a whole number of points long
            writeHits (folder.getChildFile ("hits-float96.wav"), 96000.0, 2, 32, 4.0, 63),
            writeTone (folder.getChildFile ("tone48.wav"), 48000.0, 2, 24, 3.0, 64),
            writeTone (folder.getChildFile ("short.wav"), 48000.0, 1, 16, 0.003, 65)        // less than a point
        };

        juce::Component repainted;

        auto drawn = [] (int w, int h, std::function<void (juce::Graphics&)> draw)
        {
            juce::Image image (juce::Image::ARGB, w, h, true);
            juce::Graphics g (image);
            g.setColour (juce::Colours::black);
            draw (g);
            return image;
        };

        auto sameImage = [] (const juce::Image& a, const juce::Image& b, int& differing)
        {
            differing = 0;
            const juce::Image::BitmapData da (a, juce::Image::BitmapData::readOnly), db (b, juce::Image::BitmapData::readOnly);

            for (int y = 0; y < a.getHeight(); ++y)
                for (int x = 0; x < a.getWidth(); ++x)
                    if (da.getPixelColour (x, y) != db.getPixelColour (x, y))
                        ++differing;

            return differing == 0;
        };

        for (auto& file : files)
        {
            const auto name = file.getFileNameWithoutExtension();
            const te::AudioFile af (engine, file);

            te::SmartThumbnail theirs (engine, af, repainted, nullptr);
            engine::Waveform ours (engine, af, repainted, nullptr);

            for (int i = 0; i < 400 && ! (theirs.isFullyLoaded() && ours.isFullyLoaded()); ++i)
            {
                engine::fileSummaries().waitUntilDone();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (25);
            }

            const auto length = theirs.getTotalLength();
            c.check ("waveforms: " + name + ": made, as long and as many channels as Tracktion's",
                     theirs.isFullyLoaded() && ours.isFullyLoaded() && ours.getTotalLength() == length && ours.getNumChannels() == theirs.getNumChannels()
                       && ours.getApproximatePeak() == theirs.getApproximatePeak(),
                     juce::String (ours.getTotalLength(), 6) + " against " + juce::String (length, 6) + ", peak "
                       + juce::String (ours.getApproximatePeak()) + " against " + juce::String (theirs.getApproximatePeak()));

            // Zoomed out, in, between and past the end; a channel, all of them, one that isn't
            // there; taller and shorter, and drawn into part of the image
            struct Case
            {
                juce::String what;
                int width, height;
                double start, end;
                int channel;            // -1 for all
                float zoom;
                juce::Rectangle<int> clip;
            };

            const std::vector<Case> cases {
                { "the whole of it", 400, 120, 0.0, length, -1, 1.0f, {} },
                { "the whole of it, wide", 3000, 80, 0.0, length, -1, 1.0f, {} },
                { "a second of it", 997, 100, 1.0, 2.0, -1, 1.0f, {} },
                { "zoomed right in", 640, 100, 0.5, 0.52, -1, 1.0f, {} },
                { "between the two", 777, 90, 1.234, 4.321, 0, 0.7f, {} },
                { "louder, so it's cut off", 500, 60, 0.0, length, -1, 2.5f, {} },
                { "its second channel", 500, 60, 0.25, length * 0.8, 1, 1.0f, {} },
                { "a channel that isn't there", 300, 60, 0.0, length, 5, 1.0f, {} },
                { "on past its end", 600, 100, length * 0.5, length + 1.0, -1, 1.0f, {} },
                { "zoomed in at its end", 600, 100, std::max (0.0, length - 0.01), length + 0.005, -1, 1.0f, {} },
                { "drawn into part", 800, 120, 0.0, length, -1, 1.0f, { 113, 7, 301, 80 } }
            };

            int worst = 0;
            juce::String firstApart;

            for (auto& k : cases)
            {
                const te::TimeRange range { te::TimePosition::fromSeconds (k.start), te::TimePosition::fromSeconds (k.end) };
                auto drawWith = [&] (auto& thumb)
                {
                    return drawn (k.width, k.height, [&] (juce::Graphics& g)
                    {
                        if (! k.clip.isEmpty())
                            g.reduceClipRegion (k.clip);

                        const auto area = juce::Rectangle<int> (k.width, k.height).reduced (3, 2);

                        if (k.channel < 0)
                            thumb.drawChannels (g, area, range, k.zoom);
                        else
                            thumb.drawChannel (g, area, range, k.channel, k.zoom);
                    });
                };

                int differing = 0;

                if (! sameImage (drawWith (ours), drawWith (theirs), differing) && firstApart.isEmpty())
                    firstApart = k.what + " (" + juce::String (differing) + " pixels)";

                worst = juce::jmax (worst, differing);
            }

            c.check ("waveforms: " + name + ": drawn the same as Tracktion's, to the pixel, in " + juce::String ((int) cases.size()) + " ways",
                     worst == 0, firstApart);

            // The ranges a view reads levels from
            bool sameRanges = true;
            juce::String rangeApart;

            for (int ch = -1; ch <= theirs.getNumChannels(); ++ch)
                for (double t = -0.05; t < length + 0.1 && sameRanges; t += 0.0371)
                {
                    float lo1 = 0, hi1 = 0, lo2 = 0, hi2 = 0;
                    ours.getApproximateMinMax (t, t + 0.013, ch, lo1, hi1);
                    theirs.getApproximateMinMax (t, t + 0.013, ch, lo2, hi2);

                    if (lo1 != lo2 || hi1 != hi2)
                    {
                        sameRanges = false;
                        rangeApart = "at " + juce::String (t, 3) + " on " + juce::String (ch);
                    }
                }

            c.check ("waveforms: " + name + ": the same levels as Tracktion's between times", sameRanges, rangeApart);

            // Zoomed in from before its start: nothing there (where Tracktion's shows whatever
            // it last drew in those columns)
            const auto before = drawn (200, 60, [&] (juce::Graphics& g)
            {
                ours.drawChannels (g, { 200, 60 }, { te::TimePosition::fromSeconds (-0.002), te::TimePosition::fromSeconds (0.002) }, 1.0f);
            });

            int blank = 0;

            for (int x = 0; x < 100; ++x)
                for (int y = 0; y < 60; ++y)
                    blank += before.getPixelAt (x, y).getAlpha() == 0 ? 1 : 0;

            c.check ("waveforms: " + name + ": nothing before its start", blank == 100 * 60, juce::String (blank) + " blank");
        }

        // A file that changes is shown again
        {
            const auto file = folder.getChildFile ("changes.wav");
            writeTone (file, 48000.0, 1, 24, 1.0, 66);
            engine::Waveform ours (engine, te::AudioFile (engine, file), repainted, nullptr);

            for (int i = 0; i < 200 && ! ours.isFullyLoaded(); ++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

            const auto before = ours.getTotalLength();
            writeTone (file, 48000.0, 1, 24, 2.0, 67);

            for (int i = 0; i < 300 && ! (ours.getTotalLength() != before && ours.isFullyLoaded()); ++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

            c.check ("waveforms: a file that changes is shown as it is now",
                     before == 1.0 && ours.getTotalLength() == 2.0 && ours.isFullyLoaded(),
                     juce::String (before) + " then " + juce::String (ours.getTotalLength()));
        }
    }

    /** A track bounced, and frozen, by Tracktion and by the engine (through Tracktion's own
        renders, as the app asks for them), which should come out the same to the bit. */
    /** Renders planned by the engine (RenderPlanning) beside the same asked of Tracktion
        (te::createRenderJob), on a song with a folder, a submix, a keyed compressor, sends and
        returns, a rack on two tracks, clips here and there and devices with tails: the same
        jobs, field by field, and the same refused. A tail wrapped round to the start counts the
        devices in a folder and on the song's own chain, which Tracktion leaves out, so those
        are checked against what they should be. */
    void renderPlansAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        using engine::RenderPlan::Format;
        auto folder = outDir.getChildFile ("render-plans");
        folder.deleteRecursively();
        folder.createDirectory();

        auto edit = te::createEmptyEdit (engine, folder.getChildFile ("plans.tracktionedit"));
        auto& e = *edit;
        auto band = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr, false);
        auto bass = e.insertNewAudioTrack (te::TrackInsertPoint (band.get(), nullptr), nullptr);
        auto keys = e.insertNewAudioTrack (te::TrackInsertPoint (band.get(), bass.get()), nullptr);
        auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, band.get()), nullptr, true);
        auto pad = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
        auto kick = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, sub.get()), nullptr);
        auto vox = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, kick.get()), nullptr);
        auto verb = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, vox.get()), nullptr);
        auto gtr = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, verb.get()), nullptr);
        auto gtr2 = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, gtr.get()), nullptr);
        auto silent = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, gtr2.get()), nullptr);

        auto plugin = [&] (te::Track& t, const juce::String& type)
        {
            auto p = e.getPluginCache().createNewPlugin (type, {});
            t.pluginList.insertPlugin (p, -1, nullptr);
            return p;
        };

        auto clip = [&] (te::AudioTrack& t, double start, double end)
        {
            return t.insertMIDIClip (te::TimeRange (te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end)), nullptr);
        };

        clip (*bass, 0.0, 8.0);
        clip (*keys, 9.0, 12.0);
        auto padClip = clip (*pad, 2.0, 6.0);
        clip (*kick, 0.0, 14.0);
        clip (*vox, 16.0, 18.0);
        auto gtrClip = clip (*gtr, 1.0, 3.0);
        clip (*gtr2, 4.0, 5.0);
        clip (*silent, 0.0, 2.0);

        for (auto* t : { bass.get(), keys.get(), pad.get(), kick.get(), vox.get(), gtr.get(), gtr2.get() })
            plugin (*t, "elsewherePoly");

        if (auto comp = plugin (*bass, "elsewhereCompressor"))
        {
            comp->setSidechainSourceID (kick->itemID);
            comp->guessSidechainRouting();
        }

        if (auto s = dynamic_cast<te::AuxSendPlugin*> (plugin (*vox, te::AuxSendPlugin::xmlTypeName).get()))
            s->busNumber = 2;

        if (auto r = dynamic_cast<te::AuxReturnPlugin*> (plugin (*verb, te::AuxReturnPlugin::xmlTypeName).get()))
            r->busNumber = 2;

        plugin (*verb, "elsewhereReverb");
        plugin (*keys, "elsewhereEcho");
        plugin (*band, "elsewhereReverb");
        plugin (*sub, "elsewhereCompressor");

        {
            te::Plugin::Array wrapped;
            wrapped.add (e.getPluginCache().createNewPlugin ("elsewhereFilter", {}));
            auto rack = te::RackType::createTypeToWrapPlugins (wrapped, e);

            for (auto* t : { gtr.get(), gtr2.get() })
                t->pluginList.insertPlugin (e.getPluginCache().getOrCreatePluginFor (te::RackInstance::create (*rack)), -1, nullptr);
        }

        e.getMasterPluginList().insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereReverb", {}), -1, nullptr);
        silent->getOutput().setOutputToTrack (nullptr);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

        auto id = [] (auto& t) { return engine::RenderPlanning::idOf (t->itemID); };

        auto toTracktion = [&] (const engine::RenderPlan::Spec& s)
        {
            te::RenderSpecification t;

            for (auto i : s.tracks)         t.tracks.add (engine::RenderPlanning::itemIdOf (i));
            for (auto i : s.mutedTracks)    t.mutedTracks.add (engine::RenderPlanning::itemIdOf (i));
            for (auto i : s.clips)          t.clips.add (engine::RenderPlanning::itemIdOf (i));

            t.includeSourceTracks = s.includeSourceTracks;

            if (s.time.has_value())
                t.time = te::TimeRange (te::TimePosition::fromSeconds (s.time->first), te::TimePosition::fromSeconds (s.time->second));

            t.wrapRemainder = s.wrapRemainder;
            t.includeTails = s.includeTails;
            t.destination = juce::File (s.destination);
            t.format = (te::RenderFormat) (int) s.format;
            t.sampleRate = s.sampleRate;
            t.bitDepth = s.bitDepth;
            t.quality = s.quality;
            t.channelLayout = s.channelLayout;
            t.normalise = s.normalise;
            t.normaliseByRMS = s.normaliseByRMS;
            t.normaliseByLUFS = s.normaliseByLUFS;
            t.normaliseToLevelDb = s.normaliseToLevelDb;
            t.limitTruePeak = s.limitTruePeak;
            t.truePeakCeilingDb = s.truePeakCeilingDb;
            t.trimSilence = s.trimSilence;
            t.dither = s.dither;
            t.realTime = s.realTime;
            t.usePlugins = s.usePlugins;
            t.useMasterPlugins = s.useMasterPlugins;

            for (auto& [k, v] : s.metadata)
                t.metadata.set (k, v);

            return t;
        };

        auto differences = [] (const te::PlannedRenderJob& a, const te::PlannedRenderJob& b, bool allowance)
        {
            juce::StringArray d;
            auto& x = a.params;
            auto& y = b.params;
            auto same = [&] (const char* what, bool ok) { if (! ok) d.add (what); };

            same ("name", a.name == b.name);
            same ("tracks to mute", a.tracksToMute == b.tracksToMute);
            same ("format", x.audioFormat == y.audioFormat);
            same ("midi", x.createMidiFile == y.createMidiFile);
            same ("rate", x.sampleRateForAudio == y.sampleRateForAudio);
            same ("time", x.time == y.time);
            same ("real time", x.realTimeRender == y.realTimeRender);
            same ("devices", x.usePlugins == y.usePlugins && x.useMasterPlugins == y.useMasterPlugins);
            same ("mono", x.canRenderInMono == y.canRenderInMono && x.mustRenderInMono == y.mustRenderInMono);
            same ("file", x.destFile == y.destFile);
            same ("depth and quality", x.bitDepth == y.bitDepth && x.quality == y.quality);
            same ("normalising", x.shouldNormalise == y.shouldNormalise && x.shouldNormaliseByRMS == y.shouldNormaliseByRMS
                                 && x.shouldNormaliseByLUFS == y.shouldNormaliseByLUFS && x.normaliseToLevelDb == y.normaliseToLevelDb
                                 && x.limitTruePeak == y.limitTruePeak && x.truePeakCeilingDb == y.truePeakCeilingDb);
            same ("trim", x.trimSilenceAtEnds == y.trimSilenceAtEnds);
            same ("dither", x.ditheringEnabled == y.ditheringEnabled);
            same ("metadata", x.metadata == y.metadata);
            same ("channels", x.channelConfig == y.channelConfig);
            same ("wrap", x.wrapRemainder == y.wrapRemainder);
            same ("tracks", x.tracksToDo == y.tracksToDo);
            same ("clips", x.allowedClips == y.allowedClips);
            same ("kept playing", x.tracksToProcessWhileMuted == y.tracksToProcessWhileMuted);

            if (allowance)
                same ("tail", std::abs (x.endAllowance.inSeconds() - y.endAllowance.inSeconds()) < 1.0e-9);

            return d.joinIntoString (", ");
        };

        struct Case { juce::String name; engine::RenderPlan::Spec spec; };
        std::vector<Case> cases;

        auto base = [&] (const juce::String& file)
        {
            engine::RenderPlan::Spec s;
            s.destination = folder.getChildFile (file).getFullPathName().toStdString();
            s.sampleRate = 48000.0;
            s.bitDepth = 24;
            s.channelLayout = "stereo";
            return s;
        };

        auto add = [&] (const juce::String& name, std::function<void (engine::RenderPlan::Spec&)> change)
        {
            auto s = base (name + ".wav");
            change (s);
            cases.push_back ({ name, s });
        };

        add ("the whole song", [] (auto&) {});
        add ("the whole song, its own chain, a loudness, dithered, tagged", [] (auto& s)
        {
            s.useMasterPlugins = true; s.normaliseByLUFS = true; s.normaliseToLevelDb = -14.0f; s.dither = true;
            s.metadata = { { "id3title", "Plans" }, { "id3artist", "Elsewhere" }, { "id3album", "Tests" }, { "bext", "x" } };
        });
        add ("a time, trimmed, at a peak", [] (auto& s) { s.time = std::pair { 1.0, 7.5 }; s.trimSilence = true; s.normalise = true; s.normaliseToLevelDb = -1.0f; });
        add ("a time that ends inside a clip", [] (auto& s) { s.time = std::pair { 0.0, 5.0 }; });
        add ("no tails", [] (auto& s) { s.includeTails = false; });
        add ("a muted track, the whole song", [&] (auto& s) { s.mutedTracks = { id (silent) }; });
        add ("mono", [] (auto& s) { s.channelLayout = "mono"; });
        add ("as wide as the outputs", [] (auto& s) { s.channelLayout = ""; });
        add ("5.1", [] (auto& s) { s.channelLayout = "5.1"; });
        add ("7.1 in real time, without devices", [] (auto& s) { s.channelLayout = "7.1"; s.realTime = true; s.usePlugins = false; });
        add ("some clips", [&] (auto& s) { s.clips = { engine::RenderPlanning::idOf (padClip->itemID), engine::RenderPlanning::idOf (gtrClip->itemID) }; });
        add ("MIDI", [] (auto& s) { s.format = Format::midi; s.destination = s.destination.substr (0, s.destination.size() - 4) + ".mid"; s.trimSilence = true; s.channelLayout = "5.1"; });
        add ("FLAC", [] (auto& s) { s.format = Format::flac; s.bitDepth = 16; });
        add ("AIFF", [] (auto& s) { s.format = Format::aiff; });
        add ("Ogg", [] (auto& s) { s.format = Format::ogg; s.quality = 6; s.metadata = { { "id3title", "Plans" } }; });
        add ("a wrapped tail, one track", [&] (auto& s) { s.tracks = { id (keys) }; s.wrapRemainder = true; s.useMasterPlugins = false; s.trimSilence = true; });

        for (auto& [name, track] : std::initializer_list<std::pair<const char*, te::Track*>> {
                 { "bass", bass.get() }, { "keys", keys.get() }, { "pad", pad.get() }, { "kick", kick.get() }, { "vox", vox.get() },
                 { "verb", verb.get() }, { "gtr", gtr.get() }, { "band", band.get() }, { "sub", sub.get() } })
        {
            const auto trackId = engine::RenderPlanning::idOf (track->itemID);
            add (juce::String ("a stem: ") + name, [&] (auto& s) { s.tracks = { trackId }; s.includeSourceTracks = true; s.useMasterPlugins = false; s.mutedTracks = { id (silent) }; });
            add (juce::String ("a track alone: ") + name, [&] (auto& s) { s.tracks = { trackId }; });
        }

        add ("two tracks", [&] (auto& s) { s.tracks = { id (vox), id (bass) }; s.includeSourceTracks = true; });

        // What's refused
        std::vector<Case> refused;
        auto refuse = [&] (const juce::String& name, std::function<void (engine::RenderPlan::Spec&)> change)
        {
            auto s = base (name + ".wav");
            change (s);
            refused.push_back ({ name, s });
        };

        refuse ("nowhere to write", [] (auto& s) { s.destination.clear(); });
        refuse ("a folder to write to", [&] (auto& s) { s.destination = folder.getFullPathName().toStdString(); });
        refuse ("a rate out of range", [] (auto& s) { s.sampleRate = 1000.0; });
        refuse ("a depth FLAC can't write", [] (auto& s) { s.format = Format::flac; s.bitDepth = 32; });
        refuse ("a rate Ogg can't write", [] (auto& s) { s.format = Format::ogg; s.sampleRate = 384000.0; });
        refuse ("a layout there's no such thing as", [] (auto& s) { s.channelLayout = "quad"; });
        refuse ("a track that isn't there", [] (auto& s) { s.tracks = { 1 }; });
        refuse ("a muted track that isn't there", [] (auto& s) { s.mutedTracks = { 1 }; });
        refuse ("a clip that isn't there", [] (auto& s) { s.clips = { 1 }; });
        refuse ("no time", [] (auto& s) { s.time = std::pair { 2.0, 2.0 }; });

        if (! engine::RenderPlanning::writerFor (engine, Format::mp3))
            refuse ("MP3 without LAME", [] (auto& s) { s.format = Format::mp3; });
        else
            add ("MP3", [] (auto& s) { s.format = Format::mp3; s.quality = 20; });

        juce::StringArray wrong;

        for (auto& k : cases)
        {
            juce::String error;
            auto own = engine::RenderPlanning::plan (e, k.spec, error);
            auto theirs = te::createRenderJob (e, toTracktion (k.spec));

            if (! own.has_value() || ! theirs.has_value())
                wrong.add (k.name + ": " + (own.has_value() ? juce::String ("Tracktion refused it") : "refused, " + error));
            else if (auto d = differences (*own, *theirs, true); d.isNotEmpty())
                wrong.add (k.name + ": " + d);
        }

        c.check ("render plans: " + juce::String ((int) cases.size()) + " renders planned by the engine as Tracktion plans them", wrong.isEmpty(),
                 wrong.joinIntoString ("; "));

        wrong.clear();

        for (auto& k : refused)
        {
            const auto own = engine::RenderPlanning::check (e, k.spec);
            const auto theirs = te::validateRenderSpecification (e, toTracktion (k.spec));

            if (own.isEmpty() || ! theirs.failed())
                wrong.add (k.name + (own.isEmpty() ? juce::String (": not refused (Tracktion: ") + theirs.getErrorMessage() + ")"
                                                   : juce::String (": Tracktion didn't refuse it")));
        }

        c.check ("render plans: " + juce::String ((int) refused.size()) + " renders refused, as Tracktion refuses them, each saying why", wrong.isEmpty(),
                 wrong.joinIntoString ("; "));

        // A tail wrapped round to the start: the longest tail of what's rendered
        auto wrapped = [&] (std::vector<std::uint64_t> tracks, bool master)
        {
            auto s = base ("wrapped.wav");
            s.tracks = std::move (tracks);
            s.wrapRemainder = true;
            s.useMasterPlugins = master;
            juce::String error;
            auto own = engine::RenderPlanning::plan (e, s, error);
            auto theirs = te::createRenderJob (e, toTracktion (s));
            return std::pair { own.has_value() ? own->params.endAllowance.inSeconds() : -1.0,
                               theirs.has_value() ? theirs->params.endAllowance.inSeconds() : -1.0 };
        };

        auto longestOf = [] (std::vector<te::Track*> tracks)
        {
            double longest = 0.0;

            for (auto* t : tracks)
                for (auto* p : t->pluginList)
                    longest = std::max (longest, std::min (p->getTailLength(), engine::RenderPlan::wrappedTailSeconds));

            return longest;
        };

        const auto masterTail = std::min (e.getMasterPluginList()[0]->getTailLength(), engine::RenderPlan::wrappedTailSeconds);
        const auto bandAlone = longestOf ({ band.get() }), bandAll = longestOf ({ band.get(), bass.get(), keys.get() });
        const auto kickAlone = longestOf ({ silent.get() });
        auto [folderOwn, folderTheirs] = wrapped ({ id (band) }, false);
        auto [masterOwn, masterTheirs] = wrapped ({ id (silent) }, true);

        c.check ("render plans: a tail wrapped round to the start is as long as the longest of the devices it plays through: in a folder, and on the song's own chain",
                 bandAll > bandAlone && masterTail > kickAlone
                 && std::abs (folderOwn - bandAll) < 1.0e-9 && std::abs (folderTheirs - bandAlone) < 1.0e-9
                 && std::abs (masterOwn - masterTail) < 1.0e-9 && std::abs (masterTheirs - kickAlone) < 1.0e-9,
                 juce::String (folderOwn) + " " + juce::String (folderTheirs) + " " + juce::String (masterOwn) + " " + juce::String (masterTheirs)
                 + " (master " + juce::String (masterTail) + ", folder " + juce::String (bandAll) + ", folder alone " + juce::String (bandAlone)
                 + ", a track with none " + juce::String (kickAlone) + ")");

        // The formats' writers, as the engine knows them
        c.check ("render plans: what each format can be written at, from its writer",
                 engine::RenderPlanning::abilitiesOf (engine, Format::flac).bitDepths == std::vector<int> { 16, 24 }
                 && engine::RenderPlanning::abilitiesOf (engine, Format::wav).available && ! engine::RenderPlanning::abilitiesOf (engine, Format::midi).available,
                 juce::String ((int) engine::RenderPlanning::abilitiesOf (engine, Format::flac).bitDepths.size()));
    }

    /** The renders the engine used to hand to Tracktion, played by the engine beside Tracktion:
        wider than stereo, normalised by RMS, a tail wrapped round to the start and in real
        time, the same to the bit; silence trimmed, the same but for the last sample of sound,
        which Tracktion dropped; and mono, the song's two sides averaged, where Tracktion took
        the left alone (and stopped its tail once the left went quiet). */
    void rendersAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        using engine::RenderPlan::Format;
        auto folder = outDir.getChildFile ("renders");
        folder.deleteRecursively();
        folder.createDirectory();

        const auto editFile = folder.getChildFile ("renders.tracktionedit");
        auto edit = te::createEmptyEdit (engine, editFile);
        edit->filePathResolver = [editFile] (const juce::String& p) { return editFile.getChildFile (p); };
        edit->ensureNumberOfAudioTracks (2);
        auto tracks = te::getAudioTracks (*edit);

        for (int i = 0; i < 2; ++i)
        {
            auto* t = tracks[i];
            t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);

            if (auto clip = t->insertMIDIClip (te::TimeRange (te::TimePosition::fromSeconds (0.0), te::TimePosition::fromSeconds (2.0)), nullptr))
                for (int n = 0; n < 3; ++n)
                    clip->getSequence().addNote (48 + i * 7 + n * 4, te::BeatPosition::fromBeats (1.0 + n * 0.5), te::BeatDuration::fromBeats (0.4), 100, 0, nullptr);

            if (auto vp = t->getVolumePlugin())
                vp->setPan (i == 0 ? -1.0f : 0.6f);
        }

        tracks[1]->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereReverb", {}), -1, nullptr);

        // A third track with an audio clip (a tone), through an echo
        te::Clip* toneClip = nullptr;
        {
            auto tone = writeTone (folder.getChildFile ("tone.wav"), 44100.0, 2, 24, 1.0, 5);

            edit->ensureNumberOfAudioTracks (3);
            auto* third = te::getAudioTracks (*edit)[2];
            toneClip = third->insertWaveClip ("tone", tone, { { te::TimePosition::fromSeconds (0.25), te::TimePosition::fromSeconds (1.25) }, te::TimeDuration() }, false).get();
            third->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), -1, nullptr);

        }

        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        auto read = [&] (const juce::File& f)
        {
            juce::AudioBuffer<float> b;

            if (std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f)); reader != nullptr)
            {
                b.setSize ((int) reader->numChannels, (int) reader->lengthInSamples);
                reader->read (&b, 0, b.getNumSamples(), 0, true, true);
            }

            return b;
        };

        auto sameFor = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int length, juce::String& why)
        {
            if (a.getNumChannels() != b.getNumChannels())
            {
                why = juce::String (a.getNumChannels()) + " channels, not " + juce::String (b.getNumChannels());
                return false;
            }

            for (int ch = 0; ch < a.getNumChannels(); ++ch)
                for (int i = 0; i < length; ++i)
                    if (a.getSample (ch, i) != b.getSample (ch, i))
                    {
                        why = "channel " + juce::String (ch) + " differs at " + juce::String (i);
                        return false;
                    }

            return true;
        };

        struct Rendered { juce::AudioBuffer<float> own, theirs; bool byEngine = false; double seconds = 0.0; juce::String whyNot; };

        auto render = [&] (const juce::String& name, std::function<void (engine::RenderPlan::Spec&)> change)
        {
            Rendered result;
            engine::RenderPlan::Spec spec;
            spec.format = Format::wav;
            spec.bitDepth = 32;
            spec.sampleRate = 44100.0;
            spec.channelLayout = "stereo";
            spec.useMasterPlugins = false;
            change (spec);

            const bool wasOwn = engine::isOwn();

            for (const bool own : { true, false })
            {
                auto file = folder.getChildFile (name + (own ? " engine" : " tracktion") + juce::String (std::string (engine::RenderPlan::extensionOf (spec.format))));
                spec.destination = file.getFullPathName().toStdString();
                juce::String error;
                auto job = engine::RenderPlanning::plan (*edit, spec, error);

                if (! job.has_value())
                {
                    result.whyNot = error;
                    continue;
                }

                engine::setOwn (own);
                const auto started = juce::Time::getMillisecondCounterHiRes();
                const auto byEngine = engine::RenderQueue::renderAndWait ({ *job });

                if (own)
                {
                    result.byEngine = byEngine == 1;
                    result.seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
                    result.own = read (file);
                }
                else
                {
                    result.theirs = read (file);
                }
            }

            engine::setOwn (wasOwn);
            return result;
        };

        auto checkSame = [&] (const juce::String& what, std::function<void (engine::RenderPlan::Spec&)> change)
        {
            auto r = render (what, change);
            juce::String why;
            const bool ok = r.byEngine && r.own.getNumSamples() > 0 && r.own.getNumSamples() == r.theirs.getNumSamples()
                            && sameFor (r.own, r.theirs, r.own.getNumSamples(), why);
            c.check ("renders: " + what + ", played by the engine, the same to the bit as Tracktion's", ok,
                     (r.byEngine ? juce::String() : "not by the engine " + r.whyNot + "; ") + why + " ("
                       + juce::String (r.own.getNumSamples()) + " and " + juce::String (r.theirs.getNumSamples()) + " samples, "
                       + juce::String (r.own.getNumChannels()) + " channels)");
            return r;
        };

        checkSame ("5.1", [] (auto& s) { s.channelLayout = "5.1"; });
        checkSame ("7.1", [] (auto& s) { s.channelLayout = "7.1"; });
        checkSame ("as wide as the outputs", [] (auto& s) { s.channelLayout = ""; });
        checkSame ("normalised by RMS", [] (auto& s) { s.normaliseByRMS = true; s.normaliseToLevelDb = -12.0f; });
        checkSame ("a tail wrapped round to the start", [] (auto& s) { s.time = std::pair { 0.0, 1.5 }; s.wrapRemainder = true; });

        // Loudness, measured by Tracktion's meter as a referee
        auto measured = [] (const juce::AudioBuffer<float>& b)
        {
            te::LoudnessMeter m;
            m.prepare (44100.0, b.getNumChannels(), 4096);
            m.process (b.getArrayOfReadPointers(), b.getNumChannels(), b.getNumSamples());
            m.flush();
            return m.getReadings();
        };

        auto gainBetween = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
        {
            // The one gain that takes b to a, and how far from it any sample is
            double ab = 0.0, bb = 0.0;

            for (int ch = 0; ch < std::min (a.getNumChannels(), b.getNumChannels()); ++ch)
                for (int i = 0; i < std::min (a.getNumSamples(), b.getNumSamples()); ++i)
                {
                    ab += (double) a.getSample (ch, i) * b.getSample (ch, i);
                    bb += (double) b.getSample (ch, i) * b.getSample (ch, i);
                }

            const auto g = bb > 0.0 ? ab / bb : 0.0;
            double worst = 0.0;

            for (int ch = 0; ch < std::min (a.getNumChannels(), b.getNumChannels()); ++ch)
                for (int i = 0; i < std::min (a.getNumSamples(), b.getNumSamples()); ++i)
                    worst = std::max (worst, std::abs ((double) a.getSample (ch, i) - g * b.getSample (ch, i)));

            return std::pair { g, worst };
        };

        {
            auto r = render ("a tail wrapped round, normalised by loudness", [] (auto& s) { s.time = std::pair { 0.0, 1.5 }; s.wrapRemainder = true; s.normaliseByLUFS = true; s.normaliseToLevelDb = -16.0f; s.limitTruePeak = false; });
            const auto [g, worst] = gainBetween (r.own, r.theirs);
            const auto own = measured (r.own);
            c.check ("renders: normalised by loudness, played by the engine and measured by its own meter, is Tracktion's file at a gain within 0.05 dB, and -16 LUFS",
                     r.byEngine && r.own.getNumSamples() == r.theirs.getNumSamples() && std::abs (20.0 * std::log10 (g)) < 0.05 && worst < 1.0e-5
                       && std::abs (own.integratedLufs + 16.0f) < 0.1f,
                     juce::String (20.0 * std::log10 (g), 4) + " dB, " + juce::String (worst) + ", " + juce::String (own.integratedLufs, 3) + " LUFS");

            auto limited = render ("normalised by loudness, its true peak held", [] (auto& s) { s.normaliseByLUFS = true; s.normaliseToLevelDb = -6.0f; s.truePeakCeilingDb = -1.0f; });
            const auto l = measured (limited.own);
            c.check ("renders: normalised by loudness with its true peak held under -1 dBTP: held there, quieter than asked",
                     limited.byEngine && l.truePeakDb <= -0.9f && l.truePeakDb > -1.3f && l.integratedLufs < -6.0f,
                     juce::String (l.truePeakDb, 3) + " dBTP, " + juce::String (l.integratedLufs, 3) + " LUFS");
        }

        // Rounding and dither, against the same render in float
        {
            auto asFloat = render ("float", [] (auto& s) { s.includeTails = false; });
            auto plain = render ("16-bit", [] (auto& s) { s.includeTails = false; s.bitDepth = 16; });
            auto dithered = render ("16-bit dithered", [] (auto& s) { s.includeTails = false; s.bitDepth = 16; s.dither = true; });
            auto again = render ("16-bit dithered again", [] (auto& s) { s.includeTails = false; s.bitDepth = 16; s.dither = true; });
            auto twice = render ("16-bit dithered, normalised", [] (auto& s) { s.includeTails = false; s.bitDepth = 16; s.dither = true; s.normalise = true; s.normaliseToLevelDb = -3.0f; });
            auto twiceFloat = render ("float, normalised", [] (auto& s) { s.includeTails = false; s.normalise = true; s.normaliseToLevelDb = -3.0f; });

            // Each sample's error in steps of 16 bits: its mean, and its spread
            auto errorOf = [] (const juce::AudioBuffer<float>& quantised, const juce::AudioBuffer<float>& exact, bool& rounded)
            {
                double sum = 0.0, squares = 0.0;
                int n = 0;
                rounded = quantised.getNumSamples() == exact.getNumSamples() && quantised.getNumSamples() > 0;

                for (int ch = 0; rounded && ch < exact.getNumChannels(); ++ch)
                    for (int i = 0; i < exact.getNumSamples(); ++i)
                    {
                        const auto x = (double) exact.getSample (ch, i) * 32768.0;

                        if (x == 0.0)
                            continue;

                        const auto e = (double) quantised.getSample (ch, i) * 32768.0 - x;
                        rounded = rounded && (std::abs (e) <= 0.5 || std::abs (x) >= 32767.0);
                        sum += e;
                        squares += e * e;
                        ++n;
                    }

                const auto mean = n > 0 ? sum / n : 0.0;
                return std::pair { mean, n > 0 ? squares / n - mean * mean : 0.0 };
            };

            bool ownRounded = false, theirsRounded = false, unused = false;
            const auto [ownMean, ownSpread] = errorOf (plain.own, asFloat.own, ownRounded);
            const auto [theirMean, theirSpread] = errorOf (plain.theirs, asFloat.theirs, theirsRounded);
            c.check ("renders: 16-bit, written by the engine, each sample rounded to the nearest step; Tracktion's were rounded down, half a step low on average",
                     plain.byEngine && ownRounded && std::abs (ownMean) < 0.02 && ! theirsRounded && theirMean < -0.45,
                     juce::String (ownMean, 4) + " " + juce::String (theirMean, 4));

            const auto [dMean, dSpread] = errorOf (dithered.own, asFloat.own, unused);
            const auto [tdMean, tdSpread] = errorOf (dithered.theirs, asFloat.theirs, unused);
            juce::String why;
            c.check ("renders: 16-bit dithered by the engine: no offset, the noise of one triangular dither, and the same file every time",
                     dithered.byEngine && std::abs (dMean) < 0.02 && dSpread > 0.22 && dSpread < 0.28
                       && again.own.getNumSamples() == dithered.own.getNumSamples() && sameFor (again.own, dithered.own, again.own.getNumSamples(), why),
                     juce::String (dMean, 4) + " " + juce::String (dSpread, 4) + " (Tracktion's " + juce::String (tdMean, 4) + " " + juce::String (tdSpread, 4) + ") " + why);

            const auto [nMean, nSpread] = errorOf (twice.own, twiceFloat.own, unused);
            const auto [tnMean, tnSpread] = errorOf (twice.theirs, twiceFloat.theirs, unused);
            c.check ("renders: normalised and dithered, the engine dithers once, when the file's written; Tracktion dithered twice, with more noise",
                     twice.byEngine && std::abs (nMean) < 0.02 && nSpread > 0.22 && nSpread < 0.28 && tnSpread > nSpread * 1.2,
                     juce::String (nSpread, 4) + " against Tracktion's " + juce::String (tnSpread, 4));
        }

        // Other formats: the samples as rounded as the WAV's, or the codec's
        {
            auto asFloat = render ("float, for formats", [] (auto& s) { s.includeTails = false; });

            for (auto [format, bits] : { std::pair { Format::aiff, 24 }, std::pair { Format::flac, 24 }, std::pair { Format::aiff, 16 }, std::pair { Format::flac, 16 } })
            {
                const auto name = juce::String (std::string (engine::RenderPlan::displayNameOf (format))) + " " + juce::String (bits);
                auto r = render (name, [format = format, bits = bits] (auto& s) { s.includeTails = false; s.format = format; s.bitDepth = bits; });
                const auto scale = std::ldexp (1.0, bits - 1);
                bool rounded = r.byEngine && r.own.getNumSamples() == asFloat.own.getNumSamples() && r.own.getNumSamples() > 0;

                for (int ch = 0; rounded && ch < 2; ++ch)
                    for (int i = 0; rounded && i < r.own.getNumSamples(); ++i)
                    {
                        const auto x = (double) asFloat.own.getSample (ch, i) * scale;
                        rounded = std::abs ((double) r.own.getSample (ch, i) * scale - x) <= 0.5 || std::abs (x) >= scale - 1.0;
                    }

                c.check ("renders: " + name + "-bit, written by the engine, each sample rounded to the nearest step", rounded,
                         juce::String (r.own.getNumSamples()) + " " + r.whyNot);
            }

            {
                auto aiffFloat = render ("AIFF float", [] (auto& s) { s.includeTails = false; s.format = Format::aiff; s.bitDepth = 32; });
                c.check ("renders: a 32-bit float AIFF, which Tracktion couldn't write",
                         aiffFloat.byEngine && aiffFloat.own.getNumSamples() == asFloat.own.getNumSamples()
                           && std::abs (aiffFloat.own.getSample (0, 30000) - asFloat.own.getSample (0, 30000)) == 0.0f,
                         juce::String (aiffFloat.own.getNumSamples()) + " " + aiffFloat.whyNot);
            }

            for (auto format : { Format::ogg, Format::mp3 })
            {
                const auto name = juce::String (std::string (engine::RenderPlan::displayNameOf (format)));
                auto r = render (name, [format = format] (auto& s) { s.includeTails = false; s.format = format; s.bitDepth = 16; });
                const auto [g, worst] = gainBetween (r.own, r.theirs);
                c.check ("renders: " + name + ", encoded from the engine's samples, much the same as Tracktion's",
                         r.byEngine && r.own.getNumSamples() > 40000 && std::abs (r.own.getNumSamples() - r.theirs.getNumSamples()) < 4096 && std::abs (g - 1.0) < 0.05,
                         juce::String (r.own.getNumSamples()) + " " + juce::String (r.theirs.getNumSamples()) + " " + juce::String (g) + " " + r.whyNot);
            }
        }

        // A WAV's tags and broadcast chunk, read back
        {
            render ("tagged", [] (auto& s) { s.time = std::pair { 0.5, 1.5 }; s.includeTails = false; s.bitDepth = 24;
                                            s.metadata = { { "id3title", "Night Song" }, { "id3artist", "The Band" }, { "id3comment", "Mixed" } }; });
            const auto file = folder.getChildFile ("tagged engine.wav");
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
            juce::StringPairArray m;
            if (reader != nullptr) m = reader->metadataValues;
            const auto bytes = [&] { juce::MemoryBlock b; file.loadFileAsData (b); return b; }();
            const auto* raw = static_cast<const uint8_t*> (bytes.getData());
            int at = -1;
            for (size_t i = 0; at < 0 && i + 4 < bytes.getSize(); ++i)
                if (std::memcmp (raw + i, "bext", 4) == 0)
                    at = (int) i;
            const auto loudnessHundredths = at > 0 ? (int16_t) (raw[at + 8 + 412] | (raw[at + 8 + 413] << 8)) : 0;
            const auto version = at > 0 ? (raw[at + 8 + 346] | (raw[at + 8 + 347] << 8)) : 0;
            const auto ownLoudness = reader != nullptr ? measured (read (file)).integratedLufs : 0.0f;
            c.check ("renders: a WAV's tags, read back as RIFF INFO; its broadcast chunk made by Elsewhere, with where it starts and its loudness",
                     m["INAM"] == "Night Song" && m["IART"] == "The Band" && m["ICMT"] == "Mixed"
                       && m[juce::WavAudioFormat::bwavTimeReference] == "22050" && m[juce::WavAudioFormat::bwavOriginator] == "Elsewhere"
                       && version == 2 && std::abs (loudnessHundredths / 100.0 - ownLoudness) < 0.15,
                     m.getDescription() + " " + juce::String (loudnessHundredths) + " " + juce::String (ownLoudness));
        }

        {
            auto r = checkSame ("in real time", [] (auto& s) { s.time = std::pair { 0.5, 1.5 }; s.realTime = true; s.includeTails = false; });
            c.check ("renders: in real time, it takes as long as it plays", r.seconds >= 0.95, juce::String (r.seconds) + " s");
        }

        {
            auto r = render ("silence trimmed", [] (auto& s) { s.trimSilence = true; });
            juce::String why;
            c.check ("renders: silence trimmed, played by the engine, the same as Tracktion's but for the last sample of sound, which it dropped",
                     r.byEngine && r.theirs.getNumSamples() > 1000 && r.own.getNumSamples() == r.theirs.getNumSamples() + 1
                       && sameFor (r.own, r.theirs, r.theirs.getNumSamples(), why)
                       && std::abs (r.own.getSample (0, 0)) + std::abs (r.own.getSample (1, 0)) > 0.0f
                       && std::max (std::abs (r.own.getSample (0, r.own.getNumSamples() - 1)), std::abs (r.own.getSample (1, r.own.getNumSamples() - 1)))
                            > 2.0f * juce::Decibels::decibelsToGain (-70.0f),
                     (r.byEngine ? juce::String() : "not by the engine " + r.whyNot + "; ") + why + " (" + juce::String (r.own.getNumSamples()) + " and "
                       + juce::String (r.theirs.getNumSamples()) + ")");
        }

        // Some clips only, and without devices
        const auto firstClip = engine::RenderPlanning::idOf (tracks[0]->getClips()[0]->itemID);
        const auto toneId = engine::RenderPlanning::idOf (toneClip->itemID);
        checkSame ("some clips only", [&] (auto& s) { s.clips = { firstClip, toneId }; });
        checkSame ("without devices", [] (auto& s) { s.usePlugins = false; });
        checkSame ("an audio clip alone, without devices", [&] (auto& s) { s.clips = { toneId }; s.usePlugins = false; });

        {
            auto r = render ("MIDI alone, without devices", [&] (auto& s) { s.clips = { firstClip }; s.usePlugins = false; });
            c.check ("renders: MIDI alone without devices, played by the engine, is silence the length of the time asked for (Tracktion refused it)",
                     r.byEngine && r.own.getNumSamples() > 44100 && r.own.getMagnitude (0, r.own.getNumSamples()) == 0.0f && r.theirs.getNumSamples() == 0,
                     juce::String (r.own.getNumSamples()) + " " + juce::String (r.theirs.getNumSamples()) + " " + r.whyNot);
        }

        // Rendered now, as a bounce asks: the second track (through its reverb), its tail played out
        {
            engine::RenderPlan::Spec spec;
            spec.tracks = { engine::RenderPlanning::idOf (tracks[1]->itemID) };
            spec.bitDepth = 32;
            spec.sampleRate = 44100.0;
            spec.channelLayout = "stereo";
            spec.useMasterPlugins = false;
            juce::AudioBuffer<float> now[2];
            int byEngine[2] {};
            juce::String errors;
            const bool wasOwn = engine::isOwn();

            for (const bool own : { true, false })
            {
                auto file = folder.getChildFile (juce::String ("now ") + (own ? "engine" : "tracktion") + ".wav");
                spec.destination = file.getFullPathName().toStdString();
                engine::setOwn (own);
                const auto before = engine::RenderQueue::getNumFileRendersByEngine();
                juce::String error;
                engine::RenderQueue::renderNow (*edit, spec, "Now", error);
                byEngine[own ? 0 : 1] = engine::RenderQueue::getNumFileRendersByEngine() - before;
                now[own ? 0 : 1] = read (file);
                errors << error;
            }

            engine::setOwn (wasOwn);
            juce::String why;
            const bool same = now[0].getNumSamples() > 44100 && now[0].getNumSamples() == now[1].getNumSamples()
                              && sameFor (now[0], now[1], now[0].getNumSamples(), why);
            c.check ("renders: one rendered now (as a track's bounce is) is played by the engine, the same to the bit as Tracktion's",
                     same && byEngine[0] == 1 && byEngine[1] == 0 && errors.isEmpty(),
                     why + " " + juce::String (now[0].getNumSamples()) + " " + juce::String (now[1].getNumSamples()) + " " + errors);
        }

        // MIDI files: what the clips play
        {
            struct Note { int tick, channel, note; bool on; bool operator== (const Note&) const = default; auto operator<=> (const Note&) const = default; };

            auto notesIn = [] (const juce::File& f, int& numTracks)
            {
                std::vector<Note> notes;
                juce::MidiFile mf;
                numTracks = 0;

                if (juce::FileInputStream in (f); in.openedOk() && mf.readFrom (in))
                {
                    numTracks = mf.getNumTracks();

                    for (int t = 0; t < mf.getNumTracks(); ++t)
                        for (auto* e : *mf.getTrack (t))
                            if (e->message.isNoteOnOrOff())
                                notes.push_back ({ juce::roundToInt (e->message.getTimeStamp()), e->message.getChannel(), e->message.getNoteNumber(), e->message.isNoteOn() });
                }

                std::sort (notes.begin(), notes.end());
                return notes;
            };

            auto midiRender = [&] (const juce::String& name, bool own, bool devices)
            {
                engine::RenderPlan::Spec spec;
                spec.format = Format::midi;
                spec.sampleRate = 44100.0;
                spec.usePlugins = devices;
                spec.useMasterPlugins = false;
                auto file = folder.getChildFile (name + (own ? " engine" : " tracktion") + ".mid");
                file.deleteFile();
                spec.destination = file.getFullPathName().toStdString();
                juce::String error;
                auto job = engine::RenderPlanning::plan (*edit, spec, error);
                const bool wasOwn = engine::isOwn();
                engine::setOwn (own);
                const int byEngine = job.has_value() ? engine::RenderQueue::renderAndWait ({ *job }) : 0;
                engine::setOwn (wasOwn);
                int numTracks = 0;
                auto notes = notesIn (file, numTracks);
                return std::tuple { notes, numTracks, byEngine == 1 };
            };

            auto [own, ownTracks, byEngine] = midiRender ("clips", true, false);
            auto [theirs, theirTracks, unused] = midiRender ("clips", false, false);
            auto [withDevices, withDevicesTracks, alsoByEngine] = midiRender ("with devices", true, true);
            auto [theirsWithDevices, theirTracksWithDevices, unused2] = midiRender ("with devices", false, true);
            juce::ignoreUnused (unused, unused2, theirTracks, withDevicesTracks);

            c.check ("renders: a MIDI file, written by the engine, has the notes Tracktion's has where it has them, a track for each part",
                     byEngine && own.size() == 12 && own == theirs && ownTracks == 3,
                     juce::String ((int) own.size()) + " and " + juce::String ((int) theirs.size()) + " notes, " + juce::String (ownTracks) + " tracks");
            c.check ("renders: a MIDI file with devices on, written by the engine, is the parts' notes all the same, as Tracktion's is here",
                     alsoByEngine && withDevices == own && theirsWithDevices == own,
                     juce::String ((int) withDevices.size()) + " and " + juce::String ((int) theirsWithDevices.size()) + " " + juce::String (theirTracksWithDevices));
        }

        {
            auto stereo = checkSame ("stereo", [] (auto&) {});
            auto r = render ("mono", [] (auto& s) { s.channelLayout = "mono"; });
            bool averaged = r.byEngine && r.own.getNumChannels() == 1 && r.own.getNumSamples() == stereo.own.getNumSamples();
            bool left = r.theirs.getNumChannels() == 1 && r.theirs.getNumSamples() <= stereo.theirs.getNumSamples();
            float rightAlone = 0.0f;

            for (int i = 0; averaged && i < r.own.getNumSamples(); ++i)
                averaged = r.own.getSample (0, i) == 0.5f * stereo.own.getSample (0, i) + 0.5f * stereo.own.getSample (1, i);

            juce::String firstDiff;

            for (int i = 0; i < r.theirs.getNumSamples() && i < stereo.theirs.getNumSamples(); ++i)
            {
                if (left && r.theirs.getSample (0, i) != stereo.theirs.getSample (0, i))
                {
                    left = false;
                    firstDiff = juce::String (i) + ": " + juce::String (r.theirs.getSample (0, i)) + " vs L " + juce::String (stereo.theirs.getSample (0, i))
                                + " R " + juce::String (stereo.theirs.getSample (1, i));
                }

                rightAlone = std::max (rightAlone, std::abs (stereo.theirs.getSample (1, i)));
            }

            c.check ("renders: mono, played by the engine, is the song's two sides averaged, as long as the stereo render; Tracktion's was the left alone, losing what's on the right (and its tail cut when the left went quiet)",
                     averaged && left && rightAlone > 0.01f, juce::String (r.own.getNumChannels()) + " averaged " + juce::String ((int) averaged) + " left " + juce::String ((int) left)
                       + " right " + juce::String (rightAlone) + " lengths " + juce::String (r.own.getNumSamples()) + " " + juce::String (r.theirs.getNumSamples())
                       + " " + juce::String (stereo.theirs.getNumSamples()) + " " + juce::String (r.theirs.getNumChannels()) + " " + firstDiff);
        }
    }

    void bounceAndFreezeAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("bounce");
        folder.createDirectory();
        const auto stereo48 = writeTone (folder.getChildFile ("stereo48.wav"), 48000.0, 2, 24, 4.0, 71);

        auto make = [&] (te::Edit& e)
        {
            e.ensureNumberOfAudioTracks (3);
            auto t = te::getAudioTracks (e);

            for (auto [track, root, type] : { std::tuple { t[0], 48, "elsewherePoly" }, std::tuple { t[1], 60, "elsewhereMono" } })
            {
                auto clip = track->insertMIDIClip ("notes", { 0_tp, te::TimePosition::fromSeconds (3.0) }, nullptr);

                for (int n = 0; n < 12; ++n)
                    clip->getSequence().addNote (root + (n * 5) % 12, te::BeatPosition::fromBeats (n * 0.5), te::BeatDuration::fromBeats (0.4),
                                                 60 + n * 5, 0, nullptr);

                track->pluginList.insertPlugin (e.getPluginCache().createNewPlugin (type, {}), 0, nullptr);
            }

            t[0]->pluginList.insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereEcho", {}), -1, nullptr);

            if (auto vp = t[0]->getVolumePlugin())
                vp->setVolumeDb (-2.0f);

            t[1]->getOutput().setOutputToTrack (t[0]);
            t[2]->insertWaveClip ("tone", stereo48, { { te::TimePosition::fromSeconds (0.5), te::TimePosition::fromSeconds (3.5) }, {} }, false);
            return t;
        };

        auto read = [&engine] (const juce::File& f)
        {
            juce::AudioBuffer<float> b;

            if (std::unique_ptr<juce::AudioFormatReader> r { te::AudioFileUtils::createReaderFor (engine, f) })
            {
                b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
                r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
            }

            return b;
        };

        auto same = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, juce::String& why)
        {
            if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
            {
                why = juce::String (a.getNumChannels()) + "x" + juce::String (a.getNumSamples()) + " against "
                        + juce::String (b.getNumChannels()) + "x" + juce::String (b.getNumSamples());
                return false;
            }

            for (int ch = 0; ch < a.getNumChannels(); ++ch)
                for (int i = 0; i < a.getNumSamples(); ++i)
                    if (a.getSample (ch, i) != b.getSample (ch, i))
                    {
                        why = "first differs at " + juce::String (i) + " on " + juce::String (ch);
                        return false;
                    }

            return a.getMagnitude (0, a.getNumSamples()) > 0.001f;
        };

        const bool wasOwn = engine::isOwn();
        juce::AudioBuffer<float> bounced[2], frozen[2];
        te::Renderer::Statistics measured[2];
        int byEngine[2] = {}, measuredByEngine[2] = {};

        for (int own = 0; own < 2; ++own)
        {
            engine::setOwn (own == 1);
            const auto editFile = folder.getChildFile (own ? "engine.tracktionedit" : "tracktion.tracktionedit");
            auto edit = te::createEmptyEdit (engine, editFile);
            edit->editFileRetriever = [editFile] { return editFile; };
            edit->filePathResolver = [editFile] (const juce::String& path) { return editFile.getChildFile (path); };
            auto t = make (*edit);
            const auto before = engine::RenderQueue::getNumFileRendersByEngine();

            // Bounced as the track's menu bounces it
            juce::BigInteger which;
            which.setBit (te::getAllTracks (*edit).indexOf (t[0]));
            const auto file = folder.getChildFile (own ? "bounce-engine.wav" : "bounce-tracktion.wav");
            file.deleteFile();
            te::Renderer::renderToFile ("Bouncing", file, *edit, { 0_tp, edit->getLength() }, which, true, true, {}, true);
            bounced[own] = read (file);

            // The whole mix's level, as importing a session checks it
            juce::BigInteger all;
            all.setRange (0, te::getAllTracks (*edit).size(), true);
            const auto measuresBefore = engine::RenderQueue::getNumMeasuredByEngine();
            measured[own] = engine::RenderQueue::measure ("Checking the mix's level", *edit, { 0_tp, edit->getLength() }, all, 512, 44100.0);
            measuredByEngine[own] = engine::RenderQueue::getNumMeasuredByEngine() - measuresBefore;

            // Frozen
            t[0]->setFrozen (true, te::Track::individualFreeze);
            frozen[own] = read (te::TemporaryFileManager::getFreezeFileForTrack (*t[0]));
            byEngine[own] = engine::RenderQueue::getNumFileRendersByEngine() - before;
        }

        engine::setOwn (wasOwn);

        juce::String why;
        {
            // 24-bit: the engine rounds each sample to the nearest step, where Tracktion rounded
            // down, so the engine's is the same or a step above
            const auto step = 1.0 / 8388608.0;
            bool within = bounced[1].getNumSamples() == bounced[0].getNumSamples() && bounced[1].getNumChannels() == bounced[0].getNumChannels()
                          && bounced[1].getNumSamples() > 0;
            int above = 0;

            for (int ch = 0; within && ch < bounced[1].getNumChannels(); ++ch)
                for (int i = 0; within && i < bounced[1].getNumSamples(); ++i)
                {
                    const auto d = std::round (((double) bounced[1].getSample (ch, i) - bounced[0].getSample (ch, i)) / step);
                    within = d == 0.0 || d == 1.0;
                    above += d == 1.0 ? 1 : 0;
                }

            c.check ("bounce: a track with what's routed into it, as Tracktion's but rounded to the nearest 24-bit step (Tracktion's rounded down)",
                     within && above > 0, juce::String (above) + " a step above");
        }
        why = {};
        c.check ("freeze: the same to the bit as Tracktion's", same (frozen[1], frozen[0], why), why);
        c.check ("bounce and freeze: rendered by the engine when it's on, by Tracktion when it's off",
                 byEngine[0] == 0 && byEngine[1] == 2, juce::String (byEngine[0]) + " and " + juce::String (byEngine[1]));

        auto describe = [] (const te::Renderer::Statistics& s)
        {
            return juce::String (s.peak, 9) + " peak, " + juce::String (s.average, 9) + " average, "
                     + juce::String (s.audioDuration, 6) + " s";
        };

        c.check ("a mix's level: the same peak, average and length as Tracktion measures",
                 measured[1].peak == measured[0].peak && measured[1].average == measured[0].average
                   && measured[1].audioDuration == measured[0].audioDuration && measured[0].peak > 0.01f,
                 describe (measured[1]) + " against " + describe (measured[0]));
        c.check ("a mix's level: measured by the engine when it's on, by Tracktion when it's off",
                 measuredByEngine[0] == 0 && measuredByEngine[1] == 1,
                 juce::String (measuredByEngine[0]) + " and " + juce::String (measuredByEngine[1]));
    }

    /** An edit's undo and redo kept by the engine, against the UndoManager keeping them: each
        undo back to the song as it was, the same song as Tracktion's undo gives, and what
        Tracktion holds for a clip or track put back found again. */
    void undoAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("undo");
        folder.createDirectory();
        const auto tone = writeTone (folder.getChildFile ("tone.wav"), 44100.0, 2, 24, 3.0, 51);
        const bool wasOwn = engine::isOwn();

        struct Run
        {
            std::vector<std::unique_ptr<engine::Node>> done, undone, redone;
            juce::StringArray names;
            bool clipBack = false, trackBack = false, onEngine = false, removedWhileUndone = false, scenesKept = false;
        };

        Run runs[2];

        auto pump = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (20); };

        for (int own = 0; own < 2; ++own)
        {
            engine::setOwn (own == 1);
            auto& run = runs[own];
            const auto editFile = folder.getChildFile (own ? "engine.tracktionedit" : "tracktion.tracktionedit");
            auto edit = te::createEmptyEdit (engine, editFile);
            edit->editFileRetriever = [editFile] { return editFile; };
            edit->filePathResolver = [editFile] (const juce::String& path) { return editFile.getChildFile (path); };
            pump();

            std::unique_ptr<engine::EditHistory> history;

            if (own == 1)
                history = std::make_unique<engine::EditHistory> (*edit);

            auto& um = edit->getUndoManager();
            um.clearUndoHistory();
            te::EditItemID clipID, trackID;
            juce::ValueTree clipState, trackState;

            std::vector<std::pair<juce::String, std::function<void()>>> steps {
                { "Add tracks", [&] { edit->ensureNumberOfAudioTracks (3); } },
                { "Add a clip", [&]
                    {
                        auto t = te::getAudioTracks (*edit);
                        auto clip = t[0]->insertMIDIClip ("notes", { 0_tp, te::TimePosition::fromSeconds (2.0) }, nullptr);
                        clipID = clip->itemID;
                        clipState = clip->state;
                    } },
                { "Add notes", [&]
                    {
                        if (auto clip = dynamic_cast<te::MidiClip*> (te::findClipForID (*edit, clipID)))
                            for (int n = 0; n < 4; ++n)
                                clip->getSequence().addNote (60 + n, te::BeatPosition::fromBeats (n), te::BeatDuration::fromBeats (0.5), 100, 0, &um);
                    } },
                { "Move the clip", [&]
                    {
                        if (auto clip = te::findClipForID (*edit, clipID))
                            clip->setStart (te::TimePosition::fromSeconds (1.0), false, true);
                    } },
                { "Rename a track", [&] { te::getAudioTracks (*edit)[1]->setName ("Bass"); } },
                { "Add an effect", [&]
                    {
                        auto t = te::getAudioTracks (*edit);
                        t[1]->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);
                    } },
                { "Add audio", [&]
                    {
                        te::getAudioTracks (*edit)[1]->insertWaveClip ("tone", tone, { { te::TimePosition::fromSeconds (0.5), te::TimePosition::fromSeconds (2.5) }, {} }, false);
                    } },
                { "Delete the clip", [&]
                    {
                        if (auto clip = te::findClipForID (*edit, clipID))
                            clip->removeFromParent();
                    } },
                { "Delete a track", [&]
                    {
                        auto t = te::getAudioTracks (*edit)[2];
                        trackID = t->itemID;
                        trackState = t->state;
                        edit->deleteTrack (t);
                    } },
                { "Move a track", [&]
                    {
                        auto t = te::getAudioTracks (*edit);
                        edit->moveTrack (t[0], { nullptr, t[1] });
                    } },
            };

            // (Less what Tracktion stamps on an edit: when and where it was made, when last
            // changed; and the list of scenes it makes, empty, when it's first asked for, which
            // stays, as Tracktion holds on to it: see below)
            auto snapshot = [&]
            {
                auto n = engine::toNode (edit->state);

                for (auto* stamp : { "lastSignificantChange", "creationTime", "projectID" })
                    n->remove (stamp);

                if (auto* scenes = n->firstChild ("SCENES"); scenes != nullptr && scenes->numChildren() == 0 && scenes->properties().empty())
                    n->take ((size_t) n->indexOf (*scenes));

                return n;
            };

            run.done.push_back (snapshot());

            for (auto& [name, fn] : steps)
            {
                um.beginNewTransaction (name);
                fn();
                pump();
                run.done.push_back (snapshot());
            }

            for (size_t i = 0; i < steps.size(); ++i)
            {
                run.names.add (um.getUndoDescription());
                um.undo();
                pump();
                run.undone.push_back (snapshot());

                // Put back: the clip and the track, and what Tracktion holds for them
                if (run.undone.size() == 2)
                    run.trackBack = te::findTrackForID (*edit, trackID) != nullptr && te::findTrackForID (*edit, trackID)->state == trackState;

                if (run.undone.size() == 3)
                    run.clipBack = te::findClipForID (*edit, clipID) != nullptr && te::findClipForID (*edit, clipID)->state == clipState;
            }

            run.removedWhileUndone = ! um.canUndo() && um.canRedo();

            // What Tracktion made as it was asked for (its scenes, as tracks were added) and holds
            // on to is still part of the song
            run.scenesKept = edit->getSceneList().state.getParent() == edit->state;

            for (size_t i = 0; i < steps.size(); ++i)
            {
                um.redo();
                pump();
                run.redone.push_back (snapshot());
            }

            run.onEngine = history != nullptr && history->history().getNumUndoable() == steps.size();
            history.reset();
        }

        engine::setOwn (wasOwn);

        auto& own = runs[1];
        const auto n = own.done.size() - 1;
        juce::String undoWhy, redoWhy, sameWhy;

        for (size_t i = 0; i < n; ++i)
        {
            if (undoWhy.isEmpty() && ! own.undone[i]->sameAs (*own.done[n - 1 - i]))
            {
                undoWhy = "undoing " + own.names[(int) i];
                c.keep ("undo-undone", engine::Xml::write (*own.done[n - 1 - i]), engine::Xml::write (*own.undone[i]));
            }

            if (sameWhy.isEmpty() && ! own.undone[i]->sameAs (*runs[0].undone[i]))
            {
                sameWhy = "undoing " + own.names[(int) i];
                c.keep ("undo-tracktion", engine::Xml::write (*runs[0].undone[i]), engine::Xml::write (*own.undone[i]));
            }

            if (redoWhy.isEmpty() && ! own.redone[i]->sameAs (*own.done[i + 1]))
            {
                redoWhy = "redoing step " + juce::String ((int) i + 1);
                c.keep ("undo-redone", engine::Xml::write (*own.done[i + 1]), engine::Xml::write (*own.redone[i]));
            }
        }

        c.check ("undo: kept by the engine when it's on", own.onEngine);
        c.check ("undo: each back to the song as it was", undoWhy.isEmpty(), undoWhy);
        c.check ("undo: redone to the song as it was", redoWhy.isEmpty(), redoWhy);
        c.check ("undo: the same song as Tracktion's undo gives", sameWhy.isEmpty(), sameWhy);
        c.check ("undo: named as Tracktion names them", own.names == runs[0].names, own.names.joinIntoString (", "));
        c.check ("undo: a track put back is the one taken out", own.trackBack && runs[0].trackBack);
        c.check ("undo: a clip put back is the one taken out", own.clipBack && runs[0].clipBack);
        c.check ("undo: nothing left to undo at the start, all of it to redo", own.removedWhileUndone && runs[0].removedWhileUndone);
        c.check ("undo: what Tracktion made on demand and holds stays in the song", own.scenesKept && runs[0].scenesKept);
    }

    /** Collaboration's names for nodes as they were before the engine worked them out, kept
        here to check the engine's are the same (so copies from before and after understand
        each other). */
    namespace NamesBefore
    {
        juce::var stepFor (const juce::ValueTree& node)
        {
            juce::DynamicObject::Ptr step = new juce::DynamicObject();
            step->setProperty ("t", node.getType().toString());

            if (node.hasProperty ("id"))
                step->setProperty ("id", node["id"]);
            else if (node.hasProperty ("cid"))
                step->setProperty ("cid", node["cid"]);
            else
            {
                auto parent = node.getParent();
                int n = 0;

                for (int i = 0; i < parent.getNumChildren(); ++i)
                {
                    auto c = parent.getChild (i);
                    if (c == node) break;
                    if (c.getType() == node.getType()) ++n;
                }

                step->setProperty ("n", n);
            }

            return juce::var (step.get());
        }

        juce::var pathTo (juce::ValueTree node, const juce::ValueTree& root)
        {
            juce::Array<juce::var> steps;

            for (; node.isValid() && node != root; node = node.getParent())
                steps.insert (0, stepFor (node));

            return steps;
        }

        juce::ValueTree resolve (const juce::ValueTree& root, const juce::var& path)
        {
            auto node = root;

            if (auto* steps = path.getArray())
            {
                for (auto& step : *steps)
                {
                    juce::Identifier type (step["t"].toString());
                    juce::ValueTree found;

                    if (step.hasProperty ("id") || step.hasProperty ("cid"))
                    {
                        const auto prop = step.hasProperty ("id") ? "id" : "cid";

                        for (const auto& c : node)
                            if (c.hasType (type) && c[prop].toString() == step[prop].toString()) { found = c; break; }
                    }
                    else
                    {
                        int n = (int) step["n"];

                        for (const auto& c : node)
                            if (c.hasType (type) && n-- == 0) { found = c; break; }
                    }

                    if (! (node = found).isValid())
                        return {};
                }
            }

            return node;
        }

        juce::String keyFor (const juce::var& path, const juce::String& prop)
        {
            juce::String key;

            if (auto* steps = path.getArray())
            {
                for (auto& step : *steps)
                {
                    key << step["t"].toString();

                    if (step.hasProperty ("id"))        key << "#" << step["id"].toString();
                    else if (step.hasProperty ("cid"))  key << "@" << step["cid"].toString();
                    else                                key << "[" << (int) step["n"] << "]";

                    key << "/";
                }
            }

            return key + prop;
        }
    }

    /** What collaborators call each part of a song, and the ids they make new items with: the
        engine's the same as before. */
    //==============================================================================
    /** MIDI clips of every sort played from the engine's tree of the song, the same as
        Tracktion's clips play them, message for message. */
    void midiClipsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("midi-clips");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("midi.tracktionedit");
        auto edit = te::createEmptyEdit (engine, editFile);
        edit->editFileRetriever = [editFile] { return editFile; };
        edit->ensureNumberOfAudioTracks (4);
        auto tracks = te::getAudioTracks (*edit);

        // A song whose tempo moves: a ramp, then 6/8
        auto& tempo = edit->tempoSequence;
        tempo.getTempo (0)->setBpm (100.0);
        tempo.insertTempo (te::BeatPosition::fromBeats (8.0), 140.0, 1.0f);
        tempo.insertTempo (te::BeatPosition::fromBeats (16.0), 90.0, 0.3f);
        tempo.insertTempo (te::BeatPosition::fromBeats (24.0), 90.0, 1.0f);

        if (auto ts = tempo.insertTimeSig (te::BeatPosition::fromBeats (28.0)))
        {
            ts->numerator = 6;
            ts->denominator = 8;
        }

        juce::Random random (1313);
        std::vector<te::MidiClip*> clips;

        auto addClip = [&] (int track, double startSeconds, double lengthSeconds) -> te::MidiClip*
        {
            auto clip = tracks[track]->insertMIDIClip ("m", { te::TimePosition::fromSeconds (startSeconds),
                                                              te::TimePosition::fromSeconds (startSeconds + lengthSeconds) }, nullptr);

            if (clip != nullptr)
                clips.push_back (clip.get());

            return clip.get();
        };

        auto fill = [&] (te::MidiClip& clip, int numNotes, double beats)
        {
            auto& seq = clip.getSequence();

            for (int i = 0; i < numNotes; ++i)
            {
                // A few pitches only, and beats on a grid, so notes overlap and tie
                const auto beat = random.nextInt (juce::roundToInt (beats * 8.0) + 8) / 8.0 - 0.5;
                const auto length = random.nextInt (10) == 0 ? 0.0 : random.nextInt (24) / 8.0 + 0.01;
                auto* n = seq.addNote (48 + random.nextInt (6), te::BeatPosition::fromBeats (std::max (0.0, beat)),
                                       te::BeatDuration::fromBeats (length), 1 + random.nextInt (127), 0, nullptr);

                if (n != nullptr && random.nextInt (12) == 0)
                    n->setMute (true, nullptr);
            }

            for (int i = 0; i < numNotes / 4; ++i)
            {
                const auto beat = te::BeatPosition::fromBeats (random.nextInt (juce::roundToInt (beats * 4.0)) / 4.0);

                switch (random.nextInt (5))
                {
                    case 0:  seq.addControllerEvent (beat, random.nextInt (3) + 1, random.nextInt (128) << 7, nullptr); break;
                    case 1:  seq.addControllerEvent (beat, te::MidiControllerEvent::programChangeType, random.nextInt (128) << 7, random.nextInt (300), nullptr); break;
                    case 2:  seq.addControllerEvent (beat, te::MidiControllerEvent::pitchWheelType, random.nextInt (16384), nullptr); break;
                    case 3:  seq.addControllerEvent (beat, te::MidiControllerEvent::aftertouchType, random.nextInt (128) << 7, 48 + random.nextInt (6), nullptr); break;
                    default: seq.addControllerEvent (beat, te::MidiControllerEvent::channelPressureType, random.nextInt (128) << 7, nullptr); break;
                }
            }

            const juce::uint8 sysex[] = { 0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7 };
            seq.addSysExEvent (juce::MidiMessage (sysex, (int) sizeof (sysex)), te::BeatPosition::fromBeats (beats / 3.0), nullptr);
        };

        // Plain, offset, on another channel, looped from inside, quantised, across the ramp
        // and in 6/8, and one that sends no bank changes
        if (auto* m = addClip (0, 0.0, 4.0))                { fill (*m, 40, 8.0); }
        if (auto* m = addClip (0, 5.0, 3.0))                { fill (*m, 40, 8.0); m->setOffset (te::TimeDuration::fromSeconds (0.73)); }
        if (auto* m = addClip (1, 0.5, 6.0))                { fill (*m, 60, 12.0); m->getSequence().setMidiChannel (te::MidiChannel (10)); }
        if (auto* m = addClip (1, 7.0, 9.0))                { fill (*m, 30, 6.0); m->setLoopRangeBeats ({ te::BeatPosition::fromBeats (1.5), te::BeatPosition::fromBeats (4.25) }); }
        if (auto* m = addClip (2, 3.0, 8.0))                { fill (*m, 30, 6.0); m->setLoopRangeBeats ({ te::BeatPosition::fromBeats (0.0), te::BeatPosition::fromBeats (3.0) });
                                                              m->setOffset (te::TimeDuration::fromSeconds (1.1)); }
        if (auto* m = addClip (2, 12.0, 5.0))               { fill (*m, 50, 10.0); m->getQuantisation().setType ("1/16 beat"); }
        if (auto* m = addClip (3, 1.0, 6.0))                { fill (*m, 50, 10.0); m->getQuantisation().setType ("1/3 beat");
                                                              m->getQuantisation().setProportion (0.6f); }
        if (auto* m = addClip (3, 14.0, 12.0))              { fill (*m, 80, 24.0); m->getQuantisation().setType ("1/8 beat"); }
        if (auto* m = addClip (0, 20.0, 6.0))               { fill (*m, 40, 10.0); m->state.setProperty (te::IDs::sendBankChange, false, nullptr);
                                                              m->setLoopRangeBeats ({ te::BeatPosition::fromBeats (2.0), te::BeatPosition::fromBeats (5.0) }); }

        // Each value as the song keeps it, as text (as a saved song is opened): the engine reads
        // the text, where Tracktion would otherwise read a number kept in memory to the last
        // bit, which can be a picosecond off once played
        std::function<void (juce::ValueTree)> asText = [&] (juce::ValueTree v)
        {
            for (int i = 0; i < v.getNumProperties(); ++i)
            {
                const auto name = v.getPropertyName (i);

                if (v[name].isDouble())
                    v.setProperty (name, v[name].toString(), nullptr);
            }

            for (auto child : v)
                asText (child);
        };

        asText (edit->state);

        engine::ValueTreeMirror mirror (edit->state);
        const auto tempoMap = engine::TempoMap::fromSong (mirror.tree().root());
        int same = 0, sameButOrder = 0, events = 0, rawSame = 0, rawEvents = 0;
        juce::String firstDifferent, rawDifferent;

        for (size_t index = 0; index < clips.size(); ++index)
        {
            auto* clip = clips[index];
            const auto sequence = clip->getSequenceLooped().exportToPlaybackMidiSequence (*clip, te::MidiList::TimeBase::seconds, false);
            std::vector<engine::song::MidiEvent> theirs, ours;

            for (auto* e : sequence)
                theirs.push_back ({ e->message.getTimeStamp(), { e->message.getRawData(), e->message.getRawData() + e->message.getRawDataSize() } });

            auto* node = mirror.nodeFor (clip->state);
            auto* track = clip->getAudioTrack();
            std::string whyNot;
            const bool played = node != nullptr
                                 && engine::song::MidiClip { { *node } }.playback (tempoMap, [track] (int b) { return track->getIdForBank (b); }, ours, whyNot);

            events += (int) theirs.size();

            // As it plays in beats (from a slot, say): what it plays, and how
            if (node != nullptr)
            {
                const auto rawSequence = clip->getSequence().exportToPlaybackMidiSequence (*clip, te::MidiList::TimeBase::beatsRaw, false);
                std::vector<engine::song::MidiEvent> rawTheirs, rawOurs;

                for (auto* e : rawSequence)
                    rawTheirs.push_back ({ e->message.getTimeStamp(), { e->message.getRawData(), e->message.getRawData() + e->message.getRawDataSize() } });

                std::string notHere;
                const engine::song::MidiClip view { { *node } };
                const bool rawPlayed = view.playbackInBeats ([track] (int b) { return track->getIdForBank (b); }, rawOurs, notHere);
                const auto& q = clip->getQuantisation();
                const auto quantised = view.quantise();
                const auto loop = clip->getLoopRangeBeats();

                rawEvents += (int) rawTheirs.size();

                if (rawPlayed && rawOurs == rawTheirs
                     && quantised.enabled == q.isEnabled() && quantised.fraction == q.roundBeatToNearestNonZero (te::BeatPosition()).inBeats()
                     && quantised.proportion == q.getProportion()
                     && view.offsetInBeats (tempoMap) == clip->getOffsetInBeats().inBeats()
                     && view.loopStartBeats() == loop.getStart().inBeats()
                     && view.loopStartBeats() + view.loopLengthBeats() == loop.getEnd().inBeats())
                    ++rawSame;
                else if (rawDifferent.isEmpty())
                    rawDifferent = "clip " + juce::String ((int) index) + ": " + juce::String ((int) rawOurs.size()) + " messages, Tracktion "
                                     + juce::String ((int) rawTheirs.size()) + ", offset " + juce::String (view.offsetInBeats (tempoMap), 17)
                                     + " vs " + juce::String (clip->getOffsetInBeats().inBeats(), 17);
            }

            if (played && ours == theirs)
            {
                ++same;
                continue;
            }

            // The same messages at the same times, ties in another order
            auto byTime = [] (const engine::song::MidiEvent& a, const engine::song::MidiEvent& b)
            {
                return a.seconds != b.seconds ? a.seconds < b.seconds : a.bytes < b.bytes;
            };

            auto sortedOurs = ours, sortedTheirs = theirs;
            std::sort (sortedOurs.begin(), sortedOurs.end(), byTime);
            std::sort (sortedTheirs.begin(), sortedTheirs.end(), byTime);

            if (played && sortedOurs == sortedTheirs)
            {
                ++sameButOrder;
                continue;
            }

            if (firstDifferent.isEmpty())
            {
                firstDifferent = "clip " + juce::String ((int) index) + ": " + juce::String ((int) ours.size())
                                    + " messages, Tracktion " + juce::String ((int) theirs.size()) + (played ? juce::String() : ", " + juce::String (whyNot));

                for (size_t i = 0; i < std::min (ours.size(), theirs.size()); ++i)
                    if (! (ours[i] == theirs[i]))
                    {
                        auto describe = [] (const engine::song::MidiEvent& e)
                        {
                            juce::String s (e.seconds, 17);
                            for (auto b : e.bytes) s << " " << juce::String::toHexString ((int) b);
                            return s;
                        };

                        firstDifferent << "; first at " << (int) i << ": " << describe (ours[i]) << " vs " << describe (theirs[i]);
                        break;
                    }

                for (size_t i = 0; i < std::min (ours.size(), theirs.size()); ++i)
                    if (ours[i].bytes != theirs[i].bytes || std::abs (ours[i].seconds - theirs[i].seconds) > 1.0e-12)
                    {
                        firstDifferent << "; first by more than a picosecond or in what it is at " << (int) i << ": " << juce::String (ours[i].seconds - theirs[i].seconds);
                        break;
                    }
            }
        }

        c.check ("MIDI clips: played from the engine's tree the same as Tracktion's clips play them, "
                   + juce::String (events) + " messages in " + juce::String ((int) clips.size()) + " clips (looped, offset, quantised, "
                   "across a tempo ramp and in 6/8, with controllers, program changes and system exclusive)",
                 events > 500 && same == (int) clips.size(), juce::String (sameButOrder) + " the same but for ties; " + firstDifferent);

        c.check ("MIDI clips: played in beats (from a slot, say) from the engine's tree the same as Tracktion's clips, "
                   + juce::String (rawEvents) + " messages in " + juce::String ((int) clips.size()) + " clips, with their loops, offsets "
                   "and quantising",
                 rawEvents > 500 && rawSame == (int) clips.size(), rawDifferent);

        // What isn't played from the tree yet says why
        if (auto* m = addClip (0, 30.0, 2.0))
        {
            m->state.getOrCreateChildWithName (te::IDs::GROOVE, nullptr).setProperty (te::IDs::current, "Swing 1/8 50%", nullptr);
            std::vector<engine::song::MidiEvent> ours;
            std::string whyNot;
            auto* node = mirror.nodeFor (m->state);
            c.check ("MIDI clips: one played with a groove is left to Tracktion, saying so",
                     node != nullptr && ! engine::song::MidiClip { { *node } }.playback (tempoMap, {}, ours, whyNot) && whyNot.find ("groove") != std::string::npos);
        }
    }

    //==============================================================================
    /** Audio clips of every sort read from the engine's tree of the song: where each is, the
        part of its file it loops round, its speed, fades and level, the same as Tracktion's
        clips say. */
    void audioClipsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("audio-clips");
        folder.createDirectory();
        const auto tone = writeTone (folder.getChildFile ("tone.wav"), 44100.0, 2, 24, 4.0, 61);
        const auto editFile = folder.getChildFile ("audio.tracktionedit");
        auto edit = te::createEmptyEdit (engine, editFile);
        edit->editFileRetriever = [editFile] { return editFile; };
        edit->filePathResolver = [editFile] (const juce::String& path) { return editFile.getChildFile (path); };
        edit->ensureNumberOfAudioTracks (2);
        auto tracks = te::getAudioTracks (*edit);

        auto& tempo = edit->tempoSequence;
        tempo.getTempo (0)->setBpm (97.0);
        tempo.insertTempo (te::BeatPosition::fromBeats (6.0), 131.0, 0.4f);
        tempo.insertTempo (te::BeatPosition::fromBeats (14.0), 131.0, 1.0f);

        if (auto ts = tempo.insertTimeSig (te::BeatPosition::fromBeats (16.0)))
        {
            ts->numerator = 7;
            ts->denominator = 8;
        }

        std::vector<te::WaveAudioClip*> clips;

        auto addClip = [&] (int track, double start, double end, double offset) -> te::WaveAudioClip*
        {
            auto clip = tracks[track]->insertWaveClip ("tone", tone, { { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) },
                                                                       te::TimeDuration::fromSeconds (offset) }, false);
            if (clip != nullptr)
                clips.push_back (clip.get());

            return clip.get();
        };

        addClip (0, 0.0, 1.7, 0.0);

        if (auto* a = addClip (0, 2.0, 5.3, 0.37))
        {
            a->setFadeIn (te::TimeDuration::fromSeconds (0.4));
            a->setFadeOut (te::TimeDuration::fromSeconds (0.9));
            a->setFadeInType (te::AudioFadeCurve::convex);
            a->setFadeOutType (te::AudioFadeCurve::sCurve);
            a->setGainDB (-4.5f);
            a->setPan (0.3f);
        }

        if (auto* a = addClip (0, 6.0, 7.0, 0.1))
        {
            // Fades longer than the clip share it
            a->setFadeIn (te::TimeDuration::fromSeconds (0.8));
            a->setFadeOut (te::TimeDuration::fromSeconds (0.7));
            a->setFadeOutBehaviour (te::AudioClipBase::speedRamp);
            a->setMuted (true);
        }

        if (auto* a = addClip (1, 0.5, 6.5, 0.2))
            a->setLoopRange ({ te::TimePosition::fromSeconds (0.3), te::TimePosition::fromSeconds (1.45) });

        if (auto* a = addClip (1, 7.1, 11.9, 0.0))
        {
            a->setAutoTempo (true);
            a->setLoopRangeBeats ({ te::BeatPosition::fromBeats (0.5), te::BeatPosition::fromBeats (3.25) });
        }

        if (auto* a = addClip (1, 12.4, 15.0, 0.05))
        {
            a->setSpeedRatio (1.37);
            a->setFadeInType (te::AudioFadeCurve::concave);
            a->setFadeIn (te::TimeDuration::fromSeconds (0.25));
        }

        std::function<void (juce::ValueTree)> asText = [&] (juce::ValueTree v)
        {
            for (int i = 0; i < v.getNumProperties(); ++i)
                if (const auto name = v.getPropertyName (i); v[name].isDouble())
                    v.setProperty (name, v[name].toString(), nullptr);

            for (auto child : v)
                asText (child);
        };

        asText (edit->state);

        engine::ValueTreeMirror mirror (edit->state);
        const auto tempoMap = engine::TempoMap::fromSong (mirror.tree().root());
        int same = 0;
        juce::String firstDifferent;

        for (size_t index = 0; index < clips.size(); ++index)
        {
            auto* a = clips[index];
            auto* node = mirror.nodeFor (a->state);

            if (node == nullptr)
            {
                if (firstDifferent.isEmpty())
                    firstDifferent = "clip " + juce::String ((int) index) + " isn't in the engine's tree";

                continue;
            }

            const engine::song::AudioClip clip { { *node } };
            const auto position = a->getPosition();
            const auto loop = a->getLoopRange();
            const auto ours = clip.loopRange (tempoMap);
            juce::StringArray differ;

            auto compare = [&] (const char* what, double mine, double theirs)
            {
                if (mine != theirs)
                    differ.add (juce::String (what) + " " + juce::String (mine, 17) + " vs " + juce::String (theirs, 17));
            };

            compare ("start", clip.startSeconds(), position.getStart().inSeconds());
            compare ("end", clip.endSeconds(), position.getEnd().inSeconds());
            compare ("offset", clip.offsetSeconds(), position.getOffset().inSeconds());
            compare ("start beat", tempoMap.toBeats (clip.startSeconds()), a->getStartBeat().inBeats());
            compare ("end beat", tempoMap.toBeats (clip.endSeconds()), a->getEndBeat().inBeats());
            compare ("speed", clip.speed(), a->getSpeedRatio());
            compare ("looping", clip.looping() ? 1 : 0, a->isLooping() ? 1 : 0);
            compare ("loop start", ours.start, loop.getStart().inSeconds());
            compare ("loop end", ours.end, loop.getEnd().inSeconds());
            compare ("fade in", clip.fadeInSeconds(), a->getFadeIn().inSeconds());
            compare ("fade out", clip.fadeOutSeconds(), a->getFadeOut().inSeconds());
            compare ("fade in curve", (int) clip.fadeInCurve(), (int) a->getFadeInType());
            compare ("fade out curve", (int) clip.fadeOutCurve(), (int) a->getFadeOutType());
            compare ("fade in slows", clip.fadeInSlows() ? 1 : 0, a->getFadeInBehaviour() == te::AudioClipBase::speedRamp ? 1 : 0);
            compare ("fade out slows", clip.fadeOutSlows() ? 1 : 0, a->getFadeOutBehaviour() == te::AudioClipBase::speedRamp ? 1 : 0);
            compare ("gain", (float) clip.gainDb(), a->getGainDB());
            compare ("pan", (float) clip.pan(), a->getPan());
            compare ("mute", clip.muted() ? 1 : 0, a->isMuted() ? 1 : 0);
            compare ("follows the tempo", clip.autoTempo() ? 1 : 0, a->getAutoTempo() ? 1 : 0);

            if (differ.isEmpty())
                ++same;
            else if (firstDifferent.isEmpty())
                firstDifferent = "clip " + juce::String ((int) index) + ": " + differ.joinIntoString ("; ");
        }

        c.check ("audio clips: where each is, what it loops round, its speed, fades and level read from the engine's tree "
                   "the same as Tracktion's clips say, " + juce::String ((int) clips.size()) + " clips (offset, faded, fades longer "
                   "than the clip, looped in seconds and in beats, sped up, across a tempo ramp and in 7/8)",
                 same == (int) clips.size(), firstDifferent);
    }

    //==============================================================================
    /** Which tracks are heard and where each one's sound goes, worked out from the engine's
        tree the same as Tracktion works it out, through every sort of muting, soloing,
        isolating and switching off, in and out of folders and submixes. */
    /** Mute, solo and isolate, and clicks on solo, made through the engine's song edits, leave an
        edit just as Tracktion's own calls do, step by step, with the engine's history and with the
        engine off; none of them is a step that undoes, so undoing what's between them (a rename)
        and redoing it is the same too. */
    void songEditsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("song-edits");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("song-edits.tracktionedit");
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, editFile);
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            auto first = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
            auto group = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, first.get()), nullptr, false);
            auto a = e.insertNewAudioTrack (te::TrackInsertPoint (group.get(), nullptr), nullptr);
            e.insertNewAudioTrack (te::TrackInsertPoint (group.get(), a.get()), nullptr);
            e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, group.get()), nullptr, true);
            e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
            first->setSolo (true);
            xml = e.state.toXmlString();
        }

        // Tracktion's own calls, as the app made them before
        auto tracktionClick = [] (te::Track& track, bool justThisOne)
        {
            if (! justThisOne)
            {
                track.setSolo (! track.isSolo (false));
                return;
            }

            bool onlyThisOne = track.isSolo (false);

            for (auto other : te::getAllTracks (track.edit))
            {
                if (other != &track && other->isSolo (false))
                {
                    onlyThisOne = false;
                    other->setSolo (false);
                }
            }

            track.setSolo (! onlyThisOne);
        };

        const auto state = juce::ValueTree::fromXml (xml);
        auto reference = te::loadEditFromState (engine, state.createCopy());
        auto viaEngine = te::loadEditFromState (engine, state.createCopy());
        auto engineOff = te::loadEditFromState (engine, state.createCopy());
        auto history = std::make_unique<engine::EditHistory> (*viaEngine);

        juce::Random random (1313);
        constexpr int steps = 300;
        int sameSteps = 0;
        juce::String firstDifferent;

        // As saved, but for when it was last changed (to the millisecond)
        auto text = [] (te::Edit& e)
        {
            auto v = e.state.createCopy();
            v.removeProperty (te::IDs::lastSignificantChange, nullptr);
            return v.toXmlString();
        };

        auto same = [&] (const juce::String& when)
        {
            const auto want = text (*reference);
            const bool ok = text (*viaEngine) == want && text (*engineOff) == want;

            if (! ok && firstDifferent.isEmpty())
            {
                // Kept for a look
                firstDifferent = when;
                folder.getChildFile ("tracktion.xml").replaceWithText (want);
                folder.getChildFile ("engine.xml").replaceWithText (text (*viaEngine));
                folder.getChildFile ("engine-off.xml").replaceWithText (text (*engineOff));
            }

            return ok;
        };

        for (int step = 0; step < steps; ++step)
        {
            const auto all = te::getAllTracks (*reference);
            const int which = random.nextInt (all.size());
            const int what = random.nextInt (6);
            const bool on = random.nextBool();

            for (auto* e : { reference.get(), viaEngine.get(), engineOff.get() })
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                auto& t = *te::getAllTracks (*e)[which];

                // Something that undoes, between them
                t.setName ("Track named at step " + juce::String (step));

                if (e == reference.get())
                {
                    switch (what)
                    {
                        case 0:  t.setMute (on); break;
                        case 1:  t.setSolo (on); break;
                        case 2:  t.setSoloIsolate (on); break;
                        case 3:  t.setMute (! t.isMuted (false)); break;
                        default: tracktionClick (t, what == 5); break;
                    }
                }
                else
                {
                    switch (what)
                    {
                        case 0:  engine::edits::setMuted (t, on); break;
                        case 1:  engine::edits::setSoloed (t, on); break;
                        case 2:  engine::edits::setSoloIsolated (t, on); break;
                        case 3:  engine::edits::setMuted (t, ! t.isMuted (false)); break;
                        default: engine::edits::clickSolo (t, what == 5); break;
                    }
                }
            }

            if (same ("step " + juce::String (step) + " (" + juce::String (what) + " on " + all[which]->getName() + ")"))
                ++sameSteps;
        }

        c.check ("song edits: mute, solo, isolate and clicks on solo made through the engine leave the edit as Tracktion's own calls do, "
                 + juce::String (steps) + " steps, with the engine's history and with the engine off",
                 sameSteps == steps, firstDifferent);

        bool undoneSame = true, redoneSame = true;

        for (int step = 0; step < steps; ++step)
        {
            for (auto* e : { reference.get(), viaEngine.get(), engineOff.get() })
                e->getUndoManager().undo();

            undoneSame = same ("undoing step " + juce::String (steps - 1 - step)) && undoneSame;
        }

        // Every rename undone (the mutes and solos stay as they are)
        for (auto t : te::getAllTracks (*viaEngine))
            undoneSame = undoneSame && ! t->getName().startsWith ("Track named at step");

        for (int step = 0; step < steps; ++step)
        {
            for (auto* e : { reference.get(), viaEngine.get(), engineOff.get() })
                e->getUndoManager().redo();

            redoneSame = same ("redoing step " + juce::String (step)) && redoneSame;
        }

        c.check ("song edits: and undone and redone step by step the same", undoneSame && redoneSame, firstDifferent);

        history.reset();
    }

    /** Tracks moved through the engine (dragged, singly, into and out of folders) leave an edit
        just as Tracktion's own moves did, step by step, with the engine's history and with the
        engine off, and undo and redo the same. */
    void trackMovesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("track-moves");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("track-moves.tracktionedit");
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, editFile);
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            // Tracks, a plain folder with a submix folder in it, an empty folder, and two returns
            auto first = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
            auto outer = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, first.get()), nullptr, false);
            auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (outer.get(), nullptr), nullptr, true);
            auto a = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
            e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), a.get()), nullptr);
            e.insertNewAudioTrack (te::TrackInsertPoint (outer.get(), sub.get()), nullptr);
            auto empty = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, outer.get()), nullptr, false);
            auto last = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, empty.get()), nullptr);
            e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, last.get()), nullptr);
            Mixing::createReturnTrack (e);
            Mixing::createReturnTrack (e);
            Mixing::ensureSendsOnAllTracks (e);
            xml = e.state.toXmlString();
        }

        // Tracktion's own moves, as the app made them before
        struct Before
        {
            static juce::Array<te::Track*> movable (te::Edit& edit, juce::Array<te::Track*> tracks)
            {
                const auto all = tracks;

                tracks.removeIf ([&all] (te::Track* t)
                {
                    if (t == nullptr || t->isMasterTrack() || Mixing::isReturnTrack (*t) || ! (t->isAudioTrack() || t->isFolderTrack()))
                        return true;

                    for (auto p = t->getParentTrack(); p != nullptr; p = p->getParentTrack())
                        if (all.contains (p))
                            return true;

                    return false;
                });

                auto order = te::getAllTracks (edit);
                std::sort (tracks.begin(), tracks.end(), [&order] (auto* x, auto* y) { return order.indexOf (x) < order.indexOf (y); });
                return tracks;
            }

            static bool canMove (te::Edit& edit, const juce::Array<te::Track*>& tracks, te::Track& target, Mixing::TrackDrop where)
            {
                auto moving = movable (edit, tracks);

                if (moving.isEmpty() || target.isMasterTrack() || ! (target.isAudioTrack() || target.isFolderTrack()))
                    return false;

                if (Mixing::isReturnTrack (target))
                {
                    auto top = te::getTopLevelTracks (edit);
                    auto before = top[top.indexOf (&target) - 1];

                    if (where != Mixing::TrackDrop::before || (before != nullptr && Mixing::isReturnTrack (*before)))
                        return false;
                }

                if (where == Mixing::TrackDrop::into && ! target.isFolderTrack())
                    return false;

                for (auto t = &target; t != nullptr; t = t->getParentTrack())
                    if (moving.contains (t))
                        return false;

                return true;
            }

            static void move (te::Edit& edit, const juce::Array<te::Track*>& tracks, te::Track& target, Mixing::TrackDrop where)
            {
                if (! canMove (edit, tracks, target, where))
                    return;

                auto moving = movable (edit, tracks);
                juce::ReferenceCountedArray<te::Track> keep;

                for (auto t : moving)
                    keep.add (t);

                auto parent = where == Mixing::TrackDrop::into ? &target : target.getParentTrack();
                auto siblings = parent != nullptr ? parent->getAllSubTracks (false) : te::getTopLevelTracks (edit);
                int from = where == Mixing::TrackDrop::into ? siblings.size() - 1
                         : siblings.indexOf (&target) - (where == Mixing::TrackDrop::before ? 1 : 0);
                te::Track* preceding = nullptr;

                for (int i = from; i >= 0; --i)
                    if (! moving.contains (siblings[i]))
                    {
                        preceding = siblings[i];
                        break;
                    }

                for (auto t : moving)
                {
                    const bool wasGrouped = t->isPartOfSubmix();
                    edit.moveTrack (t, te::TrackInsertPoint (parent, preceding));
                    preceding = t;

                    if (t->isPartOfSubmix())
                    {
                        if (! wasGrouped)
                            for (auto p : t->pluginList.getPlugins())
                                if (dynamic_cast<te::AuxSendPlugin*> (p) != nullptr)
                                    p->deleteFromParent();
                    }
                    else
                    {
                        Mixing::ensureSends (*t);
                    }
                }
            }
        };

        const auto state = juce::ValueTree::fromXml (xml);
        auto reference = te::loadEditFromState (engine, state.createCopy());
        auto viaEngine = te::loadEditFromState (engine, state.createCopy());
        auto engineOff = te::loadEditFromState (engine, state.createCopy());
        auto history = std::make_unique<engine::EditHistory> (*viaEngine);
        const std::array<te::Edit*, 3> edits { reference.get(), viaEngine.get(), engineOff.get() };

        auto text = [] (te::Edit& e)
        {
            auto v = e.state.createCopy();
            v.removeProperty (te::IDs::lastSignificantChange, nullptr);
            return v.toXmlString();
        };

        juce::String firstDifferent;

        auto same = [&] (const juce::String& when)
        {
            const auto want = text (*reference);
            const bool ok = text (*viaEngine) == want && text (*engineOff) == want;

            if (! ok && firstDifferent.isEmpty())
            {
                firstDifferent = when;
                folder.getChildFile ("tracktion.xml").replaceWithText (want);
                folder.getChildFile ("engine.xml").replaceWithText (text (*viaEngine));
                folder.getChildFile ("engine-off.xml").replaceWithText (text (*engineOff));
            }

            return ok;
        };

        juce::Random random (2727);
        constexpr int steps = 400;
        int sameSteps = 0, sameAnswers = 0, answers = 0, moved = 0;
        juce::String firstWrongAnswer;

        for (int step = 0; step < steps; ++step)
        {
            const int numTracks = te::getAllTracks (*reference).size();
            const bool drag = random.nextInt (4) != 0;
            juce::Array<int> picked;

            for (int n = 1 + random.nextInt (3); --n >= 0;)
                picked.add (random.nextInt (numTracks + 1) - 1);       // -1: none

            const int targetIndex = random.nextInt (numTracks);
            const auto where = (Mixing::TrackDrop) random.nextInt (3);
            const int folderPick = random.nextInt (numTracks + 2) - 2;  // below 0: none
            const int precedingPick = random.nextInt (numTracks + 1) - 1;

            juce::Array<bool> canMove;
            juce::Array<juce::Array<int>> movable;

            for (auto* e : edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const auto all = te::getAllTracks (*e);
                auto at = [&all] (int i) -> te::Track* { return i >= 0 ? all[i] : nullptr; };

                juce::Array<te::Track*> tracks;

                for (int i : picked)
                    tracks.add (at (i));

                auto& target = *all[targetIndex];
                const bool before = e == reference.get();

                if (drag)
                {
                    canMove.add (before ? Before::canMove (*e, tracks, target, where) : Mixing::canMoveTracks (*e, tracks, target, where));
                    juce::Array<int> m;

                    for (auto* t : before ? Before::movable (*e, tracks) : Mixing::movableTracks (*e, tracks))
                        m.add (all.indexOf (t));

                    movable.add (m);

                    if (before)
                        Before::move (*e, tracks, target, where);
                    else
                        Mixing::moveTracks (*e, tracks, target, where);
                }
                else
                {
                    // As the app moves them: tracks and folders, into folders
                    auto* f = folderPick >= 0 && at (folderPick)->isFolderTrack() ? at (folderPick) : nullptr;
                    auto* p = at (precedingPick);
                    auto* t = at (picked[0] >= 0 ? picked[0] : targetIndex);

                    if (! (t->isAudioTrack() || t->isFolderTrack()))
                        continue;

                    if (before)
                        e->moveTrack (t, te::TrackInsertPoint (f, p));
                    else
                        engine::edits::moveTrack (*t, f, p);
                }
            }

            if (drag)
            {
                ++answers;

                if (canMove[1] == canMove[0] && canMove[2] == canMove[0] && movable[1] == movable[0] && movable[2] == movable[0])
                    ++sameAnswers;
                else if (firstWrongAnswer.isEmpty())
                    firstWrongAnswer = "step " + juce::String (step);

                moved += canMove[0] ? 1 : 0;
            }

            if (same ("step " + juce::String (step) + (drag ? " (a drag)" : " (a move)")))
                ++sameSteps;
        }

        c.check ("track moves: which dragged tracks can move, and where, worked out by the engine as Tracktion's did, "
                 + juce::String (answers) + " drags (" + juce::String (moved) + " that could go)",
                 sameAnswers == answers, firstWrongAnswer);
        c.check ("track moves: tracks dragged and moved through the engine leave the edit as Tracktion's moves did, "
                 + juce::String (steps) + " steps, sends kept right, with the engine's history and with the engine off",
                 sameSteps == steps, firstDifferent);

        bool undoneSame = true, redoneSame = true;

        for (int step = 0; step < steps; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().undo();

            undoneSame = same ("undoing step " + juce::String (steps - 1 - step)) && undoneSame;
        }

        undoneSame = undoneSame && text (*viaEngine) == text (*te::loadEditFromState (engine, state.createCopy()));

        for (int step = 0; step < steps; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().redo();

            redoneSame = same ("redoing step " + juce::String (step)) && redoneSame;
        }

        c.check ("track moves: and undone, back to the start, and redone step by step the same", undoneSame && redoneSame, firstDifferent);

        history.reset();
    }

    /** Tracktion's own calls for sends and returns, as the app made them before. */
    struct TracktionSends
    {
        static void ensureSends (te::Track& t)
        {
            if (Mixing::isReturnTrack (t) || t.isMasterTrack() || ! (t.isAudioTrack() || t.isFolderTrack()) || t.isPartOfSubmix())
                return;

            for (auto bus : Mixing::getReturnBuses (t.edit))
            {
                if (Mixing::findSend (t, bus) != nullptr)
                    continue;

                if (auto p = t.edit.getPluginCache().createNewPlugin (te::AuxSendPlugin::xmlTypeName, {}))
                {
                    if (auto send = dynamic_cast<te::AuxSendPlugin*> (p.get()))
                    {
                        send->busNumber = bus;
                        send->setGainDb (-100.0f);
                    }

                    int index = t.pluginList.size();

                    for (int i = 0; i < t.pluginList.size(); ++i)
                        if (dynamic_cast<te::LevelMeterPlugin*> (t.pluginList[i]) != nullptr)
                            index = i;

                    t.pluginList.insertPlugin (p, index, nullptr);
                }
            }
        }

        static void ensureAll (te::Edit& edit)
        {
            for (auto t : te::getAllTracks (edit))
                ensureSends (*t);
        }

        static void removeSends (te::Track& t)
        {
            for (auto p : t.pluginList.getPlugins())
                if (dynamic_cast<te::AuxSendPlugin*> (p) != nullptr)
                    p->deleteFromParent();
        }

        static void setPreFader (te::Track& t, te::AuxSendPlugin& send, bool pre)
        {
            auto vol = Mixing::findVolume (t);

            if (vol == nullptr || Mixing::isPreFader (t, send) == pre)
                return;

            te::Plugin::Ptr keep (&send);
            send.removeFromParent();

            int index = t.pluginList.indexOf (vol);

            if (! pre)
            {
                index = t.pluginList.size();

                for (int i = 0; i < t.pluginList.size(); ++i)
                    if (dynamic_cast<te::LevelMeterPlugin*> (t.pluginList[i]) != nullptr)
                        index = i;
            }

            t.pluginList.insertPlugin (keep, index, nullptr);
        }

        static void createReturn (te::Edit& edit)
        {
            auto buses = Mixing::getReturnBuses (edit);
            int bus = 0;

            while (buses.contains (bus))
                ++bus;

            if (bus >= 8)
                return;

            auto track = edit.insertNewAudioTrack (te::TrackInsertPoint (nullptr, te::getAllTracks (edit).getLast()), nullptr);
            const bool isReverb = bus % 2 == 0;
            auto name = Mixing::busLetter (bus) + " " + (isReverb ? "Reverb" : "Delay");
            track->state.setProperty (Mixing::returnBusProp, bus, nullptr);
            track->setName (name);
            track->setColour (juce::Colour (0xff8b8e94));
            edit.setAuxBusName (bus, name);

            if (auto ret = edit.getPluginCache().createNewPlugin (te::AuxReturnPlugin::xmlTypeName, {}))
            {
                if (auto r = dynamic_cast<te::AuxReturnPlugin*> (ret.get()))
                    r->busNumber = bus;

                track->pluginList.insertPlugin (ret, 0, nullptr);
            }

            if (auto fx = edit.getPluginCache().createNewPlugin (isReverb ? "elsewhereReverb" : "elsewhereEcho", {}))
            {
                track->pluginList.insertPlugin (fx, 1, nullptr);

                for (auto param : fx->getAutomatableParameters())
                {
                    if (param->paramID == "mix" || param->paramID == "echo")
                        param->setParameter (param->getValueRange().getEnd(), juce::sendNotification);
                    else if (param->paramID == "dry")
                        param->setParameter (param->getValueRange().getStart(), juce::sendNotification);
                }
            }

            ensureAll (edit);
        }

        static void group (te::Edit& edit, juce::Array<te::Track*> tracks)
        {
            tracks.removeIf ([] (te::Track* t) { return t->isMasterTrack() || Mixing::isReturnTrack (*t) || ! (t->isAudioTrack() || t->isFolderTrack()); });

            if (tracks.isEmpty())
                return;

            auto all = te::getAllTracks (edit);
            std::sort (tracks.begin(), tracks.end(), [&all] (auto* a, auto* b) { return all.indexOf (a) < all.indexOf (b); });

            auto first = tracks.getFirst();
            te::Track* preceding = nullptr;

            for (int i = all.indexOf (first); --i >= 0;)
                if (all[i]->getParentTrack() == first->getParentTrack())
                {
                    preceding = all[i];
                    break;
                }

            auto folder = edit.insertNewFolderTrack (te::TrackInsertPoint (first->getParentTrack(), preceding), nullptr, true);

            if (folder == nullptr)
                return;

            folder->setName ("Group");
            folder->setColour (first->getColour());
            te::Track* last = nullptr;

            for (auto t : tracks)
            {
                te::Track::Ptr keep (t);
                edit.moveTrack (t, te::TrackInsertPoint (folder.get(), last));
                last = t;
                removeSends (*t);
            }

            ensureSends (*folder);
        }
    };

    /** Sends made, taken off and put before or after the fader through the engine leave an edit
        just as Tracktion's own calls did: as returns are made, as tracks move into and out of
        submixes, and as sends are switched, step by step, with the engine's history and with the
        engine off, and undo and redo the same. */
    void sendsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("sends");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("sends.tracktionedit");
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, editFile);
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            auto first = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
            auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, first.get()), nullptr, true);
            auto a = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
            e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), a.get()), nullptr);
            auto plain = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, sub.get()), nullptr, false);
            auto b = e.insertNewAudioTrack (te::TrackInsertPoint (plain.get(), nullptr), nullptr);
            e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, plain.get()), nullptr);
            xml = e.state.toXmlString();
        }

        using Before = TracktionSends;

        const auto state = juce::ValueTree::fromXml (xml);
        auto reference = te::loadEditFromState (engine, state.createCopy());
        auto viaEngine = te::loadEditFromState (engine, state.createCopy());
        auto engineOff = te::loadEditFromState (engine, state.createCopy());
        auto history = std::make_unique<engine::EditHistory> (*viaEngine);
        const std::array<te::Edit*, 3> edits { reference.get(), viaEngine.get(), engineOff.get() };

        // Undoing the first return, Tracktion's own undo takes away the list of bus names it
        // made on demand (still holding it, to name the next bus in a list that's no longer in
        // the song); the engine's leaves a child made on demand in the song (see 13a). So that
        // list is left out of what's compared while undoing.
        bool undoing = false;

        auto text = [&undoing] (te::Edit& e)
        {
            auto v = e.state.createCopy();
            v.removeProperty (te::IDs::lastSignificantChange, nullptr);

            if (undoing)
                v.removeChild (v.getChildWithName ("AUXBUSNAMES"), nullptr);

            return v.toXmlString();
        };

        juce::String firstDifferent;

        auto same = [&] (const juce::String& when)
        {
            const auto want = text (*reference);
            const bool ok = text (*viaEngine) == want && text (*engineOff) == want;

            if (! ok && firstDifferent.isEmpty())
            {
                firstDifferent = when;
                folder.getChildFile ("tracktion.xml").replaceWithText (want);
                folder.getChildFile ("engine.xml").replaceWithText (text (*viaEngine));
                folder.getChildFile ("engine-off.xml").replaceWithText (text (*engineOff));
            }

            return ok;
        };

        juce::Random random (3131);
        constexpr int steps = 160;
        int sameSteps = 0, returns = 0, switched = 0;
        const char* kinds[] = { "a return", "sends", "sends taken off", "a send switched", "a move" };
        std::vector<int> stepKinds;

        for (int step = 0; step < steps; ++step)
        {
            const int numTracks = te::getAllTracks (*reference).size();
            const int what = step < 2 ? 0 : (random.nextInt (9) == 0 ? 0 : 1 + random.nextInt (4));
            const int which = random.nextInt (numTracks);
            const int other = random.nextInt (numTracks);
            const int sendPick = random.nextInt (8);
            const bool pre = random.nextBool();
            const auto where = (Mixing::TrackDrop) random.nextInt (3);

            stepKinds.push_back (what);

            for (auto* e : edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const auto all = te::getAllTracks (*e);
                auto& t = *all[which];
                const bool before = e == reference.get();

                switch (what)
                {
                    case 0:
                        if (before) Before::createReturn (*e); else Mixing::createReturnTrack (*e);
                        returns += before ? 1 : 0;
                        break;

                    case 1:
                        if (before) Before::ensureSends (t); else Mixing::ensureSends (t);
                        break;

                    case 2:
                        if (before) Before::removeSends (t); else engine::edits::removeSends (t);
                        break;

                    case 3:
                    {
                        auto sends = Mixing::getSends (t);

                        if (auto* send = sends[sendPick % juce::jmax (1, sends.size())])
                        {
                            switched += before && Mixing::isPreFader (t, *send) != pre ? 1 : 0;

                            if (before) Before::setPreFader (t, *send, pre); else Mixing::setPreFader (t, *send, pre);
                        }

                        break;
                    }

                    default:
                    {
                        // A track moved as the app moves them, with its sends kept right
                        auto& target = *all[other];

                        if (! Mixing::canMoveTracks (*e, { &t }, target, where))
                            break;

                        auto parent = where == Mixing::TrackDrop::into ? &target : target.getParentTrack();
                        auto siblings = parent != nullptr ? parent->getAllSubTracks (false) : te::getTopLevelTracks (*e);
                        const int from = where == Mixing::TrackDrop::into ? siblings.size() - 1
                                       : siblings.indexOf (&target) - (where == Mixing::TrackDrop::before ? 1 : 0);
                        te::Track* preceding = nullptr;

                        for (int i = from; i >= 0; --i)
                            if (siblings[i] != &t)
                            {
                                preceding = siblings[i];
                                break;
                            }

                        if (before)
                        {
                            te::Track::Ptr keep (&t);
                            const bool wasGrouped = t.isPartOfSubmix();
                            e->moveTrack (&t, te::TrackInsertPoint (parent, preceding));

                            if (t.isPartOfSubmix())
                            {
                                if (! wasGrouped)
                                    Before::removeSends (t);
                            }
                            else
                            {
                                Before::ensureSends (t);
                            }
                        }
                        else
                        {
                            Mixing::moveTracks (*e, { &t }, target, where);
                        }

                        break;
                    }
                }
            }

            if (same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("sends: made, taken off and switched before and after the fader through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (returns) + " returns made, " + juce::String (switched)
                 + " sends switched), with the engine's history and with the engine off",
                 sameSteps == steps, firstDifferent);

        bool undoneSame = true, redoneSame = true;
        undoing = true;

        for (int step = 0; step < steps; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().undo();

            undoneSame = same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        undoing = false;

        for (int step = 0; step < steps; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().redo();

            redoneSame = same ("redoing step " + juce::String (step) + " (" + kinds[stepKinds[(size_t) step]] + ")") && redoneSame;
        }

        c.check ("sends: and undone and redone step by step the same (but for the bus names made on demand, which the engine's undo leaves)",
                 undoneSame && redoneSame, firstDifferent);

        history.reset();
    }

    /** Tracks and folders made through the engine (with and without devices, in folders and at
        the top, returns and groups) leave an edit just as Tracktion's own calls did, step by
        step, with the engine's history and with the engine off, and undo and redo the same. */
    void newTracksAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("new-tracks");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("new-tracks.tracktionedit");
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, editFile);
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            auto first = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
            auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, first.get()), nullptr, true);
            e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
            xml = e.state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto reference = te::loadEditFromState (engine, state.createCopy());
        auto viaEngine = te::loadEditFromState (engine, state.createCopy());
        auto engineOff = te::loadEditFromState (engine, state.createCopy());
        auto history = std::make_unique<engine::EditHistory> (*viaEngine);
        const std::array<te::Edit*, 3> edits { reference.get(), viaEngine.get(), engineOff.get() };
        bool undoing = false;

        // (The bus names made on demand are left out while undoing: see sendsAgainstTracktion)
        auto text = [&undoing] (te::Edit& e)
        {
            auto v = e.state.createCopy();
            v.removeProperty (te::IDs::lastSignificantChange, nullptr);

            if (undoing)
                v.removeChild (v.getChildWithName ("AUXBUSNAMES"), nullptr);

            return v.toXmlString();
        };

        juce::String firstDifferent;

        auto same = [&] (const juce::String& when)
        {
            const auto want = text (*reference);
            const bool ok = text (*viaEngine) == want && text (*engineOff) == want;

            if (! ok && firstDifferent.isEmpty())
            {
                firstDifferent = when;
                folder.getChildFile ("tracktion.xml").replaceWithText (want);
                folder.getChildFile ("engine.xml").replaceWithText (text (*viaEngine));
                folder.getChildFile ("engine-off.xml").replaceWithText (text (*engineOff));
            }

            return ok;
        };

        juce::Random random (4545);
        constexpr int steps = 120;
        int sameSteps = 0, made = 0;
        const char* kinds[] = { "a track", "a track with no devices", "a submix", "a VCA folder", "a return", "a group" };
        std::vector<int> stepKinds;

        for (int step = 0; step < steps; ++step)
        {
            const int numTracks = te::getAllTracks (*reference).size();
            const int what = random.nextInt (6);
            const int folderPick = random.nextInt (numTracks + 3) - 3;     // below 0: none
            const int precedingPick = random.nextInt (numTracks + 2) - 2;
            const int a = random.nextInt (numTracks), b = random.nextInt (numTracks);
            stepKinds.push_back (what);

            for (auto* e : edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const auto all = te::getAllTracks (*e);
                auto* f = folderPick >= 0 && all[folderPick]->isFolderTrack() ? all[folderPick] : nullptr;
                auto* p = precedingPick >= 0 ? all[precedingPick] : nullptr;
                const bool before = e == reference.get();
                const int countBefore = all.size();

                switch (what)
                {
                    case 0:
                    case 1:
                        if (before) e->insertNewAudioTrack (te::TrackInsertPoint (f, p), nullptr, what == 0);
                        else engine::edits::insertNewAudioTrack (*e, f, p, what == 0);
                        break;

                    case 2:
                    case 3:
                        if (before) e->insertNewFolderTrack (te::TrackInsertPoint (f, p), nullptr, what == 2);
                        else engine::edits::insertNewFolderTrack (*e, f, p, what == 2);
                        break;

                    case 4:
                        if (before) TracktionSends::createReturn (*e); else Mixing::createReturnTrack (*e);
                        break;

                    default:
                        if (before) TracktionSends::group (*e, { all[a], all[b] }); else Mixing::groupTracks (*e, { all[a], all[b] });
                        break;
                }

                made += before ? te::getAllTracks (*e).size() - countBefore : 0;
            }

            if (same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("new tracks: tracks, folders, returns and groups made through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (made) + " tracks made), with the engine's history and with the engine off",
                 sameSteps == steps, firstDifferent);

        bool undoneSame = true, redoneSame = true;
        undoing = true;

        // As far back as Tracktion's own undo goes: making a device as it did kept each of the
        // device's settings as a step too, so it drops its oldest transactions sooner
        int undone = 0;

        for (int step = 0; step < steps && reference->getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : edits)
                e->getUndoManager().undo();

            undoneSame = same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        undoing = false;

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().redo();

            redoneSame = same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("new tracks: and undone and redone step by step the same, " + juce::String (undone) + " steps back (as far as Tracktion's own undo goes)",
                 undone > 30 && undoneSame && redoneSame, firstDifferent);

        history.reset();
    }

    void duplicateAndDeleteAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("duplicate-delete");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("duplicate-delete.tracktionedit");
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, editFile);
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            auto first = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
            auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, first.get()), nullptr, true);
            auto inside = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
            auto last = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, sub.get()), nullptr);
            first->insertMIDIClip ({ te::TimePosition(), te::TimePosition::fromSeconds (2.0) }, nullptr);
            inside->insertMIDIClip ({ te::TimePosition::fromSeconds (1.0), te::TimePosition::fromSeconds (3.0) }, nullptr);
            last->setTrackToGhost (first.get(), true);
            xml = e.state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto reference = te::loadEditFromState (engine, state.createCopy());
        auto viaEngine = te::loadEditFromState (engine, state.createCopy());
        auto engineOff = te::loadEditFromState (engine, state.createCopy());
        auto history = std::make_unique<engine::EditHistory> (*viaEngine);
        const std::array<te::Edit*, 3> edits { reference.get(), viaEngine.get(), engineOff.get() };

        auto text = [] (te::Edit& e)
        {
            auto v = e.state.createCopy();
            v.removeProperty (te::IDs::lastSignificantChange, nullptr);
            return v.toXmlString();
        };

        juce::String firstDifferent;

        auto same = [&] (const juce::String& when)
        {
            const auto want = text (*reference);
            const bool ok = text (*viaEngine) == want && text (*engineOff) == want;

            if (! ok && firstDifferent.isEmpty())
            {
                firstDifferent = when;
                folder.getChildFile ("tracktion.xml").replaceWithText (want);
                folder.getChildFile ("engine.xml").replaceWithText (text (*viaEngine));
                folder.getChildFile ("engine-off.xml").replaceWithText (text (*engineOff));
            }

            return ok;
        };

        juce::Random random (5151);
        constexpr int steps = 200;
        int sameSteps = 0, duplicated = 0, deleted = 0;
        const char* kinds[] = { "a duplicate", "a delete", "a new track", "a clip", "a ghost" };
        std::vector<int> stepKinds;

        for (int step = 0; step < steps; ++step)
        {
            const auto tracksNow = te::getAllTracks (*reference);
            const int numTracks = tracksNow.size();

            // Fewer deletes while there are few tracks, so the song keeps some
            int what = random.nextInt (5);
            const int pick = random.nextInt (numTracks), other = random.nextInt (numTracks);

            if (what == 1 && te::getAudioTracks (*reference).size() < 4)
                what = 0;

            stepKinds.push_back (what);

            for (auto* e : edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const auto all = te::getAllTracks (*e);
                auto* t = all[pick];
                auto* at = dynamic_cast<te::AudioTrack*> (t);
                const bool before = e == reference.get();

                switch (what)
                {
                    case 0:
                        if (at == nullptr)
                            break;

                        if (before)
                        {
                            auto copy = at->state.createCopy();
                            te::EditItemID::remapIDs (copy, nullptr, *e);
                            e->insertTrack (copy, at->state.getParent(), at->state, nullptr);
                        }
                        else
                        {
                            engine::edits::duplicateTrack (*at);
                        }

                        duplicated += before ? 1 : 0;
                        break;

                    case 1:
                        if (at == nullptr && ! t->isFolderTrack())
                            break;

                        if (before) e->deleteTrack (t); else engine::edits::deleteTrack (t);
                        deleted += before ? 1 : 0;
                        break;

                    case 2:
                        if (before) e->insertNewAudioTrack (te::TrackInsertPoint (nullptr, t), nullptr);
                        else engine::edits::insertNewAudioTrack (*e, nullptr, t);
                        break;

                    case 3:
                        if (at != nullptr)
                            at->insertMIDIClip ({ te::TimePosition::fromSeconds (step), te::TimePosition::fromSeconds (step + 1.0) }, nullptr);
                        break;

                    default:
                        if (auto* ghost = dynamic_cast<te::AudioTrack*> (all[other]); at != nullptr && ghost != nullptr && ghost != at)
                            at->setTrackToGhost (ghost, ! at->getGhostTracks().contains (ghost));
                        break;
                }
            }

            if (same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("duplicate and delete: tracks duplicated and deleted through the engine (beside new tracks, clips and ghosts) leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (duplicated) + " duplicated, " + juce::String (deleted)
                 + " deleted), with the engine's history and with the engine off",
                 sameSteps == steps, firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference->getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : edits)
                e->getUndoManager().undo();

            undoneSame = same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().redo();

            redoneSame = same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("duplicate and delete: and undone and redone step by step the same, " + juce::String (undone) + " steps back",
                 undone > 30 && undoneSame && redoneSame, firstDifferent);

        history.reset();
    }

    // Three edits changed alike: by Tracktion's own calls, through the engine with its history,
    // and through the engine with it off; compared as text.
    //
    // Tracktion kept a clip's place in memory to more digits than it wrote; the engine works
    // from what's written, as a reopened project does. So a place, and what's worked out from
    // it, may differ past its 15th significant digit, and nothing else may differ at all.
    //
    // Undoing and redoing (once anyOrder is set), where an audio clip's source is among its
    // properties may differ too: making one, Tracktion set its source as a step that undoes and
    // then others that don't, so its own undo took the source off and its redo put it back
    // after them; the engine puts the clip back as it was made.
    struct ClipEdits
    {
        ClipEdits (te::Engine& engine, const juce::String& xml, const juce::File& outFolder) : folder (outFolder)
        {
            const auto state = juce::ValueTree::fromXml (xml);
            reference = te::loadEditFromState (engine, state.createCopy());
            viaEngine = te::loadEditFromState (engine, state.createCopy());
            engineOff = te::loadEditFromState (engine, state.createCopy());
            history = std::make_unique<engine::EditHistory> (*viaEngine);
            edits = { reference.get(), viaEngine.get(), engineOff.get() };
        }

        static juce::String text (te::Edit& e)
        {
            auto v = e.state.createCopy();
            v.removeProperty (te::IDs::lastSignificantChange, nullptr);
            return v.toXmlString();
        }

        static juce::ValueTree stripped (te::Edit& e)
        {
            return juce::ValueTree::fromXml (text (e));
        }

        // A clip's place, and what's worked out from it (a launcher clip's loop, its length
        // before it was stretched, fades the tests set from its length)
        static bool placeOrFromIt (const juce::Identifier& name)
        {
            for (auto* n : { "start", "length", "offset", "originalLength", "loopStart", "loopLength", "loopStartBeats", "loopLengthBeats",
                             "fadeIn", "fadeOut" })
                if (name.toString() == n)
                    return true;

            return false;
        }

        static bool close (const juce::ValueTree& x, const juce::ValueTree& y, bool inAnyOrder, bool beatsToo = false)
        {
            if (x.getType() != y.getType() || x.getNumProperties() != y.getNumProperties() || x.getNumChildren() != y.getNumChildren())
                return false;

            // (Only an audio clip's source may be elsewhere among its properties)
            auto namesOf = [inAnyOrder] (const juce::ValueTree& v)
            {
                juce::Array<juce::Identifier> names;

                for (int i = 0; i < v.getNumProperties(); ++i)
                    if (! (inAnyOrder && v.hasType (te::IDs::AUDIOCLIP) && v.getPropertyName (i) == te::IDs::source))
                        names.add (v.getPropertyName (i));

                return names;
            };

            if (namesOf (x) != namesOf (y))
                return false;

            for (int i = 0; i < x.getNumProperties(); ++i)
            {
                const auto name = x.getPropertyName (i);

                if (! y.hasProperty (name))
                    return false;

                const auto u = x[name].toString(), v = y[name].toString();

                if (u == v)
                    continue;

                // (and, where they're worked out from the tempo, MIDI's beats)
                const bool beat = beatsToo && (name.toString() == "b" || name.toString() == "l" || name.toString() == "time");

                if (! placeOrFromIt (name) && ! beat)
                    return false;

                const auto p = u.getDoubleValue(), q = v.getDoubleValue();

                if (std::abs (p - q) > 1.0e-13 * std::max (1.0, std::abs (p)))
                    return false;
            }

            for (int i = 0; i < x.getNumChildren(); ++i)
                if (! close (x.getChild (i), y.getChild (i), inAnyOrder, beatsToo))
                    return false;

            return true;
        }

        bool same (const juce::String& when)
        {
            const auto want = text (*reference);
            const bool exactly = text (*viaEngine) == want && text (*engineOff) == want;
            const auto r = stripped (*reference);
            const bool inOrder = exactly || (close (r, stripped (*viaEngine), false, beatsWorkedOut) && close (r, stripped (*engineOff), false, beatsWorkedOut));
            const bool ok = inOrder || (anyOrder && close (r, stripped (*viaEngine), true, beatsWorkedOut) && close (r, stripped (*engineOff), true, beatsWorkedOut));

            if (ok && ! exactly)
                ++(inOrder ? onlyLastDigit : onlyOrder);

            if (! ok && firstDifferent.isEmpty())
            {
                firstDifferent = when;
                folder.getChildFile ("tracktion.xml").replaceWithText (want);
                folder.getChildFile ("engine.xml").replaceWithText (text (*viaEngine));
                folder.getChildFile ("engine-off.xml").replaceWithText (text (*engineOff));
            }

            return ok;
        }

        juce::File folder;
        std::unique_ptr<te::Edit> reference, viaEngine, engineOff;
        std::unique_ptr<engine::EditHistory> history;
        std::array<te::Edit*, 3> edits {};
        juce::String firstDifferent;
        int onlyLastDigit = 0, onlyOrder = 0;
        bool anyOrder = false;
        bool beatsWorkedOut = false;    ///< MIDI's beats may be apart in their last digit too
    };

    void clipPlacesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("clip-places");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("clip-places.tracktionedit");
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, editFile);
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            xml = e.state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = x.reference;
        auto& history = x.history;
        const auto& edits = x.edits;
        auto& firstDifferent = x.firstDifferent;
        auto& onlyLastDigit = x.onlyLastDigit;
        auto& onlyOrder = x.onlyOrder;
        auto& anyOrder = x.anyOrder;
        auto same = [&x] (const juce::String& when) { return x.same (when); };

        auto clipsOf = [] (te::Edit& e)
        {
            juce::Array<te::Clip*> clips;

            for (auto t : te::getAudioTracks (e))
                for (auto clip : t->getClips())
                    clips.add (clip);

            return clips;
        };

        juce::Random random (8484);
        constexpr int steps = 400;
        int sameSteps = 0;
        const char* kinds[] = { "a clip made", "a move", "a front", "an end", "a length", "an offset", "a clip taken out" };
        std::vector<int> stepKinds;

        // Times as the app makes them: on a grid, from a tempo, or anywhere (a drag)
        auto someTime = [&random] (double around) -> double
        {
            switch (random.nextInt (4))
            {
                case 0:  return std::round ((around + (random.nextDouble() - 0.5) * 8.0) * 4.0) / 4.0;
                case 1:  return (around + (random.nextDouble() - 0.5) * 8.0) * (60.0 / 127.0);
                case 2:  return random.nextInt (20) == 0 ? -1.0 - random.nextDouble() : around + (random.nextDouble() - 0.5) * 6.0;
                default: return around + random.nextDouble() * 3.0 - 1.0;
            }
        };

        for (int step = 0; step < steps; ++step)
        {
            const auto refClips = clipsOf (*reference);
            int what = refClips.isEmpty() || random.nextInt (8) == 0 ? 0 : 1 + random.nextInt (6);

            if (what == 6 && refClips.size() < 4)
                what = 1;

            stepKinds.push_back (what);
            const int pick = refClips.isEmpty() ? 0 : random.nextInt (refClips.size());
            const int trackPick = random.nextInt (3);
            const double around = refClips.isEmpty() ? 4.0 : refClips[pick]->getPosition().getStart().inSeconds();
            const double t = someTime (around), t2 = someTime (around + 2.0);
            const bool a = random.nextBool(), b = random.nextBool();
            const bool midi = random.nextBool();

            for (auto* e : edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const auto clips = clipsOf (*e);
                auto* clip = clips[pick];
                const bool before = e == reference.get();
                const auto time = te::TimePosition::fromSeconds (t);

                switch (what)
                {
                    case 0:
                    {
                        auto* track = te::getAudioTracks (*e)[trackPick];
                        const te::TimeRange range (te::TimePosition::fromSeconds (std::abs (t)), te::TimePosition::fromSeconds (std::abs (t) + 1.0 + std::abs (t2 - t)));

                        if (midi)
                            track->insertMIDIClip (range, nullptr);
                        else
                            track->insertWaveClip ("clip", juce::File(), te::ClipPosition { range, {} }, false);

                        break;
                    }

                    case 1:  if (before) clip->setStart (time, a, b); else engine::edits::setClipStart (*clip, time, a, b); break;
                    case 2:  if (before) clip->setStart (time, a, false); else engine::edits::setClipStart (*clip, time, a, false); break;
                    case 3:  if (before) clip->setEnd (time, a); else engine::edits::setClipEnd (*clip, time, a); break;
                    case 4:
                    {
                        const auto length = te::TimeDuration::fromSeconds (t2 - t);
                        if (before) clip->setLength (length, a); else engine::edits::setClipLength (*clip, length, a);
                        break;
                    }
                    case 5:
                    {
                        const auto offset = te::TimeDuration::fromSeconds (t2 - around - 1.0);
                        if (before) clip->setOffset (offset); else engine::edits::setClipOffset (*clip, offset);
                        break;
                    }
                    default: if (before) clip->removeFromParent(); else engine::edits::removeClip (*clip); break;
                }
            }

            if (same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("clip places: clips moved, stretched, offset and taken out through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (clipsOf (*reference).size()) + " clips left; " + juce::String (onlyLastDigit) + " compared with a place differing only past its 15th digit), with the engine's history and with the engine off",
                 sameSteps == steps, firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;
        anyOrder = true;

        for (int step = 0; step < steps && reference->getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : edits)
                e->getUndoManager().undo();

            undoneSame = same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().redo();

            redoneSame = same ("redoing step " + juce::String (steps - undone + step) + " (" + kinds[stepKinds[(size_t) (steps - undone + step)]] + ")") && redoneSame;
        }

        c.check ("clip places: and undone and redone step by step the same, " + juce::String (undone) + " steps back ("
                   + juce::String (onlyOrder) + " compared with an audio clip's source elsewhere among its properties)",
                 undone > 100 && undoneSame && redoneSame, firstDifferent);

        history.reset();
    }

    void arrangementClipsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("arrangement clips");
        folder.createDirectory();
        auto sine = folder.getChildFile ("sine.wav");
        writeSine (sine, 8.0);

        for (const bool withHistory : { true, false })
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (withHistory ? "with-history.tracktionedit" : "engine-off.tracktionedit"));
            auto& e = *edit;
            e.ensureNumberOfAudioTracks (2);
            auto tracks = te::getAudioTracks (e);

            // MIDI and audio clips, the MIDI ones with notes, on two tracks
            for (int i = 0; i < 4; ++i)
            {
                if (auto mc = tracks[0]->insertMIDIClip ("notes " + juce::String (i), { te::TimePosition::fromSeconds (i * 3.0), te::TimePosition::fromSeconds (i * 3.0 + 2.0) }, nullptr))
                    for (int n = 0; n < 6; ++n)
                        mc->getSequence().addNote (40 + n * 3, te::BeatPosition::fromBeats (n * 0.5), te::BeatDuration::fromBeats (0.4), 30 + n * 15, 0, nullptr);

                tracks[1]->insertWaveClip ("audio " + juce::String (i), sine, { { te::TimePosition::fromSeconds (i * 3.0), te::TimePosition::fromSeconds (i * 3.0 + 2.0) }, te::TimeDuration() }, false);
            }

            std::unique_ptr<engine::EditHistory> history;

            if (withHistory)
                history = std::make_unique<engine::EditHistory> (e);

            juce::Random random (withHistory ? 41 : 42);
            constexpr int steps = 300;
            int compared = 0, differing = 0, asSaved = 0;
            juce::String first;
            const char* kinds[] = { "moved", "lengthened", "offset", "looped", "unlooped", "muted", "follows the tempo", "tempo changed",
                                    "a tempo added", "duplicated", "removed", "undone", "redone" };

            auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9 * std::max (1.0, std::abs (b)); };

            for (int step = 0; step < steps; ++step)
            {
                juce::Array<te::Clip*> clips;

                for (auto t : te::getAudioTracks (e))
                    for (auto cl : t->getClips())
                        clips.add (cl);

                const int what = random.nextInt (13);
                auto* cl = clips[random.nextInt (clips.size())];
                e.getUndoManager().beginNewTransaction ("Step " + juce::String (step));

                if (cl != nullptr || what >= 7)
                {
                    switch (what)
                    {
                        case 0: engine::edits::setClipStart (*cl, te::TimePosition::fromSeconds (random.nextDouble() * 12.0), false, true); break;
                        case 1: engine::edits::setClipLength (*cl, te::TimeDuration::fromSeconds (0.5 + random.nextDouble() * 4.0), true); break;
                        case 2: engine::edits::setClipOffset (*cl, te::TimeDuration::fromSeconds (random.nextDouble() * 1.5)); break;
                        case 3:
                        {
                            const auto start = te::BeatPosition::fromBeats (random.nextInt (4) * 0.5);
                            engine::edits::setLoopRangeBeats (*cl, { start, start + te::BeatDuration::fromBeats (0.5 + random.nextInt (8) * 0.5) });
                            break;
                        }
                        case 4: engine::edits::disableLooping (*cl); break;
                        case 5:
                        {
                            const auto* n = engine::nodeOf (*cl);
                            engine::edits::setClipMuted (*cl, n == nullptr || ! engine::song::Clip { *n }.disabled());
                            break;
                        }
                        case 6: if (auto ac = dynamic_cast<te::AudioClipBase*> (cl)) engine::edits::setAutoTempo (*ac, ! ac->getAutoTempo()); break;
                        case 7: engine::edits::setTempo (*e.tempoSequence.getTempo (0), 70.0 + random.nextInt (90), 0.0f); break;
                        case 8: engine::edits::insertTempo (e.tempoSequence, te::BeatPosition::fromBeats (2.0 + random.nextInt (16)), 70.0 + random.nextInt (90), random.nextBool() ? 0.0f : 1.0f); break;
                        case 9: if (cl != nullptr && clips.size() < 20) if (auto d = engine::edits::duplicateClip (*cl)) engine::edits::setClipStart (*d, cl->getPosition().getEnd(), false, true); break;
                        case 10: if (cl != nullptr && clips.size() > 3) engine::edits::removeClip (*cl); break;
                        case 11: e.getUndoManager().undo(); break;
                        case 12: e.getUndoManager().redo(); break;
                    }
                }

                const auto tempo = engine::tempoOf (e);

                // Tracktion's clips read the tempo from a copy it brings up to date only when
                // asked through the edit; ask first, so its clips are read as of now
                e.tempoSequence.getBeatsPerSecondAt (te::TimePosition(), true);

                for (auto t : te::getAudioTracks (e))
                    for (auto cl2 : t->getClips())
                    {
                        ++compared;
                        juce::String why;
                        const auto* n = engine::nodeOf (*cl2);

                        if (n == nullptr)
                        {
                            why = "not in the song";
                        }
                        else
                        {
                            const auto b = engine::song::beatsOf (*n, *tempo);
                            const bool looping = cl2->isLooping();
                            const auto name = n->get ("name");

                            if (! near (b.start, cl2->getStartBeat().inBeats()))         why << "start " << b.start << ", Tracktion's " << cl2->getStartBeat().inBeats();
                            else if (! near (b.end, cl2->getEndBeat().inBeats()))        why << "end " << b.end << ", Tracktion's " << cl2->getEndBeat().inBeats();
                            else if (! near (b.offset, cl2->getOffsetInBeats().inBeats()))
                            {
                                // The song holds a time as the saved file does (15 digits); on a
                                // tempo ramp, the last digit can put a clip's start in the next
                                // step of the ramp. Then Tracktion, reading the start as saved,
                                // must agree (as it does once the song's reopened)
                                const auto savedStart = cl2->state["start"].toString().getDoubleValue();
                                const auto saved = cl2->getPosition().getOffset().inSeconds() * e.tempoSequence.getBpmAt (te::TimePosition::fromSeconds (savedStart)) / 60.0;

                                if (near (b.offset, saved))
                                    ++asSaved;
                                else
                                    why << "offset " << b.offset << ", Tracktion's " << cl2->getOffsetInBeats().inBeats() << " (" << saved << " as saved)";
                            }
                            else if ((b.loopLength > 0.0) != looping)                    why << "looping " << (b.loopLength > 0.0 ? "yes" : "no") << ", Tracktion's " << (looping ? "yes" : "no");
                            else if (looping && ! near (b.loopLength, cl2->getLoopLengthBeats().inBeats())) why << "loop length " << b.loopLength << ", Tracktion's " << cl2->getLoopLengthBeats().inBeats();
                            else if (looping && ! near (b.loopStart, cl2->getLoopStartBeats().inBeats()))   why << "loop start " << b.loopStart << ", Tracktion's " << cl2->getLoopStartBeats().inBeats();
                            else if (engine::song::Clip { *n }.disabled() != cl2->disabled.get())            why << "muted differs";
                            else if (juce::String::fromUTF8 (name.data(), (int) name.size()) != cl2->getName()) why << "name differs";
                            else if (auto mc = dynamic_cast<te::MidiClip*> (cl2))
                            {
                                const auto* seq = engine::song::MidiClip { *n }.sequence();
                                const auto& notes = mc->getSequence().getNotes();
                                int i = 0;

                                for (size_t k = 0; seq != nullptr && k < seq->numChildren(); ++k)
                                    if (seq->child (k).hasType ("NOTE"))
                                    {
                                        const engine::song::Note note { seq->child (k) };
                                        auto* tn = notes[i++];

                                        if (tn == nullptr || tn->getNoteNumber() != note.pitch() || tn->getVelocity() != note.velocity()
                                             || ! near (tn->getStartBeat().inBeats(), note.startBeat()) || ! near (tn->getLengthBeats().inBeats(), note.lengthBeats()))
                                        {
                                            why << "note " << (i - 1) << " differs";
                                            break;
                                        }
                                    }

                                if (why.isEmpty() && i != notes.size())
                                    why << i << " notes, Tracktion's " << notes.size();
                            }
                        }

                        if (why.isNotEmpty() && differing++ == 0)
                            first = "step " + juce::String (step) + " (" + kinds[what] + "): " + cl2->getName() + " " + why;
                    }
            }

            c.check ("arrangement clips: where each clip lies in beats, its offset, loop, mute, name and notes, as the Arrangement draws them, "
                     "the same as Tracktion's clips over 300 steps of moves, lengths, offsets, loops, mutes, tempo changes, duplicates, "
                     "removals, undo and redo (" + juce::String (compared) + " clips compared), "
                       + (withHistory ? "with the engine's history" : "with the engine off"),
                     differing == 0, first + (asSaved > 0 ? (first.isEmpty() ? "" : "; ") + juce::String (asSaved) + " offsets on a tempo ramp as Tracktion reads them once saved" : juce::String()));
        }
    }

    //==============================================================================
    /** What's selected, held by the engine (EditSelection) and by Tracktion's SelectionManager,
        through the same edits to two copies of a song. */
    /** The track list, on the song by id, against what it did on Tracktion's tracks: what it
        lists, and hiding, moving, renaming and dragging tracks. */
    void trackListAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("track list");
        folder.createDirectory();

        juce::String xml;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("track list.tracktionedit"));
            edit->ensureNumberOfAudioTracks (6);
            auto tracks = te::getAudioTracks (*edit);
            auto groupA = engine::edits::insertNewFolderTrack (*edit, nullptr, tracks.getLast(), true);
            auto groupB = engine::edits::insertNewFolderTrack (*edit, nullptr, groupA.get(), false);
            engine::edits::setName (*groupA, "Drums");
            Mixing::moveTracks (*edit, { tracks[1], tracks[2] }, *groupA, Mixing::TrackDrop::into);
            Mixing::moveTracks (*edit, { tracks[4] }, *groupB, Mixing::TrackDrop::into);
            engine::edits::setName (*tracks[0], "Bass");
            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, canDiffer = 0, dragDiffer = 0, songsDiffer = 0, moves = 0, steps = 500;
        juce::String first, firstCan, firstDrag, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selA (*editA), selB (*editB);
            EditViewState viewA (*editA, selA), viewB (*editB, selB);
            auto list = std::make_unique<TrackList> (viewB);
            auto& song = viewB.song();

            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); };

            auto listed = [] (te::Edit& e)
            {
                juce::Array<te::Track*> found;

                for (auto t : te::getAllTracks (e))
                    if (! t->isMasterTrack() && (t->isAudioTrack() || t->isFolderTrack()))
                        found.add (t);

                return found;
            };

            auto idsOf = [] (const juce::Array<te::Track*>& tracks)
            {
                std::vector<uint64_t> ids;

                for (auto* t : tracks)
                    ids.push_back (t->itemID.getRawID());

                return ids;
            };

            // What the list showed, Tracktion's way and the engine's
            auto rowsA = [&]
            {
                juce::StringArray rows;

                for (auto* t : listed (*editA))
                    rows.add (juce::String ((juce::int64) t->itemID.getRawID()) + " " + t->getName() + " depth " + juce::String (juce::jmax (0, t->getTrackDepth()))
                              + (t->isFolderTrack() ? " group" : "") + (EditViewState::isTrackHidden (*t) ? " hidden" : ""));

                return rows.joinIntoString ("\n");
            };

            auto rowsB = [&]
            {
                juce::StringArray rows;

                for (auto id : list->getListedTracks())
                {
                    auto* t = song.track (id);

                    if (t == nullptr)
                    {
                        rows.add (juce::String ((juce::int64) id) + " (gone)");
                        continue;
                    }

                    rows.add (juce::String ((juce::int64) id) + " " + juce::String::fromUTF8 (engine::song::Track { *t }.displayName().c_str())
                              + " depth " + juce::String (engine::OpenSong::depthOf (*t))
                              + (t->hasType ("FOLDERTRACK") ? " group" : "") + (EditViewState::isTrackHidden (*t) ? " hidden" : ""));
                }

                return rows.joinIntoString ("\n");
            };

            const Mixing::TrackDrop drops[] = { Mixing::TrackDrop::before, Mixing::TrackDrop::after, Mixing::TrackDrop::into };
            const char* kinds[] = { "a track hidden or shown", "tracks moved", "a track renamed", "undone", "redone", "tracks picked and dragged",
                                    "every track shown" };
            juce::Random random (515);

            for (int step = 0; step < steps; ++step)
            {
                const int kind = random.nextInt (7);
                const int pick = random.nextInt (1000), other = random.nextInt (1000), count = 1 + random.nextInt (3);
                const auto where = drops[random.nextInt (3)];
                const bool hide = random.nextBool();
                const auto name = random.nextInt (5) == 0 ? juce::String() : "Part " + juce::String (other);

                auto tracksA = listed (*editA);

                if (tracksA.isEmpty())
                    break;

                auto* track = tracksA[pick % tracksA.size()];
                auto* target = tracksA[other % tracksA.size()];
                const auto id = track->itemID.getRawID(), targetId = target->itemID.getRawID();
                juce::Array<te::Track*> moving;

                for (int k = 0; k < count; ++k)
                    moving.addIfNotAlreadyThere (tracksA[(pick + k * 3) % tracksA.size()]);

                switch (kind)
                {
                    case 0:
                        EditViewState::setTrackHidden (*track, hide);

                        if (auto* n = song.track (id))
                            EditViewState::setTrackHidden (song, *n, hide);
                        break;

                    case 1:
                    {
                        const auto ids = idsOf (moving);
                        const bool canA = Mixing::canMoveTracks (*editA, moving, *target, where);
                        const bool canB = Mixing::canMoveTracks (song, ids, targetId, where);

                        if (canA != canB && canDiffer++ == 0)
                            firstCan = "step " + juce::String (step) + ": Tracktion's way " + (canA ? "could" : "couldn't") + ", the engine's " + (canB ? "could" : "couldn't");

                        if (canA)
                        {
                            editA->getUndoManager().beginNewTransaction ("Move tracks");
                            Mixing::moveTracks (*editA, moving, *target, where);
                        }

                        if (canB)
                        {
                            Mixing::moveTracks (song, ids, targetId, where, "Move tracks");
                            ++moves;
                        }
                        break;
                    }

                    case 2:
                        editA->getUndoManager().beginNewTransaction ("Rename track");
                        engine::edits::setName (*track, name);

                        if (auto* n = song.track (id))
                            song.change ("Rename track", [&] (engine::song::Writer& w) { engine::song::setName (w, *n, name.toStdString()); });
                        break;

                    case 3: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 4: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;

                    case 5:
                    {
                        // Picked on both, then what dragging one of them moves
                        selA.deselectAll();
                        selB.getSelection().clear();

                        for (auto* t : moving)
                        {
                            selA.addToSelection (t);
                            selB.getSelection().add ({ engine::Selection::Kind::track, t->itemID.getRawID() });
                        }

                        const auto a = idsOf (TrackDrag::tracksFor (viewA, *track));
                        const auto b = TrackDrag::tracksFor (viewB, id);

                        if (a != b && dragDiffer++ == 0)
                            firstDrag = "step " + juce::String (step) + ": Tracktion's way drags " + juce::String ((int) a.size()) + ", the engine's " + juce::String ((int) b.size());
                        break;
                    }

                    case 6:
                        for (auto* t : tracksA)
                            EditViewState::setTrackHidden (*t, false);

                        for (auto i : list->getListedTracks())
                            if (auto* n = song.track (i))
                                EditViewState::setTrackHidden (song, *n, false);
                        break;

                    default: break;
                }

                settle();

                const auto a = rowsA(), b = rowsB();

                if (a == b)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's way:\n" + a + "\nthe engine's:\n" + b;

                // (but for when each was last changed)
                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }

            list.reset();
        }

        c.check ("track list: lists the song's tracks as it did Tracktion's through " + juce::String (steps) + " steps of hiding, moving, renaming, undoing and dragging ("
                   + juce::String (same) + " the same)", differing == 0, first);
        c.check ("track list: where tracks can be dragged, by id, as by Tracktion's tracks (" + juce::String (moves) + " moves made)", canDiffer == 0 && moves > 20, firstCan);
        c.check ("track list: what a drag takes, by id, as by Tracktion's tracks", dragDiffer == 0, firstDrag);
        c.check ("track list: the song changed by id just as by Tracktion's tracks", songsDiffer == 0, firstSong);
    }

    /** The track headers and the Mixer, on the song by id, against what they showed and did on
        Tracktion's tracks: their names, mute and solo, groups and returns, and the changes made
        from them (mute, solo, renaming, colours, dragging tracks), with the Mixer's strips kept to
        what's shown. */
    void headersAndMixerAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("headers and mixer");
        folder.createDirectory();

        juce::String xml;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("headers and mixer.tracktionedit"));
            edit->ensureNumberOfAudioTracks (6);
            auto tracks = te::getAudioTracks (*edit);
            auto group = engine::edits::insertNewFolderTrack (*edit, nullptr, tracks.getLast(), true);
            engine::edits::insertNewFolderTrack (*edit, nullptr, group.get(), false);
            engine::edits::setName (*group, "Drums");
            Mixing::moveTracks (*edit, { tracks[1], tracks[2] }, *group, Mixing::TrackDrop::into);
            Mixing::createReturnTrack (*edit);
            engine::edits::setName (*tracks[0], "Bass");
            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, mixerSame = 0, mixerDiffering = 0, songsDiffer = 0, moves = 0, steps = 400;
        juce::String first, firstMixer, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selB (*editB);
            EditViewState viewB (*editB, selB);
            auto& song = viewB.song();
            std::map<uint64_t, std::unique_ptr<TrackHeader>> headers;
            auto mixer = std::make_unique<MixerView> (viewB);
            mixer->setSize (1600, 700);

            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (20); };

            auto listed = [] (te::Edit& e)
            {
                juce::Array<te::Track*> found;

                for (auto t : te::getAllTracks (e))
                    if (t->isMasterTrack() || t->isAudioTrack() || t->isFolderTrack())
                        found.add (t);

                return found;
            };

            // A header for every track, kept from step to step as the Arrangement keeps its rows
            auto keepHeaders = [&]
            {
                std::set<uint64_t> now;

                for (auto* t : listed (*editB))
                {
                    const auto id = t->itemID.getRawID();
                    now.insert (id);

                    if (! headers.count (id))
                    {
                        headers[id] = std::make_unique<TrackHeader> (viewB, id);
                        headers[id]->setBounds (0, 0, 300, 80);
                    }
                }

                for (auto i = headers.begin(); i != headers.end();)
                    i = now.count (i->first) ? std::next (i) : headers.erase (i);
            };

            auto findToggle = [] (juce::Component& parent, const juce::String& title) -> juce::Button*
            {
                for (auto* ch : parent.getChildren())
                    if (auto* b = dynamic_cast<juce::Button*> (ch); b != nullptr && b->getTitle() == title)
                        return b;

                return nullptr;
            };

            // What a header showed of a track on Tracktion's tracks
            auto expectedHeader = [] (te::Track& t)
            {
                const bool hasMixer = t.isAudioTrack() || t.isFolderTrack();
                return (t.isMasterTrack() ? juce::String ("Main") : t.getName())
                       + (hasMixer && engine::isMuted (t, false) ? " muted" : "") + (hasMixer && engine::isSoloed (t, false) ? " soloed" : "")
                       + " indent " + juce::String (juce::jmax (0, t.getTrackDepth()) * TrackHeader::indentPerLevel)
                       + (Mixing::isReturnTrack (t) ? " return" : "") + " " + Theme::ofTrack (t).toDisplayString (true);
            };

            auto expectedStrip = [] (te::Track& t)
            {
                return (t.isMasterTrack() ? juce::String ("Main") : t.getName())
                       + (! t.isMasterTrack() && engine::isMuted (t, false) ? " muted" : "") + (! t.isMasterTrack() && engine::isSoloed (t, false) ? " soloed" : "")
                       + (Mixing::isReturnTrack (t) ? " return" : "");
            };

            const char* kinds[] = { "muted from a header", "soloed from a header", "renamed in a header", "a colour chosen", "tracks dragged onto a header",
                                    "undone", "redone", "a track hidden or shown", "a group closed or opened", "muted from a strip", "soloed from a strip" };
            juce::Random random (616);
            keepHeaders();
            settle();

            for (int step = 0; step < steps; ++step)
            {
                const int kind = random.nextInt (11);
                const int pick = random.nextInt (1000), other = random.nextInt (1000), count = 1 + random.nextInt (2);
                const auto y = random.nextInt (80);
                const auto name = random.nextInt (5) == 0 ? juce::String ("Lead") : "Part " + juce::String (other);
                const int colour = 1 + random.nextInt (12);

                auto tracksA = listed (*editA);
                juce::Array<te::Track*> mixable;

                for (auto* t : tracksA)
                    if (! t->isMasterTrack())
                        mixable.add (t);

                auto* track = mixable[pick % mixable.size()];
                auto* target = mixable[other % mixable.size()];
                const auto id = track->itemID.getRawID(), targetId = target->itemID.getRawID();
                auto& header = *headers[id];

                switch (kind)
                {
                    case 0:
                    case 9:
                    {
                        engine::edits::setMuted (*track, ! engine::isMuted (*track, false));
                        juce::Component* from = &header;

                        if (kind == 9)
                            for (auto* s : mixer->getStrips())
                                if (s->getTrackId() == id)
                                    from = s;

                        // (a hidden track has no strip: it's done from its header)
                        if (auto* b = findToggle (*from, "Mute"))
                            b->triggerClick();
                        break;
                    }

                    case 1:
                    case 10:
                    {
                        Mixing::clickSolo (*track);
                        juce::Component* from = &header;

                        if (kind == 10)
                            for (auto* s : mixer->getStrips())
                                if (s->getTrackId() == id)
                                    from = s;

                        if (auto* b = findToggle (*from, "Solo"))
                            b->triggerClick();
                        break;
                    }

                    case 2:
                        engine::edits::setName (*track, name);

                        for (auto* ch : header.getChildren())
                            if (auto* l = dynamic_cast<juce::Label*> (ch))
                                l->setText (name, juce::sendNotificationSync);
                        break;

                    case 3:
                        applyColourChoice (*track, colour);
                        applyColourChoice (song, id, colour);
                        break;

                    case 4:
                    {
                        // Dragging from the track picked onto the target's header, where the drop lands
                        juce::Array<te::Track*> moving;

                        for (int k = 0; k < count; ++k)
                            moving.addIfNotAlreadyThere (mixable[(pick + k * 2) % mixable.size()]);

                        moving = Mixing::movableTracks (*editA, moving);
                        std::vector<uint64_t> ids;

                        for (auto* t : moving)
                            ids.push_back (t->itemID.getRawID());

                        auto where = target->isFolderTrack() ? (y < 80 / 4 ? Mixing::TrackDrop::before : Mixing::TrackDrop::into)
                                                             : (y < 80 / 2 ? Mixing::TrackDrop::before : Mixing::TrackDrop::after);

                        if (! moving.isEmpty() && Mixing::canMoveTracks (*editA, moving, *target, where))
                        {
                            editA->getUndoManager().beginNewTransaction ("Move tracks");
                            Mixing::moveTracks (*editA, moving, *target, where);
                            ++moves;
                        }

                        juce::DragAndDropTarget::SourceDetails details (TrackDrag::describe (ids), nullptr, { 100, y });

                        if (! ids.empty() && headers[targetId]->isInterestedInDragSource (details))
                            headers[targetId]->itemDropped (details);
                        break;
                    }

                    case 5: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 6: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;

                    case 7:
                    {
                        const bool hide = ! EditViewState::isTrackHidden (*track);
                        EditViewState::setTrackHidden (*track, hide);

                        if (auto* n = song.track (id))
                            EditViewState::setTrackHidden (song, *n, hide);
                        break;
                    }

                    case 8:
                        if (track->isFolderTrack())
                        {
                            auto& set = viewB.collapsedGroups;
                            if (set.count (track->itemID)) set.erase (track->itemID); else set.insert (track->itemID);
                            viewB.sendChangeMessage();
                        }
                        break;

                    default: break;
                }

                settle();
                keepHeaders();
                settle();

                // Every header shows what it showed of Tracktion's track
                juce::StringArray want, got;

                for (auto* t : listed (*editB))
                {
                    want.add (expectedHeader (*t));
                    got.add (headers[t->itemID.getRawID()]->describe());
                }

                if (want == got)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + want.joinIntoString ("\n") + "\nthe headers:\n" + got.joinIntoString ("\n");

                // The Mixer has a strip for each track shown, in order, then the master's
                juce::StringArray wantMixer, gotMixer;

                for (auto* t : listed (*editB))
                    if (! t->isMasterTrack() && ! EditViewState::isTrackHidden (*t) && ! viewB.isHiddenByCollapsedGroup (*t))
                        wantMixer.add (expectedStrip (*t));

                wantMixer.add (expectedStrip (*editB->getMasterTrack()));

                for (auto* s : mixer->getStrips())
                    gotMixer.add (s->describe());

                if (auto* m = mixer->getMasterStrip())
                    gotMixer.add (m->describe());

                if (wantMixer == gotMixer)
                    ++mixerSame;
                else if (mixerDiffering++ == 0)
                    firstMixer = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + wantMixer.joinIntoString ("\n") + "\nthe Mixer:\n" + gotMixer.joinIntoString ("\n");

                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }

            mixer.reset();
            headers.clear();
        }

        c.check ("headers: show what they showed of Tracktion's tracks through " + juce::String (steps) + " steps of muting, soloing, renaming, colouring, dragging, "
                   "undoing, hiding and closing groups (" + juce::String (same) + " the same, " + juce::String (moves) + " moves)", differing == 0 && moves > 10, first);
        c.check ("mixer: a strip for each track shown, as on Tracktion's tracks (" + juce::String (mixerSame) + " the same)", mixerDiffering == 0, firstMixer);
        c.check ("headers and mixer: the song changed by id just as by Tracktion's tracks", songsDiffer == 0, firstSong);
    }

    /** The Arrangement, on the song by id, against what it showed and did on Tracktion's tracks
        and clips: its rows and the clips on each lane, where each clip sits, and the clips'
        drags (moving, trimming either end, the loop handle, fades) and moves to other tracks. */
    void arrangementAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("arrangement");
        folder.createDirectory();
        auto sine = folder.getChildFile ("sine.wav");
        writeSine (sine, 8.0);

        juce::String xml;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("arrangement.tracktionedit"));
            edit->ensureNumberOfAudioTracks (4);
            auto tracks = te::getAudioTracks (*edit);
            auto group = engine::edits::insertNewFolderTrack (*edit, nullptr, tracks.getLast(), false);
            Mixing::moveTracks (*edit, { tracks[2], tracks[3] }, *group, Mixing::TrackDrop::into);

            for (int i = 0; i < 4; ++i)
                for (int k = 0; k < 2; ++k)
                {
                    const auto t0 = te::TimePosition::fromSeconds (k * 5.0 + i * 0.5);
                    const auto t1 = t0 + te::TimeDuration::fromSeconds (3.0);

                    if (i % 2 == 0)
                        engine::edits::insertMIDIClip (*tracks[i], "midi", { t0, t1 });
                    else
                        tracks[i]->insertWaveClip ("audio", sine, { { t0, t1 }, te::TimeDuration() }, false);
                }

            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, songsDiffer = 0, drags = 0, moves = 0, steps = 800;
        juce::String first, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selB (*editB);
            EditViewState viewB (*editB, selB);
            auto& song = viewB.song();
            auto view = std::make_unique<ArrangementView> (viewB);
            view->setSize (1400, 2000);

            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (20); };

            auto clipsOf = [] (te::Edit& e)
            {
                juce::Array<te::Clip*> clips;

                for (auto* t : te::getAudioTracks (e))
                    clips.addArray (t->getClips());

                return clips;
            };

            // What the Arrangement showed, from Tracktion's tracks and clips: each row's track, its
            // clips, and where each sits
            auto expected = [&]
            {
                juce::StringArray rows;
                auto add = [&] (te::Track& t)
                {
                    juce::String row ((juce::int64) t.itemID.getRawID());

                    if (auto* ct = dynamic_cast<te::ClipTrack*> (&t))
                        for (auto* clip : ct->getClips())
                        {
                            const auto x1 = juce::roundToInt (viewB.timeToX (clip->getPosition().getStart()));
                            const auto x2 = juce::roundToInt (viewB.timeToX (clip->getPosition().getEnd()));
                            row << " " << juce::String ((juce::int64) clip->itemID.getRawID()) << "@" << x1 << "+" << juce::jmax (4, x2 - x1);
                        }

                    rows.add (row);
                };

                for (auto* t : te::getAllTracks (*editB))
                    if ((t->isAudioTrack() || t->isFolderTrack()) && ! viewB.isHiddenByCollapsedGroup (*t) && ! EditViewState::isTrackHidden (*t))
                        add (*t);

                add (*editB->getMasterTrack());
                return rows.joinIntoString ("\n");
            };

            auto shown = [&]
            {
                juce::StringArray rows;

                for (auto& [trackId, clipIds] : view->getShownRows())
                {
                    juce::String row ((juce::int64) trackId);

                    for (auto id : clipIds)
                        if (auto* comp = view->getLane (trackId)->getClipComponent (id))
                            row << " " << juce::String ((juce::int64) id) << "@" << comp->getX() << "+" << comp->getWidth();

                    rows.add (row);
                }

                return rows.joinIntoString ("\n");
            };

            using Zone = ArrangementClip::DragZone;
            const Zone zones[] = { Zone::body, Zone::leftEdge, Zone::rightEdge, Zone::loopEnd, Zone::fadeIn, Zone::fadeOut };
            const char* kinds[] = { "a clip dragged", "a clip moved to another track", "a clip added", "a clip removed", "undone", "redone",
                                    "a track hidden or shown", "the group closed or opened", "a clip looped", "a track added", "a track deleted" };
            juce::Random random (717);
            settle();

            for (int step = 0; step < steps; ++step)
            {
                const int kind = juce::jmin (random.nextInt (17), 11) % 11;    // (drags most often)
                const int pick = random.nextInt (1000), other = random.nextInt (1000);
                const auto zone = zones[random.nextInt (6)];
                const auto delta = (random.nextFloat() - 0.5f) * 8.0f;
                const auto fraction = random.nextFloat();

                auto clipsA = clipsOf (*editA);
                auto tracksA = te::getAudioTracks (*editA);
                auto* clipA = clipsA.isEmpty() ? nullptr : clipsA[pick % clipsA.size()];
                auto* trackA = tracksA.isEmpty() ? nullptr : tracksA[other % tracksA.size()];
                const auto clipId = clipA != nullptr ? clipA->itemID.getRawID() : 0;

                switch (kind)
                {
                    case 0:
                    {
                        // Only a clip that's shown can be dragged
                        auto* trackB = clipA != nullptr ? song.track (engine::OpenSong::idOf (*engine::OpenSong::trackOf (*song.clip (clipId)))) : nullptr;
                        auto* lane = trackB != nullptr ? view->getLane (engine::OpenSong::idOf (*trackB)) : nullptr;
                        auto* comp = lane != nullptr ? lane->getClipComponent (clipId) : nullptr;

                        if (comp == nullptr || (zone == Zone::loopEnd && ! clipA->isLooping())
                             || ((zone == Zone::fadeIn || zone == Zone::fadeOut) && dynamic_cast<te::AudioClipBase*> (clipA) == nullptr))
                            break;

                        // Tracktion's way, as the clip did it on Tracktion's clip
                        auto* nodeA = engine::nodeOf (*clipA);
                        const auto beats = engine::song::beatsOf (*nodeA, *engine::tempoOf (*editA));
                        const auto loop = clipA->getLoopRangeBeats();
                        auto toTime = [&] (double beat) { return engine::toTime (*editA, beat); };
                        editA->getUndoManager().beginNewTransaction ("Edit clip");

                        switch (zone)
                        {
                            case Zone::body:
                                engine::edits::setClipStart (*clipA, toTime (viewB.snapBeat (beats.start + delta, false)), false, true);
                                break;
                            case Zone::leftEdge:
                                engine::edits::setClipStart (*clipA, toTime (juce::jmin (viewB.snapBeat (beats.start + delta, false), beats.end - 1.0 / 16.0)), true, false);
                                break;
                            case Zone::rightEdge:
                            {
                                const auto end = juce::jmax (viewB.snapBeat (beats.end + delta, false), beats.start + 1.0 / 16.0);
                                engine::edits::setClipLength (*clipA, toTime (end) - clipA->getPosition().getStart(), true);
                                break;
                            }
                            case Zone::loopEnd:
                            {
                                const auto handle = beats.start + loop.getLength().inBeats() - beats.offset;
                                const auto length = juce::jmax (1.0 / 16.0, viewB.snapBeat (handle + delta, false) - beats.start + beats.offset);
                                engine::edits::setLoopRangeBeats (*clipA, { loop.getStart(), loop.getStart() + te::BeatDuration::fromBeats (length) });
                                break;
                            }
                            case Zone::fadeIn:
                            case Zone::fadeOut:
                            {
                                auto* ac = dynamic_cast<te::AudioClipBase*> (clipA);
                                const auto len = clipA->getPosition().getLength().inSeconds();
                                const auto x = fraction * (float) comp->getWidth();
                                const auto secs = juce::jlimit (0.0, len, (double) x / comp->getWidth() * len);

                                if (zone == Zone::fadeIn)
                                    engine::edits::setFadeIn (*ac, te::TimeDuration::fromSeconds (secs));
                                else
                                    engine::edits::setFadeOut (*ac, te::TimeDuration::fromSeconds (len - secs));
                                break;
                            }
                        }

                        // The engine's, through the clip on the Arrangement
                        editB->getUndoManager().beginNewTransaction ("Edit clip");
                        comp->startDrag (zone);
                        comp->dragBy (delta, false, fraction * (float) comp->getWidth());
                        ++drags;
                        break;
                    }

                    case 1:
                        if (clipA != nullptr && trackA != nullptr && clipA->getTrack() != trackA)
                        {
                            editA->getUndoManager().beginNewTransaction ("Move clip");
                            engine::edits::moveClip (*clipA, *trackA);
                            editB->getUndoManager().beginNewTransaction ("Move clip");
                            view->moveClipToTrack (clipId, trackA->itemID.getRawID());
                            ++moves;
                        }
                        break;

                    case 2:
                        if (trackA != nullptr)
                            for (auto* e : { editA.get(), editB.get() })
                                if (auto* t = te::findAudioTrackForID (*e, trackA->itemID))
                                {
                                    e->getUndoManager().beginNewTransaction ("Add clip");
                                    const auto t0 = te::TimePosition::fromSeconds (20.0 + other * 0.01);
                                    engine::edits::insertMIDIClip (*t, "new", { t0, t0 + te::TimeDuration::fromSeconds (1.5) });
                                }
                        break;

                    case 3:
                        if (clipA != nullptr)
                            for (auto* e : { editA.get(), editB.get() })
                                if (auto* cl = te::findClipForID (*e, clipA->itemID))
                                {
                                    e->getUndoManager().beginNewTransaction ("Remove clip");
                                    engine::edits::removeClip (*cl);
                                }
                        break;

                    case 4: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 5: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;

                    case 6:
                        if (trackA != nullptr)
                        {
                            const bool hide = ! EditViewState::isTrackHidden (*trackA);
                            EditViewState::setTrackHidden (*trackA, hide);

                            if (auto* n = song.track (trackA->itemID.getRawID()))
                                EditViewState::setTrackHidden (song, *n, hide);
                        }
                        break;

                    case 7:
                        for (auto* t : te::getAllTracks (*editB))
                            if (t->isFolderTrack())
                            {
                                auto& set = viewB.collapsedGroups;
                                if (set.count (t->itemID)) set.erase (t->itemID); else set.insert (t->itemID);
                                viewB.sendChangeMessage();
                                break;
                            }
                        break;

                    case 8:
                        if (clipA != nullptr && clipA->canLoop() && ! clipA->isLooping())
                            for (auto* e : { editA.get(), editB.get() })
                                if (auto* cl = te::findClipForID (*e, clipA->itemID))
                                {
                                    e->getUndoManager().beginNewTransaction ("Loop");
                                    engine::edits::setLoopRangeBeats (*cl, { te::BeatPosition() + cl->getOffsetInBeats(), cl->getLengthInBeats() });
                                }
                        break;

                    case 9:
                        if (tracksA.size() < 8)
                            for (auto* e : { editA.get(), editB.get() })
                            {
                                e->getUndoManager().beginNewTransaction ("Add track");
                                e->ensureNumberOfAudioTracks (te::getAudioTracks (*e).size() + 1);
                            }
                        break;

                    case 10:
                        if (trackA != nullptr && tracksA.size() > 2)
                            for (auto* e : { editA.get(), editB.get() })
                                if (auto* t = te::findTrackForID (*e, trackA->itemID))
                                {
                                    e->getUndoManager().beginNewTransaction ("Delete track");
                                    engine::edits::deleteTrack (t);
                                }
                        break;

                    default: break;
                }

                settle();
                settle();

                const auto want = expected(), got = shown();

                if (want == got)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + want + "\nthe Arrangement:\n" + got;

                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }

            view.reset();
        }

        c.check ("arrangement: shows the rows and clips it showed of Tracktion's tracks and clips through " + juce::String (steps)
                   + " steps (" + juce::String (same) + " the same)", differing == 0, first);
        c.check ("arrangement: clips dragged and moved by id just as by Tracktion's clips (" + juce::String (drags) + " drags, "
                   + juce::String (moves) + " moves to other tracks)", songsDiffer == 0 && drags > 60 && moves > 10, firstSong);
    }

    /** The piano roll, on the song by id, against what it did on Tracktion's clips and notes:
        notes drawn (by clicking and dragging), moved, resized from either end, selected,
        deleted, transposed and quantised, in the clip being edited and in one opened with it,
        with undo and redo, and where every note is drawn. */
    void pianoRollAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("piano roll");
        folder.createDirectory();

        juce::String xml;
        uint64_t idA = 0, idB = 0;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("piano roll.tracktionedit"));
            edit->ensureNumberOfAudioTracks (3);
            auto tracks = te::getAudioTracks (*edit);
            auto beats = [&] (double b) { return engine::toTime (*edit, b); };
            auto a = engine::edits::insertMIDIClip (*tracks[0], "target", { beats (0.0), beats (16.0) });
            auto b = engine::edits::insertMIDIClip (*tracks[1], "other", { beats (4.0), beats (12.0) });
            auto l = engine::edits::insertMIDIClip (*tracks[2], "looped", { beats (8.0), beats (14.0) });
            juce::Random random (31);

            for (auto* clip : { a.get(), b.get(), l.get() })
                for (int i = 0; i < 6; ++i)
                    engine::edits::addNote (*clip, { 50 + random.nextInt (20), random.nextInt (24) * 0.25, 0.25 + random.nextInt (6) * 0.25, 60 + random.nextInt (60), 0 });

            engine::edits::setLoopRangeBeats (*l, { te::BeatPosition(), te::BeatPosition::fromBeats (2.0) });
            idA = a->itemID.getRawID();
            idB = b->itemID.getRawID();
            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, songsDiffer = 0, drawn = 0, drags = 0, steps = 600;
        bool detailOpens = false, detailLetsGo = false;
        juce::String first, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selB (*editB);
            EditViewState viewB (*editB, selB);
            auto roll = std::make_unique<PianoRoll> (viewB, idA);
            roll->setSize (1000, 600);
            roll->setView ({ 100.0, 0.0, 624.0f });     // 100 px a beat from beat 0; note 60 at y = 180
            constexpr float keysW = 56.0f, keyH = 12.0f;
            const int notesBottom = 600 - roll->getLane().getHeight();
            auto xOf = [&] (double beat) { return keysW + (float) beat * 100.0f; };
            auto yOf = [&] (int pitch) { return (float) (127 - pitch) * keyH - 624.0f; };

            // Tracktion's way: its clips and notes, edited as the piano roll did through the engine's edits
            auto clipA = [&] (uint64_t id) { return dynamic_cast<te::MidiClip*> (te::findClipForID (*editA, te::EditItemID::fromRawID (id))); };
            std::vector<uint64_t> editedA { idA };
            std::vector<juce::ValueTree> selectedA;
            double lastLength = 0.0, grid = 0.25;

            auto contentStart = [] (te::Clip& cl) { return cl.getStartBeat().inBeats() - cl.getOffsetInBeats().inBeats(); };
            auto shiftA = [&] (uint64_t id) { return contentStart (*clipA (id)) - contentStart (*clipA (idA)); };
            auto noteOf = [&] (const juce::ValueTree& v, uint64_t& owner) -> te::MidiNote*
            {
                for (auto id : editedA)
                    if (auto* cl = clipA (id))
                        for (auto* n : cl->getSequence().getNotes())
                            if (n->state == v)
                                return owner = id, n;

                return owner = 0, nullptr;
            };
            // A clip's notes in the order the song keeps them (its take's), as Tracktion has them
            auto notesInOrder = [&] (uint64_t id)
            {
                std::vector<te::MidiNote*> notes;
                auto* cl = clipA (id);
                auto& list = cl->getSequence();

                for (auto child : list.state)
                    for (auto* n : list.getNotes())
                        if (n->state == child)
                            notes.push_back (n);

                return notes;
            };
            auto rectOf = [&] (te::MidiNote& n, double shift)
            {
                auto x1 = xOf (n.getStartBeat().inBeats() + shift), x2 = xOf (n.getStartBeat().inBeats() + shift + n.getLengthBeats().inBeats());
                return juce::Rectangle<float> (x1, yOf (n.getNoteNumber()) + 0.5f, juce::jmax (3.0f, x2 - x1), keyH - 1.0f);
            };
            auto isSelectedA = [&] (const juce::ValueTree& v) { return std::find (selectedA.begin(), selectedA.end(), v) != selectedA.end(); };
            auto pruneA = [&]
            {
                selectedA.erase (std::remove_if (selectedA.begin(), selectedA.end(), [&] (auto& v) { uint64_t o; return noteOf (v, o) == nullptr; }),
                                 selectedA.end());
            };
            // The note a click lands on: the target's first, and in each clip the last drawn
            auto hitA = [&] (juce::Point<float> p) -> std::pair<uint64_t, te::MidiNote*>
            {
                for (auto id : editedA)
                {
                    auto notes = notesInOrder (id);

                    for (auto it = notes.rbegin(); it != notes.rend(); ++it)
                        if (rectOf (**it, shiftA (id)).contains (p))
                            return { id, *it };
                }

                return { 0, nullptr };
            };
            auto snapDelta = [&] (double start, double delta) { return start + std::round (delta / grid) * grid; };

            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (10); };
            auto source = juce::Desktop::getInstance().getMainMouseSource();
            auto event = [&] (juce::Point<float> p, juce::Point<float> down, juce::ModifierKeys m)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (source, p, m, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, roll.get(), roll.get(), now, down, now, 1, false);
            };
            auto gesture = [&] (juce::Point<float> from, juce::Point<float> to, juce::ModifierKeys extra)
            {
                const auto mods = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier).withFlags (extra.getRawFlags());
                roll->mouseDown (event (from, from, mods));
                roll->mouseDrag (event (from, from, mods));
                roll->mouseDrag (event (to, from, mods));
                roll->mouseUp (event (to, from, {}));
            };

            // What each shows: every note of the clips open where it's drawn, and which are selected
            auto expected = [&]
            {
                juce::StringArray out;

                for (auto id : editedA)
                    if (clipA (id) != nullptr)
                        for (auto* n : notesInOrder (id))
                        {
                            auto r = rectOf (*n, shiftA (id));
                            out.add (juce::String ((juce::int64) id) + " " + juce::String (r.getX(), 2) + "," + juce::String (r.getY(), 2) + " "
                                     + juce::String (r.getWidth(), 2) + (isSelectedA (n->state) ? " selected" : ""));
                        }

                return out.joinIntoString ("\n");
            };
            auto shown = [&]
            {
                juce::StringArray out;
                auto& sel = roll->getSelectedNotes();

                for (auto id : roll->getEditedClips())
                    for (auto* n : roll->notesOf (id))
                    {
                        auto r = roll->getNoteBounds (*n);
                        out.add (juce::String ((juce::int64) id) + " " + juce::String (r.getX(), 2) + "," + juce::String (r.getY(), 2) + " "
                                 + juce::String (r.getWidth(), 2) + (std::find (sel.begin(), sel.end(), n) != sel.end() ? " selected" : ""));
                    }

                return out.joinIntoString ("\n");
            };

            const char* kinds[] = { "a note drawn", "notes dragged", "a note shift-clicked", "a note double-clicked away",
                                    "the selection deleted", "transposed", "all selected", "quantised", "undone", "redone",
                                    "a clip opened with it or closed", "the other clip moved", "the grid changed" };
            juce::Random random (4242);
            settle();

            for (int step = 0; step < steps; ++step)
            {
                const int r = random.nextInt (20);
                const int kind = r < 13 ? r : r < 17 ? 1 : 0;      // (drags and new notes most often)
                const auto shiftKey = random.nextInt (4) == 0;
                const auto cmd = random.nextInt (6) == 0;
                const auto dxBeats = (random.nextFloat() - 0.5f) * 3.0f;
                const auto dy = (random.nextFloat() - 0.5f) * 80.0f;
                const auto where = random.nextInt (3);     // a note's middle, its end or its start

                // A note to click on, picked from what Tracktion has
                std::vector<std::pair<uint64_t, te::MidiNote*>> all;
                for (auto id : editedA)
                    for (auto* n : notesInOrder (id))
                        all.push_back ({ id, n });

                auto pick = all.empty() ? std::pair<uint64_t, te::MidiNote*> { 0, nullptr } : all[(size_t) random.nextInt ((int) all.size())];
                auto pointOn = [&] (te::MidiNote& n, uint64_t id)
                {
                    auto r = rectOf (n, shiftA (id));
                    const auto x = where == 1 ? r.getRight() - 1.0f : where == 2 && r.getWidth() >= 9.0f ? r.getX() + 1.0f : r.getCentreX();
                    return juce::Point<float> (x, r.getCentreY()).roundToInt().toFloat();     // the mouse moves in whole pixels
                };
                auto onScreen = [&] (juce::Point<float> p) { return p.x >= keysW + 1.0f && p.x < 999.0f && p.y >= 0.0f && p.y < (float) notesBottom; };

                switch (kind)
                {
                    case 0:     // click an empty place and drag out a new note
                    {
                        const auto p = juce::Point<float> (xOf (random.nextInt (64) * 0.125) + 3.0f, yOf (48 + random.nextInt (24)) + 6.0f).roundToInt().toFloat();

                        if (! onScreen (p) || hitA (p).second != nullptr)
                            break;

                        const auto to = p.translated ((float) juce::roundToInt (dxBeats * 100.0f), 0.0f);
                        const auto start = std::floor (((p.x - keysW) / 100.0) / grid) * grid;
                        const auto pitch = juce::jlimit (0, 127, 127 - (int) std::floor ((p.y + 624.0f) / keyH));
                        const auto length = lastLength > 0.0 ? lastLength : grid;

                        editA->getUndoManager().beginNewTransaction ("Edit notes");
                        auto* n = engine::edits::addNote (*clipA (idA), { pitch, start, length, 100, 0 });

                        if (n == nullptr)
                            break;

                        // Dragged out from the note as it's kept
                        selectedA = { n->state };
                        const auto delta = (to.x - p.x) / 100.0;
                        const auto kept = n->getStartBeat().inBeats(), keptLength = n->getLengthBeats().inBeats();
                        const auto end = cmd ? kept + keptLength + delta : snapDelta (kept + keptLength, delta);
                        lastLength = juce::jmax (1.0 / 64.0, end - kept);
                        engine::edits::setNote (*clipA (idA), *n, pitch, kept, lastLength);

                        gesture (p, to, cmd ? juce::ModifierKeys::commandModifier : 0);
                        ++drawn;
                        break;
                    }

                    case 1:     // press on a note and drag: move or resize what's selected
                    case 2:     // or shift-click it, to add it to the selection or take it out
                    {
                        if (pick.second == nullptr)
                            break;

                        const auto p = pointOn (*pick.second, pick.first);
                        auto [owner, hit] = hitA (p);

                        if (! onScreen (p) || hit == nullptr)
                            break;

                        const bool shift = kind == 2 || shiftKey;
                        const auto to = kind == 2 ? p : p.translated ((float) juce::roundToInt (dxBeats * 100.0f), (float) juce::roundToInt (dy));
                        editA->getUndoManager().beginNewTransaction ("Edit notes");

                        if (shift)
                        {
                            if (isSelectedA (hit->state)) selectedA.erase (std::find (selectedA.begin(), selectedA.end(), hit->state));
                            else selectedA.push_back (hit->state);
                        }
                        else if (! isSelectedA (hit->state))
                        {
                            selectedA = { hit->state };
                        }

                        auto r = rectOf (*hit, shiftA (owner));
                        auto handle = juce::jlimit (3.0f, 8.0f, r.getWidth() / 3.0f);
                        const int mode = p.x >= r.getRight() - handle ? 1 : (r.getWidth() >= 9.0f && p.x < r.getX() + handle) ? 2 : 0;

                        struct Start { juce::ValueTree v; double start, length; int pitch; };
                        std::vector<Start> starts;
                        for (auto& v : selectedA)
                        {
                            uint64_t o;
                            if (auto* n = noteOf (v, o))
                                starts.push_back ({ v, n->getStartBeat().inBeats(), n->getLengthBeats().inBeats(), n->getNoteNumber() });
                        }

                        const auto delta = (to.x - p.x) / 100.0;
                        const auto deltaNotes = -juce::roundToInt ((to.y - p.y) / keyH);
                        auto snapped = [&] (double from) { return cmd ? from + delta : snapDelta (from, delta); };

                        for (auto& st : starts)
                        {
                            uint64_t o;
                            auto* n = noteOf (st.v, o);

                            if (n == nullptr)
                                continue;

                            if (mode == 0)
                            {
                                engine::edits::setNote (*clipA (o), *n, juce::jlimit (0, 127, st.pitch + deltaNotes), juce::jmax (0.0, snapped (st.start)), st.length);
                            }
                            else if (mode == 2)
                            {
                                const auto end = st.start + st.length;
                                const auto ns = juce::jlimit (0.0, end - 1.0 / 64.0, snapped (st.start));
                                engine::edits::setNote (*clipA (o), *n, n->getNoteNumber(), ns, end - ns);
                                lastLength = end - ns;
                            }
                            else
                            {
                                const auto len = juce::jmax (1.0 / 64.0, snapped (st.start + st.length) - st.start);
                                engine::edits::setNote (*clipA (o), *n, n->getNoteNumber(), st.start, len);
                                lastLength = len;
                            }
                        }

                        gesture (p, to, (shift ? juce::ModifierKeys::shiftModifier : 0) | (cmd ? juce::ModifierKeys::commandModifier : 0));
                        ++drags;
                        break;
                    }

                    case 3:
                    {
                        if (pick.second == nullptr)
                            break;

                        const auto p = pointOn (*pick.second, pick.first);
                        auto [owner, hit] = hitA (p);

                        if (! onScreen (p) || hit == nullptr)
                            break;

                        editA->getUndoManager().beginNewTransaction ("Delete note");
                        engine::edits::removeNote (*clipA (owner), *hit);
                        roll->mouseDoubleClick (event (p, p, juce::ModifierKeys::leftButtonModifier));
                        break;
                    }

                    case 4:
                    {
                        editA->getUndoManager().beginNewTransaction ("Delete notes");

                        for (auto& v : std::exchange (selectedA, {}))
                        {
                            uint64_t o;
                            if (auto* n = noteOf (v, o))
                                engine::edits::removeNote (*clipA (o), *n);
                        }

                        roll->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
                        break;
                    }

                    case 5:
                    {
                        const auto delta = (shiftKey ? 12 : 1) * (dy > 0 ? 1 : -1);
                        editA->getUndoManager().beginNewTransaction ("Transpose");

                        for (auto& v : selectedA)
                        {
                            uint64_t o;
                            if (auto* n = noteOf (v, o))
                                engine::edits::setNote (*clipA (o), *n, n->getNoteNumber() + delta, n->getStartBeat().inBeats(), n->getLengthBeats().inBeats());
                        }

                        roll->keyPressed (juce::KeyPress (dy > 0 ? juce::KeyPress::upKey : juce::KeyPress::downKey,
                                                          shiftKey ? juce::ModifierKeys::shiftModifier : juce::ModifierKeys(), 0));
                        break;
                    }

                    case 6:
                        selectedA.clear();
                        for (auto& [id, n] : all)
                            selectedA.push_back (n->state);
                        roll->keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0));
                        break;

                    case 7:
                    {
                        std::vector<juce::ValueTree> notes = selectedA;

                        if (notes.empty())
                            for (auto& [id, n] : all)
                                notes.push_back (n->state);

                        editA->getUndoManager().beginNewTransaction ("Quantise");

                        for (auto& v : notes)
                        {
                            uint64_t o;
                            if (auto* n = noteOf (v, o))
                            {
                                const auto shift = shiftA (o);
                                const auto st = juce::jmax (0.0, std::round ((n->getStartBeat().inBeats() + shift) / grid) * grid - shift);
                                engine::edits::setNote (*clipA (o), *n, n->getNoteNumber(), st, n->getLengthBeats().inBeats());
                            }
                        }

                        roll->keyPressed (juce::KeyPress ('q'));
                        break;
                    }

                    case 8: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 9: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;

                    case 10:
                        if (editedA.size() == 1) editedA.push_back (idB); else editedA = { idA };
                        roll->setOtherEditedClips (editedA);
                        break;

                    case 11:
                    {
                        const auto beat = 2.0 + random.nextInt (16) * 0.5;

                        for (auto* e : { editA.get(), editB.get() })
                            if (auto* cl = te::findClipForID (*e, te::EditItemID::fromRawID (idB)))
                            {
                                e->getUndoManager().beginNewTransaction ("Move clip");
                                engine::edits::setClipStart (*cl, engine::toTime (*e, beat), false, true);
                            }
                        break;
                    }

                    case 12:
                    {
                        const double grids[] = { 0.125, 0.25, 0.5, 1.0 };
                        grid = grids[random.nextInt (4)];
                        roll->gridOverride = grid;
                        break;
                    }

                    default: break;
                }

                pruneA();
                settle();

                const auto want = expected(), got = shown();

                if (want == got)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + want + "\nthe piano roll:\n" + got;

                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }

            roll.reset();

            // The detail view opens the clip selected, by id, with the MIDI clips selected with it,
            // and lets go of it when it leaves the song
            {
                DetailView detail (viewB);
                detail.setSize (1000, 600);
                auto& sel = selB.getSelection();
                sel.selectOnly ({ { engine::Selection::Kind::clip, idA }, { engine::Selection::Kind::clip, idB } });
                settle();
                auto* opened = detail.getPianoRoll();
                const auto edited = opened != nullptr ? opened->getEditedClips() : std::vector<uint64_t> {};
                detailOpens = edited == std::vector<uint64_t> { idA, idB };

                editB->getUndoManager().beginNewTransaction ("Remove clip");
                engine::edits::removeClip (*te::findClipForID (*editB, te::EditItemID::fromRawID (idA)));
                settle();
                settle();
                detailLetsGo = detail.getPianoRoll() == nullptr || detail.getPianoRoll()->getClipId() != idA;
            }
        }

        c.check ("piano roll: the detail view opens the clip selected by id, with the MIDI clip selected with it, and closes it when it's removed",
                 detailOpens && detailLetsGo);
        c.check ("piano roll: draws and selects the notes it did of Tracktion's notes through " + juce::String (steps)
                   + " steps (" + juce::String (same) + " the same)", differing == 0, first);
        c.check ("piano roll: notes drawn, dragged, deleted, transposed and quantised on the song just as on Tracktion's clips ("
                   + juce::String (drawn) + " drawn, " + juce::String (drags) + " drags)", songsDiffer == 0 && drawn > 20 && drags > 60, firstSong);
    }

    /** The audio clip's editors, on the song by id, against what they showed and did on
        Tracktion's clip: the panel's gain, transpose, following the tempo, reversing, looping
        and warp markers, kept up with changes from anywhere (undo, redo, another view), and
        the clips the selection editor draws of the clip's track. */
    void audioEditorsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("audio editors");
        folder.createDirectory();
        auto sine = folder.getChildFile ("sine.wav");
        writeSine (sine, 8.0);

        juce::String xml;
        uint64_t idX = 0;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("audio editors.tracktionedit"));
            edit->ensureNumberOfAudioTracks (2);
            auto tracks = te::getAudioTracks (*edit);
            auto add = [&] (te::AudioTrack& t, double from, double to)
            {
                return t.insertWaveClip ("audio", sine, { { te::TimePosition::fromSeconds (from), te::TimePosition::fromSeconds (to) }, te::TimeDuration() }, false);
            };

            idX = add (*tracks[0], 0.0, 4.0)->itemID.getRawID();
            add (*tracks[0], 4.0, 7.0);
            add (*tracks[0], 9.0, 11.0);
            add (*tracks[1], 1.0, 3.0);
            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, songsDiffer = 0, steps = 300;
        juce::String first, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selB (*editB);
            EditViewState viewB (*editB, selB);
            auto panel = std::make_unique<AudioClipPanel> (viewB, idX);
            panel->setSize (1000, 400);
            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (20); };
            auto clipOf = [] (te::Edit& e, uint64_t id) { return dynamic_cast<te::AudioClipBase*> (te::findClipForID (e, te::EditItemID::fromRawID (id))); };
            const auto span = clipOf (*editA, idX)->getEditTimeRange();

            // What the panel showed of Tracktion's clip, and the clips its selection editor drew
            auto expected = [&]
            {
                auto* x = clipOf (*editA, idX);

                if (x == nullptr)
                    return juce::String ("(gone)");

                const bool warpEditor = x->getWarpTime();
                juce::String controls = juce::String (juce::jlimit (-48.0, 24.0, (double) x->getGainDB()) + 0.0, 1) + " dB, "
                    + juce::String (juce::jlimit (-24.0, 24.0, (double) x->getPitchChange()) + 0.0, 0) + " st"     // (no "-0")
                    + (x->getAutoTempo() ? ", follows tempo" : "") + (x->getWarpTime() ? ", warp markers" : "")
                    + (x->getIsReversed() ? ", reversed" : "") + (x->isLooping() ? ", loops" : "")
                    + (warpEditor ? ", warp editor" : ", selection editor");

                juce::StringArray drawn;
                if (auto* ct = x->getClipTrack())
                    for (auto* cl : ct->getClips())
                        if (dynamic_cast<te::AudioClipBase*> (cl) != nullptr && cl->getEditTimeRange().overlaps (span))
                            drawn.add (juce::String ((juce::int64) cl->itemID.getRawID()));

                return controls + "\n" + drawn.joinIntoString (" ");
            };
            auto shown = [&]
            {
                if (viewB.song().clip (idX) == nullptr)
                    return juce::String ("(gone)");

                auto& sel = panel->getSelectionEditor();
                sel.setSize (800, 300);
                sel.createComponentSnapshot (sel.getLocalBounds());    // drawn, to see which clips it draws

                juce::StringArray drawn;
                for (auto id : sel.getDrawnClips())
                    drawn.add (juce::String ((juce::int64) id));

                return panel->describeControls() + "\n" + drawn.joinIntoString (" ");
            };

            const char* kinds[] = { "gain turned", "transposed", "follow tempo switched", "reversed or not", "looped or not",
                                    "warp markers switched", "undone", "redone", "gain changed elsewhere", "split elsewhere" };
            juce::Random random (99);
            settle();

            for (int step = 0; step < steps; ++step)
            {
                const int kind = random.nextInt (10);
                const auto amount = random.nextFloat();
                auto* a = clipOf (*editA, idX);

                if (a == nullptr && kind < 6)
                    continue;

                switch (kind)
                {
                    case 0:
                    {
                        const auto db = std::round ((-48.0 + amount * 72.0) * 10.0) / 10.0;
                        editA->getUndoManager().beginNewTransaction ("Clip gain");
                        engine::edits::setClipGain (*a, (float) db);
                        panel->setGain (db);
                        break;
                    }
                    case 1:
                    {
                        const auto st = std::round (-24.0 + amount * 48.0);
                        editA->getUndoManager().beginNewTransaction ("Transpose clip");
                        engine::edits::setPitchChange (*a, (float) st);
                        panel->setPitch (st);
                        break;
                    }
                    case 2:
                    {
                        const bool on = ! a->getAutoTempo();
                        editA->getUndoManager().beginNewTransaction ("Follow tempo");
                        engine::edits::setAutoTempo (*a, on);
                        panel->setFollowsTempo (on);
                        break;
                    }
                    case 3:
                    {
                        const bool on = ! a->getIsReversed();
                        editA->getUndoManager().beginNewTransaction ("Reverse clip");
                        engine::edits::setReversed (*a, on);
                        panel->setReversed (on);
                        break;
                    }
                    case 4:
                    {
                        const bool on = ! a->isLooping();
                        editA->getUndoManager().beginNewTransaction ("Loop clip");

                        if (on)
                        {
                            const auto b = engine::song::beatsOf (*engine::nodeOf (*a), *engine::tempoOf (*editA));
                            engine::edits::setLoopRangeBeats (*a, { te::BeatPosition::fromBeats (b.offset), te::BeatDuration::fromBeats (b.end - b.start) });
                        }
                        else
                        {
                            engine::edits::disableLooping (*a);
                        }

                        panel->setLooping (on);
                        break;
                    }
                    case 5:
                    {
                        const bool on = ! a->getWarpTime();
                        editA->getUndoManager().beginNewTransaction ("Warp markers");
                        a->setWarpTime (on);
                        panel->setWarpMarkers (on);
                        break;
                    }
                    case 6: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 7: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;
                    case 8:
                        for (auto* e : { editA.get(), editB.get() })
                            if (auto* cl = clipOf (*e, idX))
                            {
                                e->getUndoManager().beginNewTransaction ("Gain");
                                engine::edits::setClipGain (*cl, (float) std::round (-20.0 + amount * 30.0));
                            }
                        break;
                    case 9:
                    {
                        const int which = random.nextInt (100);

                        for (auto* e : { editA.get(), editB.get() })
                            if (auto* t = te::getAudioTracks (*e)[0]; t != nullptr && t->getClips().size() < 8)
                                if (auto* cl = t->getClips()[which % t->getClips().size()])
                                {
                                    e->getUndoManager().beginNewTransaction ("Split");
                                    engine::edits::splitClip (*cl, cl->getPosition().getStart() + cl->getPosition().getLength() * 0.5);
                                }
                        break;
                    }
                    default: break;
                }

                settle();
                const auto want = expected(), got = shown();

                if (want == got)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + want + "\nthe panel:\n" + got;

                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }

            panel.reset();
        }

        c.check ("audio editors: the panel and selection editor show what they showed of Tracktion's clip through " + juce::String (steps)
                   + " steps (" + juce::String (same) + " the same)", differing == 0, first);
        c.check ("audio editors: the panel's settings change the song just as Tracktion's clip did", songsDiffer == 0, firstSong);
    }

    /** The automation lane and take lanes, on the song by id, against what they showed and did
        on Tracktion's track: points added, dragged, deleted and cleared from the lane, takes
        used whole, comped in part and deleted from their lanes, with undo and redo between. */
    void automationAndTakeLanesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("automation and take lanes");
        folder.createDirectory();
        juce::File files[3];

        for (int i = 0; i < 3; ++i)
            writeSine (files[i] = folder.getChildFile ("take " + juce::String (i + 1) + ".wav"), 6.0);

        juce::String xml;
        uint64_t autoTrack = 0, takeTrack = 0;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("automation and take lanes.tracktionedit"));
            edit->ensureNumberOfAudioTracks (2);
            auto tracks = te::getAudioTracks (*edit);
            autoTrack = tracks[0]->itemID.getRawID();
            takeTrack = tracks[1]->itemID.getRawID();

            // Two passes over the same bars (two lanes) and one further on
            auto at = [] (double s, double l) { return te::TimeRange (te::TimePosition::fromSeconds (s), te::TimeDuration::fromSeconds (l)); };
            Takes::addTake (*tracks[1], files[0], at (2.0, 4.0), te::TimeDuration());
            Takes::addTake (*tracks[1], files[1], at (2.0, 4.0), te::TimeDuration());
            Takes::addTake (*tracks[1], files[2], at (8.0, 3.0), te::TimeDuration::fromSeconds (1.0));
            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, songsDiffer = 0, added = 0, dragged = 0, deleted = 0, comped = 0, steps = 400;
        juce::String first, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selA (*editA), selB (*editB);
            EditViewState viewA (*editA, selA), viewB (*editB, selB);
            auto trackA = [&] (uint64_t id) { return dynamic_cast<te::AudioTrack*> (te::findTrackForID (*editA, te::EditItemID::fromRawID (id))); };
            auto* volA = Mixing::findVolume (*trackA (autoTrack))->volParam.get();
            auto* volB = Mixing::findVolume (*dynamic_cast<te::AudioTrack*> (te::findTrackForID (*editB, te::EditItemID::fromRawID (autoTrack))))->volParam.get();
            viewB.automationLanes[te::EditItemID::fromRawID (autoTrack)] = EditViewState::choiceOf (*volB);

            const int width = 1000, height = EditViewState::automationLaneHeight;
            auto lane = std::make_unique<AutomationLane> (viewB, autoTrack);
            auto header = std::make_unique<AutomationLaneHeader> (viewB, autoTrack);
            lane->setSize (width, height);
            std::vector<std::unique_ptr<Takes::Lane>> takeLanes;
            auto makeTakeLanes = [&]
            {
                takeLanes.clear();

                for (int i = 0, n = Takes::getNumLanes (viewB.song(), takeTrack); i < n; ++i)
                {
                    takeLanes.push_back (std::make_unique<Takes::Lane> (viewB, takeTrack, i));
                    takeLanes.back()->setSize (width, EditViewState::takeLaneHeight);
                }
            };

            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (10); };

            // Tracktion's way: what the lane did on Tracktion's curve
            auto& curveA = volA->getCurve();
            const auto area = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.0f, 5.0f);
            auto valueToY = [&] (float v)
            {
                auto r = volA->getValueRange();
                auto norm = r.getLength() > 0.0f ? (v - r.getStart()) / r.getLength() : 0.0f;
                return area.getBottom() - juce::jlimit (0.0f, 1.0f, norm) * area.getHeight();
            };
            auto yToValue = [&] (float y)
            {
                auto r = volA->getValueRange();
                return r.getStart() + juce::jlimit (0.0f, 1.0f, (area.getBottom() - y) / area.getHeight()) * r.getLength();
            };
            auto pointA = [&] (int i) { return juce::Point<float> (viewA.timeToX (curveA.getPointTime (i)), valueToY (curveA.getPointValue (i))); };
            auto nearA = [&] (juce::Point<float> p)
            {
                for (int i = curveA.getNumPoints(); --i >= 0;)
                    if (pointA (i).getDistanceFrom (p) < 6.0f)
                        return i;

                return -1;
            };
            auto timeAt = [&] (int x) { return viewA.beatToTime (viewA.snapBeat (viewA.xToBeat ((float) x), false)); };

            auto source = juce::Desktop::getInstance().getMainMouseSource();
            auto event = [&] (juce::Point<float> p, juce::Point<float> down, juce::ModifierKeys m, int clicks = 1)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (source, p, m, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, lane.get(), lane.get(), now, down, now, clicks, false);
            };
            const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);

            // What each shows: the lane's points where they're drawn, and each take lane's takes and the parts in use
            auto expected = [&]
            {
                juce::StringArray out;

                for (int i = 0; i < curveA.getNumPoints(); ++i)
                    out.add (juce::String (pointA (i).x, 2) + "," + juce::String (pointA (i).y, 2));

                auto* t = trackA (takeTrack);
                auto takes = Takes::getTakes (*t);
                int numLanes = 0;
                auto laneOf = Takes::packLanes (takes, numLanes);

                for (int l = 0; l < numLanes; ++l)
                {
                    juce::String line ("lane " + juce::String (l) + ":");

                    for (size_t k = 0; k < takes.size(); ++k)
                        if (laneOf[k] == l)
                        {
                            line << " " << takes[k].number;

                            for (auto r : Takes::getUsedRanges (*t, takes[k]))
                                line << " [" << juce::String (r.getStart().inSeconds(), 3) << "-" << juce::String (r.getEnd().inSeconds(), 3) << "]";
                        }

                    out.add (line);
                }

                return out.joinIntoString ("\n");
            };
            auto shown = [&]
            {
                juce::StringArray out;

                for (auto p : lane->getPointPositions())
                    out.add (juce::String (p.x, 2) + "," + juce::String (p.y, 2));

                for (size_t l = 0; l < takeLanes.size(); ++l)
                {
                    juce::String line ("lane " + juce::String ((int) l) + ":");

                    for (auto& [number, used] : takeLanes[l]->describe())
                    {
                        line << " " << number;

                        for (auto r : used)
                            line << " [" << juce::String (r.getStart().inSeconds(), 3) << "-" << juce::String (r.getEnd().inSeconds(), 3) << "]";
                    }

                    out.add (line);
                }

                return out.joinIntoString ("\n");
            };

            const char* kinds[] = { "point added", "point dragged", "point deleted", "cleared", "take used", "take comped",
                                    "take deleted", "unused takes deleted", "undone", "redone" };
            const int weights[] = { 4, 4, 2, 1, 2, 3, 1, 1, 2, 2 };
            juce::Random random (4242);
            makeTakeLanes();
            settle();

            for (int step = 0; step < steps; ++step)
            {
                int pick = random.nextInt (22), kind = 0;
                while (pick >= weights[kind]) pick -= weights[kind++];

                const int x1 = 20 + random.nextInt (width - 40), y1 = 6 + random.nextInt (height - 12);
                const int x2 = 20 + random.nextInt (width - 40), y2 = 6 + random.nextInt (height - 12);
                const int which = random.nextInt (100);
                const double r1 = random.nextDouble(), r2 = random.nextDouble();

                switch (kind)
                {
                    case 0:     // a click, then a drag, where there's no point
                    case 1:     // a drag from a point
                    {
                        juce::Point<float> from ((float) x1, (float) y1);

                        if (kind == 1)
                        {
                            if (curveA.getNumPoints() == 0)
                                continue;

                            from = pointA (which % curveA.getNumPoints());
                        }
                        else if (nearA (from) >= 0)
                            continue;

                        const juce::Point<float> to ((float) x2, (float) y2);

                        // Tracktion's way
                        editA->getUndoManager().beginNewTransaction ("Edit automation");
                        int index = nearA (from);

                        if (index < 0)
                            index = engine::edits::addPoint (curveA, timeAt ((int) from.x), yToValue ((float) (int) from.y), 0.0f);

                        index = engine::edits::movePoint (curveA, *volA, index, timeAt ((int) to.x), yToValue ((float) (int) to.y), false);

                        // The lane's
                        lane->mouseDown (event (from, from, left));
                        lane->mouseDrag (event (to, from, left));
                        lane->mouseUp (event (to, from, {}));
                        ++(kind == 0 ? added : dragged);
                        break;
                    }
                    case 2:
                    {
                        if (curveA.getNumPoints() == 0)
                            continue;

                        const auto at = pointA (which % curveA.getNumPoints());
                        const int index = nearA (at);

                        // The last point takes the curve away, and Tracktion keeps the value its
                        // parameter last read from it, which it reads when it gets round to it:
                        // both brought up to date at the playhead first, to compare like with like
                        if (curveA.getNumPoints() == 1)
                        {
                            volA->updateToFollowCurve (te::TimePosition());
                            volB->updateToFollowCurve (te::TimePosition());
                        }

                        editA->getUndoManager().beginNewTransaction ("Delete automation point");
                        engine::edits::removePoint (curveA, index);

                        lane->mouseDoubleClick (event (at, at, left, 2));
                        ++deleted;
                        break;
                    }
                    case 3:
                        editA->getUndoManager().beginNewTransaction ("Clear automation");
                        engine::edits::clearPoints (curveA);
                        header->clear();
                        break;

                    case 4:
                    case 5:
                    {
                        auto takes = Takes::getTakes (*trackA (takeTrack));

                        if (takes.empty())
                            continue;

                        const auto& take = takes[(size_t) (which % (int) takes.size())];
                        std::optional<te::TimeRange> range;

                        if (kind == 5)
                        {
                            const auto s = take.range.getStart().inSeconds(), l = take.range.getLength().inSeconds();
                            const auto a = std::round ((s + r1 * l) * 4.0) / 4.0, b = std::round ((s + r2 * l) * 4.0) / 4.0;

                            if (std::abs (a - b) < 0.25)
                                continue;

                            range = te::TimeRange (te::TimePosition::fromSeconds (std::min (a, b)), te::TimePosition::fromSeconds (std::max (a, b)));
                            editA->getUndoManager().beginNewTransaction ("Comp Take " + juce::String (take.number));
                            Takes::comp (*trackA (takeTrack), take, *range, &selA);
                            ++comped;
                        }
                        else
                        {
                            editA->getUndoManager().beginNewTransaction ("Use Take " + juce::String (take.number));
                            Takes::useWholeTake (*trackA (takeTrack), take, &selA);
                        }

                        for (auto& l : takeLanes)      // (only the lane it's in has it)
                            l->use (take.number, range);
                        break;
                    }
                    case 6:
                    {
                        auto takes = Takes::getTakes (*trackA (takeTrack));

                        if (takes.size() < 3 || takeLanes.empty())    // (kept to comp, mostly)
                            continue;

                        const auto& take = takes[(size_t) (which % (int) takes.size())];
                        editA->getUndoManager().beginNewTransaction ("Delete take");
                        Takes::removeTake (*trackA (takeTrack), take);
                        takeLanes.front()->deleteTake (take.number);
                        break;
                    }
                    case 7:
                    {
                        if (takeLanes.empty())
                            continue;

                        auto unused = Takes::getUnusedTakes (*trackA (takeTrack));

                        if (unused.size() >= Takes::getTakes (*trackA (takeTrack)).size() - 1)
                            continue;

                        if (! unused.empty())
                            editA->getUndoManager().beginNewTransaction ("Delete unused takes");

                        for (auto& u : unused)
                            Takes::removeTake (*trackA (takeTrack), u);

                        takeLanes.front()->deleteUnusedTakes();
                        break;
                    }
                    case 8: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 9: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;
                    default: break;
                }

                settle();
                makeTakeLanes();

                // Tracktion writes the value its volume reads from the curve back to the device when
                // it gets round to it (its reader catches up on a timer): both brought up to date at the
                // playhead once it has, to compare like with like
                juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
                volA->updateToFollowCurve (te::TimePosition());
                volB->updateToFollowCurve (te::TimePosition());
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                const auto want = expected(), got = shown();

                if (want == got)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + want + "\nthe lanes:\n" + got;

                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }

            takeLanes.clear();
            header.reset();
            lane.reset();
        }

        c.check ("automation and take lanes: the automation lane and take lanes show what they showed of Tracktion's track through " + juce::String (steps)
                   + " steps (" + juce::String (same) + " the same)", differing == 0, first);
        c.check ("automation and take lanes: points added, dragged and deleted, and takes used, comped and deleted, change the song just as Tracktion's way did ("
                   + juce::String (added) + " added, " + juce::String (dragged) + " dragged, " + juce::String (deleted) + " deleted, "
                   + juce::String (comped) + " comped)", songsDiffer == 0 && added > 30 && dragged > 30 && comped > 15, firstSong);
    }

    /** The comments, on the song by id, against what they showed and did on Tracktion's edit:
        notes marked across a track in the arrangement, added to a clip, resolved, reopened and
        deleted from the book, its pages turned, resolved notes shown and hidden, tracks renamed
        elsewhere, with undo and redo between. */
    void commentsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("comments");
        folder.createDirectory();

        juce::String xml;
        uint64_t trackIds[2] {}, clipId = 0;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("comments.tracktionedit"));
            edit->ensureNumberOfAudioTracks (2);
            auto tracks = te::getAudioTracks (*edit);
            tracks[0]->setName ("Drums");
            tracks[1]->setName ("Vox");
            trackIds[0] = tracks[0]->itemID.getRawID();
            trackIds[1] = tracks[1]->itemID.getRawID();
            clipId = tracks[1]->insertMIDIClip ("verse", { te::TimePosition::fromSeconds (8.0), te::TimePosition::fromSeconds (16.0) }, nullptr)->itemID.getRawID();
            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, songsDiffer = 0, marked = 0, resolved = 0, deleted = 0, steps = 300;
        juce::String first, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selB (*editB);
            EditViewState viewB (*editB, selB);
            Collab::Identity who { "test", "Nicholas", juce::Colour (0xffd9875a) };
            juce::String nextId;
            juce::int64 nextTime = 0;

            // The app's way of adding one, with the id and time the test gives it
            viewB.addComment = [&] (te::EditItemID target, te::TimeRange range, const juce::String&)
            {
                viewB.song().newStep ("Add comment");
                viewB.openCommentId = Comments::add (viewB.song(), who, target.getRawID(), range, "note " + nextId, nextId, nextTime);
            };

            const int width = 1200, laneH = 80;
            Comments::Book book (viewB, who);
            book.setSize (1100, 240);
            Comments::Overlay overlay (viewB);
            overlay.setSize (width, laneH * 2);
            overlay.setLanes ({ { trackIds[0], 0, laneH, false }, { trackIds[1], laneH, laneH, false } });
            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (10); };

            // Tracktion's way: the comments in Tracktion's edit, as the app kept them there
            auto rootA = [&]
            {
                auto root = editA->state.getChildWithName ("ELSEWHERE_COMMENTS");

                if (! root.isValid())
                {
                    root = juce::ValueTree ("ELSEWHERE_COMMENTS");
                    engine::edits::appendChild (*editA, editA->state, root, false);
                }

                return root;
            };
            auto addA = [&] (uint64_t target, double from, double to, const juce::String& text, const juce::String& id, juce::int64 time)
            {
                juce::ValueTree n ("COMMENT");
                n.setProperty ("cid", id, nullptr);
                n.setProperty ("author", who.name, nullptr);
                n.setProperty ("colour", who.colour.toString(), nullptr);
                n.setProperty ("text", text, nullptr);
                n.setProperty ("time", time, nullptr);
                n.setProperty ("target", (juce::int64) target, nullptr);
                n.setProperty ("position", from, nullptr);
                n.setProperty ("end", to, nullptr);
                rootA().appendChild (n, &editA->getUndoManager());
            };
            auto findA = [&] (const juce::String& id)
            {
                for (auto n : editA->state.getChildWithName ("ELSEWHERE_COMMENTS"))
                    if (n["cid"].toString() == id)
                        return n;

                return juce::ValueTree();
            };

            // What each shows: the book's notes in order (number, what they're about, bars, text,
            // resolved), the open page, and where each note's band is drawn
            struct NoteA { juce::String id, text; double start, end; juce::int64 time; uint64_t target; bool resolved; };
            auto notesA = [&]
            {
                std::vector<NoteA> notes;

                for (auto n : editA->state.getChildWithName ("ELSEWHERE_COMMENTS"))
                    if (viewB.showResolvedComments || ! (bool) n["resolved"])
                        notes.push_back ({ n["cid"].toString(), n["text"].toString(), (double) n["position"],
                                           n.hasProperty ("end") ? juce::jmax ((double) n["position"], (double) n["end"]) : (double) n["position"],
                                           (juce::int64) n["time"], (uint64_t) (juce::int64) n["target"], (bool) n["resolved"] });

                std::stable_sort (notes.begin(), notes.end(), [] (auto& a, auto& b) { return a.time > b.time; });
                std::stable_sort (notes.begin(), notes.end(), [] (auto& a, auto& b)
                {
                    return a.start != b.start ? a.start < b.start : a.time < b.time;
                });
                return notes;
            };
            auto trackOfA = [&] (uint64_t target) -> te::Track*
            {
                for (auto* t : te::getAllTracks (*editA))
                {
                    if (t->itemID.getRawID() == target)
                        return t;

                    if (auto* ct = dynamic_cast<te::ClipTrack*> (t))
                        for (auto* cl : ct->getClips())
                            if (cl->itemID.getRawID() == target)
                                return t;
                }

                return nullptr;
            };
            auto barsA = [&] (double from, double to)
            {
                auto barAt = [&] (double s) { return engine::toBarsAndBeats (*editA, te::TimePosition::fromSeconds (s)).bars + 1; };
                auto f = barAt (from), l = to - from > 0.001 ? barAt (to - 0.001) : f;
                return f == l ? "bar " + juce::String (f) : "bars " + juce::String (f) + "-" + juce::String (l);
            };
            auto bandA = [&] (const NoteA& n) -> juce::Rectangle<float>
            {
                auto* t = trackOfA (n.target);

                for (int l = 0; l < 2; ++l)
                    if (t != nullptr && t->itemID.getRawID() == trackIds[l])
                    {
                        auto x1 = viewB.timeToX (te::TimePosition::fromSeconds (n.start)), x2 = viewB.timeToX (te::TimePosition::fromSeconds (n.end));
                        return { x1, (float) (l * laneH + laneH) - 14.0f - 3.0f, juce::jmax (14.0f, x2 - x1), 14.0f };
                    }

                return {};
            };
            auto expected = [&]
            {
                juce::StringArray out;
                auto notes = notesA();
                int open = -1;

                for (int i = 0; i < (int) notes.size(); ++i)
                    if (notes[(size_t) i].id == viewB.openCommentId)
                        open = i;

                for (int i = 0; i < (int) notes.size(); ++i)
                {
                    auto& n = notes[(size_t) i];
                    auto* t = trackOfA (n.target);
                    out.add (juce::String (i + 1) + " " + (t != nullptr ? t->getName() : juce::String ("Project")) + ", " + barsA (n.start, n.end)
                             + ": " + n.text + (n.resolved ? " (resolved)" : "") + " at " + bandA (n).toString());
                }

                out.add ("open " + juce::String (open < 0 && ! notes.empty() ? 0 : open));
                return out.joinIntoString ("\n");
            };
            auto shown = [&]
            {
                juce::StringArray out;
                auto& notes = book.getNotes();
                auto bands = overlay.getBands();

                for (int i = 0; i < (int) notes.size(); ++i)
                {
                    auto& n = notes[(size_t) i];
                    auto range = Comments::describeRange (viewB.song(), n.getRange()).replace (juce::String::fromUTF8 ("\xe2\x80\x93"), "-");
                    out.add (juce::String (i + 1) + " " + Comments::describeTarget (viewB.song(), n.getTarget()) + ", " + range
                             + ": " + n.getText() + (n.isResolved() ? " (resolved)" : "") + " at "
                             + (i < (int) bands.size() ? bands[(size_t) i].toString() : juce::String ("?")));
                }

                out.add ("open " + juce::String (book.getOpenIndex()));
                return out.joinIntoString ("\n");
            };

            auto source = juce::Desktop::getInstance().getMainMouseSource();
            auto event = [&] (juce::Point<float> p, juce::Point<float> down, juce::ModifierKeys m)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (source, p, m, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &overlay, &overlay, now, down, now, 1, false);
            };
            const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);

            const char* kinds[] = { "marked across a track", "added to a clip", "resolved or reopened", "deleted", "page turned",
                                    "resolved shown or hidden", "undone", "redone", "track renamed elsewhere" };
            const int weights[] = { 5, 2, 3, 2, 3, 1, 2, 2, 1 };
            juce::Random random (777);
            settle();

            for (int step = 0; step < steps; ++step)
            {
                int pick = random.nextInt (21), kind = 0;
                while (pick >= weights[kind]) pick -= weights[kind++];

                const int x1 = 10 + random.nextInt (width - 20), x2 = 10 + random.nextInt (width - 20), lane = random.nextInt (2);
                const int which = random.nextInt (100);
                nextId = "c" + juce::String (step);
                nextTime = 1700000000000 + step * 1000;

                switch (kind)
                {
                    case 0:
                    {
                        // Tracktion's way: where the overlay's drag lands, snapped to the grid
                        auto snapped = [&] (int x) { return viewB.beatToTime (viewB.snapBeat (viewB.xToBeat ((float) x))); };
                        const auto a = snapped (x1), b = snapped (x2);
                        editA->getUndoManager().beginNewTransaction ("Add comment");
                        addA (trackIds[lane], std::min (a, b).inSeconds(), std::max (a, b).inSeconds(), "note " + nextId, nextId, nextTime);

                        // The overlay's
                        const juce::Point<float> from ((float) x1, (float) (lane * laneH + 30)), to ((float) x2, (float) (lane * laneH + 30));
                        viewB.addingComment = true;
                        overlay.mouseDown (event (from, from, left));
                        overlay.mouseDrag (event (to, from, left));
                        overlay.mouseUp (event (to, from, {}));
                        ++marked;
                        break;
                    }
                    case 1:
                    {
                        const double from = 8.0 + random.nextInt (8), to = from + random.nextInt (4);
                        editA->getUndoManager().beginNewTransaction ("Add comment");
                        addA (clipId, from, to, "clip " + nextId, nextId, nextTime);
                        viewB.song().newStep ("Add comment");
                        Comments::add (viewB.song(), who, clipId, { te::TimePosition::fromSeconds (from), te::TimePosition::fromSeconds (to) },
                                       "clip " + nextId, nextId, nextTime);
                        break;
                    }
                    case 2:
                    case 3:
                    {
                        if (book.getOpenIndex() < 0)
                            continue;

                        const auto id = book.getNotes()[(size_t) book.getOpenIndex()].getId();
                        auto n = findA (id);

                        if (kind == 2)
                        {
                            editA->getUndoManager().beginNewTransaction ("Resolve comment");
                            engine::edits::setProperty (*editA, n, "resolved", ! (bool) n["resolved"], true);
                            book.toggleResolved();
                            ++resolved;
                        }
                        else
                        {
                            editA->getUndoManager().beginNewTransaction ("Delete comment");
                            n.getParent().removeChild (n, &editA->getUndoManager());
                            book.deleteOpen();
                            ++deleted;
                        }
                        break;
                    }
                    case 4:
                    {
                        // Turning a page moves the playhead to the note: Tracktion's way too
                        const int before = book.getOpenIndex(), to = before + (which % 2 == 0 ? -1 : 1);

                        if (before >= 0 && to >= 0 && to < (int) book.getNotes().size())
                            Playback (*editA).setPosition (book.getNotes()[(size_t) to].getRange().getStart());

                        book.turnPage (to - before);
                        break;
                    }
                    case 5: viewB.showResolvedComments = ! viewB.showResolvedComments; viewB.sendChangeMessage(); break;
                    case 6: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 7: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;
                    case 8:
                        for (auto* e : { editA.get(), editB.get() })
                            if (auto* t = te::findTrackForID (*e, te::EditItemID::fromRawID (trackIds[lane])))
                            {
                                e->getUndoManager().beginNewTransaction ("Rename");
                                engine::edits::setName (*t, (lane == 0 ? "Drums " : "Vox ") + juce::String (which));
                            }
                        break;
                    default: break;
                }

                settle();
                const auto want = expected(), got = shown();

                if (want == got)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + want + "\nthe book and marks:\n" + got;

                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }
        }

        c.check ("comments: the book and the marks along the tracks show what they showed of Tracktion's edit through " + juce::String (steps)
                   + " steps (" + juce::String (same) + " the same)", differing == 0, first);
        c.check ("comments: notes marked, added, resolved and deleted change the song just as Tracktion's way did (" + juce::String (marked)
                   + " marked, " + juce::String (resolved) + " resolved or reopened, " + juce::String (deleted) + " deleted)",
                 songsDiffer == 0 && marked > 40 && resolved > 15 && deleted > 8, firstSong);
    }

    /** The transport and the markers, read from and changed on the song, against Tracktion's
        own: looping, punching in and out, the loop, the pre-roll, the click and the launch
        quantisation from the transport bar; markers added, renamed, deleted and gone to; and
        the clip list's markers and clips, with the tempo changed elsewhere and undo and redo. */
    void transportAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("transport");
        folder.createDirectory();

        juce::String xml;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("transport.tracktionedit"));
            edit->ensureNumberOfAudioTracks (2);
            auto tracks = te::getAudioTracks (*edit);
            tracks[0]->setName ("Keys");
            tracks[1]->setName ("Bass");
            tracks[0]->insertMIDIClip ("verse", { te::TimePosition::fromSeconds (0.0), te::TimePosition::fromSeconds (8.0) }, nullptr);
            tracks[1]->insertMIDIClip ("chorus", { te::TimePosition::fromSeconds (8.0), te::TimePosition::fromSeconds (14.0) }, nullptr);
            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        int same = 0, differing = 0, songsDiffer = 0, markersAdded = 0, steps = 400;
        juce::String first, firstSong;
        {
            engine::EditHistory historyA (*editA), historyB (*editB);
            engine::EditSelection selB (*editB);
            EditViewState viewB (*editB, selB);
            auto& songB = viewB.song();
            TransportBar bar (viewB);
            ClipList list (viewB);
            list.setSize (250, 600);
            auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (10); };
            static const juce::Identifier preRoll ("elsewherePreRollBars");

            // Tracktion's way of reading a place as bars, from its own tempo sequence (a hair
            // later: a clip that keeps its beats, placed again in seconds after a tempo change, can
            // land a hair before its beat, which Tracktion read as the sixteenth before; the app
            // reads it as the beat it's on)
            auto barsA = [&] (double seconds)
            {
                const auto bb = editA->tempoSequence.toBarsAndBeats (te::TimePosition::fromSeconds (seconds + 1.0e-6));
                const auto beats = bb.beats.inBeats();
                const auto beat = (int) std::floor (beats);
                return juce::String (bb.bars + 1) + "." + juce::String (beat + 1) + "." + juce::String ((int) std::floor ((beats - beat) * 4.0) + 1);
            };
            auto markersA = [&]
            {
                std::vector<te::MarkerClip*> markers;

                for (auto* m : editA->getMarkerManager().getMarkers())
                    markers.push_back (m);

                std::stable_sort (markers.begin(), markers.end(), [] (auto* a, auto* b) { return a->getPosition().getStart() < b->getPosition().getStart(); });
                return markers;
            };

            auto expected = [&]
            {
                auto& t = editA->getTransport();
                juce::StringArray out;
                out.add (juce::String ("loop ") + (t.looping.get() ? "on" : "off") + ", punch " + (editA->recordingPunchInOut.get() ? "on" : "off")
                         + ", brace " + juce::String (t.getLoopRange().getStart().inSeconds(), 3) + "-" + juce::String (t.getLoopRange().getEnd().inSeconds(), 3)
                         + ", pre-roll " + juce::String ((int) editA->state.getProperty (preRoll, 0))
                         + ", click " + (editA->clickTrackEnabled.get() ? "on" : "off")
                         + ", launches every " + juce::String (te::toBarFraction (editA->getLaunchQuantisation().type.get()), 4) + " bar");

                for (auto* m : markersA())
                    out.add (m->getName() + " | " + juce::String (m->getMarkerID()) + " | " + barsA (m->getPosition().getStart().inSeconds()));

                juce::StringArray clips;
                for (auto* tr : te::getAudioTracks (*editA))
                    for (auto* cl : tr->getClips())
                    {
                        const auto len = cl->getPosition().getLength().inSeconds();
                        clips.add ((cl->getName().isNotEmpty() ? cl->getName() : juce::String ("(unnamed)")) + " | " + tr->getName()
                                   + juce::String::fromUTF8 ("  \xc2\xb7  ") + (len >= 60.0 ? juce::String ((int) len / 60) + ":" + juce::String ((int) len % 60).paddedLeft ('0', 2)
                                                                                         : juce::String (len, 1) + " s")
                                   + " | " + barsA (cl->getPosition().getStart().inSeconds()));
                    }

                clips.sortNatural();
                out.addArray (clips);
                out.add ("at " + juce::String (Playback (*editA).getPosition().inSeconds(), 3));
                return out.joinIntoString ("\n");
            };
            auto shown = [&]
            {
                Playback p (songB);
                juce::StringArray out;
                out.add (juce::String ("loop ") + (p.isLooping() ? "on" : "off") + ", punch " + (p.isPunching() ? "on" : "off")
                         + ", brace " + juce::String (p.getLoopRange().getStart().inSeconds(), 3) + "-" + juce::String (p.getLoopRange().getEnd().inSeconds(), 3)
                         + ", pre-roll " + juce::String (p.getPreRollBars())
                         + ", click " + (bar.clickOn() ? "on" : "off")
                         + ", launches every " + juce::String (bar.launchQuantisation(), 4) + " bar");

                list.setTab (ClipList::Tab::markers);
                out.addArray (list.describeRows());
                list.setTab (ClipList::Tab::clips);
                out.addArray (list.describeRows());
                out.add ("at " + juce::String (p.getPosition().inSeconds(), 3));
                return out.joinIntoString ("\n");
            };

            const char* kinds[] = { "looping switched", "punching switched", "brace moved", "pre-roll chosen", "click switched",
                                    "launch quantisation chosen", "marker added", "marker deleted", "marker renamed", "gone to a marker",
                                    "tempo changed elsewhere", "undone", "redone" };
            const int weights[] = { 2, 2, 2, 1, 2, 2, 4, 2, 2, 3, 1, 2, 2 };
            static const double fractions[] = { 0.0, 1.0 / 16.0, 1.0 / 8.0, 1.0 / 4.0, 1.0 / 2.0, 1.0, 2.0, 4.0 };
            juce::Random random (515);
            settle();

            for (int step = 0; step < steps; ++step)
            {
                int pick = random.nextInt (27), kind = 0;
                while (pick >= weights[kind]) pick -= weights[kind++];

                const int which = random.nextInt (1000);
                const double r1 = std::round (random.nextDouble() * 64.0) / 4.0, r2 = std::round (random.nextDouble() * 64.0) / 4.0;

                switch (kind)
                {
                    case 0:
                    {
                        const bool on = ! editA->getTransport().looping.get();
                        engine::edits::setLooping (*editA, on);
                        Playback (songB).setLooping (on);
                        break;
                    }
                    case 1:
                    {
                        const bool on = ! editA->recordingPunchInOut.get();
                        engine::edits::setPunching (*editA, on);
                        Playback (songB).setPunching (on);
                        break;
                    }
                    case 2:
                    {
                        const te::TimeRange r (te::TimePosition::fromSeconds (std::min (r1, r2)), te::TimePosition::fromSeconds (std::max (r1, r2) + 1.0));
                        engine::edits::setLoopRange (*editA, r);
                        Playback (songB).setLoopRange (r);
                        break;
                    }
                    case 3:
                        editA->state.setProperty (preRoll, which % 3, nullptr);
                        Playback (songB).setPreRollBars (which % 3);
                        break;
                    case 4:
                    {
                        const bool on = ! editA->clickTrackEnabled.get();
                        editA->clickTrackEnabled = on;
                        bar.setClick (on);
                        break;
                    }
                    case 5:
                        editA->getUndoManager().beginNewTransaction ("Launch quantisation");
                        editA->getLaunchQuantisation().type = te::fromBarFraction (fractions[which % 8]);
                        bar.setLaunchQuantisation (which % 8);
                        break;
                    case 6:
                    {
                        // Tracktion's way, as the app added markers before (through the song's writer)
                        editA->getUndoManager().beginNewTransaction ("Add marker");
                        {
                            engine::EditSongWriter w (*editA);
                            const auto number = engine::song::nextMarkerNumber (w.root());
                            engine::song::addMarker (w, w.root(), r1, engine::song::barFrom (*engine::tempoOf (*editA), r1),
                                                     ("Marker " + juce::String (number)).toStdString(), number, true);
                        }

                        Markers::add (songB, te::TimePosition::fromSeconds (r1));
                        ++markersAdded;
                        break;
                    }
                    case 7:
                    case 8:
                    {
                        auto markers = markersA();

                        if (markers.empty())
                            continue;

                        auto* m = markers[(size_t) (which % (int) markers.size())];
                        const auto id = m->itemID.getRawID();

                        if (kind == 7)
                        {
                            editA->getUndoManager().beginNewTransaction ("Delete marker");
                            m->removeFromParent();
                            Markers::remove (songB, id);
                        }
                        else
                        {
                            editA->getUndoManager().beginNewTransaction ("Rename marker");
                            m->setName ("Bridge " + juce::String (which));
                            Markers::setName (songB, id, "Bridge " + juce::String (which));
                        }
                        break;
                    }
                    case 9:
                    {
                        // Tracktion's way: the next marker after the playhead, or the one before
                        const bool forwards = which % 2 == 0;
                        const auto now = Playback (*editA).getPosition().inSeconds();
                        std::optional<double> to;

                        for (auto* m : markersA())
                        {
                            const auto at = m->getPosition().getStart().inSeconds();

                            if (forwards && at > now && ! to)
                                to = at;
                            else if (! forwards && at < now - 0.001)
                                to = at;
                        }

                        if (to || ! forwards)
                            Playback (*editA).setPosition (te::TimePosition::fromSeconds (to.value_or (0.0)));

                        Markers::goToNext (songB, forwards);
                        break;
                    }
                    case 10:
                        for (auto* e : { editA.get(), editB.get() })
                        {
                            e->getUndoManager().beginNewTransaction ("Tempo");
                            engine::setSongBpm (*e, 80.0 + which % 80);
                        }
                        break;
                    case 11: editA->getUndoManager().undo(); editB->getUndoManager().undo(); break;
                    case 12: editA->getUndoManager().redo(); editB->getUndoManager().redo(); break;
                    default: break;
                }

                settle();
                const auto want = expected(), got = shown();

                if (want == got)
                    ++same;
                else if (differing++ == 0)
                    first = "step " + juce::String (step) + " (" + kinds[kind] + "):\nTracktion's:\n" + want + "\nthe song's:\n" + got;

                auto songXml = [] (te::Edit& e)
                {
                    auto copy = e.state.createCopy();
                    copy.removeProperty ("lastSignificantChange", nullptr);
                    return copy.toXmlString();
                };

                if (const auto xa = songXml (*editA), xb = songXml (*editB); xa != xb && songsDiffer++ == 0)
                {
                    firstSong = "step " + juce::String (step) + " (" + kinds[kind] + "; both written to " + folder.getFullPathName() + ")";
                    folder.getChildFile ("tracktion's way.xml").replaceWithText (xa);
                    folder.getChildFile ("the engine's.xml").replaceWithText (xb);
                }
            }
        }

        c.check ("transport: the loop, punch, pre-roll, click, launch quantisation, markers, clip list and playhead read from the song as Tracktion has them through "
                   + juce::String (steps) + " steps (" + juce::String (same) + " the same)", differing == 0, first);
        c.check ("transport: changed on the song just as Tracktion's way changed it (" + juce::String (markersAdded) + " markers added)",
                 songsDiffer == 0 && markersAdded > 40, firstSong);
    }

    void selectionAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("selection");
        folder.createDirectory();

        juce::String xml;
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("selection.tracktionedit"));
            edit->ensureNumberOfAudioTracks (4);

            for (auto* t : te::getAudioTracks (*edit))
                for (int k = 0; k < 3; ++k)
                    t->insertMIDIClip ("clip", { te::TimePosition::fromSeconds (k * 4.0), te::TimePosition::fromSeconds (k * 4.0 + 3.0) }, nullptr);

            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        engine::EditHistory historyA (*editA), historyB (*editB);
        te::SelectionManager theirs (engine);
        engine::EditSelection ours (*editB);
        te::Edit* edits[] = { editA.get(), editB.get() };

        auto tracksOf = [] (te::Edit& e) { return te::getAudioTracks (e); };
        auto clipsOf = [] (te::Edit& e)
        {
            juce::Array<te::Clip*> clips;

            for (auto* t : te::getAudioTracks (e))
                clips.addArray (t->getClips());

            return clips;
        };

        auto idsOf = [] (const te::SelectableList& list)
        {
            std::vector<engine::Selection::Item> items;

            for (auto* s : list)
                if (auto i = engine::EditSelection::itemOf (s))
                    items.push_back (*i);

            return items;
        };

        auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); };

        juce::Random random (424);
        constexpr int steps = 600;
        int same = 0, keptWhereTracktionLost = 0, differing = 0, keptGone = 0, tracktionHeldWhatsGone = 0;
        juce::String first;
        const char* kinds[] = { "a track picked", "a clip picked", "a clip added", "a device picked", "nothing picked", "a clip removed",
                                "a track deleted", "undone", "redone", "a clip moved", "a clip made" };

        for (int step = 0; step < steps; ++step)
        {
            const int kind = random.nextInt (11);
            const int pick = random.nextInt (1000), other = random.nextInt (1000);

            for (int side = 0; side < 2; ++side)
            {
                auto& e = *edits[side];
                auto tracks = tracksOf (e);
                auto clips = clipsOf (e);
                auto* track = tracks.isEmpty() ? nullptr : tracks[pick % tracks.size()];
                auto* clip = clips.isEmpty() ? nullptr : clips[pick % clips.size()];

                auto selectOnly = [&] (te::Selectable* sel) { if (side == 0) theirs.selectOnly (sel); else ours.selectOnly (sel); };
                auto addTo = [&] (te::Selectable* sel) { if (side == 0) theirs.addToSelection (sel); else ours.addToSelection (sel); };

                switch (kind)
                {
                    case 0:  if (track != nullptr) selectOnly (track); break;
                    case 1:  if (clip != nullptr) selectOnly (clip); break;
                    case 2:  if (clip != nullptr) addTo (clip); break;
                    case 3:  if (track != nullptr && track->getVolumePlugin() != nullptr) selectOnly (track->getVolumePlugin()); break;
                    case 4:  if (side == 0) theirs.deselectAll(); else ours.deselectAll(); break;
                    case 5:  if (clip != nullptr) { e.getUndoManager().beginNewTransaction(); engine::edits::removeClip (*clip); } break;
                    case 6:
                        if (track != nullptr && tracks.size() > 1)
                        {
                            // (deleting a track clears every selection of its song, as it always
                            // has Tracktion's: a note in it may have been selected)
                            if (side == 0)
                                theirs.deselectAll();

                            e.getUndoManager().beginNewTransaction();
                            engine::edits::deleteTrack (track);
                        }
                        break;
                    case 7:  e.getUndoManager().undo(); break;
                    case 8:  e.getUndoManager().redo(); break;
                    case 9:
                        if (clip != nullptr && tracks.size() > 1)
                        {
                            e.getUndoManager().beginNewTransaction();
                            engine::edits::moveClip (*clip, *tracks[other % tracks.size()]);
                        }
                        break;
                    case 10:
                        if (track != nullptr)
                        {
                            e.getUndoManager().beginNewTransaction();
                            engine::edits::insertMIDIClip (*track, "new", { te::TimePosition::fromSeconds (20.0 + other * 0.01),
                                                                            te::TimePosition::fromSeconds (21.0 + other * 0.01) });
                        }
                        break;
                    default: break;
                }
            }

            settle();

            const auto a = idsOf (theirs.getSelectedObjects());
            const auto b = ours.getSelection().all();

            // Everything the engine holds is still in the song
            for (auto& i : b)
                if (ours.find (i) == nullptr)
                    ++keptGone;

            if (a == b)
            {
                ++same;
                continue;
            }

            // Tracktion lets go of what it shows when an undo, a redo or a move makes it again;
            // the engine keeps it, as it's still in the song. And Tracktion goes on holding a
            // track that's been deleted until it lets go of the track's object; the engine doesn't
            std::vector<engine::Selection::Item> bWithoutKept, aInSong;
            engine::EditSelection lookupA (*editA);

            for (auto& i : a)
                if (lookupA.find (i) != nullptr)
                    aInSong.push_back (i);

            const bool tracktionHeldGone = aInSong.size() != a.size();
            tracktionHeldWhatsGone += tracktionHeldGone ? 1 : 0;

            for (auto& i : b)
                if (std::find (aInSong.begin(), aInSong.end(), i) != aInSong.end())
                    bWithoutKept.push_back (i);

            if (bWithoutKept == aInSong)
            {
                keptWhereTracktionLost += bWithoutKept.size() != b.size() ? 1 : 0;
                continue;
            }

            if (differing++ == 0)
                first = "step " + juce::String (step) + " (" + kinds[kind] + "): Tracktion " + juce::String ((int) a.size())
                         + " selected, the engine " + juce::String ((int) b.size());
        }

        c.check ("selection: the engine's selection as Tracktion's through " + juce::String (steps) + " steps (" + juce::String (same)
                   + " the same, " + juce::String (keptWhereTracktionLost) + " keeping what Tracktion let go of though it's still in the song, "
                   + juce::String (tracktionHeldWhatsGone) + " where Tracktion held what had left the song)",
                 differing == 0, first);
        c.check ("selection: never holds anything that's left the song", keptGone == 0, juce::String (keptGone));

        // Undoing a clip's removal doesn't select it again; a clip moved and moved back stays selected
        {
            ours.deselectAll();
            settle();
            auto clips = clipsOf (*editB);

            if (clips.size() >= 2)
            {
                auto* gone = clips[0];
                const auto goneItem = *engine::EditSelection::itemOf (gone);
                ours.selectOnly (gone);
                editB->getUndoManager().beginNewTransaction();
                engine::edits::removeClip (*gone);
                settle();
                const bool dropped = ours.getSelection().empty();
                editB->getUndoManager().undo();
                settle();
                const bool notBack = ! ours.getSelection().isSelected (goneItem);

                auto* moving = clipsOf (*editB)[0];
                auto tracks = tracksOf (*editB);
                const auto movingItem = *engine::EditSelection::itemOf (moving);
                ours.selectOnly (moving);
                editB->getUndoManager().beginNewTransaction();
                engine::edits::moveClip (*moving, *tracks.getLast());
                settle();
                editB->getUndoManager().undo();
                settle();
                const bool stays = ours.getSelection().isSelected (movingItem) && ours.find (movingItem) != nullptr;

                c.check ("selection: a removed clip leaves it, and its removal undone doesn't select it again", dropped && notBack);
                c.check ("selection: a clip moved and moved back by an undo stays selected", stays);
            }
        }
    }

    //==============================================================================
    /** Songs written and read by the engine (SongFile), against Tracktion's own file. */
    void songFilesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("song files");
        folder.createDirectory();
        auto sine = folder.getChildFile ("sine.wav");
        writeSine (sine, 4.0);

        juce::Random random (1215);
        constexpr int songs = 60;
        const char* names[] = { "Bass", "Vox & Harmony", "<lead>", "\"Quoted\" 'name'", "Caf\xc3\xa9 \xf0\x9f\x8e\xb5", "tab\there",
                                "line\nbreak", "  spaced  ", "", "amp;&amp;", "Track 3" };
        const char* devices[] = { "elsewherePoly", "elsewhereHaze", te::VolumeAndPanPlugin::xmlTypeName, "elsewhereDelay" };
        int bytesDiffering = 0, readDiffering = 0, ownReadDiffering = 0, binaryDiffering = 0, projectIdChanged = 0, notSaved = 0, inhibitedWritten = 0;
        juce::String firstBytes, firstRead;
        int64_t totalBytes = 0;

        auto firstDifference = [] (const juce::String& a, const juce::String& b)
        {
            int i = 0;

            while (i < a.length() && i < b.length() && a[i] == b[i])
                ++i;

            return "at " + juce::String (i) + ": \"" + a.substring (std::max (0, i - 40), i + 40).replace ("\n", "\\n")
                    + "\" / \"" + b.substring (std::max (0, i - 40), i + 40).replace ("\n", "\\n") + "\"";
        };

        for (int n = 0; n < songs; ++n)
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("song " + juce::String (n) + ".elsewhere"));
            std::unique_ptr<engine::EditHistory> history;

            if (n % 2 == 0)
                history = std::make_unique<engine::EditHistory> (*edit);

            // A song made at random
            edit->ensureNumberOfAudioTracks (1 + random.nextInt (5));

            if (random.nextBool())
            {
                auto f = edit->insertNewFolderTrack (te::TrackInsertPoint (nullptr, te::getAllTracks (*edit).getLast()), nullptr, false);
                edit->insertNewAudioTrack (te::TrackInsertPoint (f.get(), nullptr), nullptr, false);
                f->setName (names[random.nextInt (std::size (names))]);
            }

            for (int t = 1; t < random.nextInt (4); ++t)
                edit->tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0 * t + random.nextInt (8)), 60.0 + random.nextInt (120), random.nextFloat() - 0.5f);

            if (random.nextBool())
                edit->tempoSequence.insertTimeSig (te::BeatPosition::fromBeats (8.0 + random.nextInt (16)));

            for (int m = 0; m < random.nextInt (4); ++m)
                edit->getMarkerManager().createMarker (-1, te::TimePosition::fromSeconds (random.nextDouble() * 30.0), te::TimeDuration::fromSeconds (2.0), nullptr);

            for (auto* t : te::getAudioTracks (*edit))
            {
                t->setName (names[random.nextInt (std::size (names))]);
                t->setColour (juce::Colour (random.nextInt()));
                t->setMute (random.nextInt (4) == 0);

                for (int k = 0; k < random.nextInt (4); ++k)
                {
                    auto start = random.nextDouble() * 20.0;
                    te::TimeRange range { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (start + 0.25 + random.nextDouble() * 6.0) };

                    if (random.nextBool())
                    {
                        if (auto mc = t->insertMIDIClip (names[random.nextInt (std::size (names))], range, nullptr))
                            for (int x = 0; x < random.nextInt (30); ++x)
                                mc->getSequence().addNote (random.nextInt (128), te::BeatPosition::fromBeats (random.nextDouble() * 8.0),
                                                           te::BeatDuration::fromBeats (random.nextDouble() * 2.0 + 1.0 / 960.0), random.nextInt (128), 0, nullptr);
                    }
                    else if (auto wc = t->insertWaveClip (names[random.nextInt (std::size (names))], sine, { range, te::TimeDuration::fromSeconds (random.nextDouble()) }, false))
                    {
                        wc->setGainDB (random.nextFloat() * 12.0f - 6.0f);
                        wc->setFadeIn (te::TimeDuration::fromSeconds (random.nextDouble() * 0.5));
                    }
                }

                for (int d = 0; d < random.nextInt (3); ++d)
                    if (auto p = edit->getPluginCache().createNewPlugin (devices[random.nextInt (std::size (devices))], {}))
                        t->pluginList.insertPlugin (p, -1, nullptr);

                if (random.nextBool() && t->getVolumePlugin() != nullptr)
                {
                    auto& curve = t->getVolumePlugin()->volParam->getCurve();

                    for (int x = 0; x < random.nextInt (8); ++x)
                        curve.addPoint (te::TimePosition::fromSeconds (random.nextDouble() * 20.0), random.nextFloat(), random.nextFloat() * 2.0f - 1.0f, nullptr);
                }
            }

            // Written by the engine, and as Tracktion writes it
            auto ours = folder.getChildFile ("song " + juce::String (n) + " engine.elsewhere");
            auto theirs = folder.getChildFile ("song " + juce::String (n) + " tracktion.elsewhere");
            bool saved = engine::SongFile::save (*edit, ours, false);
            notSaved += (saved && ! edit->hasChangedSinceSaved()) ? 0 : 1;
            if (auto xml = edit->state.createXml())
                xml->writeTo (theirs);

            auto ourText = ours.loadFileAsString(), theirText = theirs.loadFileAsString();
            totalBytes += ours.getSize();

            if (ourText != theirText && bytesDiffering++ == 0)
                firstBytes = "song " + juce::String (n) + " " + firstDifference (ourText, theirText);

            // Read back by Tracktion, and by the engine, the same
            auto tracktionOurs = te::loadEditFromFile (engine, ours, te::ProjectItemID{}), tracktionTheirs = te::loadEditFromFile (engine, theirs, te::ProjectItemID{});

            if (! tracktionOurs.isEquivalentTo (tracktionTheirs) && readDiffering++ == 0)
                firstRead = "song " + juce::String (n);

            // (Tracktion's reading stamps the song with a blank project id, which nothing reads;
            // the engine's leaves the song as the file holds it)
            auto withoutProjectId = [] (juce::ValueTree v)
            {
                v = v.createCopy();
                v.removeProperty (te::IDs::projectID, nullptr);
                return v;
            };

            auto ownRead = engine::SongFile::read (theirs);

            if (! withoutProjectId (ownRead).isEquivalentTo (withoutProjectId (tracktionTheirs)))
                ++ownReadDiffering;

            if (ownRead[te::IDs::projectID] != edit->state[te::IDs::projectID])
                ++projectIdChanged;

            // Tracktion's binary form
            auto binary = folder.getChildFile ("song " + juce::String (n) + " binary.elsewhere");

            if (juce::FileOutputStream out (binary); out.openedOk())
            {
                out.setPosition (0);
                out.truncate();
                edit->state.writeToStream (out);
            }

            if (! withoutProjectId (engine::SongFile::read (binary)).isEquivalentTo (withoutProjectId (te::loadEditFromFile (engine, binary, te::ProjectItemID{}))))
                ++binaryDiffering;

            // Nothing's written while the song is changed for a moment
            {
                auto inhibited = folder.getChildFile ("inhibited.elsewhere");
                inhibited.deleteFile();
                te::Edit::SaveInhibitor inhibitor (*edit);
                inhibitedWritten += engine::SongFile::write (*edit, inhibited) || inhibited.existsAsFile() ? 1 : 0;
            }

            history.reset();
        }

        c.check ("song files: written by the engine byte for byte as Tracktion wrote them (" + juce::String (songs) + " songs, "
                   + juce::String (totalBytes / 1024) + " KB)", bytesDiffering == 0, firstBytes);
        c.check ("song files: read back by Tracktion the same", readDiffering == 0, firstRead);
        c.check ("song files: read by the engine as Tracktion reads them", ownReadDiffering == 0, juce::String (ownReadDiffering) + " differ");
        c.check ("song files: the engine reads a song as the file holds it (its project id kept)", projectIdChanged == 0, juce::String (projectIdChanged) + " changed");
        c.check ("song files: Tracktion's binary form read by the engine", binaryDiffering == 0, juce::String (binaryDiffering) + " differ");
        c.check ("song files: saving marks the song saved", notSaved == 0, juce::String (notSaved) + " not");
        c.check ("song files: nothing written while the song's changed for a moment", inhibitedWritten == 0);

        // A damaged file, an empty one and one that isn't a song aren't read
        auto damaged = folder.getChildFile ("damaged.elsewhere"), empty = folder.getChildFile ("empty.elsewhere"), other = folder.getChildFile ("other.elsewhere");
        damaged.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<EDIT appVersion=\"1\"><TRACK name=\"half");
        empty.replaceWithText ({});
        other.replaceWithText ("<?xml version=\"1.0\"?>\n<PLUGIN type=\"x\"/>\n");
        c.check ("song files: a damaged, an empty and another kind of file aren't read as songs",
                 ! engine::SongFile::read (damaged).isValid() && ! engine::SongFile::read (empty).isValid() && ! engine::SongFile::read (other).isValid()
                  && ! engine::SongFile::isSong (damaged) && ! engine::SongFile::isSong (empty) && ! engine::SongFile::isSong (other)
                  && engine::SongFile::isSong (folder.getChildFile ("song 0 engine.elsewhere")));
    }

    void lanesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("lanes");
        folder.createDirectory();

        // Two songs the same: one edited through the engine, the other through Tracktion
        auto make = [&] (const juce::String& name)
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (name + ".tracktionedit"));
            edit->ensureNumberOfAudioTracks (1);
            auto t = te::getAudioTracks (*edit)[0];

            if (auto mc = t->insertMIDIClip ("lanes", { te::TimePosition(), te::TimePosition::fromSeconds (8.0) }, nullptr))
                for (int n = 0; n < 12; ++n)
                    mc->getSequence().addNote (50 + n, te::BeatPosition::fromBeats (n * 0.5), te::BeatDuration::fromBeats (0.5), 30 + n * 8, 0, nullptr);

            return edit;
        };

        auto ownEdit = make ("engine"), refEdit = make ("tracktion");
        auto& e = *ownEdit;
        auto& r = *refEdit;
        engine::EditHistory history (e);

        auto clipOf = [] (te::Edit& ed) { return dynamic_cast<te::MidiClip*> (te::getAudioTracks (ed)[0]->getClips()[0]); };
        auto curveOf = [] (te::Edit& ed) -> te::AutomationCurve& { return te::getAudioTracks (ed)[0]->getVolumePlugin()->volParam->getCurve(); };
        auto childAt = [] (te::MidiClip& mc, const juce::Identifier& type, int index)
        {
            int k = 0;

            for (int i = 0; i < mc.getSequence().state.getNumChildren(); ++i)
                if (mc.getSequence().state.getChild (i).hasType (type) && k++ == index)
                    return i;

            return -1;
        };

        juce::Random random (71);
        constexpr int steps = 400;
        const int types[] = { 1, 11, 64, te::MidiControllerEvent::pitchWheelType, te::MidiControllerEvent::channelPressureType };
        int differing = 0, eventsDiffering = 0, curvesDiffering = 0, valuesDiffering = 0, valuesCompared = 0, tracktionDrewWrong = 0;
        juce::String first, firstEvents, firstValue;
        const char* kinds[] = { "a velocity", "a controller added", "a controller moved", "a controller removed", "controllers removed between",
                                "a point added", "the curve cleared", "undone", "redone" };

        for (int step = 0; step < steps; ++step)
        {
            auto* oc = clipOf (e);
            auto* rc = clipOf (r);
            auto* rum = &r.getUndoManager();
            const int what = random.nextInt (9);
            const int type = types[random.nextInt (5)];
            const auto beat = random.nextInt (40) * 0.25 - 0.5;
            const int value = random.nextInt (16384);
            e.getUndoManager().beginNewTransaction ("Step " + juce::String (step));
            r.getUndoManager().beginNewTransaction ("Step " + juce::String (step));

            switch (what)
            {
                case 0:
                {
                    const int i = childAt (*oc, te::IDs::NOTE, random.nextInt (oc->getSequence().getNumNotes()));
                    const int v = random.nextInt (160) - 10;

                    if (i >= 0)
                    {
                        engine::edits::setVelocity (*oc, (size_t) i, v);

                        for (auto n : rc->getSequence().getNotes())
                            if (n->state == rc->getSequence().state.getChild (i))
                                n->setVelocity (v, rum);
                    }
                    break;
                }
                case 1:
                    engine::edits::addController (*oc, juce::jmax (0.0, beat), type, value);
                    rc->getSequence().addControllerEvent (te::BeatPosition::fromBeats (juce::jmax (0.0, beat)), type, value, rum);
                    break;
                case 2: case 3:
                {
                    const int count = oc->getSequence().getControllerEvents().size();
                    const int i = count > 0 ? childAt (*oc, te::IDs::CONTROL, random.nextInt (count)) : -1;

                    if (i >= 0)
                        for (auto ev : rc->getSequence().getControllerEvents())
                            if (ev->state == rc->getSequence().state.getChild (i))
                            {
                                if (what == 2)
                                {
                                    engine::edits::setController (*oc, (size_t) i, beat, value);
                                    ev->setBeatPosition (te::BeatPosition::fromBeats (beat), rum);
                                    ev->setControllerValue (value, rum);
                                }
                                else
                                {
                                    engine::edits::removeController (*oc, (size_t) i);
                                    rc->getSequence().removeControllerEvent (*ev, rum);
                                }

                                break;
                            }
                    break;
                }
                case 4:
                {
                    const auto to = beat + random.nextInt (16) * 0.25;
                    engine::edits::removeControllersBetween (*oc, type, beat, to);
                    rc->getSequence().removeControllersBetween (type, te::BeatPosition::fromBeats (beat), te::BeatPosition::fromBeats (to), rum);
                    break;
                }
                case 5:
                {
                    const auto t = te::TimePosition::fromSeconds (random.nextDouble() * 8.0);
                    const auto v = random.nextFloat(), cv = random.nextFloat() * 2.0f - 1.0f;
                    engine::edits::addPoint (curveOf (e), t, v, cv);
                    curveOf (r).addPoint (t, v, cv, rum);
                    break;
                }
                case 6:
                    if (random.nextInt (4) == 0)
                    {
                        engine::edits::clearPoints (curveOf (e));
                        curveOf (r).clear (rum);
                    }
                    break;
                case 7: e.getUndoManager().undo(); r.getUndoManager().undo(); break;
                case 8: e.getUndoManager().redo(); r.getUndoManager().redo(); break;
            }

            oc = clipOf (e);
            rc = clipOf (r);

            // Written as Tracktion writes them
            const auto a = oc->getSequence().state.toXmlString(), b = rc->getSequence().state.toXmlString();

            if (a != b && differing++ == 0)
                first = "step " + juce::String (step) + " (" + kinds[what] + ")";

            if (curveOf (e).state.toXmlString() != curveOf (r).state.toXmlString() && curvesDiffering++ == 0 && first.isEmpty())
                first = "step " + juce::String (step) + " (" + kinds[what] + "): the curve differs";

            // Each lane's changes as the song has them, as Tracktion's has them (those on one
            // beat in any order: Tracktion's sort doesn't keep theirs)
            if (auto* node = engine::nodeOf (*oc))
                if (auto* seq = engine::song::MidiClip { *node }.sequence())
                    for (auto t : types)
                    {
                        std::multiset<std::tuple<double, int>> own, theirs;
                        std::vector<double> ownBeats, theirBeats;

                        for (auto& ev : engine::song::controllersOf (*seq, t))
                            own.insert ({ ev.beat, ev.value }), ownBeats.push_back (ev.beat);

                        juce::Array<te::MidiControllerEvent*> events;

                        for (auto ev : oc->getSequence().getControllerEvents())
                            if (ev->getType() == t)
                                events.add (ev);

                        std::sort (events.begin(), events.end(), [] (auto x, auto y) { return x->getBeatPosition() < y->getBeatPosition(); });

                        for (auto ev : events)
                            theirs.insert ({ ev->getBeatPosition().inBeats(), ev->getControllerValue() }), theirBeats.push_back (ev->getBeatPosition().inBeats());

                        if ((own != theirs || ownBeats != theirBeats) && eventsDiffering++ == 0)
                            firstEvents = "step " + juce::String (step) + " (" + kinds[what] + "): controller " + juce::String (t) + ", "
                                            + juce::String ((int) own.size()) + " changes, Tracktion's " + juce::String ((int) theirs.size());
                    }

            // The curve drawn from the song as Tracktion works it out
            if (auto* cn = engine::nodeOf (e, curveOf (e).state); cn != nullptr && curveOf (e).getNumPoints() > 0)
            {
                const auto automation = engine::song::automationOf (*cn);
                engine::AutomationReader reader;

                // What Tracktion plays: its curve's own drawing doubles the bend of a curve held
                // at one end (beyond ±0.5), so it drew a different curve from the one heard
                te::AutomationIterator played (e, curveOf (e));

                for (int k = 0; k < 40; ++k)
                {
                    const auto t = random.nextDouble() * 9.0 - 0.5;
                    const auto own = reader.valueAt (automation, t);
                    played.setPosition (te::TimePosition::fromSeconds (t));
                    const auto theirs = played.getCurrentValue();
                    const auto drawn = curveOf (e).getValueAt (te::TimePosition::fromSeconds (t), 0.0f);

                    if (std::abs (drawn - theirs) > 1.0e-5f)
                        ++tracktionDrewWrong;

                    ++valuesCompared;

                    if (std::abs (own - theirs) > 1.0e-5f && valuesDiffering++ == 0)
                    {
                        firstValue = "step " + juce::String (step) + ": at " + juce::String (t, 6) + " s, " + juce::String (own) + ", Tracktion's " + juce::String (theirs) + "; points";

                        for (auto& pt : automation.points)
                            firstValue << " (" << juce::String (pt.time, 6) << ", " << pt.value << ", " << pt.curve << ")";
                    }
                }
            }
        }

        c.check ("lanes: velocities, controller changes added, moved and removed, and automation cleared, written as Tracktion writes them, "
                 "400 steps undone and redone", differing == 0 && curvesDiffering == 0, first);
        c.check ("lanes: each controller's changes read from the song in order, as Tracktion's lane had them", eventsDiffering == 0, firstEvents);
        c.check ("lanes: automation drawn from the song's points as Tracktion plays it (" + juce::String (valuesCompared) + " places; "
                   + juce::String (tracktionDrewWrong) + " where Tracktion's own lane drew it elsewhere)",
                 valuesDiffering == 0, firstValue);
    }

    void detailViewsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("detail views");
        folder.createDirectory();

        // The notes the piano roll showed behind another clip, as it worked them out from
        // Tracktion's clips, to check the song's played notes against
        struct Played { double start, length; int pitch; };
        auto tracktionPlayed = [] (te::MidiClip& c, double shift, double from, double to)
        {
            std::vector<Played> out;
            auto contentStart = c.getContentStartBeat().inBeats();
            auto spanStart = c.getStartBeat().inBeats() - contentStart;
            auto spanEnd = c.getEndBeat().inBeats() - contentStart;

            if (juce::jmin (spanEnd, to - shift) <= juce::jmax (spanStart, from - shift))
                return out;

            auto add = [&] (te::MidiNote* n, double s, double e)
            {
                s = juce::jmax (s, spanStart);
                e = juce::jmin (e, spanEnd);

                if (e > s && e + shift > from && s + shift < to)
                    out.push_back ({ s + shift, e - s, n->getNoteNumber() });
            };

            // In the order the song holds them
            juce::Array<te::MidiNote*> notes;

            for (int i = 0; i < c.getSequence().state.getNumChildren(); ++i)
                for (auto n : c.getSequence().getNotes())
                    if (n->state == c.getSequence().state.getChild (i))
                        notes.add (n);

            for (auto n : notes)
            {
                if (c.isLooping())
                {
                    auto loopStart = c.getLoopStartBeats().inBeats();
                    auto loopLen = c.getLoopLengthBeats().inBeats();
                    auto ns = n->getStartBeat().inBeats();

                    if (loopLen <= 0.0 || ns < loopStart || ns >= loopStart + loopLen)
                        continue;

                    auto ne = juce::jmin (n->getEndBeat().inBeats(), loopStart + loopLen);

                    for (auto k = std::floor ((juce::jmax (spanStart, from - shift) - ne) / loopLen); ns + k * loopLen < juce::jmin (spanEnd, to - shift); k += 1.0)
                        add (n, ns + k * loopLen, ne + k * loopLen);
                }
                else
                {
                    add (n, n->getStartBeat().inBeats(), n->getEndBeat().inBeats());
                }
            }

            return out;
        };

        // Two songs the same: one edited through the engine, the other through Tracktion's notes
        auto make = [&] (const juce::String& name)
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (name + ".tracktionedit"));
            edit->ensureNumberOfAudioTracks (2);
            auto tracks = te::getAudioTracks (*edit);

            for (int i = 0; i < 3; ++i)
                for (auto t : { tracks[0], tracks[1] })
                    if (auto mc = t->insertMIDIClip ("notes " + juce::String (i), { te::TimePosition::fromSeconds (i * 4.0), te::TimePosition::fromSeconds (i * 4.0 + 3.0) }, nullptr))
                        for (int n = 0; n < 5; ++n)
                            mc->getSequence().addNote (48 + n * 2 + i, te::BeatPosition::fromBeats (n * 0.75), te::BeatDuration::fromBeats (0.5), 40 + n * 20, 0, nullptr);

            return edit;
        };

        auto ownEdit = make ("engine"), refEdit = make ("tracktion");
        auto& e = *ownEdit;
        auto& r = *refEdit;
        engine::EditHistory history (e);

        auto clipsOf = [] (te::Edit& ed)
        {
            juce::Array<te::MidiClip*> clips;

            for (auto t : te::getAudioTracks (ed))
                for (auto cl : t->getClips())
                    if (auto mc = dynamic_cast<te::MidiClip*> (cl))
                        clips.add (mc);

            return clips;
        };

        auto noteAt = [] (te::MidiClip& mc, int index) -> te::MidiNote*
        {
            int k = 0;

            for (int i = 0; i < mc.getSequence().state.getNumChildren(); ++i)
                if (auto v = mc.getSequence().state.getChild (i); v.hasType (te::IDs::NOTE) && k++ == index)
                    for (auto n : mc.getSequence().getNotes())
                        if (n->state == v)
                            return n;

            return nullptr;
        };

        juce::Random random (61);
        constexpr int steps = 400;
        int notesCompared = 0, sequencesDiffering = 0, notesDiffering = 0, playedCompared = 0, playedDiffering = 0, shiftsDiffering = 0;
        juce::String firstSequence, firstNote, firstPlayed;
        const char* kinds[] = { "a note added", "moved", "pitch changed", "resized", "moved and transposed", "removed", "clip moved",
                                "clip offset", "clip looped", "clip unlooped", "tempo changed", "undone", "redone" };
        auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-9 * std::max (1.0, std::abs (b)); };

        for (int step = 0; step < steps; ++step)
        {
            auto own = clipsOf (e), ref = clipsOf (r);
            const int ci = random.nextInt (own.size());
            auto* oc = own[ci];
            auto* rc = ref[ci];
            const int count = oc->getSequence().getNumNotes();
            const int ni = count > 0 ? random.nextInt (count) : 0;
            auto* on = noteAt (*oc, ni);
            auto* rn = noteAt (*rc, ni);
            const int what = random.nextInt (13);
            const auto start = random.nextInt (24) * 0.25 - 0.5, length = random.nextInt (8) * 0.25;
            const int pitch = random.nextInt (140) - 6;
            e.getUndoManager().beginNewTransaction ("Step " + juce::String (step));
            r.getUndoManager().beginNewTransaction ("Step " + juce::String (step));
            auto* rum = &r.getUndoManager();

            switch (what)
            {
                case 0:
                    engine::edits::addNote (*oc, { juce::jlimit (0, 127, pitch), juce::jmax (0.0, start), length, 100, 0 });
                    rc->getSequence().addNote (juce::jlimit (0, 127, pitch), te::BeatPosition::fromBeats (juce::jmax (0.0, start)), te::BeatDuration::fromBeats (length), 100, 0, rum);
                    break;
                case 1: case 3: case 4:
                    if (on != nullptr && rn != nullptr)
                    {
                        const auto newPitch = what == 4 ? pitch : on->getNoteNumber();
                        const auto newStart = what == 3 ? on->getStartBeat().inBeats() : start;
                        const auto newLength = what == 1 ? on->getLengthBeats().inBeats() : length;
                        engine::edits::setNote (*oc, *on, newPitch, newStart, newLength);
                        rn->setStartAndLength (te::BeatPosition::fromBeats (newStart), te::BeatDuration::fromBeats (newLength), rum);
                        rn->setNoteNumber (newPitch, rum);
                    }
                    break;
                case 2:
                    if (on != nullptr && rn != nullptr)
                    {
                        engine::edits::setNote (*oc, *on, pitch, on->getStartBeat().inBeats(), on->getLengthBeats().inBeats());
                        rn->setNoteNumber (pitch, rum);
                    }
                    break;
                case 5:
                    if (on != nullptr && rn != nullptr && count > 1)
                    {
                        engine::edits::removeNote (*oc, *on);
                        rc->getSequence().removeNote (*rn, rum);
                    }
                    break;
                case 6:
                {
                    const auto t = te::TimePosition::fromSeconds (random.nextDouble() * 14.0);
                    engine::edits::setClipStart (*oc, t, false, true);
                    engine::edits::setClipStart (*rc, t, false, true);
                    break;
                }
                case 7:
                {
                    const auto o = te::TimeDuration::fromSeconds (random.nextDouble() * 1.5);
                    engine::edits::setClipOffset (*oc, o);
                    engine::edits::setClipOffset (*rc, o);
                    break;
                }
                case 8:
                {
                    const auto s0 = te::BeatPosition::fromBeats (random.nextInt (4) * 0.5);
                    const te::BeatRange range { s0, s0 + te::BeatDuration::fromBeats (0.5 + random.nextInt (8) * 0.5) };
                    engine::edits::setLoopRangeBeats (*oc, range);
                    engine::edits::setLoopRangeBeats (*rc, range);
                    break;
                }
                case 9: engine::edits::disableLooping (*oc); engine::edits::disableLooping (*rc); break;
                case 10:
                {
                    const auto bpm = 70.0 + random.nextInt (90);
                    engine::edits::setTempo (*e.tempoSequence.getTempo (0), bpm, 0.0f);
                    engine::edits::setTempo (*r.tempoSequence.getTempo (0), bpm, 0.0f);
                    break;
                }
                case 11: e.getUndoManager().undo(); r.getUndoManager().undo(); break;
                case 12: e.getUndoManager().redo(); r.getUndoManager().redo(); break;
            }

            own = clipsOf (e);
            ref = clipsOf (r);
            const auto tempo = engine::tempoOf (e);

            for (int i = 0; i < own.size() && i < ref.size(); ++i)
            {
                // The notes written the same as Tracktion writes them
                const auto a = own[i]->getSequence().state.toXmlString(), b = ref[i]->getSequence().state.toXmlString();

                if (a != b && sequencesDiffering++ == 0)
                    firstSequence = "step " + juce::String (step) + " (" + kinds[what] + "): " + own[i]->getName() + "\n" + a.substring (0, 600) + "\nTracktion's:\n" + b.substring (0, 600);

                // Each note as the song has it, as Tracktion's has it
                auto* node = engine::nodeOf (*own[i]);
                auto* seq = node != nullptr ? engine::song::MidiClip { *node }.sequence() : nullptr;

                for (auto n : own[i]->getSequence().getNotes())
                {
                    ++notesCompared;
                    auto* nn = engine::nodeOf (e, n->state);
                    juce::String why;

                    if (nn == nullptr || nn->parent() != seq)
                        why = "not in the song";
                    else if (const engine::song::Note note { *nn }; note.pitch() != n->getNoteNumber() || note.velocity() != n->getVelocity()
                               || ! near (note.startBeat(), n->getStartBeat().inBeats()) || ! near (note.lengthBeats(), n->getLengthBeats().inBeats()))
                        why << "pitch " << note.pitch() << " at " << note.startBeat() << " for " << note.lengthBeats() << ", Tracktion's " << n->getNoteNumber()
                            << " at " << n->getStartBeat().inBeats() << " for " << n->getLengthBeats().inBeats();

                    if (why.isNotEmpty() && notesDiffering++ == 0)
                        firstNote = "step " + juce::String (step) + " (" + kinds[what] + "): " + why;
                }

                // Where the piano roll puts this clip's notes behind each other, and the shift
                // between them
                for (int j = 0; j < own.size(); ++j)
                {
                    auto* target = engine::nodeOf (*own[j]);

                    if (node == nullptr || target == nullptr)
                        continue;

                    const auto shift = engine::song::beatsOf (*node, *tempo).contentStart - engine::song::beatsOf (*target, *tempo).contentStart;
                    const auto tShift = own[i]->getContentStartBeat().inBeats() - own[j]->getContentStartBeat().inBeats();

                    if (! near (shift, tShift))
                        ++shiftsDiffering;

                    const auto from = random.nextInt (16) - 4.0, to = from + 1.0 + random.nextInt (20);
                    std::vector<engine::song::PlayedNote> played;
                    engine::song::playedNotes (*node, *tempo, tShift, from, to, played);
                    const auto expected = tracktionPlayed (*own[i], tShift, from, to);
                    ++playedCompared;
                    bool same = played.size() == expected.size();

                    for (size_t k = 0; same && k < played.size(); ++k)
                        same = played[k].pitch == expected[k].pitch && std::abs (played[k].start - expected[k].start) < 1.0e-9
                                 && std::abs (played[k].length - expected[k].length) < 1.0e-9;

                    if (! same && playedDiffering++ == 0)
                        firstPlayed = "step " + juce::String (step) + " (" + kinds[what] + "): " + own[i]->getName() + " in " + own[j]->getName() + ", "
                                        + juce::String ((int) played.size()) + " notes, Tracktion's " + juce::String ((int) expected.size());
                }
            }
        }

        c.check ("detail views: notes added, moved, transposed, resized and removed in the piano roll written as Tracktion writes them, "
                 "400 steps with clips moved, offset, looped and the tempo changed, undone and redone",
                 sequencesDiffering == 0, firstSequence);
        c.check ("detail views: every note's pitch, start, length and velocity read from the song, as Tracktion's notes have them (" + juce::String (notesCompared) + " notes)",
                 notesDiffering == 0, firstNote);
        c.check ("detail views: the notes of other clips the piano roll shows, where they sound, and how far each clip's beats are from another's, "
                 "as worked out from Tracktion's clips (" + juce::String (playedCompared) + " views)",
                 playedDiffering == 0 && shiftsDiffering == 0, firstPlayed + (shiftsDiffering > 0 ? " " + juce::String (shiftsDiffering) + " shifts differ" : juce::String()));
    }

    void trackStatesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("track states");
        folder.createDirectory();

        // Once with the engine's history, once with the engine off (a mirror kept for the song)
        for (const bool withHistory : { true, false })
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (withHistory ? "with-history.tracktionedit" : "engine-off.tracktionedit"));
            auto& e = *edit;
            std::unique_ptr<engine::EditHistory> history;

            if (withHistory)
                history = std::make_unique<engine::EditHistory> (e);

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            const auto mirrorsBefore = engine::getNumSongMirrorsMade();
            const auto routingsBefore = engine::getNumRoutingsMade();

            // Two folders (a submix and not), tracks in and out of them
            auto submix = engine::edits::insertNewFolderTrack (e, nullptr, nullptr, true);
            auto plain = engine::edits::insertNewFolderTrack (e, nullptr, submix.get(), false);

            for (int i = 0; i < 3; ++i)
            {
                engine::edits::insertNewAudioTrack (e, submix.get(), nullptr);
                engine::edits::insertNewAudioTrack (e, plain.get(), nullptr);
                engine::edits::insertNewAudioTrack (e, nullptr, te::getAllTracks (e).getLast());
            }

            juce::Random random (withHistory ? 31 : 32);
            constexpr int steps = 300;
            int sameSteps = 0, compared = 0, changes = 0, destinationsDiffering = 0;
            juce::String firstDifferent, firstDestination;
            const char* kinds[] = { "muted", "soloed", "isolated", "a solo clicked", "sent to another track", "sent to the output",
                                    "moved", "a track added", "a track deleted", "undone", "redone" };

            for (int step = 0; step < steps; ++step)
            {
                auto tracks = te::getAllTracks (e);
                tracks.removeIf ([] (te::Track* t) { return ! (t->isAudioTrack() || t->isFolderTrack()); });
                auto audio = te::getAudioTracks (e);
                const int what = random.nextInt (11);
                auto* t = tracks[random.nextInt (tracks.size())];
                auto* a = audio[random.nextInt (audio.size())];
                e.getUndoManager().beginNewTransaction ("Step " + juce::String (step));

                switch (what)
                {
                    case 0: engine::edits::setMuted (*t, ! t->isMuted (false)); break;
                    case 1: engine::edits::setSoloed (*t, ! t->isSolo (false)); break;
                    case 2: engine::edits::setSoloIsolated (*t, ! t->isSoloIsolate (false)); break;
                    case 3: engine::edits::clickSolo (*t, random.nextBool()); break;
                    case 4:
                    {
                        // To a track it could go to, as the app offers them: not itself, not from in a
                        // submix, and not round in a circle
                        auto* to = audio[random.nextInt (audio.size())];

                        if (a != nullptr && to != nullptr && to != a && ! a->isPartOfSubmix() && ! to->getOutput().feedsInto (a))
                            engine::edits::setOutputToTrack (*a, to);

                        break;
                    }
                    case 5: if (a != nullptr) engine::edits::setOutputToDefaultDevice (*a, false); break;
                    case 6:
                    {
                        auto* into = random.nextBool() ? static_cast<te::Track*> (random.nextBool() ? submix.get() : plain.get()) : nullptr;

                        if (t != into && t != submix.get() && t != plain.get())
                            engine::edits::moveTrack (*t, into, nullptr);

                        break;
                    }
                    case 7: if (audio.size() < 16) engine::edits::insertNewAudioTrack (e, random.nextBool() ? submix.get() : nullptr, nullptr); break;
                    case 8: if (audio.size() > 4 && a != nullptr) engine::edits::deleteTrack (a); break;
                    case 9: e.getUndoManager().undo(); break;
                    default: e.getUndoManager().redo(); break;
                }

                ++changes;

                // Read over and over, as views do
                for (int i = 0; i < 20; ++i)
                    engine::routingOf (e);

                bool same = engine::routingOf (e)->anySoloed() == e.areAnyTracksSolo();
                juce::String why = same ? juce::String() : "anything soloed";

                for (auto* track : te::getAllTracks (e))
                {
                    if (! (track->isAudioTrack() || track->isFolderTrack()))
                        continue;

                    ++compared;

                    for (const bool b : { false, true })
                    {
                        auto agree = [&] (const char* what_, bool ours, bool theirs)
                        {
                            if (ours != theirs && why.isEmpty())
                                why = track->getName() + " " + what_ + (b ? " (indirectly)" : "") + ": " + (ours ? "yes" : "no") + ", Tracktion's " + (theirs ? "yes" : "no");

                            return ours == theirs;
                        };

                        same = agree ("muted", engine::isMuted (*track, b), track->isMuted (b)) && same;
                        same = agree ("soloed", engine::isSoloed (*track, b), track->isSolo (b)) && same;
                        same = agree ("isolated", engine::isSoloIsolated (*track, b), track->isSoloIsolate (b)) && same;
                    }

                    if (auto* at = dynamic_cast<te::AudioTrack*> (track))
                    {
                        same = (engine::isPartOfSubmix (*track) == at->isPartOfSubmix() || (why.isEmpty() && (why = track->getName() + " in a submix").isNotEmpty() && false)) && same;

                        // Where its sound goes
                        auto* ours = engine::routingOf (e)->destination (*engine::nodeOf (*track));
                        auto* theirs = at->getOutput().getDestinationTrack();
                        const auto ourId = ours != nullptr ? engine::song::Track { *ours }.id() : 0;
                        const auto theirId = theirs != nullptr ? theirs->itemID.getRawID() : 0;

                        if (ourId != theirId)
                        {
                            ++destinationsDiffering;

                            if (firstDestination.isEmpty())
                                firstDestination = "step " + juce::String (step) + " (" + kinds[what] + "): " + track->getName() + " (output \""
                                                     + at->getOutput().getOutputName() + "\") to " + juce::String ((juce::int64) ourId) + ", Tracktion's "
                                                     + juce::String ((juce::int64) theirId);
                        }
                    }
                }

                if (same)
                    ++sameSteps;
                else if (firstDifferent.isEmpty())
                    firstDifferent = "step " + juce::String (step) + " (" + kinds[what] + "): " + why;
            }

            c.check ("track states: where each track's sound goes, the same as Tracktion's", destinationsDiffering == 0, firstDestination);
            const auto mirrors = engine::getNumSongMirrorsMade() - mirrorsBefore;
            const auto routings = engine::getNumRoutingsMade() - routingsBefore;
            const juce::String how (withHistory ? "with the engine's history" : "with the engine off");

            c.check ("track states: muted, soloed and isolated, each its own and as it's heard, in a submix, and anything soloed, read through the engine "
                       "as Tracktion's tracks have them, " + juce::String (steps) + " steps of switches, outputs, moves, tracks added and deleted, undone and redone ("
                       + juce::String (compared) + " tracks compared), " + how, sameSteps == steps, firstDifferent);
            c.check ("track states: the song mirrored " + juce::String (withHistory ? "by its history alone" : "once and kept") + ", how it's heard worked out at most once a change ("
                       + juce::String (routings) + " for " + juce::String (changes) + "), " + how,
                     mirrors == (withHistory ? 0 : 1) && routings <= changes + 1, juce::String (mirrors) + " mirrors");
        }
    }

    void songTempoAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("song tempo");
        folder.createDirectory();
        auto edit = te::createEmptyEdit (engine, folder.getChildFile ("song-tempo.tracktionedit"));
        auto& e = *edit;
        engine::EditHistory history (e);
        auto& ts = e.tempoSequence;

        juce::Random random (777);
        constexpr int steps = 150;
        int sameSteps = 0, remadeOnce = 0, tempoSteps = 0, keptOver = 0, otherSteps = 0;
        double worst = 0.0;
        juce::String firstDifferent;
        const char* kinds[] = { "the song's tempo", "a tempo and curve", "a new tempo", "a new time signature", "a time signature",
                                "the song's time signature", "undone", "redone", "a track renamed" };

        for (int step = 0; step < steps; ++step)
        {
            const int what = random.nextInt (9);
            e.getUndoManager().beginNewTransaction ("Step " + juce::String (step));
            const auto madeBefore = engine::getNumTempoMapsMade();
            engine::tempoOf (e);
            const auto madeAfterRead = engine::getNumTempoMapsMade();

            switch (what)
            {
                case 0: engine::setSongBpm (e, 60.0 + random.nextDouble() * 120.0); break;
                case 1:
                {
                    auto* t = ts.getTempo (random.nextInt (ts.getNumTempos()));
                    engine::edits::setTempo (*t, 60.0 + random.nextDouble() * 120.0, random.nextBool() ? 0.0f : (float) (random.nextDouble() - 0.5));
                    break;
                }
                case 2: engine::edits::insertTempo (ts, te::BeatPosition::fromBeats (1.0 + random.nextInt (64)), 60.0 + random.nextDouble() * 120.0,
                                                    random.nextBool() ? 0.0f : (float) (random.nextDouble() - 0.5)); break;
                case 3: engine::edits::insertTimeSig (ts, te::BeatPosition::fromBeats (4.0 * (1 + random.nextInt (16)))); break;
                case 4:
                {
                    const char* sigs[] = { "3/4", "6/8", "4/4", "5/4", "7/8" };
                    engine::edits::setTimeSignature (*ts.getTimeSig (random.nextInt (ts.getNumTimeSigs())), sigs[random.nextInt (5)]);
                    break;
                }
                case 5: engine::setSongTimeSignature (e, random.nextBool() ? 3 : 4, 4); break;
                case 6: e.getUndoManager().undo(); break;
                case 7: e.getUndoManager().redo(); break;
                default:
                    if (auto t = te::getAudioTracks (e).getFirst())
                        engine::edits::setName (*t, "Track " + juce::String (step));
                    break;
            }

            // Read many times: made again at most once, and only after a change of tempo
            const auto tempo = engine::tempoOf (e);

            for (int i = 0; i < 50; ++i)
                engine::tempoOf (e);

            const auto made = engine::getNumTempoMapsMade() - madeAfterRead;
            juce::ignoreUnused (madeBefore);

            if (what == 8)
            {
                ++otherSteps;
                keptOver += made == 0 ? 1 : 0;
            }
            else
            {
                ++tempoSteps;
                remadeOnce += made <= 1 ? 1 : 0;
            }

            // The same as the song's tempo read afresh, and as Tracktion's tempo sequence
            engine::EditSongWriter w (e);
            const auto fresh = engine::TempoMap::fromSong (w.root());
            bool same = tempo->tempos().size() == fresh.tempos().size() && tempo->timeSigs().size() == fresh.timeSigs().size();
            juce::String why;

            auto near = [&] (double a, double b, const juce::String& what_)
            {
                worst = std::max (worst, std::abs (a - b));

                if (std::abs (a - b) > 1e-9 && why.isEmpty())
                    why = what_ + ": " + juce::String (a, 12) + " and Tracktion's " + juce::String (b, 12);

                return std::abs (a - b) <= 1e-9;
            };

            for (int i = 0; i < 20; ++i)
            {
                const auto t = random.nextDouble() * 120.0;
                const auto pos = te::TimePosition::fromSeconds (t);
                const auto beat = random.nextDouble() * 200.0;
                const auto bb = tempo->toBarsAndBeats (t);
                const auto theirs = ts.toBarsAndBeats (pos);
                same = near (tempo->toBeats (t), ts.toBeats (pos).inBeats(), "beats at " + juce::String (t)) && same;
                same = near (tempo->toSeconds (beat), ts.toTime (te::BeatPosition::fromBeats (beat)).inSeconds(), "time at beat " + juce::String (beat)) && same;
                same = near (bb.bars, theirs.bars, "bar at " + juce::String (t)) && near (bb.beats, theirs.beats.inBeats(), "beat in the bar at " + juce::String (t)) && same;
                same = near (fresh.toBeats (t), tempo->toBeats (t), "read afresh at " + juce::String (t)) && same;
            }

            same = near (engine::songBpm (e), ts.getTempo (0)->getBpm(), "the song's tempo")
                && near (engine::songTimeSignature (e).numerator, ts.getTimeSig (0)->numerator.get(), "the song's time signature")
                && near (engine::songTimeSignature (e).denominator, ts.getTimeSig (0)->denominator.get(), "its denominator") && same;

            if (same)
                ++sameSteps;
            else if (firstDifferent.isEmpty())
                firstDifferent = "step " + juce::String (step) + " (" + kinds[what] + "): " + why;
        }

        c.check ("song tempo: kept by the engine, its beats, times, bars and the song's tempo and time signature the same as Tracktion's, "
                   + juce::String (steps) + " steps of tempo changes, undone and redone (" + juce::String (ts.getNumTempos()) + " tempos, "
                   + juce::String (ts.getNumTimeSigs()) + " time signatures left; at most " + juce::String (worst) + " apart)",
                 sameSteps == steps, firstDifferent);
        c.check ("song tempo: made again at most once after a change of tempo however often it's read (" + juce::String (tempoSteps)
                   + " changes), and not after other changes (" + juce::String (otherSteps) + ")",
                 remadeOnce == tempoSteps && keptOver == otherSteps,
                 juce::String (remadeOnce) + ", " + juce::String (keptOver));
    }

    void markersAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("markers");
        folder.createDirectory();
        juce::String xml;

        // 97 BPM in 4/4, then 130 in 3/4 from 40 s: markers go where a bar keeps to one tempo
        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("markers.tracktionedit"));
            auto& e = *edit;
            e.tempoSequence.getTempos()[0]->setBpm (97.0);
            const auto at = e.tempoSequence.toBeats (te::TimePosition::fromSeconds (40.0));
            e.tempoSequence.insertTempo (at, 130.0, 0.0f);
            e.tempoSequence.insertTimeSig (at)->setStringTimeSig ("3/4");
            xml = e.state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        const int mode = engine.getPropertyStorage().getProperty (te::SettingID::newMarker);

        auto markersOf = [] (te::Edit& e) { return e.getMarkerManager().getMarkers(); };

        juce::Random random (4242);
        constexpr int steps = 200;
        int sameSteps = 0, sameFinds = 0, finds = 0;
        juce::String firstFind;
        const char* kinds[] = { "an added marker", "an added marker", "a moved marker", "a renamed marker", "a marker taken out" };
        const char* names[] = { "Verse", "Chorus", "", "a marker with a name that goes on" };

        for (int step = 0; step < steps; ++step)
        {
            const int count = markersOf (reference).size();
            int what = random.nextInt (5);

            if (count == 0)
                what = 0;

            const int pick = count == 0 ? 0 : random.nextInt (count);
            const auto name = juce::String (names[random.nextInt (4)]);
            double start = random.nextBool() ? random.nextDouble() * 30.0 : 45.0 + random.nextDouble() * 30.0;

            if (random.nextInt (4) == 0)
                start = std::round (start);     // (some at the same time as another)

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                auto& mm = e->getMarkerManager();
                te::MarkerClip::Ptr marker = count == 0 ? nullptr : markersOf (*e)[pick];
                const auto pos = te::TimePosition::fromSeconds (start);

                if (e == &reference)
                {
                    switch (what)
                    {
                        case 0: case 1:
                        {
                            // (a bar long, as the engine measures one: see below)
                            const auto number = mm.getNextUniqueID();
                            const auto bar = te::TimeDuration::fromSeconds (engine::song::barFrom (engine::songTempoOf (*e), start));
                            if (auto m = mm.createMarker (number, pos, bar, nullptr))
                                m->setName (name.isNotEmpty() ? name : "Marker " + juce::String (number));
                            break;
                        }
                        case 2: marker->setStart (pos, false, true); break;
                        case 3: marker->setName (name); break;
                        default: marker->removeFromParent(); break;
                    }

                    continue;
                }

                engine::EditSongWriter w (*e);
                const auto& song = w.root();
                const auto* node = marker != nullptr ? w.nodeFor (marker->state) : nullptr;

                switch (what)
                {
                    case 0: case 1:
                    {
                        const auto number = engine::song::nextMarkerNumber (song);
                        engine::song::addMarker (w, song, start, engine::song::barFrom (engine::songTempoOf (*e), start),
                                                 (name.isNotEmpty() ? name : "Marker " + juce::String (number)).toStdString(), number,
                                                 mode == 0 || (mode == 2 && e->getTimecodeFormat().isBarsBeats()));
                        break;
                    }
                    case 2: engine::song::setClipStart (w, *node, start, false, true); break;
                    case 3: engine::song::setProperty (w, *node, "name", name.toStdString()); break;
                    default: engine::song::removeClip (w, *node); break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;

            // What's found, as Tracktion's marker manager finds it
            auto& mm = reference.getMarkerManager();
            engine::EditSongWriter w (*x.viaEngine);
            const auto& song = w.root();

            auto same = [&] (te::MarkerClip* m, const engine::Node* n)
            {
                return (m == nullptr && n == nullptr)
                    || (m != nullptr && n != nullptr && m->itemID.getRawID() == engine::song::Clip { *n }.id());
            };

            auto found = [&] (const juce::String& what_, bool ok)
            {
                ++finds;
                sameFinds += ok ? 1 : 0;

                if (! ok && firstFind.isEmpty())
                    firstFind = "step " + juce::String (step) + ": " + what_;
            };

            // (Tracktion's markers at the same time come in no set order, so which of them is
            // next isn't either: it's the time that's compared, and the rest as a set)
            auto sameTime = [] (te::MarkerClip* m, const engine::Node* n)
            {
                return (m == nullptr && n == nullptr)
                    || (m != nullptr && n != nullptr && std::abs (m->getPosition().getStart().inSeconds() - engine::song::placeOf (*n).start) < 1e-9);
            };

            const auto t = random.nextInt (3) == 0 ? (double) random.nextInt (80) : random.nextDouble() * 80.0;
            found ("next after " + juce::String (t), sameTime (mm.getNextMarker (te::TimePosition::fromSeconds (t)), engine::song::markerAfter (song, t)));
            auto startOf = [] (te::MarkerClip* m) { return m != nullptr ? juce::String (m->getPosition().getStart().inSeconds(), 17) : juce::String ("none"); };
            auto ourStart = [] (const engine::Node* n) { return n != nullptr ? juce::String (engine::song::placeOf (*n).start, 17) : juce::String ("none"); };
            found ("previous before " + juce::String (t) + ": " + startOf (mm.getPrevMarker (te::TimePosition::fromSeconds (t))) + " and "
                     + ourStart (engine::song::markerBefore (song, t)), sameTime (mm.getPrevMarker (te::TimePosition::fromSeconds (t)), engine::song::markerBefore (song, t)));
            found ("the next number free", mm.getNextUniqueID() == engine::song::nextMarkerNumber (song));

            for (int n = 1; n <= 8; ++n)
                found ("marker " + juce::String (n), same (mm.getMarkerByID (n), engine::song::markerNumbered (song, n)));

            const auto refMarkers = markersOf (reference);
            const auto ours = engine::song::markersOf (song);
            bool inOrder = (size_t) refMarkers.size() == ours.size();

            std::vector<std::pair<double, uint64_t>> theirs, ourOrder;

            for (auto& m : refMarkers)
                theirs.push_back ({ m->getPosition().getStart().inSeconds(), m->itemID.getRawID() });

            for (auto& m : ours)
                ourOrder.push_back ({ m.start, engine::song::Clip { *m.node }.id() });

            inOrder = inOrder && std::is_sorted (ourOrder.begin(), ourOrder.end(), [] (auto& a, auto& b) { return a.first < b.first; });
            // (the same markers, at the same times to within the last digit of a place)
            auto byId = [] (auto& a, auto& b) { return a.second < b.second; };
            std::sort (theirs.begin(), theirs.end(), byId);
            std::sort (ourOrder.begin(), ourOrder.end(), byId);

            for (size_t i = 0; inOrder && i < ours.size(); ++i)
                inOrder = theirs[i].second == ourOrder[i].second && std::abs (theirs[i].first - ourOrder[i].first) < 1e-9;

            found ("the markers in order", inOrder);
        }

        c.check ("markers: added, moved, renamed and taken out through the engine leave the edit as Tracktion's calls did, "
                   + juce::String (steps) + " steps (" + juce::String (markersOf (reference).size()) + " markers left), with the engine's history and with the engine off",
                 sameSteps == steps, x.firstDifferent);
        c.check ("markers: the next, the previous, one by its number, the next number free and all in order, found as Tracktion's marker manager finds them, "
                   + juce::String (finds) + " times", sameFinds == finds, firstFind);

        // A marker lasts the bar it starts: in 3/4 three beats, where Tracktion's lasted four
        {
            auto tempo = engine::songTempoOf (*x.viaEngine);
            const auto pos = te::TimePosition::fromSeconds (60.0);
            const auto theirs = reference.tempoSequence.getTempoAt (pos).getMatchingTimeSig().numerator.get()
                                  * reference.tempoSequence.getTempoAt (pos).getApproxBeatLength().inSeconds();
            const auto bar = engine::song::barFrom (tempo, 60.0);
            c.check ("markers: one made in 3/4 lasts three beats", std::abs (bar - 3 * 60.0 / 130.0) < 1e-12
                       && std::abs (tempo.toBeats (60.0 + bar) - tempo.toBeats (60.0) - 3.0) < 1e-9,
                     juce::String (bar) + " (Tracktion's " + juce::String (theirs) + ")");
        }

        // and over a change of tempo, the bar, where Tracktion's lasted a bar at the tempo before
        {
            auto tempo = engine::songTempoOf (*x.viaEngine);
            const auto bar = engine::song::barFrom (tempo, 38.0);
            const auto endBeat = tempo.toBeats (38.0 + bar);
            c.check ("markers: one made over a change of tempo lasts the bar from it, to the beat", std::abs (endBeat - tempo.toBeats (38.0) - 4.0) < 1e-9
                       && std::abs (bar - 4 * 60.0 / 97.0) > 0.01, juce::String (bar));
        }
    }

    void clipsMadeAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("clips-made");
        folder.createDirectory();

        // Audio as the app is given it: a plain take, and a loop that says its beats and key
        auto writeWav = [&folder] (const juce::String& name, double seconds, std::unordered_map<juce::String, juce::String> metadata)
        {
            auto file = folder.getChildFile (name);
            file.deleteFile();
            juce::AudioBuffer<float> b (1, (int) (seconds * 44100.0));

            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.25f * std::sin ((float) i * 0.05f));

            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
            juce::WavAudioFormat wav;

            if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1)
                                                                                           .withBitsPerSample (16).withMetadataValues (metadata)))
                writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());

            return file;
        };

        const auto plain = writeWav ("take.wav", 1.5, {});
        const auto loop = writeWav ("loop.wav", 2.0, { { juce::WavAudioFormat::acidBeats, "4" }, { juce::WavAudioFormat::acidNumerator, "4" },
                                                       { juce::WavAudioFormat::acidDenominator, "4" }, { juce::WavAudioFormat::acidRootSet, "1" },
                                                       { juce::WavAudioFormat::acidRootNote, "60" }, { juce::WavAudioFormat::acidTempo, "120" } });
        const std::array<juce::File, 3> files { plain, loop, juce::File() };

        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("clips-made.tracktionedit"));
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            e.getSceneList().ensureNumberOfScenes (3);

            for (auto t : te::getAudioTracks (e))
                t->getClipSlotList().ensureNumberOfSlots (3);

            te::getAudioTracks (e)[0]->setColour (juce::Colour (0xff3a7bd5));
            e.tempoSequence.getTempos()[0]->setBpm (97.0);
            xml = e.state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;

        auto clipsOf = [] (te::Edit& e)
        {
            juce::Array<te::Clip*> clips;

            for (auto t : te::getAudioTracks (e))
                for (auto clip : t->getClips())
                    clips.add (clip);

            return clips;
        };

        juce::Random random (9595);
        constexpr int steps = 300;
        int sameSteps = 0, inSlots = 0, past = 0;
        const char* kinds[] = { "a MIDI clip", "an audio clip", "a MIDI clip in a slot", "an audio clip in a slot",
                                "a copy as it is", "a copy named and placed", "a move", "a clip taken out" };
        const char* names[] = { "MIDI Clip", "Keys", "Take 3", "a name that goes on for rather longer than most names do, and then some more" };
        std::vector<int> stepKinds;

        for (int step = 0; step < steps; ++step)
        {
            const auto refClips = clipsOf (reference);
            int what = random.nextInt (8);

            if (refClips.isEmpty() && what >= 4)
                what = random.nextInt (4);

            stepKinds.push_back (what);
            const int pick = refClips.isEmpty() ? 0 : random.nextInt (refClips.size());
            const int trackPick = random.nextInt (3), slotPick = random.nextInt (3);
            const auto name = juce::String (names[random.nextInt (4)]);
            const auto& file = files[(size_t) random.nextInt (3)];

            // Mostly where the app puts clips; now and then at or past the end of the longest song
            double start = random.nextInt (4) == 0 ? std::round (random.nextDouble() * 64.0) / 4.0 : random.nextDouble() * 30.0;
            double length = 0.25 + random.nextDouble() * 6.0;

            if (random.nextInt (25) == 0)
            {
                start = engine::song::longestSong - (random.nextBool() ? 2.0 : -1.0);
                ++past;
            }

            const te::TimeRange range (te::TimePosition::fromSeconds (start), te::TimeDuration::fromSeconds (length));
            const te::ClipPosition position { range, te::TimeDuration::fromSeconds (random.nextBool() ? 0.0 : random.nextDouble()) };

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto* track = te::getAudioTracks (*e)[trackPick];
                auto* slot = track->getClipSlotList().getClipSlots()[slotPick];
                auto* clip = clipsOf (*e)[pick];

                switch (what)
                {
                    case 0:
                        if (before) track->insertMIDIClip (name, range, nullptr); else engine::edits::insertMIDIClip (*track, name, range);
                        break;

                    case 1:
                        if (before) track->insertWaveClip (name, file, position, false); else engine::edits::insertWaveClip (*track, name, file, position);
                        break;

                    case 2:
                        if (before) te::insertMIDIClip (*slot, name, range); else engine::edits::insertMIDIClip (*slot, name, range);
                        inSlots += before ? 1 : 0;
                        break;

                    case 3:
                        if (before) te::insertWaveClip (*slot, name, file, position, te::DeleteExistingClips::no);
                        else engine::edits::insertWaveClip (*slot, name, file, position);
                        inSlots += before ? 1 : 0;
                        break;

                    case 4:
                    {
                        auto copy = clip->state.createCopy();
                        te::EditItemID::remapIDs (copy, nullptr, *e);
                        if (before) track->insertClipWithState (copy); else engine::edits::insertClipWithState (*track, copy);
                        break;
                    }

                    case 5:
                    {
                        auto copy = clip->state.createCopy();
                        if (before) track->insertClipWithState (copy, name, clip->type, position, false, false);
                        else engine::edits::insertClipWithState (*track, copy, name, position);
                        break;
                    }

                    case 6:
                        if (before) clip->setStart (range.getStart(), false, true);
                        else engine::edits::setClipStart (*clip, range.getStart(), false, true);
                        break;

                    default:
                        if (before) clip->removeFromParent(); else engine::edits::removeClip (*clip);
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        // (Clips that took a loop's beats and key from its file)
        int looped = 0;

        for (auto clip : clipsOf (reference))
            looped += clip->state.getChildWithName (te::IDs::LOOPINFO).isValid() && clip->state[te::IDs::autoTempo] ? 1 : 0;

        c.check ("clips made: MIDI and audio clips made through the engine, on tracks and in clip slots, new and copied, leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (clipsOf (reference).size()) + " clips on tracks, " + juce::String (looped)
                 + " of them loops stretched to the tempo; " + juce::String (inSlots) + " made in slots, " + juce::String (past) + " at the end of the longest song; " + juce::String (x.onlyLastDigit)
                 + " compared with a place differing only past its 15th digit), with the engine's history and with the engine off",
                 sameSteps == steps, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;
        x.anyOrder = true;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step) + " (" + kinds[stepKinds[(size_t) (steps - undone + step)]] + ")") && redoneSame;
        }

        c.check ("clips made: and undone and redone step by step the same, " + juce::String (undone) + " steps back ("
                   + juce::String (x.onlyOrder) + " compared with an audio clip's source elsewhere among its properties)",
                 undone > 50 && undoneSame && redoneSame, x.firstDifferent);

        x.history.reset();
    }

    void clipsSplitAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("clips-split");
        folder.createDirectory();

        const auto take = folder.getChildFile ("take.wav");

        {
            take.deleteFile();
            juce::AudioBuffer<float> b (1, 44100 * 3);

            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.25f * std::sin ((float) i * 0.03f));

            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (take);
            juce::WavAudioFormat wav;

            if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1).withBitsPerSample (16)))
                writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }

        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("clips-split.tracktionedit"));
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            e.getSceneList().ensureNumberOfScenes (2);

            for (auto t : te::getAudioTracks (e))
                t->getClipSlotList().ensureNumberOfSlots (2);

            e.tempoSequence.getTempos()[0]->setBpm (111.0);
            xml = e.state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;

        // Every clip, on tracks and in slots, in the same order in each edit
        auto clipsOf = [] (te::Edit& e)
        {
            juce::Array<te::Clip*> clips;

            for (auto t : te::getAudioTracks (e))
            {
                for (auto clip : t->getClips())
                    clips.add (clip);

                for (auto slot : t->getClipSlotList().getClipSlots())
                    if (auto clip = slot->getClip())
                        clips.add (clip);
            }

            return clips;
        };

        juce::Random random (4747);
        constexpr int steps = 300;
        int sameSteps = 0, splits = 0, regions = 0, looped = 0, slotSplits = 0, slotSplitMade = 0;
        const char* kinds[] = { "a clip made", "a clip looped and faded", "a split", "a duplicate", "a region cleared",
                                "audio put in over what's there", "a copy put in over what's there", "a clip taken out" };
        std::vector<int> stepKinds;

        for (int step = 0; step < steps; ++step)
        {
            const auto refClips = clipsOf (reference);
            int what = refClips.size() < 3 ? 0 : random.nextInt (8);
            stepKinds.push_back (what);

            const int pick = refClips.isEmpty() ? 0 : random.nextInt (refClips.size());
            const int trackPick = random.nextInt (3), slotPick = random.nextInt (2);
            const bool midi = random.nextBool(), inSlot = random.nextInt (5) == 0;

            // (Tracktion's split of a clip slot's clip put the second half in the same slot,
            // which took out the first, then went on changing the clip it had taken out; the
            // engine splits no clip slot's clip, so the edit's left as it was)
            const bool slotSplit = what == 2 && refClips[pick]->getClipSlot() != nullptr;
            slotSplits += slotSplit ? 1 : 0;
            const double start = random.nextInt (3) == 0 ? std::round (random.nextDouble() * 80.0) / 4.0 : random.nextDouble() * 20.0;
            const double length = 0.5 + random.nextDouble() * 6.0;
            const double fraction = random.nextDouble() * 1.2 - 0.1, fraction2 = random.nextDouble();
            const te::TimeRange range (te::TimePosition::fromSeconds (start), te::TimeDuration::fromSeconds (length));

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto* track = te::getAudioTracks (*e)[trackPick];
                auto* slot = track->getClipSlotList().getClipSlots()[slotPick];
                auto* clip = clipsOf (*e)[pick];
                const auto place = clip != nullptr ? clip->getPosition().time : te::TimeRange();
                const auto within = place.getStart() + place.getLength() * fraction;

                switch (what)
                {
                    case 0:
                    {
                        const te::ClipPosition position { range, te::TimeDuration::fromSeconds (fraction2) };

                        if (inSlot) { if (before) te::insertMIDIClip (*slot, "Slot", range); else engine::edits::insertMIDIClip (*slot, "Slot", range); }
                        else if (midi) { if (before) track->insertMIDIClip ("Notes", range, nullptr); else engine::edits::insertMIDIClip (*track, "Notes", range); }
                        else if (before) track->insertWaveClip ("Take", take, position, false);
                        else engine::edits::insertWaveClip (*track, "Take", take, position);
                        break;
                    }

                    case 1:
                        // What the splits have to keep: loops, offsets into them, and fades
                        {
                            const auto beats = clip->getLengthInBeats();
                            clip->setLoopRangeBeats ({ te::BeatPosition(), te::BeatDuration::fromBeats (std::max (0.5, std::round (beats.inBeats() * fraction2 * 2.0) / 2.0)) });
                            looped += before ? 1 : 0;
                        }

                        if (auto* acb = dynamic_cast<te::AudioClipBase*> (clip))
                        {
                            acb->setFadeIn (place.getLength() * 0.2);
                            acb->setFadeOut (place.getLength() * 0.3);
                        }
                        break;

                    case 2:
                        if (slotSplit) { if (! before) slotSplitMade += engine::edits::splitClip (*clip, within) != nullptr ? 1 : 0; }
                        else if (before) te::split (*clip, within);
                        else engine::edits::splitClip (*clip, within);
                        splits += before && ! slotSplit ? 1 : 0;
                        break;

                    case 3:
                        if (before) te::duplicateClip (*clip); else engine::edits::duplicateClip (*clip);
                        break;

                    case 4:
                    {
                        const te::TimeRange region (place.getStart() + place.getLength() * fraction, te::TimeDuration::fromSeconds (fraction2 * 4.0));
                        if (before) track->deleteRegion (region, nullptr); else engine::edits::deleteRegion (*track, region);
                        regions += before ? 1 : 0;
                        break;
                    }

                    case 5:
                        if (inSlot)
                        {
                            // From the start of the slot, as the app drops audio on one
                            const te::TimeRange fromStart (te::TimePosition(), range.getLength());
                            if (before) te::insertWaveClip (*slot, "Over", take, { fromStart, {} }, te::DeleteExistingClips::yes);
                            else engine::edits::insertWaveClip (*slot, "Over", take, { fromStart, {} }, true);
                        }
                        else
                        {
                            if (before) track->insertWaveClip ("Over", take, { range, {} }, true);
                            else engine::edits::insertWaveClip (*track, "Over", take, { range, {} }, true);
                        }
                        break;

                    case 6:
                    {
                        auto copy = clip->state.createCopy();
                        if (before) track->insertClipWithState (copy, "Recorded", clip->type, { range, {} }, true, false);
                        else engine::edits::insertClipWithState (*track, copy, "Recorded", { range, {} }, true);
                        break;
                    }

                    default:
                        if (before) clip->removeFromParent(); else engine::edits::removeClip (*clip);
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("clips split: clips split, duplicated and cleared from regions through the engine, on tracks and in clip slots, looped and faded, leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (clipsOf (reference).size()) + " clips left; " + juce::String (splits) + " splits, "
                 + juce::String (regions) + " regions cleared, " + juce::String (looped) + " clips looped, " + juce::String (slotSplits)
                 + " clip slots' clips left unsplit; " + juce::String (x.onlyLastDigit)
                 + " compared with a place differing only past its 15th digit), with the engine's history and with the engine off",
                 sameSteps == steps && slotSplits > 0 && slotSplitMade == 0, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;
        x.anyOrder = true;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step) + " (" + kinds[stepKinds[(size_t) (steps - undone + step)]] + ")") && redoneSame;
        }

        c.check ("clips split: and undone and redone step by step the same, " + juce::String (undone) + " steps back ("
                   + juce::String (x.onlyOrder) + " compared with an audio clip's source elsewhere among its properties)",
                 undone > 50 && undoneSame && redoneSame, x.firstDifferent);

        x.history.reset();
    }

    void clipLevelsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("clip-levels");
        folder.createDirectory();

        auto writeWav = [&folder] (const juce::String& name, double seconds, std::unordered_map<juce::String, juce::String> metadata)
        {
            auto file = folder.getChildFile (name);
            file.deleteFile();
            juce::AudioBuffer<float> b (1, (int) (seconds * 44100.0));

            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.25f * std::sin ((float) i * 0.04f));

            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
            juce::WavAudioFormat wav;

            if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1)
                                                                                           .withBitsPerSample (16).withMetadataValues (metadata)))
                writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());

            return file;
        };

        const auto plain = writeWav ("take.wav", 2.5, {});
        const auto loop = writeWav ("loop.wav", 2.0, { { juce::WavAudioFormat::acidBeats, "4" }, { juce::WavAudioFormat::acidNumerator, "4" },
                                                       { juce::WavAudioFormat::acidDenominator, "4" }, { juce::WavAudioFormat::acidTempo, "120" } });

        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("clip-levels.tracktionedit"));
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            for (int i = 0; i < 2; ++i)
                e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            e.tempoSequence.getTempos()[0]->setBpm (104.0);
            xml = e.state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;

        auto clipsOf = [] (te::Edit& e)
        {
            juce::Array<te::Clip*> clips;

            for (auto t : te::getAudioTracks (e))
                for (auto clip : t->getClips())
                    clips.add (clip);

            return clips;
        };

        juce::Random random (5353);
        constexpr int steps = 400;
        int sameSteps = 0, loopsSet = 0, loopsOff = 0, fades = 0;
        const char* kinds[] = { "a clip made", "a gain", "a fade in", "a fade out", "a loop", "a loop turned off", "a place", "a move" };
        std::vector<int> stepKinds;

        for (int step = 0; step < steps; ++step)
        {
            const auto refClips = clipsOf (reference);
            int what = refClips.size() < 3 || random.nextInt (12) == 0 ? 0 : 1 + random.nextInt (7);
            stepKinds.push_back (what);

            const int pick = refClips.isEmpty() ? 0 : random.nextInt (refClips.size());
            const int trackPick = random.nextInt (2), kind = random.nextInt (3);
            const double r1 = random.nextDouble(), r2 = random.nextDouble();
            const float db = random.nextInt (8) == 0 ? (random.nextBool() ? -140.0f : 40.0f) : (float) (r1 * 30.0 - 20.0);
            const double start = random.nextDouble() * 24.0, length = 0.5 + random.nextDouble() * 5.0;
            const te::TimeRange range (te::TimePosition::fromSeconds (start), te::TimeDuration::fromSeconds (length));

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto* track = te::getAudioTracks (*e)[trackPick];
                auto* clip = clipsOf (*e)[pick];
                auto* audio = dynamic_cast<te::AudioClipBase*> (clip);
                auto* midi = dynamic_cast<te::MidiClip*> (clip);

                switch (what)
                {
                    case 0:
                        if (kind == 0) { if (before) track->insertMIDIClip ("Notes", range, nullptr); else engine::edits::insertMIDIClip (*track, "Notes", range); }
                        else
                        {
                            const auto& file = kind == 1 ? plain : loop;
                            if (before) track->insertWaveClip ("Take", file, { range, {} }, false); else engine::edits::insertWaveClip (*track, "Take", file, { range, {} });
                        }
                        break;

                    case 1:
                        if (before) { if (audio != nullptr) audio->setGainDB (db); else if (midi != nullptr) midi->setVolumeDb (db); }
                        else engine::edits::setClipGain (*clip, db);
                        break;

                    case 2:
                    case 3:
                        if (audio != nullptr)
                        {
                            // Up to past its length, so fades overlap and are scaled back
                            const auto fade = clip->getPosition().getLength() * (r1 * 1.3);
                            if (what == 2) { if (before) audio->setFadeIn (fade); else engine::edits::setFadeIn (*audio, fade); }
                            else { if (before) audio->setFadeOut (fade); else engine::edits::setFadeOut (*audio, fade); }
                            fades += before ? 1 : 0;
                        }
                        break;

                    case 4:
                    {
                        const auto from = te::BeatPosition::fromBeats (std::round (r1 * 8.0) / 2.0 - (r2 < 0.05 ? 3.0 : 0.0));
                        const te::BeatRange loopRange (from, te::BeatDuration::fromBeats (r2 < 0.1 ? 0.0 : std::round (r2 * 24.0) / 2.0));
                        if (before) clip->setLoopRangeBeats (loopRange); else engine::edits::setLoopRangeBeats (*clip, loopRange);
                        loopsSet += before ? 1 : 0;
                        break;
                    }

                    case 5:
                        loopsOff += before && clip->isLooping() ? 1 : 0;
                        if (before) clip->disableLooping(); else engine::edits::disableLooping (*clip);
                        break;

                    case 6:
                    {
                        const te::ClipPosition position { range, te::TimeDuration::fromSeconds (r1 < 0.1 ? -1.0 : r1 * 2.0) };
                        if (before) clip->setPosition (position); else engine::edits::setClipPosition (*clip, position);
                        break;
                    }

                    default:
                        if (before) clip->setStart (range.getStart(), r1 < 0.5, true); else engine::edits::setClipStart (*clip, range.getStart(), r1 < 0.5, true);
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("clip levels: gains, fades and loops set and loops turned off through the engine, on MIDI clips and audio clips (stretched to the tempo or not), leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (clipsOf (reference).size()) + " clips; " + juce::String (fades) + " fades, "
                 + juce::String (loopsSet) + " loops set, " + juce::String (loopsOff) + " turned off; " + juce::String (x.onlyLastDigit)
                 + " compared with a place differing only past its 15th digit), with the engine's history and with the engine off",
                 sameSteps == steps && loopsOff > 0, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;
        x.anyOrder = true;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step) + " (" + kinds[stepKinds[(size_t) (steps - undone + step)]] + ")") && redoneSame;
        }

        c.check ("clip levels: and undone and redone step by step the same, " + juce::String (undone) + " steps back ("
                   + juce::String (x.onlyOrder) + " compared with an audio clip's source elsewhere among its properties)",
                 undone > 50 && undoneSame && redoneSame, x.firstDifferent);

        x.history.reset();
    }

    void takesAgainstTheOldWay (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("takes");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("takes.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        const juce::Identifier listType ("ELSEWHERE_TAKES"), takeType ("TAKE");

        // Takes as the app always added and removed them, straight to the track's tree
        auto addTheOldWay = [&] (te::Track& track, const juce::String& cid, const juce::String& source, double start, double length, double offset)
        {
            auto um = &track.edit.getUndoManager();
            auto tree = track.state.getChildWithName (listType);

            if (! tree.isValid())
            {
                tree = juce::ValueTree (listType, { { "cid", "takes" }, { "next", 1 } });
                track.state.appendChild (tree, um);
            }

            int number = juce::jmax (1, (int) tree["next"]);
            tree.setProperty ("next", number + 1, um);
            tree.appendChild (juce::ValueTree (takeType, { { "cid", cid }, { "number", number }, { "source", source },
                                                           { "start", start }, { "length", length }, { "offset", offset } }), um);
        };

        auto takesOf = [&] (te::Edit& e)
        {
            juce::Array<juce::ValueTree> takes;

            for (auto t : te::getAudioTracks (e))
                for (auto take : t->state.getChildWithName (listType))
                    takes.add (take);

            return takes;
        };

        juce::Random random (2121);
        constexpr int steps = 200;
        int sameSteps = 0, added = 0, removed = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "a take added", "a take removed" };

        for (int step = 0; step < steps; ++step)
        {
            const auto refTakes = takesOf (reference);
            const int what = refTakes.isEmpty() || random.nextInt (3) > 0 ? 0 : 1;
            stepKinds.push_back (what);
            const int pick = refTakes.isEmpty() ? 0 : random.nextInt (refTakes.size()), trackPick = random.nextInt (3);
            const auto cid = juce::Uuid().toDashedString();
            const auto source = "Samples/Recorded/Take_" + juce::String (step) + ".wav";
            const double start = random.nextDouble() * 60.0, length = 0.1 + random.nextDouble() * 12.0, offset = random.nextBool() ? 0.0 : random.nextDouble() * 4.0;

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto* track = te::getAudioTracks (*e)[trackPick];

                if (what == 0)
                {
                    if (before)
                    {
                        addTheOldWay (*track, cid, source, start, length, offset);
                    }
                    else
                    {
                        engine::EditSongWriter w (*e);

                        if (auto* n = w.nodeFor (*track))
                            engine::song::addTake (w, *n, cid.toStdString(), source.toStdString(), start, length, offset);
                    }

                    added += before ? 1 : 0;
                }
                else
                {
                    auto take = takesOf (*e)[pick];

                    if (before)
                    {
                        take.getParent().removeChild (take, &e->getUndoManager());
                    }
                    else
                    {
                        engine::EditSongWriter w (*e);

                        if (auto* n = w.nodeFor (take))
                            engine::song::removeTake (w, *n);
                    }

                    removed += before ? 1 : 0;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("takes: added (the list made on the first) and removed through the engine leave the edit as the app's own writes did, "
                 + juce::String (steps) + " steps (" + juce::String (added) + " added, " + juce::String (removed) + " removed), with the engine's history and with the engine off",
                 sameSteps == steps, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("takes: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);
        x.history.reset();
    }

    void drumsAgainstTheOldWay (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("drums");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("drums.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                if (auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr))
                    for (int j = 0; j < 2; ++j)
                        t->insertMIDIClip ("Section", { te::TimePosition::fromSeconds (j * 8.0), te::TimePosition::fromSeconds (j * 8.0 + 6.0) }, nullptr);

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (6161);

        auto clipOf = [] (te::Edit& e, int pick) -> te::MidiClip&
        {
            return *dynamic_cast<te::MidiClip*> (te::getAudioTracks (e)[pick / 2]->getClips()[pick % 2]);
        };

        auto randomNotes = [&random]
        {
            std::vector<engine::song::NewNote> notes ((size_t) random.nextInt (40));

            for (auto& n : notes)
                n = { 35 + random.nextInt (20), random.nextInt (64) * 0.125 + (random.nextInt (5) == 0 ? random.nextDouble() * 0.01 : 0.0),
                      random.nextInt (6) == 0 ? -0.25 : random.nextDouble() * 2.0, 1 + random.nextInt (127), random.nextInt (8) == 0 ? 2 : 0 };

            return notes;
        };

        // Notes as the app always wrote them, through the clip's MidiList
        auto replaceTheOldWay = [] (te::MidiClip& clip, const std::vector<engine::song::NewNote>& notes, juce::UndoManager* um)
        {
            auto& seq = clip.getSequence();
            seq.clear (um);

            for (auto& n : notes)
                seq.addNote (n.pitch, te::BeatPosition::fromBeats (n.beat), te::BeatDuration::fromBeats (n.length), n.velocity, n.colour, um);
        };

        // Made as a new section is: settings and notes that never undo
        bool madeSame = true;

        for (int pick = 0; pick < 6; ++pick)
        {
            const auto notes = randomNotes();
            const int style = random.nextInt (6), seed = random.nextInt (1000000) + 1;

            for (auto* e : x.edits)
            {
                auto& clip = clipOf (*e, pick);

                if (e == x.reference.get())
                {
                    clip.state.setProperty ("section", true, nullptr);
                    clip.state.setProperty ("label", "Verse", nullptr);
                    clip.state.setProperty ("style", style, nullptr);
                    clip.state.setProperty ("seed", seed, nullptr);
                    replaceTheOldWay (clip, notes, nullptr);
                }
                else
                {
                    engine::edits::setProperty (*e, clip.state, "section", true, false);
                    engine::edits::setProperty (*e, clip.state, "label", "Verse", false);
                    engine::edits::setProperty (*e, clip.state, "style", style, false);
                    engine::edits::setProperty (*e, clip.state, "seed", seed, false);
                    engine::edits::replaceNotes (clip, notes, false);
                }
            }

            madeSame = x.same ("section " + juce::String (pick) + " made") && madeSame;
        }

        c.check ("drums: sections made through the engine (settings and notes that don't undo) leave the edit as the app's own writes did",
                 madeSame, x.firstDifferent);

        constexpr int steps = 200;
        int sameSteps = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "notes regenerated", "a setting changed", "a setting set as it was", "a setting removed", "a track's kit notes" };
        const char* settings[] = { "complexity", "loudness", "var0", "var1", "fills", "swing", "fillAtEnd", "part0" };

        for (int step = 0; step < steps; ++step)
        {
            const int what = random.nextInt (5);
            stepKinds.push_back (what);
            const int pick = random.nextInt (6);
            const juce::Identifier setting (settings[random.nextInt (8)]);
            const auto notes = randomNotes();
            juce::var value;

            if (what == 1)
                value = setting == juce::Identifier ("fillAtEnd") || setting == juce::Identifier ("part0") ? juce::var (random.nextBool())
                                                                                                         : juce::var (random.nextInt (101) / 100.0);
            else if (what == 2)
                value = clipOf (reference, pick).state.getProperty (setting, 0.5);
            else if (what == 4)
                value = random.nextBool() ? juce::String() : juce::String (36 + random.nextInt (4)) + ",38,42,46";

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto* um = &e->getUndoManager();
                auto& clip = clipOf (*e, pick);
                auto& track = *clip.getTrack();

                switch (what)
                {
                    case 0:
                        if (before) replaceTheOldWay (clip, notes, um);
                        else        engine::edits::replaceNotes (clip, notes);
                        break;

                    case 1:
                    case 2:
                        if (before) clip.state.setProperty (setting, value, um);
                        else        engine::edits::setProperty (*e, clip.state, setting, value);
                        break;

                    case 3:
                        if (before) clip.state.removeProperty (setting, um);
                        else        engine::edits::removeProperty (*e, clip.state, setting);
                        break;

                    default:
                        if (before) track.state.setProperty ("tdNoteMap", value, um);
                        else        engine::edits::setProperty (*e, track.state, "tdNoteMap", value);
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("drums: sections' notes regenerated and their settings (and tracks' kit notes) changed through the engine leave the edit as the app's own writes did, "
                 + juce::String (steps) + " steps, with the engine's history and with the engine off",
                 sameSteps == steps, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("drums: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);
        x.history.reset();
    }

    void devicesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("devices");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("devices.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (8383);
        const char* types[] = { te::ReverbPlugin::xmlTypeName, te::DelayPlugin::xmlTypeName, te::ChorusPlugin::xmlTypeName,
                                te::PhaserPlugin::xmlTypeName, te::CompressorPlugin::xmlTypeName, te::LowPassPlugin::xmlTypeName };

        auto listOf = [] (te::Edit& e, int pick) -> te::PluginList&
        {
            return pick < 3 ? te::getAudioTracks (e)[pick]->pluginList : e.getMasterPluginList();
        };

        // The devices the test made, in the edit's order
        auto madeIn = [&] (te::Edit& e)
        {
            juce::Array<te::Plugin*> made;

            for (int l = 0; l < 4; ++l)
                for (auto* p : listOf (e, l))
                    for (auto* t : types)
                        if (p->getPluginType() == t)
                            made.add (p);

            return made;
        };

        constexpr int steps = 200;
        int sameSteps = 0, keptTheSame = 0, inserts = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "a device put on", "a device taken out and put back", "a device moved", "a device deleted", "a device turned on or off" };

        for (int step = 0; step < steps; ++step)
        {
            const auto made = madeIn (reference);
            const int what = made.size() < 3 ? 0 : random.nextInt (5);
            stepKinds.push_back (what);
            const int listPick = random.nextInt (4), pick = made.isEmpty() ? 0 : random.nextInt (made.size());
            const int index = random.nextInt (listOf (reference, listPick).size() + 3) - 1;
            const auto type = juce::String (types[random.nextInt (6)]);
            const bool on = random.nextBool();

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto& list = listOf (*e, listPick);

                if (what == 0)
                {
                    auto p = e->getPluginCache().createNewPlugin (type, {});

                    if (before)
                    {
                        list.insertPlugin (p, index, nullptr);
                    }
                    else
                    {
                        engine::edits::insertDevice (list, p, index);
                        keptTheSame += p->state.getParent() == list.state && list.indexOf (p.get()) >= 0 ? 1 : 0;
                        ++inserts;
                    }

                    continue;
                }

                te::Plugin::Ptr p = madeIn (*e)[pick];

                switch (what)
                {
                    case 1:
                        if (before) { p->removeFromParent(); list.insertPlugin (p, index, nullptr); }
                        else        { engine::edits::removeDevice (*p); engine::edits::insertDevice (list, p, index); }
                        break;

                    case 2:
                        if (before) list.insertPlugin (p, index, nullptr);
                        else        engine::edits::insertDevice (list, p, index);
                        break;

                    case 3:
                        if (before) p->deleteFromParent();
                        else        engine::edits::deleteDevice (*p);
                        break;

                    default:
                        if (before) p->setEnabled (on);
                        else        engine::edits::setDeviceEnabled (*p, on);
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("devices: put on, taken out and put back, moved, deleted and turned on and off through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps, with the engine's history and with the engine off",
                 sameSteps == steps, x.firstDifferent);

        c.check ("devices: each one put on through the engine is the very device made for it",
                 inserts > 0 && keptTheSame == inserts, juce::String (keptTheSame) + " of " + juce::String (inserts));

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("devices: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);
        x.history.reset();
    }

    void songSettingsAgainstTheOldWay (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("settings");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("settings.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (4343);
        const juce::Identifier childType ("ELSEWHERE_NOTE"), names[] = { "elsewhereMastering", "songGap", "armedByHand", "hidden", "returnBus" };

        // The edit itself, or one of its tracks
        auto partOf = [] (te::Edit& e, int pick) { return pick < 3 ? te::getAudioTracks (e)[pick]->state : e.state; };
        auto added = [&] (te::Edit& e)
        {
            juce::Array<juce::ValueTree> all;

            for (int p = 0; p < 4; ++p)
                for (auto child : partOf (e, p))
                    if (child.hasType (childType))
                        all.add (child);

            return all;
        };

        constexpr int steps = 200;
        int sameSteps = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "a setting set", "a setting set that doesn't undo", "a setting removed", "something added", "something taken out" };

        for (int step = 0; step < steps; ++step)
        {
            const auto there = added (reference);
            int what = random.nextInt (5);

            if (what == 4 && there.isEmpty())
                what = 3;

            // Settings that don't undo are kept to a name of their own, as the app's are
            stepKinds.push_back (what);
            const int pick = random.nextInt (4), which = there.isEmpty() ? 0 : random.nextInt (there.size());
            const juce::Identifier name (what == 1 ? juce::Identifier ("elsewhereSavedBy") : names[random.nextInt (5)]);
            // Each setting always one kind of value, as the app writes them
            const bool flag = name == juce::Identifier ("armedByHand") || name == juce::Identifier ("hidden");
            const juce::var value = flag ? juce::var (random.nextBool()) : juce::var (random.nextInt (20) * 0.5);
            const auto label = "Note " + juce::String (step);

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto part = partOf (*e, pick);
                auto* um = &e->getUndoManager();

                switch (what)
                {
                    case 0:
                        if (before) part.setProperty (name, value, um);
                        else        engine::edits::setProperty (*e, part, name, value, true);
                        break;

                    case 1:
                        if (before) part.setProperty (name, label, nullptr);
                        else        engine::edits::setProperty (*e, part, name, label, false);
                        break;

                    case 2:
                        if (before) part.removeProperty (name, um);
                        else        engine::edits::removeProperty (*e, part, name, true);
                        break;

                    case 3:
                    {
                        juce::ValueTree child (childType, { { "text", label }, { "at", value } });

                        if (before) part.appendChild (child, um);
                        else        engine::edits::appendChild (*e, part, child, true);
                        break;
                    }

                    default:
                    {
                        auto child = added (*e)[which];

                        if (before) child.getParent().removeChild (child, um);
                        else        engine::edits::removeChild (*e, child, true);
                        break;
                    }
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("song settings: set, removed, and things added to and taken out of the edit and its tracks through the engine leave the edit as the app's own writes did, "
                 + juce::String (steps) + " steps, with the engine's history and with the engine off",
                 sameSteps == steps, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("song settings: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);
        x.history.reset();
    }

    void deviceSettingsAgainstTheOldWay (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("device-settings");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("device-settings.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            if (auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr))
                for (auto* type : { "elsewhereSteps", "elsewhereModular" })
                    if (auto p = DeviceRegistry::create (*edit, type))
                    {
                        t->pluginList.insertPlugin (p, 0, nullptr);

                        // The test's own part of each device, away from the parts the device
                        // keeps for itself (which it makes again if they go)
                        p->state.appendChild (juce::ValueTree ("TESTPART"), nullptr);
                    }

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (2727);
        const juce::Identifier partType ("PART"), named ("PATCH"), names[] = { "kit", "patch", "on", "note", "pos" };

        auto deviceOf = [] (te::Edit& e, int pick) -> ElsewhereDevice*
        {
            auto devices = te::getAudioTracks (e)[0]->pluginList.getPlugins();
            juce::Array<ElsewhereDevice*> own;

            for (auto* p : devices)
                if (auto* d = elsewhere::deviceOf<ElsewhereDevice> (p))
                    own.add (d);

            return own[pick % juce::jmax (1, own.size())];
        };

        // A tree in the device: its state, or a part of it (the first of the parts, by count)
        auto treeIn = [] (ElsewhereDevice& d, int which)
        {
            auto t = d.state.getChildWithName ("TESTPART");

            for (int depth = 0; depth < 2 && t.getNumChildren() > 0 && which > 0; ++depth, which /= 3)
                t = t.getChild (which % t.getNumChildren());

            return t;
        };

        constexpr int steps = 200;
        int sameSteps = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "a setting set", "a setting removed", "a part added", "a part taken out", "a part's parts all taken out",
                                "a part made by name", "a part copied from another", "a setting set through a value" };

        for (int step = 0; step < steps; ++step)
        {
            const int what = random.nextInt (8);
            stepKinds.push_back (what);
            const int pick = random.nextInt (2), which = random.nextInt (12), index = random.nextInt (8) - 2;
            // What doesn't undo is a setting of its own ("view", say), as devices' are: never a
            // part added or taken out, which the UndoManager would take back by where it was
            const bool undoable = what != 0 || random.nextInt (5) > 0;
            const juce::Identifier name (undoable ? names[random.nextInt (5)] : "view");
            const juce::var value = random.nextInt (16) * 0.25;

            juce::ValueTree source (partType, { { "pos", random.nextInt (9) }, { "on", "0101" } });
            source.appendChild (juce::ValueTree (partType, { { "note", 36 + random.nextInt (12) } }), nullptr);

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto* d = deviceOf (*e, pick);
                auto tree = treeIn (*d, which);
                auto* um = undoable ? &e->getUndoManager() : nullptr;
                const auto du = undoable ? Undo::yes() : Undo::no();
                auto part = juce::ValueTree (partType, { { "pos", step } });

                switch (what)
                {
                    case 0:  if (before) tree.setProperty (name, value, um);    else d->setSetting (tree, name, value, du);   break;
                    case 1:  if (before) tree.removeProperty (name, um);        else d->removeSetting (tree, name, du);       break;
                    case 2:  if (before) tree.addChild (part, index, um);       else d->addPart (tree, part, index, du);      break;

                    case 3:
                        if (! tree.hasType ("TESTPART"))
                        {
                            if (before) tree.getParent().removeChild (tree, um);
                            else        d->removePart (tree, du);
                        }
                        break;

                    case 4:
                        if (! tree.hasType ("TESTPART"))
                        {
                            if (before) tree.removeAllChildren (um);
                            else        d->removeAllParts (tree, du);
                        }
                        break;

                    case 5:  if (before) tree.getOrCreateChildWithName (named, um);    else d->partNamed (tree, named, du);    break;

                    case 6:
                        if (! tree.hasType ("TESTPART"))
                        {
                            if (before) tree.copyPropertiesAndChildrenFrom (source, &e->getUndoManager());
                            else        d->copyPart (tree, source, du);
                        }
                        break;

                    default:
                        if (before) tree.getPropertyAsValue (name, um) = value;
                        else        d->settingAsValue (tree, name, du) = value;
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("device settings: set, removed, parts added at any place, taken out, emptied, made by name, copied and set through values, through the engine, leave the edit as the devices' own writes did, "
                 + juce::String (steps) + " steps, with the engine's history and with the engine off",
                 sameSteps == steps, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("device settings: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);
        x.history.reset();
    }

    void clipPropertiesAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("clip-properties");
        folder.createDirectory();

        auto writeWav = [&folder] (const juce::String& name, double seconds, std::unordered_map<juce::String, juce::String> metadata)
        {
            auto file = folder.getChildFile (name);
            file.deleteFile();
            juce::AudioBuffer<float> b (1, (int) (seconds * 44100.0));

            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.25f * std::sin ((float) i * 0.04f));

            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
            juce::WavAudioFormat wav;

            if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1)
                                                                                           .withBitsPerSample (16).withMetadataValues (metadata)))
                writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());

            return file;
        };

        const auto plain = writeWav ("take.wav", 2.5, {});
        const auto loop = writeWav ("loop.wav", 2.0, { { juce::WavAudioFormat::acidBeats, "4" }, { juce::WavAudioFormat::acidNumerator, "4" },
                                                       { juce::WavAudioFormat::acidDenominator, "4" }, { juce::WavAudioFormat::acidTempo, "120" } });
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("clip-properties.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 3; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            int n = 0;

            for (auto t : te::getAudioTracks (*edit))
                for (int i = 0; i < 3; ++i, ++n)
                {
                    const te::TimeRange range (te::TimePosition::fromSeconds (i * 6.0), te::TimeDuration::fromSeconds (4.0));

                    if (n % 3 == 0)  t->insertMIDIClip ("Notes", range, nullptr);
                    else             t->insertWaveClip ("Take", n % 3 == 1 ? plain : loop, { range, {} }, false);
                }

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (3131);

        auto clipsOf = [] (te::Edit& e)
        {
            juce::Array<te::Clip*> clips;

            for (auto t : te::getAudioTracks (e))
                for (auto clip : t->getClips())
                    clips.add (clip);

            return clips;
        };

        constexpr int steps = 200;
        int sameSteps = 0, moved = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "a name", "following the tempo", "reversed", "a pitch", "a way of stretching", "a speed", "a move to another track" };

        for (int step = 0; step < steps; ++step)
        {
            const auto refClips = clipsOf (reference);
            const int what = random.nextInt (7);
            stepKinds.push_back (what);
            const int pick = random.nextInt (refClips.size()), trackPick = random.nextInt (3);
            const bool on = random.nextBool();
            const auto name = random.nextInt (4) == 0 ? refClips[pick]->getName() : "Clip " + juce::String (random.nextInt (50));
            const float semitones = (float) (random.nextDouble() * 120.0 - 60.0);
            const auto mode = random.nextBool() ? te::TimeStretcher::defaultMode : te::TimeStretcher::disabled;
            const double speed = random.nextInt (6) == 0 ? (random.nextBool() ? 0.001 : 40.0) : 0.25 + random.nextDouble() * 3.0;

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto* clip = clipsOf (*e)[pick];
                auto* audio = dynamic_cast<te::AudioClipBase*> (clip);
                auto* track = te::getAudioTracks (*e)[trackPick];

                switch (what)
                {
                    case 0:  if (before) clip->setName (name); else engine::edits::setClipName (*clip, name); break;
                    case 1:  if (audio != nullptr) { if (before) audio->setAutoTempo (on); else engine::edits::setAutoTempo (*audio, on); } break;
                    case 2:  if (audio != nullptr) { if (before) audio->setIsReversed (on); else engine::edits::setReversed (*audio, on); } break;
                    case 3:  if (audio != nullptr) { if (before) audio->setPitchChange (semitones); else engine::edits::setPitchChange (*audio, semitones); } break;
                    case 4:  if (audio != nullptr) { if (before) audio->setTimeStretchMode (mode); else engine::edits::setTimeStretchMode (*audio, mode); } break;
                    case 5:  if (audio != nullptr) { if (before) audio->setSpeedRatio (speed); else engine::edits::setSpeedRatio (*audio, speed); } break;

                    default:
                        if (before) moved += clip->moveTo (*track) ? 1 : 0;
                        else        engine::edits::moveClip (*clip, *track);
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("clip properties: names, following the tempo, reversing, pitch, stretching, speed and moves to another track through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (moved) + " moves), with the engine's history and with the engine off",
                 sameSteps == steps && moved > 0, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("clip properties: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);
        x.history.reset();
    }

    void tempoAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("tempo");
        folder.createDirectory();

        auto loop = folder.getChildFile ("loop.wav");
        loop.deleteFile();

        {
            juce::AudioBuffer<float> b (1, 88200);

            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.25f * std::sin ((float) i * 0.04f));

            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (loop);
            juce::WavAudioFormat wav;

            if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1).withBitsPerSample (16)
                                                              .withMetadataValues ({ { juce::WavAudioFormat::acidBeats, "4" }, { juce::WavAudioFormat::acidNumerator, "4" },
                                                                                     { juce::WavAudioFormat::acidDenominator, "4" }, { juce::WavAudioFormat::acidTempo, "120" } })))
                writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }

        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("tempo.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 2; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            int n = 0;

            for (auto t : te::getAudioTracks (*edit))
                for (int i = 0; i < 4; ++i, ++n)
                {
                    const te::TimeRange range (te::TimePosition::fromSeconds (i * 5.0 + 0.5 * n), te::TimeDuration::fromSeconds (3.0));

                    if (n % 2 == 0)
                        t->insertMIDIClip ("Notes", range, nullptr);
                    else if (auto w = t->insertWaveClip ("Loop", loop, { range, {} }, false); w != nullptr && n % 4 == 1)
                        w->setAutoTempo (true);
                }

            edit->getTransport().setLoopRange ({ te::TimePosition::fromSeconds (2.0), te::TimePosition::fromSeconds (10.0) });
            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (5151);

        constexpr int steps = 160;
        int sameSteps = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "a tempo's bpm", "a tempo's curve", "a tempo's bpm and curve", "a new tempo", "a new time signature", "a time signature" };
        const char* signatures[] = { "3/4", "7/8", "4/4", "5/4", "6/8", "12/8", "4", " 2 / 2 " };

        for (int step = 0; step < steps; ++step)
        {
            const auto& refSeq = reference.tempoSequence;
            const int what = random.nextInt (6);
            stepKinds.push_back (what);
            const int tempoPick = random.nextInt (refSeq.getNumTempos()), sigPick = random.nextInt (refSeq.getNumTimeSigs());
            // (tempos to a thousandth of a beat a minute and beats to a thousandth of a beat, as the app and the songs it reads give
            // them: they're written as text, to the 15 figures a saved song keeps, so one with more would come back a hair
            // different from the number Tracktion moves clips with)
            const double bpm = random.nextInt (8) == 0 ? (random.nextBool() ? 5.0 : 400.0) : std::round ((60.0 + random.nextDouble() * 140.0) * 1000.0) / 1000.0;
            const float curve = random.nextInt (8) == 0 ? (random.nextBool() ? -3.0f : 2.0f) : (float) (random.nextDouble() * 2.0 - 1.0);
            const double beat = random.nextInt (5) == 0 ? (double) random.nextInt (40) : std::round (random.nextDouble() * 40000.0) / 1000.0;
            const auto sig = juce::String (signatures[random.nextInt (8)]);
            const bool room = what == 3 ? refSeq.getNumTempos() < 8 : refSeq.getNumTimeSigs() < 8;

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto& seq = e->tempoSequence;
                auto& tempo = *seq.getTempo (tempoPick);
                auto& timeSig = *seq.getTimeSig (sigPick);

                switch (what)
                {
                    case 0:  if (before) tempo.setBpm (bpm); else engine::edits::setBpm (tempo, bpm); break;
                    case 1:  if (before) tempo.setCurve (curve); else engine::edits::setCurve (tempo, curve); break;
                    case 2:  if (before) tempo.set (tempo.getStartBeat(), bpm, curve, true); else engine::edits::setTempo (tempo, bpm, curve); break;
                    case 3:  if (room) { if (before) seq.insertTempo (te::BeatPosition::fromBeats (beat), bpm, curve); else engine::edits::insertTempo (seq, te::BeatPosition::fromBeats (beat), bpm, curve); } break;
                    case 4:  if (room) { if (before) seq.insertTimeSig (te::BeatPosition::fromBeats (beat)); else engine::edits::insertTimeSig (seq, te::BeatPosition::fromBeats (beat)); } break;
                    default: if (before) { if (sig.containsChar ('/')) timeSig.setStringTimeSig (sig); } else engine::edits::setTimeSignature (timeSig, sig); break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        const auto tempos = reference.tempoSequence.getNumTempos(), sigs = reference.tempoSequence.getNumTimeSigs();
        c.check ("tempo: bpm, curves, new tempos, new time signatures and time signatures through the engine leave the edit as Tracktion's calls did, clips kept on their beats, "
                 + juce::String (steps) + " steps (" + juce::String (tempos) + " tempos, " + juce::String (sigs) + " time signatures), with the engine's history and with the engine off",
                 sameSteps == steps && tempos > 2 && sigs > 2, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("tempo: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);
        x.history.reset();
    }

    void parametersAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("parameters");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("parameters.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 2; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            for (auto t : te::getAudioTracks (*edit))
            {
                t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);
                t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereFilter", {}), 1, nullptr);
            }

            if (auto* list = te::getAudioTracks (*edit)[0]->getModifierList())
                list->insertModifier (juce::ValueTree (te::IDs::LFO), -1, nullptr);

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (4747);

        // The parameters of the devices (Echo and Filter on each track), each in the same order in every edit
        auto deviceParams = [] (te::Edit& e)
        {
            juce::Array<te::AutomatableParameter*> params;

            for (auto t : te::getAudioTracks (e))
                for (auto p : t->pluginList)
                    if (deviceOf<ElsewhereDevice> (p) != nullptr)
                        for (auto* ap : p->getAutomatableParameters())
                            params.add (ap);

            return params;
        };

        auto lfoParams = [] (te::Edit& e)
        {
            juce::Array<te::AutomatableParameter*> params;

            if (auto* list = te::getAudioTracks (e)[0]->getModifierList())
                for (auto m : list->getModifiers())
                    for (auto* ap : m->getAutomatableParameters())
                        params.add (ap);

            return params;
        };

        c.check ("parameters: every device parameter and the modulator's keep their values where the engine can write them",
                 [&]
                 {
                     for (auto* p : deviceParams (*x.viaEngine))     if (engine::edits::storedValueOf (*p) == nullptr) return false;
                     for (auto* p : lfoParams (*x.viaEngine))        if (engine::edits::storedValueOf (*p) == nullptr) return false;
                     return lfoParams (*x.viaEngine).size() == 9 && deviceParams (*x.viaEngine).size() > 6;
                 }());

        constexpr int steps = 400;
        int sameSteps = 0, points = 0, moved = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "a device's parameter", "a device's parameter, normalised", "a volume", "a pan", "the modulator", "an automation point", "an automation point taken out", "an automation point moved" };

        for (int step = 0; step < steps; ++step)
        {
            const auto refParams = deviceParams (reference), refLfo = lfoParams (reference);
            const int what = random.nextInt (8);
            stepKinds.push_back (what);

            // Points go on the first few parameters, so curves fill up
            const int pick = what >= 5 ? random.nextInt (4) : random.nextInt (refParams.size());
            const int lfoPick = random.nextInt (refLfo.size()), track = random.nextInt (2);
            auto* refParam = refParams[pick];
            const auto range = refParam->getValueRange();
            const float value = range.getStart() + (float) (random.nextDouble() * 1.4 - 0.2) * range.getLength();
            const auto lfoRange = refLfo[lfoPick]->getValueRange();
            const float lfoValue = lfoRange.getStart() + (float) (random.nextDouble() * 1.2 - 0.1) * lfoRange.getLength();
            const float normalised = (float) (random.nextDouble() * 1.2 - 0.1);
            const float db = random.nextInt (6) == 0 ? -100.0f : (float) (random.nextDouble() * 18.0 - 12.0);
            const float pan = random.nextInt (5) == 0 ? (float) (random.nextDouble() * 0.01 - 0.005) : (float) (random.nextDouble() * 2.4 - 1.2);
            const auto time = te::TimePosition::fromSeconds (random.nextInt (6) == 0 ? (double) random.nextInt (8) : std::round (random.nextDouble() * 8000.0) / 1000.0);
            const float curveValue = random.nextBool() ? 0.0f : (float) (random.nextDouble() * 2.0 - 1.0);
            const int numPoints = refParam->getCurve().getNumPoints();
            const int pointPick = numPoints > 0 ? random.nextInt (numPoints) : 0;
            const bool removeIntervening = random.nextBool(), takeOut = random.nextInt (3) == 0;

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto& param = *deviceParams (*e)[pick];
                auto& curve = param.getCurve();
                auto& volume = *te::getAudioTracks (*e)[track]->getVolumePlugin();
                auto& um = e->getUndoManager();

                switch (what)
                {
                    case 0:  if (before) param.setParameter (value, juce::sendNotification); else engine::edits::setParameter (param, value); break;
                    case 1:  if (before) param.setNormalisedParameter (normalised, juce::sendNotification); else engine::edits::setNormalisedParameter (param, normalised); break;
                    case 2:  if (before) volume.setVolumeDb (db); else engine::edits::setVolumeDb (volume, db); break;
                    case 3:  if (before) volume.setPan (pan); else engine::edits::setPan (volume, pan); break;

                    case 4:
                    {
                        auto& lfo = *lfoParams (*e)[lfoPick];
                        if (before) lfo.setParameter (lfoValue, juce::sendNotification); else engine::edits::setParameter (lfo, lfoValue);
                        break;
                    }

                    case 5:
                        if (curve.getNumPoints() < 12)
                        {
                            if (before) { curve.addPoint (time, value, curveValue, &um); ++points; }
                            else        engine::edits::addPoint (curve, time, value, curveValue);
                        }
                        break;

                    case 6:
                        if (numPoints > 0 && takeOut)
                        {
                            if (before) curve.removePoint (pointPick, &um); else engine::edits::removePoint (curve, pointPick);
                        }
                        break;

                    default:
                        if (numPoints > 0)
                        {
                            if (before) { curve.movePoint (param, pointPick, time, value, removeIntervening, &um); ++moved; }
                            else        engine::edits::movePoint (curve, param, pointPick, time, value, removeIntervening);
                        }
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("parameters: devices' parameters, volume, pan, the modulator's and automation points through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (points) + " points put in, " + juce::String (moved) + " moved), with the engine's history and with the engine off",
                 sameSteps == steps && points > 10 && moved > 10, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("parameters: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);

        // And the parameters themselves hold what Tracktion's do
        bool valuesSame = true;
        const auto refParams = deviceParams (reference), engineParams = deviceParams (*x.viaEngine);

        for (int i = 0; i < refParams.size(); ++i)
            valuesSame = valuesSame && refParams[i]->getCurrentValue() == engineParams[i]->getCurrentValue();

        c.check ("parameters: each holds the value Tracktion's does, after all that", valuesSame);
        x.history.reset();
    }

    void outputsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("outputs");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("outputs.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 4; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            for (auto t : te::getAudioTracks (*edit))
            {
                t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);
                t->insertMIDIClip ("Notes", { te::TimePosition::fromSeconds (1.0), te::TimeDuration::fromSeconds (4.0) }, nullptr);
            }

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (6262);

        constexpr int steps = 240;
        int sameSteps = 0, modulators = 0, wired = 0;
        std::vector<int> stepKinds;
        const char* kinds[] = { "an output to a track", "an output to a device", "the default output", "no output", "a sidechain",
                                "a modulator", "a loop", "looping", "punching" };
        const juce::Identifier modulatorTypes[] = { te::IDs::LFO, te::IDs::STEP, te::IDs::RANDOM, te::IDs::ENVELOPEFOLLOWER };

        for (int step = 0; step < steps; ++step)
        {
            const int what = random.nextInt (9);
            stepKinds.push_back (what);
            const int pick = random.nextInt (4), other = random.nextInt (5), index = random.nextInt (4) - 1;
            const auto type = modulatorTypes[random.nextInt (4)];
            const bool on = random.nextBool(), midi = random.nextBool();
            const bool room = te::getAudioTracks (reference)[pick]->getModifierList()->getModifiers().size() < 4;
            const auto start = te::TimePosition::fromSeconds (std::round (random.nextDouble() * 20000.0) / 1000.0);
            const auto end = random.nextInt (8) == 0 ? te::TimePosition::fromSeconds (500000.0)
                                                     : start + te::TimeDuration::fromSeconds (std::round (random.nextDouble() * 8000.0) / 1000.0);
            const auto deviceId = juce::String ("device ") + juce::String (random.nextInt (3));

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                const bool before = e == x.reference.get();
                auto tracks = te::getAudioTracks (*e);
                auto& track = *tracks[pick];
                auto* to = other < 4 && other != pick ? tracks[other] : nullptr;
                auto& device = *track.pluginList[0];
                auto* source = other < 4 ? tracks[other] : nullptr;

                switch (what)
                {
                    case 0:  if (before) track.getOutput().setOutputToTrack (to); else engine::edits::setOutputToTrack (track, to); break;
                    case 1:  if (before) track.getOutput().setOutputToDeviceID (deviceId); else engine::edits::setOutputToDeviceID (track, deviceId); break;
                    case 2:  if (before) track.getOutput().setOutputToDefaultDevice (midi); else engine::edits::setOutputToDefaultDevice (track, midi); break;
                    case 3:  if (before) track.getOutput().setOutputToNone(); else engine::edits::setOutputToNone (track); break;

                    case 4:
                        if (before)
                        {
                            device.setSidechainSourceID (source != nullptr ? source->itemID : te::EditItemID());
                            if (source != nullptr) { device.guessSidechainRouting(); ++wired; }
                        }
                        else
                        {
                            engine::edits::setSidechainSource (device, source != nullptr ? source->itemID : te::EditItemID());
                            if (source != nullptr) engine::edits::guessSidechainWires (device);
                        }
                        break;

                    case 5:
                        if (room)
                        {
                            if (before) { track.getModifierList()->insertModifier (juce::ValueTree (type), index, nullptr); ++modulators; }
                            else        engine::edits::insertModulator (track, juce::ValueTree (type), index, nullptr);
                        }
                        break;

                    case 6:  if (before) e->getTransport().setLoopRange ({ start, end }); else engine::edits::setLoopRange (*e, { start, end }); break;

                    case 7:
                        if (before) { if (on) e->recordingPunchInOut = false; e->getTransport().looping = on; }
                        else        engine::edits::setLooping (*e, on);
                        break;

                    default:
                        if (before) { if (on) e->getTransport().looping = false; e->recordingPunchInOut = on; }
                        else        engine::edits::setPunching (*e, on);
                        break;
                }
            }

            if (x.same ("step " + juce::String (step) + " (" + kinds[what] + ")"))
                ++sameSteps;
        }

        c.check ("outputs: outputs, sidechains, modulators, the loop, looping and punching through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps (" + juce::String (modulators) + " modulators, " + juce::String (wired)
                 + " sidechains wired), with the engine's history and with the engine off",
                 sameSteps == steps && modulators > 5 && wired > 5, x.firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference.getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step) + " (" + kinds[stepKinds[(size_t) (steps - 1 - step)]] + ")") && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("outputs: and undone and redone step by step the same, " + juce::String (undone) + " steps back", undone > 50 && undoneSame && redoneSame, x.firstDifferent);

        // Each modulator made is Tracktion's object for its tree, with an id of its own
        bool modulatorsMade = true;

        for (auto t : te::getAudioTracks (*x.viaEngine))
            for (auto m : t->getModifierList()->getModifiers())
                modulatorsMade = modulatorsMade && m->state.getParent().isValid() && m->itemID.isValid();

        c.check ("outputs: each modulator put in is Tracktion's, with its own id", modulatorsMade);
        x.history.reset();
    }

    // MIDI learn: controls mapped in MIDI Map mode, moving what's mapped, mappings taken out,
    // by Tracktion's own mappings (written out as it saves the song) and through the engine
    void midiLearnAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("midi-learn");
        folder.createDirectory();
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("midi-learn.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 2; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            for (auto t : te::getAudioTracks (*edit))
            {
                t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);
                t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereFilter", {}), 1, nullptr);
            }

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        auto& reference = *x.reference;
        juce::Random random (3131);
        const bool wasOwn = engine::isOwn();
        auto* wasFocused = ElsewhereUIBehaviour::currentEdit();

        // The devices' parameters and the master volume, in the same order in every edit
        auto paramsOf = [] (te::Edit& e)
        {
            juce::Array<te::AutomatableParameter*> params;

            for (auto t : te::getAudioTracks (e))
                for (auto p : t->pluginList)
                    if (deviceOf<ElsewhereDevice> (p) != nullptr)
                        for (auto* ap : p->getAutomatableParameters())
                            params.add (ap);

            if (auto master = e.getMasterVolumePlugin())
                params.add (master->volParam.get());

            return params;
        };

        const int controls[] = { 0x10001, 0x10007, 0x1004a, 0x20081, 0x30000, 0x40000 };
        constexpr int steps = 300;
        int sameSteps = 0, learnt = 0, moves = 0;
        const char* kinds[] = { "a control learnt", "a control moved", "a mapping taken out", "a control moved in MIDI Map mode with nothing picked" };
        juce::String firstKind;

        for (int step = 0; step < steps; ++step)
        {
            const int what = random.nextInt (4);
            const int pick = random.nextInt (paramsOf (reference).size());
            const int control = controls[random.nextInt (6)], channel = 1 + random.nextInt (2);
            const float value = (float) random.nextInt (128) / 127.0f;
            const engine::midi::ControlMove move { control, channel, value };

            for (auto* e : x.edits)
            {
                auto& param = *paramsOf (*e)[pick];
                ElsewhereUIBehaviour::currentEdit() = e;

                if (e == x.reference.get())
                {
                    engine::setOwn (false);
                    auto& mappings = e->getParameterControlMappings();
                    const auto learn = [&] (bool picked)
                    {
                        engine.getMidiLearnState().setActive (true);

                        if (picked)
                            e->getParameterChangeHandler().parameterChanged (param, false);

                        mappings.sendChange (control, value, channel);

                        // Its mapping is made as the message loop comes round
                        for (int i = 0; i < 40 && picked && e->getParameterChangeHandler().isParameterPending(); ++i)
                            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);

                        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
                        engine.getMidiLearnState().setActive (false);
                    };

                    switch (what)
                    {
                        case 0:  learn (true); break;
                        case 1:  mappings.sendChange (control, value, channel); break;
                        case 2:  mappings.removeParameterMapping (param); break;
                        default: learn (false); break;
                    }

                    mappings.saveToEdit();
                }
                else
                {
                    engine::setOwn (true);
                    const auto learn = [&] (bool picked)
                    {
                        engine::midiLearn::setActive (engine, true);

                        if (picked)
                            engine::midiLearn::pick (param);

                        engine::midiLearn::controlMoved (engine, move);
                        engine::midiLearn::setActive (engine, false);
                    };

                    switch (what)
                    {
                        case 0:  learn (true); break;
                        case 1:  engine::midiLearn::controlMoved (engine, move); break;
                        case 2:  engine::midiLearn::removeMapping (param); break;
                        default: learn (false); break;
                    }
                }
            }

            if (what == 0) ++learnt;
            if (what == 1 && reference.getParameterControlMappings().isParameterMapped (*paramsOf (reference)[pick])) ++moves;

            if (x.same ("step " + juce::String (step) + ": " + kinds[what]))
                ++sameSteps;
            else if (firstKind.isEmpty())
                firstKind = kinds[what];
        }

        // What the engine keeps is what Tracktion writes out as the song's saved
        const auto kept = ClipEdits::text (*x.viaEngine);
        x.viaEngine->getParameterControlMappings().saveToEdit();
        const bool savedAlike = ClipEdits::text (*x.viaEngine) == kept;

        const bool mapped = engine::midiLearn::isMapped (*paramsOf (*x.viaEngine)[0]) == reference.getParameterControlMappings().isParameterMapped (*paramsOf (reference)[0]);

        engine::setOwn (wasOwn);
        ElsewhereUIBehaviour::currentEdit() = wasFocused;

        c.check ("MIDI learn: " + juce::String (steps) + " steps (" + juce::String (learnt) + " learnt, " + juce::String (moves) + " moving what was mapped) make the same song through the engine as by Tracktion's own calls",
                 sameSteps == steps && learnt > 40,
                 sameSteps == steps ? juce::String() : x.firstDifferent + " (" + firstKind + "), " + juce::String (steps - sameSteps) + " differ");
        c.check ("MIDI learn: the mappings kept are what's saved, and read alike", savedAlike && mapped);
    }

    // Mackie Control: the engine's surface and Tracktion's, side by side, told the same and sent
    // the same from a surface, each sending to an output of its own; what they send compared
    // byte for byte
    void mackieAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        if (! DeviceLayer::isOwn())
        {
            c.check ("Mackie Control: needs the device layer's test outputs (not with --juce-devices)", true);
            return;
        }

        auto folder = outDir.getChildFile ("mackie");
        folder.createDirectory();

        struct Capture
        {
            std::mutex lock;
            std::vector<std::vector<std::uint8_t>> messages;

            std::vector<std::vector<std::uint8_t>> take()
            {
                std::lock_guard<std::mutex> sl (lock);
                return messages;
            }
        };

        Capture theirs, ours;
        const juce::String names[] = { "Elsewhere Surface Test Tracktion", "Elsewhere Surface Test Engine" };
        Capture* captures[] = { &theirs, &ours };

        for (int i = 0; i < 2; ++i)
            DeviceLayer::setTestOutput (names[i], [cap = captures[i]] (const std::uint8_t* d, std::size_t n)
            {
                std::lock_guard<std::mutex> sl (cap->lock);
                cap->messages.emplace_back (d, d + n);
            });

        auto& dm = engine.getDeviceManager();
        dm.rescanMidiDeviceList();
        auto pump = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };

        auto outputNamed = [&] (const juce::String& name) -> te::MidiOutputDevice*
        {
            for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                if (auto d = dm.getMidiOutDevice (i); d != nullptr && d->getName() == name)
                    return d;

            return {};
        };

        for (int i = 0; i < 100 && (outputNamed (names[0]) == nullptr || outputNamed (names[1]) == nullptr); ++i)
            pump (20);

        bool listed = true;

        for (auto& n : names)
        {
            if (auto d = outputNamed (n))
                d->setEnabled (true);
            else
                listed = false;
        }

        if (! listed)
        {
            for (auto& n : names)
                DeviceLayer::setTestOutput (n, {});

            c.check ("Mackie Control: the test outputs are listed", false);
            return;
        }

        auto& ecm = engine.getExternalControllerManager();
        auto* tracktionSurface = new te::MackieMCU (ecm);
        auto* engineSurface = engine::mackie::createSurface (ecm);
        tracktionSurface->deviceDescription = "Mackie Test Tracktion";
        engineSurface->deviceDescription = "Mackie Test Engine";

        {
            te::ExternalController a (engine, tracktionSurface), b (engine, engineSurface);
            a.setBackChannelDevice (0, names[0]);
            b.setBackChannelDevice (0, names[1]);
            te::ControlSurface* both[] = { tracktionSurface, engineSurface };

            juce::Random random (8282);
            constexpr int steps = 800;
            int sameSteps = 0, firstDifferent = -1;
            juce::String firstWhat;

            const char* bus[] = { "Reverb", "Delay", "Bus 1", "Longer Bus", "" };
            const juce::String trackNames[] = { "Drums", "Bass", juce::String::fromUTF8 ("Gr\xc3\xbcn"), "A long track name", "", "Keys", "Vox", "Pad", "FX" };
            // Buttons that only reach the app's windows or settings are left out
            const int buttons[] = { 0x00, 0x03, 0x07, 0x08, 0x0b, 0x10, 0x14, 0x18, 0x1c, 0x20, 0x23, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d,
                                    0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x35, 0x38, 0x39, 0x40, 0x41, 0x46, 0x46, 0x46, 0x48, 0x4e, 0x54, 0x55,
                                    0x58, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x61, 0x62, 0x63, 0x64 };

            for (int step = 0; step < steps; ++step)
            {
                const int what = random.nextInt (24);
                const int ch = random.nextInt (9), n = random.nextInt (128);
                const float v = random.nextInt (8) == 0 ? (float) random.nextInt (2) : random.nextFloat();
                const float pan = random.nextFloat() * 2.0f - 1.0f;
                const bool flag = random.nextBool(), flag2 = random.nextBool();
                const int button = buttons[random.nextInt ((int) std::size (buttons))];
                const int busPick = random.nextInt ((int) std::size (bus));
                juce::StringArray namesShown;

                for (int i = 0; i < 8; ++i)
                    namesShown.add (trackNames[random.nextInt ((int) std::size (trackNames))]);

                juce::MidiMessage message;
                juce::String kind;

                switch (random.nextInt (5))
                {
                    case 0:  message = juce::MidiMessage (0x90, button, flag ? 0x7f : 0); kind = "button " + juce::String::toHexString (button); break;
                    case 1:  message = juce::MidiMessage (0xb0, 0x10 + random.nextInt (8), random.nextInt (16) | (flag ? 0x40 : 0)); kind = "V-Pot"; break;
                    case 2:  message = juce::MidiMessage (0xe0 + random.nextInt (9), random.nextInt (128), random.nextInt (128)); kind = "fader"; break;
                    case 3:  message = juce::MidiMessage (0xb0, 0x3c, flag ? 0x41 : 0x01); kind = "jog wheel"; break;
                    default: message = juce::MidiMessage (0x90, button, 0x7f); kind = "button " + juce::String::toHexString (button); break;
                }

                if (random.nextInt (60) == 0)
                {
                    const juce::uint8 ready[] = { 0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x00, 0xf7 };
                    message = juce::MidiMessage (ready, 8);
                    kind = "device ready";
                }

                juce::String said;

                for (auto* s : both)
                {
                    te::ParameterSetting setting;
                    std::strncpy (setting.label, namesShown[0].toRawUTF8(), sizeof (setting.label) - 1);
                    std::strncpy (setting.valueDescription, juce::String (v, 2).toRawUTF8(), sizeof (setting.valueDescription) - 1);
                    setting.value = v;
                    te::MarkerSetting markerSetting;
                    markerSetting.number = n;
                    std::strncpy (markerSetting.label, namesShown[1].toRawUTF8(), sizeof (markerSetting.label) - 1);
                    const float levels[] = { v, v * 0.5f };

                    switch (what)
                    {
                        case 0:  s->moveFader (ch % 8, v); said = "a fader"; break;
                        case 1:  s->movePanPot (ch % 8, pan); said = "a pan"; break;
                        case 2:  s->moveMasterLevelFader (v); said = "the master fader"; break;
                        case 3:  s->moveAux (ch % 8, 0, bus[busPick], v); said = "a send"; break;
                        case 4:  s->clearAux (ch % 8, 0); said = "a send cleared"; break;
                        case 5:  s->updateSoloAndMute (ch % 8, (te::Track::MuteAndSoloLightState) n, flag); said = "solo and mute"; break;
                        case 6:  s->soloCountChanged (flag); s->trackSelectionChanged (ch % 8, flag2); said = "solos and selection"; break;
                        case 7:  s->playStateChanged (flag); s->recordStateChanged (flag2); said = "playing and recording"; break;
                        case 8:  s->loopOnOffChanged (flag); s->punchOnOffChanged (flag2); s->clickOnOffChanged (! flag); s->snapOnOffChanged (flag2); s->slaveOnOffChanged (flag); said = "switches"; break;
                        case 9:  s->undoStatusChanged (flag, flag2); s->automationReadModeChanged (! flag); s->automationWriteModeChanged (flag2); said = "undo and automation"; break;
                        case 10: s->parameterChanged (ch % 8, setting); said = "a parameter"; break;
                        case 11: s->clearParameter (ch % 8); said = "a parameter cleared"; break;
                        case 12: s->faderBankChanged (n % 20, namesShown); said = "the fader bank"; break;
                        case 13: s->channelLevelChanged (ch % 8, levels); said = "a level"; break;
                        case 14: s->timecodeChanged (n, ch, n * 7 % 1000, n * 3, flag, flag2); said = "the timecode"; break;
                        case 15: s->trackRecordEnabled (ch % 8, flag); said = "arming"; break;
                        case 16: s->markerChanged (ch % 8, markerSetting); said = "a marker"; break;
                        case 17: s->clearMarker (ch % 8); said = "a marker cleared"; break;
                        case 18: s->auxBankChanged (n % 4 - 1); said = "the send bank"; break;
                        case 19: s->updateMiscFeatures(); said = "misc features"; break;
                        default: s->acceptMidiMessage (0, message); said = "from the surface: " + kind; break;
                    }
                }

                // Let what's shown later be shown, by both
                pump (15);

                for (int i = 0; i < 400 && engine::mackie::isWaiting (*engineSurface); ++i)
                    pump (10);

                pump (40);

                if (theirs.take() == ours.take())
                {
                    ++sameSteps;
                }
                else if (firstDifferent < 0)
                {
                    firstDifferent = step;
                    firstWhat = said;

                    auto dump = [] (const std::vector<std::vector<std::uint8_t>>& list)
                    {
                        juce::String text;
                        for (auto& m : list)
                            text << juce::String::toHexString (m.data(), (int) m.size()) << "\n";
                        return text;
                    };

                    folder.getChildFile ("tracktion.txt").replaceWithText (dump (theirs.take()));
                    folder.getChildFile ("engine.txt").replaceWithText (dump (ours.take()));
                }
            }

            const auto sent = theirs.take().size();

            c.check ("Mackie Control: " + juce::String (steps) + " steps told and sent alike (" + juce::String ((int) sent)
                       + " messages) make the engine's surface send what Tracktion's did, byte for byte",
                     sameSteps == steps && (int) sent > steps,
                     firstDifferent < 0 ? juce::String() : "step " + juce::String (firstDifferent) + ": " + firstWhat + ", " + juce::String (steps - sameSteps) + " differ");

            a.setBackChannelDevice (0, {});
            b.setBackChannelDevice (0, {});
        }

        for (auto& n : names)
            DeviceLayer::setTestOutput (n, {});

        dm.rescanMidiDeviceList();
    }

    /** What a Mackie Control surface shows, from what it's been sent: its lights, faders,
        V-Pot rings and two-digit display, its LCD, and its other settings. */
    struct SurfaceModel
    {
        std::map<std::string, std::string> state;

        static std::string hex (int v)    { return juce::String::toHexString (v).paddedLeft ('0', 2).toStdString(); }

        void apply (const std::vector<std::uint8_t>& m)
        {
            if (m.empty())
                return;

            const auto s = m[0];

            if (s == 0xf0)
            {
                if (m.size() > 7 && m[1] == 0 && m[2] == 0 && m[3] == 0x66 && m[5] == 0x12)
                {
                    for (size_t i = 7; i + 1 < m.size(); ++i)
                        state["lcd " + juce::String ((int) m[6] + (int) i - 7).paddedLeft ('0', 3).toStdString()] = std::string (1, (char) m[i]);
                }
                else if (m.size() > 6)
                {
                    state["sysex " + hex (m[5]) + " " + hex (m[6])] = juce::String::toHexString (m.data(), (int) m.size()).toStdString();
                }
            }
            else if (m.size() == 3 && (s & 0xf0) == 0x90)
            {
                state["led " + hex (m[1])] = hex (m[2]);
            }
            else if (m.size() == 3 && (s & 0xf0) == 0xe0)
            {
                state["fader " + std::to_string (s & 0x0f)] = std::to_string (m[1] | (m[2] << 7));
            }
            else if (m.size() == 3 && s == 0xb0)
            {
                state["cc " + hex (m[1])] = hex (m[2]);
            }
        }
    };

    void deskAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        if (! engine::mackie::isOwn())
        {
            c.check ("Mackie desk: Tracktion's surface is used here (with its engine, or JUCE's devices)", true);
            return;
        }

        auto folder = outDir.getChildFile ("mackie-desk");
        folder.createDirectory();

        struct Capture
        {
            std::mutex lock;
            std::vector<std::vector<std::uint8_t>> messages;

            std::vector<std::vector<std::uint8_t>> take()
            {
                std::lock_guard<std::mutex> sl (lock);
                auto list = std::move (messages);
                messages.clear();
                return list;
            }
        };

        Capture theirs, ours;
        const juce::String ins[] = { "Elsewhere Desk Test Tracktion In", "Elsewhere Desk Test Engine In" };
        const juce::String outs[] = { "Elsewhere Desk Test Tracktion Out", "Elsewhere Desk Test Engine Out" };
        Capture* captures[] = { &theirs, &ours };

        for (int i = 0; i < 2; ++i)
        {
            DeviceLayer::setTestInput (ins[i], true);
            DeviceLayer::setTestOutput (outs[i], [cap = captures[i]] (const std::uint8_t* d, std::size_t n)
            {
                std::lock_guard<std::mutex> sl (cap->lock);
                cap->messages.emplace_back (d, d + n);
            });
        }

        auto& dm = engine.getDeviceManager();
        dm.rescanMidiDeviceList();
        auto pump = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };

        auto inputNamed = [&] (const juce::String& name) -> te::MidiInputDevice*
        {
            for (auto& d : dm.getMidiInDevices())
                if (d->getName() == name)
                    return d.get();

            return {};
        };

        auto outputNamed = [&] (const juce::String& name) -> te::MidiOutputDevice*
        {
            for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                if (auto d = dm.getMidiOutDevice (i); d != nullptr && d->getName() == name)
                    return d;

            return {};
        };

        auto cleanUp = [&]
        {
            for (int i = 0; i < 2; ++i)
            {
                DeviceLayer::setTestInput (ins[i], false);
                DeviceLayer::setTestOutput (outs[i], {});
            }

            dm.rescanMidiDeviceList();
            pump (50);
        };

        for (int i = 0; i < 100 && (inputNamed (ins[0]) == nullptr || outputNamed (outs[0]) == nullptr); ++i)
            pump (20);

        if (inputNamed (ins[0]) == nullptr || outputNamed (outs[0]) == nullptr)
        {
            cleanUp();
            c.check ("Mackie desk: the test ports are listed", false);
            return;
        }

        inputNamed (ins[0])->setEnabled (true);
        outputNamed (outs[0])->setEnabled (true);

        // A song with a dozen channels (one a folder of two), devices on some, and markers
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("desk.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            const char* names[] = { "Drums", "Bass", "Track 3", "A long track name", "Keys", "Vox", "Gr\xc3\xbcn", "Pad", "Track 12", "FX" };

            for (auto* n : names)
            {
                auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, te::getAllTracks (*edit).getLast()), nullptr);
                t->setName (juce::String::fromUTF8 (n));
            }

            auto tracks = te::getAudioTracks (*edit);

            for (int i : { 0, 3, 5 })
                tracks[i]->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);

            auto group = edit->insertNewFolderTrack (te::TrackInsertPoint (nullptr, tracks.getLast()), nullptr, false);
            group->setName ("Group");

            for (auto* n : { "In Group", "Also in" })
            {
                auto t = edit->insertNewAudioTrack (te::TrackInsertPoint (group.get(), nullptr), nullptr);
                t->setName (n);
            }

            for (int i = 0; i < 3; ++i)
                edit->getMarkerManager().createMarker (-1, te::TimePosition::fromSeconds (2.0 * i + 1.0), te::TimeDuration::fromSeconds (1.0), nullptr);

            xml = edit->state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto editA = te::loadEditFromState (engine, state.createCopy());
        auto editB = te::loadEditFromState (engine, state.createCopy());
        te::SelectionManager smA (engine);
        engine::EditSelection smB (*editB);
        auto* wasFocused = ElsewhereUIBehaviour::currentEdit();

        auto isChannel = [] (const te::Track& t)
        {
            return (t.isAudioTrack() || t.isFolderTrack()) && ! t.isMasterTrack() && ! EditViewState::isTrackHidden (t);
        };

        auto& ecm = engine.getExternalControllerManager();
        auto* tracktionSurface = new te::MackieMCU (ecm);
        tracktionSurface->deviceDescription = "Mackie Desk Test Tracktion";
        auto* theirController = ecm.addController (tracktionSurface);
        theirController->setMidiInputDevice (0, ins[0]);
        theirController->setBackChannelDevice (0, outs[0]);
        ecm.isVisibleOnControlSurface = isChannel;
        ecm.setCurrentEdit (editA.get(), &smA);

        juce::String firstWhat, firstKey;
        int sameSteps = 0, firstDifferent = -1, differentSteps = 0;
        constexpr int steps = 300;
        size_t compared = 0;

        {
            engine::mackie::EngineSurface engineSurface (engine, "Mackie Desk Test Engine");
            engineSurface.setInputPort (ins[1]);
            engineSurface.setOutputPort (outs[1]);
            engineSurface.attach (*editB, &smB, isChannel);

            SurfaceModel modelA, modelB;
            te::Edit* edits[] = { editA.get(), editB.get() };
            auto selectOnly = [&] (int side, te::Selectable* s)
            {
                if (side == 0)
                    smA.selectOnly (s);
                else
                    smB.selectOnly (s);
            };

            auto settle = [&]
            {
                for (int i = 0; i < 300; ++i)
                {
                    pump (10);

                    if (i > 8 && ! engineSurface.isWaiting())
                        break;
                }

                // Tracktion's surface shows everything as it is (it only shows some changes as
                // they happen); the engine's has followed them as they did
                ecm.updateDeviceState();
                ecm.updateParameters();
                ecm.updateMarkers();
                engineSurface.follow();

                for (int i = 0; i < 100; ++i)
                {
                    pump (10);

                    if (i > 5 && ! engineSurface.isWaiting())
                        break;
                }

                for (auto& m : theirs.take())  modelA.apply (m);
                for (auto& m : ours.take())    modelB.apply (m);
            };

            for (int i = 0; i < 50 && ! (theirController->isEnabled() && engineSurface.isOn()); ++i)
                pump (20);

            pump (300);
            settle();

            juce::Random random (9393);
            const int buttons[] = { 0x00, 0x02, 0x08, 0x09, 0x0b, 0x0f, 0x10, 0x11, 0x14, 0x17, 0x18, 0x19, 0x1b, 0x1e, 0x20, 0x21, 0x23,
                                    0x28, 0x29, 0x2a, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x31, 0x32, 0x35, 0x47,
                                    0x50, 0x51, 0x54, 0x55, 0x56, 0x57, 0x58 };

            for (int step = 0; step < steps; ++step)
            {
                juce::String said;
                const int what = random.nextInt (16);
                const float v = random.nextFloat();
                const int pick = random.nextInt (100), flag = random.nextInt (2);

                if (what < 7)
                {
                    // The same message from both surfaces
                    std::vector<std::uint8_t> bytes, release;

                    switch (random.nextInt (5))
                    {
                        case 0:
                        {
                            const auto b = (std::uint8_t) buttons[random.nextInt ((int) std::size (buttons))];
                            bytes = { 0x90, b, 0x7f };
                            release = { 0x90, b, 0x00 };
                            said = "button " + juce::String::toHexString ((int) b);
                            break;
                        }
                        case 1:  bytes = { 0xb0, (std::uint8_t) (0x10 + random.nextInt (8)), (std::uint8_t) (1 + random.nextInt (5) + (flag ? 0x40 : 0)) }; said = "a V-Pot"; break;
                        case 2:  bytes = { (std::uint8_t) (0xe0 + random.nextInt (9)), (std::uint8_t) random.nextInt (128), (std::uint8_t) random.nextInt (128) }; said = "a fader"; break;
                        case 3:  bytes = { 0xb0, 0x3c, (std::uint8_t) (flag ? 0x41 : 0x01) }; said = "the jog wheel"; break;
                        default: bytes = { 0x90, (std::uint8_t) (0x18 + random.nextInt (8)), 0x7f }; release = { bytes[0], bytes[1], 0x00 }; said = "a select button"; break;
                    }

                    for (int i = 0; i < 2; ++i)
                    {
                        ElsewhereUIBehaviour::currentEdit() = edits[i];
                        DeviceLayer::sendToTestInput (ins[i], bytes.data(), bytes.size());

                        if (! release.empty())
                            DeviceLayer::sendToTestInput (ins[i], release.data(), release.size());

                        for (int k = 0; k < 10; ++k)
                            pump (5);
                    }
                }
                else
                {
                    // The same change to both songs
                    for (int i = 0; i < 2; ++i)
                    {
                        auto& e = *edits[i];
                        auto all = te::getAllTracks (e);
                        juce::Array<te::Track*> channels;

                        for (auto* t : all)
                            if ((t->isAudioTrack() || t->isFolderTrack()) && ! t->isMasterTrack())
                                channels.add (t);

                        auto* t = channels[pick % channels.size()];
                        auto* at = dynamic_cast<te::AudioTrack*> (t);

                        switch (what)
                        {
                            case 7:  if (at != nullptr) at->getVolumePlugin()->setSliderPos (v); said = "a track's volume"; break;
                            case 8:  if (at != nullptr) at->getVolumePlugin()->setPan (v * 2.0f - 1.0f); said = "a track's pan"; break;
                            case 9:  t->setMute (! t->isMuted (false)); said = "a track muted"; break;
                            case 10: if (flag) t->setSolo (! t->isSolo (false)); else t->setSoloIsolate (! t->isSoloIsolate (false)); said = "a track soloed"; break;
                            case 11: t->setName (flag ? juce::String ("Track ") + juce::String (pick) : juce::String ("Renamed ") + juce::String (pick)); said = "a track renamed"; break;
                            case 12:
                                if (flag && at != nullptr && at->pluginList.size() > 0)
                                    selectOnly (i, at->pluginList[0]);
                                else
                                    selectOnly (i, t);
                                said = "a track or device picked";
                                break;
                            case 13: EditViewState::setTrackHidden (*t, ! EditViewState::isTrackHidden (*t)); said = "a track hidden or shown"; break;
                            case 14:
                                if (flag)
                                    e.getMarkerManager().createMarker (-1, te::TimePosition::fromSeconds (pick * 0.1), te::TimeDuration::fromSeconds (0.5), nullptr);
                                else if (auto m = e.getMarkerManager().getMarkers()[pick % std::max (1, e.getMarkerManager().getMarkers().size())])
                                    m->setName ("Marker " + juce::String (pick));
                                said = "a marker";
                                break;
                            default:
                                if (auto mv = e.getMasterVolumePlugin())
                                    mv->setSliderPos (v);
                                for (auto p : te::getAllPlugins (e, false))
                                    if (auto* d = deviceOf<ElsewhereDevice> (p))
                                        if (auto params = d->plugin().getAutomatableParameters(); ! params.isEmpty())
                                            params[pick % params.size()]->setParameter (v, juce::sendNotification);
                                said = "the master volume and devices' parameters";
                                break;
                        }
                    }
                }

                settle();

                // The lights that flash, the timecode and its lights aren't compared
                std::set<std::string> skip { "led 71", "led 72" };

                for (int cc = 0x40; cc <= 0x49; ++cc)
                    skip.insert ("cc " + SurfaceModel::hex (cc));

                if (editA->areAnyTracksSolo())
                    skip.insert ("led 73");

                for (int i = 0; i < 8; ++i)
                    if (auto* t = ecm.getChannelTrack (theirController->getActiveChannels().getStart() + i))
                        if ((t->getMuteAndSoloLightState() & (te::Track::soloFlashing | te::Track::muteFlashing)) != 0)
                        {
                            skip.insert ("led " + SurfaceModel::hex (0x08 + i));
                            skip.insert ("led " + SurfaceModel::hex (0x10 + i));
                        }

                juce::String differ;
                std::set<std::string> keys;

                for (auto& kv : modelA.state)  keys.insert (kv.first);
                for (auto& kv : modelB.state)  keys.insert (kv.first);

                for (auto& k : keys)
                {
                    if (skip.count (k) != 0)
                        continue;

                    ++compared;
                    auto a = modelA.state.find (k), b = modelB.state.find (k);
                    const auto x = a != modelA.state.end() ? a->second : std::string ("-"), y = b != modelB.state.end() ? b->second : std::string ("-");

                    if (x != y && differ.isEmpty())
                        differ = juce::String (k) + ": " + x + " (Tracktion's) / " + y;
                }

                if (differ.isEmpty())
                {
                    ++sameSteps;
                }
                else
                {
                    ++differentSteps;

                    if (firstDifferent < 0)
                    {
                        firstDifferent = step;
                        firstWhat = said;
                        firstKey = differ;

                        auto dump = [] (const SurfaceModel& m)
                        {
                            juce::String text;
                            for (auto& kv : m.state)
                                text << kv.first << " = " << kv.second << "\n";
                            return text;
                        };

                        folder.getChildFile ("tracktion.txt").replaceWithText (dump (modelA));
                        folder.getChildFile ("engine.txt").replaceWithText (dump (modelB));
                    }

                    // Start the next step alike
                    modelB = modelA;
                }
            }

            engineSurface.detach();
            engineSurface.setInputPort ({});
            engineSurface.setOutputPort ({});
        }

        ecm.setCurrentEdit (nullptr, nullptr);
        ecm.deleteController (theirController);
        ElsewhereUIBehaviour::currentEdit() = wasFocused;
        cleanUp();

        c.check ("Mackie desk: " + juce::String (steps) + " steps (the songs changed, and the surfaces used, alike) leave the engine's surface showing what Tracktion's does ("
                   + juce::String ((int) compared) + " things compared)",
                 sameSteps == steps && compared > (size_t) steps * 100,
                 firstDifferent < 0 ? juce::String() : "step " + juce::String (firstDifferent) + " (" + firstWhat + "): " + firstKey + ", " + juce::String (differentSteps) + " differ");
    }

    //==============================================================================
    /** A MIDI input played live through the engine's node and Tracktion's, side by side: the
        same messages handed to both, block by block, with the song jumping and looping, the
        input's channel and program changing, a pause long enough that what's waiting is
        dropped, and the graph rebuilt (a new node carrying on from the last). */
    void liveMidiInputAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto& dm = engine.getDeviceManager();
        const juce::String name ("Elsewhere Live MIDI Test");
        [[maybe_unused]] auto made = dm.createVirtualMidiDevice (name);
        dm.rescanMidiDeviceList();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);

        te::MidiInputDevice* device = nullptr;

        for (auto& d : dm.getMidiInDevices())
            if (d->getName() == name)
                device = d.get();

        if (device == nullptr)
        {
            c.check ("live MIDI input: a virtual input to play", false);
            return;
        }

        device->setEnabled (true);
        dm.dispatchPendingUpdates();

        auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("live-midi-input.tracktionedit"));
        edit->ensureNumberOfAudioTracks (1);
        auto track = te::getAudioTracks (*edit)[0];
        edit->getTransport().ensureContextAllocated();
        te::InputDeviceInstance* instance = nullptr;

        if (auto context = edit->getCurrentPlaybackContext())
            for (auto in : context->getAllInputs())
                if (&in->getInputDevice() == device)
                    instance = in;

        if (instance == nullptr)
        {
            c.check ("live MIDI input: the input in the song's playback", false);
            return;
        }

        const double rate = 48000.0;
        const int blockSize = 480;

        struct Side
        {
            tracktion::graph::PlayHead playHead;
            tracktion::graph::PlayHeadState playHeadState { playHead };
            tracktion::graph::NodePlayer player { {}, &playHeadState };
            te::InputDeviceInstance::Consumer* consumer = nullptr;
        };

        auto sides = std::make_unique<Side[]> (2);

        auto makeNode = [&] (int side) -> std::unique_ptr<tracktion::graph::Node>
        {
            auto& s = sides[side];

            if (side == 0)
                return std::make_unique<te::MidiInputDeviceNode> (*instance, *device, device->getMPESourceID(), s.playHeadState, track->itemID);

            return engine::makeLiveMidiInputNode (*instance, *device, s.playHeadState, track->itemID);
        };

        auto build = [&]
        {
            for (int side = 0; side < 2; ++side)
            {
                auto node = makeNode (side);
                sides[side].consumer = dynamic_cast<te::InputDeviceInstance::Consumer*> (node.get());
                sides[side].player.setNode (std::move (node), rate, blockSize);
            }
        };

        const auto savedChannel = device->getChannelToUse().getChannelNumber();
        const auto savedProgram = device->getProgramToUse();
        device->setChannelToUse (0);
        device->setProgramToUse (0);
        build();

        for (int side = 0; side < 2; ++side)
            sides[side].playHead.play ({ 0, std::numeric_limits<int64_t>::max() / 2 }, false);

        juce::Random random (4141);
        int64_t reference = 0;
        double clock = 100.0;
        int compared = 0, messages = 0, differences = 0, programs = 0, rebuilds = 0, pauses = 0;
        juce::String firstDifference;

        auto describe = [] (const tracktion::graph::Node::AudioAndMidiBuffer& out)
        {
            juce::String text;

            for (auto& m : out.midi)
                text << juce::String::toHexString (m.getRawData(), m.getRawDataSize()) << "@" << juce::String (m.getTimeStamp(), 6)
                     << "/" << (int) m.mpeSourceID << " ";

            return text;
        };

        for (int block = 0; block < 600; ++block)
        {
            const auto roll = random.nextInt (100);

            if (roll < 4)
            {
                // The song jumps
                const auto to = (int64_t) random.nextInt (200) * blockSize;

                for (int side = 0; side < 2; ++side)
                    sides[side].playHead.setPosition (to);
            }
            else if (roll < 7)
            {
                // Round a loop
                const auto start = (int64_t) random.nextInt (50) * 100;
                const juce::Range<int64_t> loop (start, start + 2000 + random.nextInt (8000));

                for (int side = 0; side < 2; ++side)
                    sides[side].playHead.setLoopRange (true, loop);
            }
            else if (roll < 9)
            {
                for (int side = 0; side < 2; ++side)
                    sides[side].playHead.setLoopRange (false, {});
            }
            else if (roll < 12)
            {
                device->setChannelToUse (random.nextInt (3) == 0 ? 0 : 1 + random.nextInt (16));
                device->setProgramToUse (random.nextInt (3) == 0 ? 0 : 1 + random.nextInt (128));
            }
            else if (roll < 14)
            {
                build();
                ++rebuilds;
            }

            // Messages as they came in since the last block
            const int num = random.nextInt (5);

            for (int i = 0; i < num; ++i)
            {
                clock += random.nextDouble() * 0.006;
                const int channel = 1 + random.nextInt (16);
                juce::MidiMessage m;

                switch (random.nextInt (5))
                {
                    case 0:  m = juce::MidiMessage::noteOn (channel, random.nextInt (128), (juce::uint8) (1 + random.nextInt (127))); break;
                    case 1:  m = juce::MidiMessage::noteOff (channel, random.nextInt (128)); break;
                    case 2:  m = juce::MidiMessage::controllerEvent (channel, random.nextInt (120), random.nextInt (128)); break;
                    case 3:  m = juce::MidiMessage::pitchWheel (channel, random.nextInt (16384)); break;
                    default: { const juce::uint8 data[] = { 0x7d, (juce::uint8) random.nextInt (128) }; m = juce::MidiMessage::createSysExMessage (data, 2); break; }
                }

                m.setTimeStamp (clock);
                const auto source = (te::MPESourceID) (1 + random.nextInt (3));

                for (int side = 0; side < 2; ++side)
                    sides[side].consumer->handleIncomingMidiMessage (m, source);

                ++messages;
            }

            // Now and then a pause long enough that what's waiting is dropped
            if (random.nextInt (100) == 0)
            {
                juce::Thread::sleep (200);
                ++pauses;
            }

            const juce::Range<int64_t> range (reference, reference + blockSize);
            reference += blockSize;
            juce::String said[2];

            for (int side = 0; side < 2; ++side)
            {
                auto& s = sides[side];
                choc::buffer::ChannelArrayBuffer<float> audio (0, (choc::buffer::FrameCount) blockSize);
                te::MidiMessageArray midi;
                s.player.process ({ (choc::buffer::FrameCount) blockSize, range, { audio.getView(), midi } });
                said[side] = describe (s.player.getNode()->getProcessedOutput());
            }

            programs += said[0].startsWith ("c") ? 1 : 0;
            ++compared;

            if (said[0] != said[1])
            {
                if (differences++ == 0)
                    firstDifference = "block " + juce::String (block) + ": Tracktion " + said[0] + "| engine " + said[1];
            }
        }

        c.check ("live MIDI input: the engine's node plays the same as Tracktion's, block by block ("
                   + juce::String (compared) + " blocks, " + juce::String (messages) + " messages, " + juce::String (rebuilds) + " rebuilds, "
                   + juce::String (pauses) + " pauses, " + juce::String (programs) + " programs sent)",
                 differences == 0 && messages > 500 && rebuilds > 3 && programs > 0,
                 juce::String (differences) + " differ" + (firstDifference.isEmpty() ? juce::String() : "; " + firstDifference));

        // Both let go of before the song
        sides.reset();

        device->setChannelToUse (savedChannel);
        device->setProgramToUse (savedProgram);
        edit->getTransport().freePlaybackContext();
        edit.reset();
        dm.deleteVirtualMidiDevice (*dynamic_cast<te::VirtualMidiInputDevice*> (device));
        dm.rescanMidiDeviceList();
    }

    //==============================================================================
    /** What MIDI inputs on the computer take in, through the engine's intake and Tracktion's
        side by side: two test inputs, one left to Tracktion, sent the same messages in bursts
        with pauses between, their settings (shortest note, channels, notes, full velocity)
        changed alike now and then; what reaches the song from each is the same, at the same
        times to within a few milliseconds. */
    void midiIntakeAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        if (! engine::isOwn())
        {
            c.check ("MIDI intake: Tracktion's is used here (with its engine)", true);
            return;
        }

        const juce::String names[] = { "Elsewhere Intake Test Tracktion", "Elsewhere Intake Test Engine" };
        engine::MidiIntakeHost::leaveToTracktion (names[0], true);

        for (auto& n : names)
            DeviceLayer::setTestInput (n, true);

        auto& dm = engine.getDeviceManager();
        dm.rescanMidiDeviceList();
        auto pump = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };

        auto inputNamed = [&] (const juce::String& name) -> te::MidiInputDevice*
        {
            for (auto& d : dm.getMidiInDevices())
                if (d->getName() == name)
                    return d.get();

            return {};
        };

        for (int i = 0; i < 100 && (inputNamed (names[0]) == nullptr || inputNamed (names[1]) == nullptr); ++i)
            pump (20);

        te::MidiInputDevice* devices[] = { inputNamed (names[0]), inputNamed (names[1]) };

        auto cleanUp = [&]
        {
            for (auto& n : names)
            {
                DeviceLayer::setTestInput (n, false);
                engine::MidiIntakeHost::leaveToTracktion (n, false);
            }

            dm.rescanMidiDeviceList();
            pump (50);
        };

        if (devices[0] == nullptr || devices[1] == nullptr)
        {
            cleanUp();
            c.check ("MIDI intake: the test inputs are listed", false);
            return;
        }

        auto applySettings = [&] (double shortest, int disallowed, int noteStart, int noteEnd, bool full)
        {
            for (auto* d : devices)
            {
                d->setMinimumLengthMs (shortest);

                for (int ch = 1; ch <= 16; ++ch)
                    d->setChannelAllowed (ch, ch != disallowed);

                te::MidiInputDevice::NoteFilterRange range;
                range.set (noteStart, noteEnd);
                d->setNoteFilterRange (range);
                d->setOverridingNoteVelocities (full);
            }
        };

        applySettings (0.0, 0, 0, 128, false);

        for (auto* d : devices)
            d->setEnabled (true);

        dm.dispatchPendingUpdates();
        pump (100);

        // What reaches the song from each, through a listener on the input as the song plays it
        struct Heard final : public te::InputDeviceInstance::Consumer
        {
            std::mutex lock;
            std::vector<std::pair<std::vector<std::uint8_t>, double>> messages;

            void handleIncomingMidiMessage (const juce::MidiMessage& m, te::MPESourceID) override
            {
                const std::lock_guard<std::mutex> sl (lock);
                messages.push_back ({ std::vector<std::uint8_t> (m.getRawData(), m.getRawData() + m.getRawDataSize()), m.getTimeStamp() });
            }
        };

        Heard heard[2];
        auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("midi-intake.tracktionedit"));
        edit->getTransport().ensureContextAllocated();
        te::InputDeviceInstance* instances[2] = {};

        if (auto context = edit->getCurrentPlaybackContext())
            for (auto in : context->getAllInputs())
                for (int i = 0; i < 2; ++i)
                    if (&in->getInputDevice() == devices[i])
                        instances[i] = in;

        if (instances[0] == nullptr || instances[1] == nullptr)
        {
            edit.reset();
            cleanUp();
            c.check ("MIDI intake: the test inputs in the song's playback", false);
            return;
        }

        for (int i = 0; i < 2; ++i)
            instances[i]->addConsumer (&heard[i]);

        juce::Random random (7171);
        int sent = 0, settingsChanged = 0;

        for (int burst = 0; burst < 250; ++burst)
        {
            if (burst % 40 == 39)
            {
                const double lengths[] = { 0.0, 12.0, 25.0 };
                applySettings (lengths[random.nextInt (3)], random.nextInt (3) == 0 ? 1 + random.nextInt (4) : 0,
                               random.nextInt (2) == 0 ? 0 : 50, random.nextInt (2) == 0 ? 128 : 70, random.nextInt (3) == 0);
                ++settingsChanged;
            }

            // A burst of a few messages, sent to both at once: few notes on few channels, so they're
            // played again while held and let go of when they aren't
            for (int i = random.nextInt (5) + 1; --i >= 0;)
            {
                const int channel = random.nextInt (4);
                const int note = 48 + random.nextInt (30);
                std::vector<std::uint8_t> m;

                switch (random.nextInt (8))
                {
                    case 0: case 1: case 2: m = { (std::uint8_t) (0x90 | channel), (std::uint8_t) note, (std::uint8_t) (1 + random.nextInt (127)) }; break;
                    case 3: case 4: m = { (std::uint8_t) (0x80 | channel), (std::uint8_t) note, 0 }; break;
                    case 5: m = { (std::uint8_t) (0x90 | channel), (std::uint8_t) note, 0 }; break;
                    case 6: m = { (std::uint8_t) (0xb0 | channel), (std::uint8_t) random.nextInt (100), (std::uint8_t) random.nextInt (128) }; break;
                    default: m = random.nextBool() ? std::vector<std::uint8_t> { 0xfe } : std::vector<std::uint8_t> { 0xf0, 0x7d, 1, 0xf7 }; break;
                }

                for (auto& n : names)
                    DeviceLayer::sendToTestInput (n, m.data(), m.size());

                ++sent;
            }

            juce::Thread::sleep (3 + random.nextInt (40));
        }

        juce::Thread::sleep (200);     // the last notes held on

        for (int i = 0; i < 2; ++i)
            instances[i]->removeConsumer (&heard[i]);

        // Each side's messages, the same ones; in step to within a few milliseconds (each input
        // keeps its own timer for the notes it holds on)
        auto lists = [&] (int i)
        {
            const std::lock_guard<std::mutex> sl (heard[i].lock);
            return heard[i].messages;
        };

        auto theirs = lists (0), ours = lists (1);
        juce::String apart;
        double worst = 0.0;
        int heldOn = 0;

        auto inOrder = [] (auto list)
        {
            std::stable_sort (list.begin(), list.end(), [] (auto& a, auto& b) { return a.first < b.first; });
            return list;
        };

        if (theirs.size() != ours.size())
            apart << (int) ours.size() << " messages, not " << (int) theirs.size();

        const auto a = inOrder (theirs), b = inOrder (ours);

        for (size_t i = 0; i < std::min (a.size(), b.size()) && apart.isEmpty(); ++i)
        {
            if (a[i].first != b[i].first)
                apart << "message " << (int) i << " differs";

            worst = std::max (worst, std::abs (a[i].second - b[i].second));
        }

        // How far each kept to the other, in the order they came
        for (size_t i = 0; i < std::min (theirs.size(), ours.size()); ++i)
            if (theirs[i].first != ours[i].first)
                ++heldOn;

        c.check ("MIDI intake: what two inputs take in is the same through the engine as through Tracktion ("
                   + juce::String (sent) + " messages sent, " + juce::String ((int) theirs.size()) + " taken in, "
                   + juce::String (settingsChanged) + " changes of settings)",
                 apart.isEmpty() && worst < 0.008 && ! theirs.empty() && (int) theirs.size() < sent,
                 apart + " (apart by up to " + juce::String (worst * 1000.0, 2) + " ms; " + juce::String (heldOn) + " out of step)");
        c.check ("MIDI intake: the engine took in for its input, and not for the one left to Tracktion",
                 devices[1]->getHostIntake() != nullptr && devices[0]->getHostIntake() == nullptr);

        edit.reset();
        applySettings (0.0, 0, 0, 128, false);
        cleanUp();
    }

    //==============================================================================
    /** What MIDI recordings leave in the song, put in by the engine and by Tracktion's input
        device in twin songs: random recordings (notes, some never let go of, controllers,
        pitch bend, aftertouch, programs, channel pressure, system exclusive) merged into clips
        they overlap or not, new clips replacing what's there or not, and takes of clips,
        with the input's channel and program; with the engine's history and with the engine
        off, and undone and redone. */
    void recordedMidiAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        if (! engine::isOwn())
        {
            c.check ("recorded MIDI: Tracktion puts recordings in the song here (with its engine)", true);
            return;
        }

        auto folder = outDir.getChildFile ("recorded-midi");
        folder.createDirectory();
        auto& dm = engine.getDeviceManager();
        const juce::String name ("Elsewhere Placement Test");
        [[maybe_unused]] auto made = dm.createVirtualMidiDevice (name);
        dm.rescanMidiDeviceList();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        te::MidiInputDevice* mi = nullptr;

        for (auto& d : dm.getMidiInDevices())
            if (d->getName() == name)
                mi = d.get();

        if (mi == nullptr)
        {
            c.check ("recorded MIDI: a virtual input to record from", false);
            return;
        }

        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, folder.getChildFile ("recorded-midi.tracktionedit"));

            for (auto t : te::getAudioTracks (*edit))
                edit->deleteTrack (t);

            for (int i = 0; i < 2; ++i)
                edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);

            edit->tempoSequence.getTempo (0)->setBpm (100.0);
            edit->tempoSequence.insertTempo (te::BeatPosition::fromBeats (16.0), 140.0, 0.0f);

            auto t = te::getAudioTracks (*edit)[0];

            for (double start : { 4.0, 14.0 })
                if (auto clip = t->insertMIDIClip ("Earlier", { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (start + 3.0) }, nullptr))
                    for (int n = 0; n < 4; ++n)
                        clip->getSequence().addNote (60 + n, te::BeatPosition::fromBeats (n), te::BeatDuration::fromBeats (0.5), 90, 0, nullptr);

            xml = edit->state.toXmlString();
        }

        ClipEdits x (engine, xml, folder);
        x.beatsWorkedOut = true;    // from seconds through the tempo (which ramps here), each rounding its own way
        engine::RecordedMidiPlacement::leaveToTracktion (*x.reference, true);

        const auto savedMerge = mi->mergeRecordings, savedReplace = mi->replaceExistingClips;
        const auto savedProgram = mi->getProgramToUse();
        const auto placedBefore = engine::RecordedMidiPlacement::getNumPlaced();

        juce::Random random (5151);
        constexpr int steps = 150;
        int sameSteps = 0, takes = 0, merges = 0, replaced = 0;

        auto recording = [&random] (double length)
        {
            juce::MidiMessageSequence ms;
            const int channel = 1 + random.nextInt (3);

            for (int i = random.nextInt (12) + 1; --i >= 0;)
            {
                const double t = random.nextDouble() * length;

                switch (random.nextInt (9))
                {
                    case 0: case 1: case 2: case 3:
                    {
                        const int note = 40 + random.nextInt (40);
                        ms.addEvent (juce::MidiMessage::noteOn (channel, note, (juce::uint8) (1 + random.nextInt (127))), t);

                        if (random.nextInt (6) > 0)
                            ms.addEvent (juce::MidiMessage::noteOff (channel, note), std::min (length, t + 0.05 + random.nextDouble())); 
                        break;
                    }
                    case 4: ms.addEvent (juce::MidiMessage::controllerEvent (channel, random.nextInt (100), random.nextInt (128)), t); break;
                    case 5: ms.addEvent (juce::MidiMessage::pitchWheel (channel, random.nextInt (16384)), t); break;
                    case 6: ms.addEvent (random.nextBool() ? juce::MidiMessage::aftertouchChange (channel, 60, random.nextInt (128))
                                                           : juce::MidiMessage::channelPressureChange (channel, random.nextInt (128)), t); break;
                    case 7: ms.addEvent (juce::MidiMessage::programChange (channel, random.nextInt (128)), t); break;
                    default: { const juce::uint8 data[] = { 0x7d, (juce::uint8) random.nextInt (128) }; ms.addEvent (juce::MidiMessage::createSysExMessage (data, 2), t); break; }
                }
            }

            ms.sort();
            ms.updateMatchedPairs();
            return ms;
        };

        const te::MidiInputDevice::MergeMode modes[] = { te::MidiInputDevice::MergeMode::always, te::MidiInputDevice::MergeMode::never,
                                                         te::MidiInputDevice::MergeMode::optional };

        for (int step = 0; step < steps; ++step)
        {
            const double length = 0.5 + random.nextDouble() * 6.0;
            const auto sequence = recording (length);
            const te::TimeRange position (te::TimePosition::fromSeconds (random.nextDouble() * 30.0), te::TimeDuration::fromSeconds (length));
            const auto merge = modes[random.nextInt (3)];
            const auto channel = te::MidiChannel::fromChannelOrZero (random.nextInt (3) == 0 ? 0 : 1 + random.nextInt (16));
            mi->mergeRecordings = random.nextBool();
            mi->replaceExistingClips = random.nextInt (3) == 0;
            mi->setProgramToUse (random.nextInt (3) == 0 ? 1 + random.nextInt (128) : 0);
            const int trackPick = random.nextInt (4) == 0 ? 1 : 0;

            // Now and then another take of one of the track's MIDI clips
            int takePick = -1;
            {
                auto clips = te::getAudioTracks (*x.reference)[trackPick]->getClips();

                if (! clips.isEmpty() && random.nextInt (4) == 0)
                    takePick = random.nextInt (clips.size());
            }

            for (auto* e : x.edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                auto* track = te::getAudioTracks (*e)[trackPick];
                te::Clip* take = takePick >= 0 ? track->getClips()[takePick] : nullptr;
                auto ms = sequence;
                mi->addMidiAsTransaction (*e, track->itemID, take, ms, position, merge, channel);
            }

            takes += takePick >= 0 ? 1 : 0;
            merges += takePick < 0 && merge != te::MidiInputDevice::MergeMode::never ? 1 : 0;
            replaced += mi->replaceExistingClips ? 1 : 0;

            if (x.same ("step " + juce::String (step)))
                ++sameSteps;
        }

        const auto placed = engine::RecordedMidiPlacement::getNumPlaced() - placedBefore;
        c.check ("recorded MIDI: put in the song through the engine as Tracktion's input device does, " + juce::String (steps) + " recordings ("
                   + juce::String (takes) + " as takes, " + juce::String (merges) + " that could merge, " + juce::String (replaced) + " replacing), "
                   + "with the engine's history and with the engine off",
                 sameSteps == steps && placed == 2 * steps, x.firstDifferent + " (" + juce::String (placed) + " placed by the engine; "
                   + juce::String (x.onlyLastDigit) + " steps apart only in a last digit)");

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        // (as far back as every song's history goes, each keeping as much as its size allows)
        auto canUndo = [&] { return std::all_of (x.edits.begin(), x.edits.end(), [] (auto* e) { return e->getUndoManager().canUndo(); }); };

        for (int step = 0; step < steps && canUndo(); ++step, ++undone)
        {
            for (auto* e : x.edits)
                e->getUndoManager().undo();

            undoneSame = x.same ("undoing step " + juce::String (steps - 1 - step)) && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : x.edits)
                e->getUndoManager().redo();

            redoneSame = x.same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("recorded MIDI: and undone and redone step by step the same, " + juce::String (undone) + " steps back",
                 undone > 50 && undoneSame && redoneSame, x.firstDifferent);

        engine::RecordedMidiPlacement::leaveToTracktion (*x.reference, false);
        x.history.reset();
        mi->mergeRecordings = savedMerge;
        mi->replaceExistingClips = savedReplace;
        mi->setProgramToUse (savedProgram);
        dm.deleteVirtualMidiDevice (*dynamic_cast<te::VirtualMidiInputDevice*> (mi));
        dm.rescanMidiDeviceList();
    }

    //==============================================================================
    /** Step 14c-3: what goes out of MIDI outputs, sent by the engine and by Tracktion side by
        side. Two test outputs of the device layer, one left to Tracktion's sending, each fed by
        a dispatcher of its own (one left to Tracktion's timing) with the same blocks of random
        messages as a song plays them, some sent straight away and now and then everything let
        go of; what each output sends is the same, in time to within a few milliseconds. */
    void midiSendingAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        if (! engine::isOwn())
        {
            c.check ("MIDI sending: Tracktion's is used here (with its engine)", true);
            return;
        }

        struct Capture
        {
            std::mutex lock;
            std::vector<std::pair<std::vector<std::uint8_t>, double>> messages;

            std::vector<std::pair<std::vector<std::uint8_t>, double>> take()
            {
                const std::lock_guard<std::mutex> sl (lock);
                return std::exchange (messages, {});
            }
        };

        Capture captures[2];
        const juce::String names[] = { "Elsewhere Sending Test Tracktion", "Elsewhere Sending Test Engine" };
        engine::MidiSendingHost::leaveToTracktion (names[0], true);

        for (int i = 0; i < 2; ++i)
            DeviceLayer::setTestOutput (names[i], [cap = &captures[i]] (const std::uint8_t* d, std::size_t n)
            {
                const std::lock_guard<std::mutex> sl (cap->lock);
                cap->messages.push_back ({ std::vector<std::uint8_t> (d, d + n), juce::Time::getMillisecondCounterHiRes() });
            });

        auto& dm = engine.getDeviceManager();
        dm.rescanMidiDeviceList();
        auto pump = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };

        auto outputNamed = [&] (const juce::String& name) -> te::MidiOutputDevice*
        {
            for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
                if (auto d = dm.getMidiOutDevice (i); d != nullptr && d->getName() == name)
                    return d;

            return {};
        };

        auto cleanUp = [&]
        {
            for (auto& n : names)
            {
                if (auto d = outputNamed (n))
                    d->setEnabled (false);

                DeviceLayer::setTestOutput (n, {});
                engine::MidiSendingHost::leaveToTracktion (n, false);
            }

            dm.rescanMidiDeviceList();
            pump (50);
        };

        for (int i = 0; i < 100 && (outputNamed (names[0]) == nullptr || outputNamed (names[1]) == nullptr); ++i)
            pump (20);

        for (auto& n : names)
            if (auto d = outputNamed (n))
                d->setEnabled (true);

        // Enabling opens the ports on the next scan: send until both are there
        bool open = false;

        for (int i = 0; i < 100 && ! open; ++i)
        {
            pump (30);
            open = true;

            for (int o = 0; o < 2; ++o)
            {
                if (auto d = outputNamed (names[o]))
                {
                    d->fireMessage (juce::MidiMessage (0xfe));
                    open = ! captures[o].take().empty() && open;
                }
                else
                {
                    open = false;
                }
            }
        }

        te::MidiOutputDevice* outputs[] = { outputNamed (names[0]), outputNamed (names[1]) };

        if (! open || outputs[0] == nullptr || outputs[1] == nullptr)
        {
            cleanUp();
            c.check ("MIDI sending: the test outputs are listed and open", false);
            return;
        }

        c.check ("MIDI sending: the engine sends for its output, Tracktion for the other",
                 outputs[0]->getHostSending() == nullptr && outputs[1]->getHostSending() != nullptr);

        auto edit = te::createEmptyEdit (engine, outDir.getChildFile ("midi-sending.tracktionedit"));
        edit->getTransport().ensureContextAllocated();
        auto* context = edit->getCurrentPlaybackContext();

        if (context == nullptr)
        {
            cleanUp();
            c.check ("MIDI sending: a playback context to send from", false);
            return;
        }

        engine::MidiSendingHost::leaveTimingToTracktion (true);
        auto theirs = std::make_unique<te::MidiNoteDispatcher>();
        engine::MidiSendingHost::leaveTimingToTracktion (false);
        auto ours = std::make_unique<te::MidiNoteDispatcher>();
        te::MidiNoteDispatcher* dispatchers[] = { theirs.get(), ours.get() };

        std::unique_ptr<te::MidiOutputDeviceInstance> instances[] = { std::unique_ptr<te::MidiOutputDeviceInstance> (outputs[0]->createInstance (*context)),
                                                                     std::unique_ptr<te::MidiOutputDeviceInstance> (outputs[1]->createInstance (*context)) };

        for (int i = 0; i < 2; ++i)
        {
            juce::OwnedArray<te::MidiOutputDeviceInstance> list;
            list.add (instances[i].get());
            dispatchers[i]->setMidiDeviceList (list);
            list.clear (false);
        }

        juce::Random random (1403);
        const double block = 0.01;
        auto editTime = te::TimePosition::fromSeconds (3.0);
        int sent = 0, straight = 0, letGo = 0, dropped = 0;

        auto randomMessage = [&]() -> juce::MidiMessage
        {
            const int channel = 1 + random.nextInt (3);

            switch (random.nextInt (9))
            {
                case 0: case 1: case 2: return juce::MidiMessage::noteOn (channel, 36 + random.nextInt (24), (juce::uint8) (1 + random.nextInt (127)));
                case 3: case 4:         return juce::MidiMessage::noteOff (channel, 36 + random.nextInt (24), (juce::uint8) random.nextInt (128));
                case 5:                 return juce::MidiMessage::controllerEvent (channel, 64, random.nextInt (128));
                case 6:                 return juce::MidiMessage::controllerEvent (channel, 1 + random.nextInt (30), random.nextInt (128));
                case 7:                 { const juce::uint8 data[] = { 0x7d, (juce::uint8) random.nextInt (128) }; return juce::MidiMessage::createSysExMessage (data, 2); }
                default:                return juce::MidiMessage::textMetaEvent (1, "a meta event");
            }
        };

        for (int round = 0; round < 400; ++round)
        {
            te::MidiMessageArray messages;
            const int count = random.nextInt (4);

            for (int i = 0; i < count; ++i)
            {
                auto m = randomMessage();
                const bool ahead = random.nextInt (30) == 0;
                dropped += ahead ? 1 : 0;
                sent += ahead || m.isMetaEvent() ? 0 : 1;
                messages.addMidiMessage (m, ahead ? 0.6 + random.nextDouble() : random.nextDouble() * block, {});
            }

            messages.sortByTimestamp();

            for (int i = 0; i < 2; ++i)
            {
                dispatchers[i]->masterTimeUpdate (editTime);
                instances[i]->mergeInMidiMessages (messages, editTime);
                dispatchers[i]->dispatchPendingMessagesForDevices (editTime);
            }

            juce::Thread::sleep (10);
            editTime = editTime + te::TimeDuration::fromSeconds (block);

            // Now and then something sent straight away, or everything let go of (as playback
            // stops), once what was waiting has gone out
            if (random.nextInt (25) == 0)
            {
                juce::Thread::sleep (30);
                auto m = randomMessage();
                straight += m.isMetaEvent() ? 0 : 1;

                for (auto* o : outputs)
                    o->fireMessage (m);
            }
            else if (random.nextInt (40) == 0)
            {
                juce::Thread::sleep (30);
                ++letGo;

                for (auto* o : outputs)
                    o->sendNoteOffMessages();
            }
        }

        juce::Thread::sleep (300);

        for (auto* d : dispatchers)
            d->setMidiDeviceList ({});

        theirs.reset();
        ours.reset();

        for (auto& i : instances)
            i.reset();

        const auto tracktionSent = captures[0].take(), engineSent = captures[1].take();
        bool sameBytes = tracktionSent.size() == engineSent.size();
        double worst = 0.0;
        juce::String firstDifferent;

        for (size_t i = 0; i < std::min (tracktionSent.size(), engineSent.size()); ++i)
        {
            if (tracktionSent[i].first != engineSent[i].first)
            {
                if (firstDifferent.isEmpty())
                    firstDifferent = "message " + juce::String ((int) i) + " differs";

                sameBytes = false;
            }

            worst = std::max (worst, std::abs (tracktionSent[i].second - engineSent[i].second));
        }

        juce::String log;

        for (int i = 0; i < 2; ++i)
        {
            log << (i == 0 ? "Tracktion" : "Engine") << "\n";

            for (auto& [bytes, t] : (i == 0 ? tracktionSent : engineSent))
            {
                for (auto b : bytes)
                    log << juce::String::toHexString ((int) b).paddedLeft ('0', 2) << " ";

                log << juce::String (t, 1) << "\n";
            }
        }

        outDir.getChildFile ("midi-sending.txt").replaceWithText (log);
        cleanUp();

        c.check ("MIDI sending: " + juce::String (sent) + " messages from 400 blocks (" + juce::String (dropped) + " too far ahead, dropped), "
                   + juce::String (straight) + " sent straight away and everything let go of " + juce::String (letGo)
                   + " times, sent by the engine as by Tracktion, byte for byte",
                 sameBytes && tracktionSent.size() >= (size_t) sent && sent > 300 && letGo > 3,
                 firstDifferent + " (" + juce::String ((int) tracktionSent.size()) + " sent by Tracktion, "
                   + juce::String ((int) engineSent.size()) + " by the engine)");
        c.check ("MIDI sending: and in time with Tracktion's to within a few milliseconds", sameBytes && worst < 5.0,
                 "up to " + juce::String (worst, 2) + " ms apart");
    }

    void numbersWrittenAsJuceDoes (Checks& c)
    {
        juce::Random random (7373);
        int checked = 0;
        juce::String firstDifferent;

        auto compare = [&] (double v)
        {
            ++checked;
            const auto want = juce::var (v).toString().toStdString();
            const auto got = engine::Values::fromDouble (v);

            if (got != want && firstDifferent.isEmpty())
                firstDifferent = juce::String (v, 20) + ": " + juce::String (got) + " rather than " + juce::String (want);

        };

        for (double v : { 0.0, -0.0, 1.0, -1.0, 3.0, 0.5, 0.25, 0.1, 0.2, 0.3, 1.0 / 3.0, 2.0 / 3.0, 1.0e-5, 1.0e-6, 2.0e-6, 9.99e-6,
                          1.0e6, 1.5e7, 999999.5, 123456.789, 0.0001, 0.00012345, 0.001, 0.01, 0.099, 1.0 + 1.0e-15,
                          44100.0, 48000.0 / 44100.0, 120.0, 60.0 / 128.0, 1.0e300, -1.0e-300, 2147483647.0, -2147483648.0, 1.0e10 })
            compare (v);

        for (int i = 0; i < 20000; ++i)
        {
            const double scale = std::pow (10.0, random.nextInt (16) - 8);
            const double v = (random.nextDouble() - 0.3) * scale;
            compare (v);
            compare (std::round (v * 1000.0) / 1000.0);
            compare ((double) random.nextInt (1000) / 8.0);
        }

        c.check ("numbers: written as text exactly as JUCE writes them, " + juce::String (checked) + " numbers",
                 firstDifferent.isEmpty(), firstDifferent);
    }

    void namesAndColoursAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("names-colours");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("names-colours.tracktionedit");
        juce::String xml;

        {
            auto edit = te::createEmptyEdit (engine, editFile);
            auto& e = *edit;

            for (auto t : te::getAudioTracks (e))
                e.deleteTrack (t);

            auto first = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
            auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, first.get()), nullptr, true);
            e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
            e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, sub.get()), nullptr);

            // A colour written in capitals, as another program might have
            first->state.setProperty (te::IDs::colour, "FF8B8E94", nullptr);
            xml = e.state.toXmlString();
        }

        const auto state = juce::ValueTree::fromXml (xml);
        auto reference = te::loadEditFromState (engine, state.createCopy());
        auto viaEngine = te::loadEditFromState (engine, state.createCopy());
        auto engineOff = te::loadEditFromState (engine, state.createCopy());
        auto history = std::make_unique<engine::EditHistory> (*viaEngine);
        const std::array<te::Edit*, 3> edits { reference.get(), viaEngine.get(), engineOff.get() };

        auto text = [] (te::Edit& e)
        {
            auto v = e.state.createCopy();
            v.removeProperty (te::IDs::lastSignificantChange, nullptr);
            return v.toXmlString();
        };

        juce::String firstDifferent;

        auto same = [&] (const juce::String& when)
        {
            const auto want = text (*reference);
            const bool ok = text (*viaEngine) == want && text (*engineOff) == want;

            if (! ok && firstDifferent.isEmpty())
            {
                firstDifferent = when;
                folder.getChildFile ("tracktion.xml").replaceWithText (want);
                folder.getChildFile ("engine.xml").replaceWithText (text (*viaEngine));
                folder.getChildFile ("engine-off.xml").replaceWithText (text (*engineOff));
            }

            return ok;
        };

        const juce::String names[] = { "", "Bass", "Drums", juce::String::repeatedString ("long ", 20),
                                       juce::String (juce::CharPointer_UTF8 ("Caf\xc3\xa9 ")) + juce::String::repeatedString ("\xe2\x80\x94", 70) };
        const juce::Colour colours[] = { juce::Colour(), juce::Colour (0xff8b8e94), juce::Colour (0x0a0b0c0d), juce::Colour (0xff4a90d9) };

        juce::Random random (6262);
        constexpr int steps = 300;
        int sameSteps = 0;

        for (int step = 0; step < steps; ++step)
        {
            const int numTracks = te::getAllTracks (*reference).size();
            const int pick = random.nextInt (numTracks);
            const bool rename = random.nextBool();
            const int which = random.nextInt (rename ? 5 : 4);

            for (auto* e : edits)
            {
                e->getUndoManager().beginNewTransaction ("Step " + juce::String (step));
                auto* t = te::getAllTracks (*e)[pick];
                const bool before = e == reference.get();

                if (rename)
                {
                    if (before) t->setName (names[which]); else engine::edits::setName (*t, names[which]);
                }
                else
                {
                    if (before) t->setColour (colours[which]); else engine::edits::setColour (*t, colours[which]);
                }
            }

            if (same ("step " + juce::String (step) + (rename ? " (a name)" : " (a colour)")))
                ++sameSteps;
        }

        c.check ("names and colours: tracks renamed and coloured through the engine leave the edit as Tracktion's calls did, "
                 + juce::String (steps) + " steps, with the engine's history and with the engine off",
                 sameSteps == steps, firstDifferent);

        bool undoneSame = true, redoneSame = true;
        int undone = 0;

        for (int step = 0; step < steps && reference->getUndoManager().canUndo(); ++step, ++undone)
        {
            for (auto* e : edits)
                e->getUndoManager().undo();

            undoneSame = same ("undoing step " + juce::String (steps - 1 - step)) && undoneSame;
        }

        for (int step = 0; step < undone; ++step)
        {
            for (auto* e : edits)
                e->getUndoManager().redo();

            redoneSame = same ("redoing step " + juce::String (steps - undone + step)) && redoneSame;
        }

        c.check ("names and colours: and undone and redone step by step the same, " + juce::String (undone) + " steps back",
                 undone > 100 && undoneSame && redoneSame, firstDifferent);

        history.reset();
    }

    void routingAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("routing");
        folder.createDirectory();
        const auto editFile = folder.getChildFile ("routing.tracktionedit");
        auto edit = te::createEmptyEdit (engine, editFile);
        edit->editFileRetriever = [editFile] { return editFile; };
        auto& e = *edit;

        for (auto t : te::getAudioTracks (e))
            e.deleteTrack (t);

        // A track, a submix folder in a plain folder (with a track sent elsewhere from inside
        // it), a folder with nothing of its own, a bus, tracks sent to it, and one sent through
        // another to it
        auto first = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
        auto outer = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, first.get()), nullptr, false);
        auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (outer.get(), nullptr), nullptr, true);
        auto a = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), nullptr), nullptr);
        auto b = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), a.get()), nullptr);
        auto d = e.insertNewAudioTrack (te::TrackInsertPoint (outer.get(), sub.get()), nullptr);
        auto empty = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, outer.get()), nullptr, false);
        auto inEmpty = e.insertNewAudioTrack (te::TrackInsertPoint (empty.get(), nullptr), nullptr);
        auto bus = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, empty.get()), nullptr);
        auto via = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, bus.get()), nullptr);
        auto viaVia = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, via.get()), nullptr);

        via->getOutput().setOutputToTrack (bus.get());
        d->getOutput().setOutputToTrack (bus.get());
        a->getOutput().setOutputToTrack (bus.get());
        viaVia->getOutput().setOutputToTrack (via.get());
        inEmpty->getOutput().setOutputToTrack (first.get());

        auto tracks = te::getAllTracks (e);
        juce::Random random (4242);
        int rounds = 0, sameRounds = 0;
        juce::String firstDifferent;

        auto describe = [] (te::Track* t) { return t != nullptr ? t->getName() : juce::String ("none"); };

        for (int round = 0; round < 400; ++round)
        {
            for (auto t : tracks)
            {
                if (dynamic_cast<te::AudioTrack*> (t) == nullptr && dynamic_cast<te::FolderTrack*> (t) == nullptr)
                    continue;

                // Mostly off, so a round has a few of each
                t->state.setProperty (te::IDs::mute, random.nextInt (7) == 0, nullptr);
                t->state.setProperty (te::IDs::solo, random.nextInt (9) == 0, nullptr);
                t->state.setProperty (te::IDs::soloIsolate, random.nextInt (12) == 0, nullptr);
                t->setProcessing (random.nextInt (14) != 0);
            }

            e.updateMuteSoloStatuses();

            engine::ValueTreeMirror mirror (e.state);
            const engine::song::Routing routing (mirror.tree().root());
            std::map<const engine::Node*, te::Track*> trackFor;

            for (auto t : tracks)
                if (auto* n = mirror.nodeFor (t->state))
                    trackFor[n] = t;

            juce::StringArray differ;

            for (auto t : tracks)
            {
                auto* n = mirror.nodeFor (t->state);

                if (n == nullptr)
                {
                    differ.add (t->getName() + " isn't in the tree");
                    continue;
                }

                auto* at = dynamic_cast<te::AudioTrack*> (t);
                auto* ft = dynamic_cast<te::FolderTrack*> (t);

                te::Track* theirDest = at != nullptr ? at->getOutput().getDestinationTrack()
                                     : ft != nullptr && ft->getOutput() != nullptr ? ft->getOutput()->getDestinationTrack() : nullptr;
                auto* ourDestNode = routing.destination (*n);
                auto* ourDest = ourDestNode != nullptr ? trackFor[ourDestNode] : nullptr;

                auto compare = [&] (const char* what, bool mine, bool theirs)
                {
                    if (mine != theirs)
                        differ.add (t->getName() + " " + what + (mine ? " (ours)" : " (Tracktion's)"));
                };

                compare ("heard", routing.isHeard (*n), t->shouldBePlayed());
                compare ("processing", routing.isProcessing (*n), t->isProcessing (true));
                compare ("muted", routing.isMuted (*n, true), t->isMuted (true));
                compare ("soloed", routing.isSoloed (*n, true), t->isSolo (true));
                compare ("isolated", routing.isSoloIsolated (*n, true), t->isSoloIsolate (true));
                compare ("part of a submix", routing.isPartOfSubmix (*n), t->isPartOfSubmix());

                if (ft != nullptr)
                    compare ("a submix", routing.isSubmix (*n), ft->isSubmixFolder());

                if (at != nullptr && routing.audioTrackNumber (*n) != at->getAudioTrackNumber())
                    differ.add (t->getName() + " numbered " + juce::String (routing.audioTrackNumber (*n)));

                if (ourDest != theirDest)
                    differ.add (t->getName() + " goes to " + describe (ourDest) + ", Tracktion's to " + describe (theirDest));
            }

            ++rounds;

            if (differ.isEmpty())
                ++sameRounds;
            else if (firstDifferent.isEmpty())
                firstDifferent = "round " + juce::String (round) + ": " + differ.joinIntoString ("; ");
        }

        c.check ("routing: which tracks are heard and where each goes, worked out from the engine's tree the same as Tracktion "
                   "works it out, " + juce::String (rounds) + " rounds of muting, soloing, isolating and switching off, in and out "
                   "of folders and submixes",
                 sameRounds == rounds, firstDifferent);
    }

    void collaborationAgainstBefore (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        namespace Ids = engine::Collaboration::ItemIds;

        // Ranges placed by the same hash of the user's id as before
        bool sameHash = true, sameRange = true;
        juce::String firstDifferent;

        for (const char* utf8 : { "aaaaaaaaaaaaaaaa", "bbbbbbbbbbbbbbbb", "0f3a9c2e71d4b856", "Zo\xc3\xab", "", "\xe5\x90\x8d\xe5\x89\x8d" })
        {
            const auto user = juce::String::fromUTF8 (utf8);
            const auto text = user.toStdString();
            sameHash = sameHash && Ids::hash (text) == (uint64_t) user.hashCode64();

            const juce::uint64 slot = 1 + ((juce::uint64) (user.hashCode64() & 0x7fffffff) % 4000);
            sameRange = sameRange && Ids::rangeFor (text).first == (slot << 40);

            if (! sameHash && firstDifferent.isEmpty())
                firstDifferent = user;
        }

        c.check ("collaboration: a user's id hashed as it always has been", sameHash, firstDifferent);
        c.check ("collaboration: each collaborator's range of ids where it always was", sameRange);

        // Every part of an edit named the same as before, and found again by either
        auto folder = outDir.getChildFile ("collaboration");
        folder.createDirectory();
        const auto tone = writeTone (folder.getChildFile ("tone.wav"), 44100.0, 2, 24, 2.0, 61);
        const auto editFile = folder.getChildFile ("names.tracktionedit");
        auto edit = te::createEmptyEdit (engine, editFile);
        edit->editFileRetriever = [editFile] { return editFile; };
        edit->filePathResolver = [editFile] (const juce::String& path) { return editFile.getChildFile (path); };
        edit->ensureNumberOfAudioTracks (3);
        auto tracks = te::getAudioTracks (*edit);

        if (auto clip = tracks[0]->insertMIDIClip ("notes", { 0_tp, te::TimePosition::fromSeconds (2.0) }, nullptr))
            for (int n = 0; n < 3; ++n)
                clip->getSequence().addNote (60 + n, te::BeatPosition::fromBeats (n), te::BeatDuration::fromBeats (0.5), 100, 0, nullptr);

        tracks[1]->insertWaveClip ("tone", tone, { { te::TimePosition::fromSeconds (0.5), te::TimePosition::fromSeconds (1.5) }, {} }, false);
        tracks[1]->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);
        tracks[2]->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 0, nullptr);

        juce::ValueTree comment ("COMMENT");
        comment.setProperty ("cid", "c-41", nullptr);
        edit->state.getOrCreateChildWithName ("ELSEWHERE_COMMENTS", nullptr).appendChild (comment, nullptr);

        engine::ValueTreeMirror mirror (edit->state);
        int nodes = 0, keysDiffer = 0, notFound = 0;
        juce::String firstKeyDifferent;

        std::function<void (const juce::ValueTree&)> visit = [&] (const juce::ValueTree& v)
        {
            ++nodes;
            const auto before = NamesBefore::pathTo (v, edit->state);
            auto* n = mirror.nodeFor (v);
            std::optional<engine::Collaboration::Path> now;

            if (n != nullptr)
                now = engine::Collaboration::pathTo (*n, mirror.tree().root());

            if (! now)
            {
                ++notFound;
            }
            else
            {
                const auto keyNow = juce::String (engine::Collaboration::keyFor (*now, "x"));
                const auto keyBefore = NamesBefore::keyFor (before, "x");

                if (keyNow != keyBefore)
                {
                    if (firstKeyDifferent.isEmpty())
                        firstKeyDifferent = keyBefore + " / " + keyNow;

                    ++keysDiffer;
                }

                // Found again: the engine's way from the old path, and the old way from the engine's
                auto* again = engine::Collaboration::resolve (mirror.tree().root(), *now);
                juce::Array<juce::var> nowAsVar;

                for (auto& step : *now)
                {
                    juce::DynamicObject::Ptr o = new juce::DynamicObject();
                    o->setProperty ("t", juce::String (step.type));

                    if (step.by == engine::Collaboration::Step::By::id)          o->setProperty ("id", juce::String (step.key));
                    else if (step.by == engine::Collaboration::Step::By::cid)    o->setProperty ("cid", juce::String (step.key));
                    else                                                         o->setProperty ("n", (int) step.place);

                    nowAsVar.add (juce::var (o.get()));
                }

                if (again != n || NamesBefore::resolve (edit->state, nowAsVar) != v)
                    ++notFound;
            }

            for (const auto& child : v)
                visit (child);
        };

        visit (edit->state);
        c.check ("collaboration: every part of an edit named as it was before (" + juce::String (nodes) + " nodes)", keysDiffer == 0, firstKeyDifferent);
        c.check ("collaboration: and found again from the engine's name, by the engine and as before", notFound == 0, juce::String (notFound));

        // New items' ids: the engine hands out what the edit would have, and from a
        // collaborator's range once they've claimed it
        const bool wasOwn = engine::isOwn();
        uint64_t ids[2][3] {};

        for (int own = 0; own < 2; ++own)
        {
            engine::setOwn (own == 1);
            const auto file = folder.getChildFile (own ? "ids-engine.tracktionedit" : "ids-tracktion.tracktionedit");
            auto e = te::createEmptyEdit (engine, file);
            std::unique_ptr<engine::EditHistory> history;
            std::unique_ptr<engine::EditItemIds> itemIds;

            if (own == 1)
            {
                history = std::make_unique<engine::EditHistory> (*e);
                itemIds = std::make_unique<engine::EditItemIds> (*e, history->tree());
            }

            e->ensureNumberOfAudioTracks (2);
            ids[own][0] = te::getAudioTracks (*e)[1]->itemID.getRawID();

            const auto range = Ids::rangeFor ("aaaaaaaaaaaaaaaa");

            if (itemIds != nullptr)
                itemIds->claim ("aaaaaaaaaaaaaaaa");
            else
                e->setNextItemIDRaw (Ids::next (*engine::toNode (e->state), range));

            e->ensureNumberOfAudioTracks (4);
            ids[own][1] = te::getAudioTracks (*e)[2]->itemID.getRawID();
            ids[own][2] = te::getAudioTracks (*e)[3]->itemID.getRawID();

            if (own == 1)
            {
                c.check ("item ids: a collaborator's new items from their range", range.contains (ids[1][1]) && ids[1][2] > ids[1][1],
                         juce::String ((juce::int64) ids[1][1]) + ", " + juce::String ((juce::int64) ids[1][2]));
                c.check ("item ids: handed out by the engine when it's on", e->itemIDSource != nullptr);
            }

            itemIds.reset();
            history.reset();
        }

        engine::setOwn (wasOwn);
        c.check ("item ids: the same as the edit would have given, before and after a range is claimed",
                 std::equal (std::begin (ids[0]), std::end (ids[0]), std::begin (ids[1])),
                 juce::String ((juce::int64) ids[0][0]) + "/" + juce::String ((juce::int64) ids[1][0]) + ", "
                   + juce::String ((juce::int64) ids[0][1]) + "/" + juce::String ((juce::int64) ids[1][1]));
    }

    /** A stretched clip's file made again when what it's made from changes, however little,
        and not when it doesn't. */
    void stretchedFilesMadeAgain (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("stretched-again");
        folder.createDirectory();
        const auto tone = writeTone (folder.getChildFile ("tone.wav"), 44100.0, 2, 24, 6.0, 41);
        const bool wasOwn = engine::isOwn();

        for (int own = 0; own < 2; ++own)
        {
            engine::setOwn (own == 1);
            const juce::String who (own ? "engine" : "Tracktion");
            const auto editFile = folder.getChildFile (who + ".tracktionedit");
            auto edit = te::createEmptyEdit (engine, editFile);
            edit->editFileRetriever = [editFile] { return editFile; };
            edit->filePathResolver = [editFile] (const juce::String& path) { return editFile.getChildFile (path); };
            edit->tempoSequence.getTempo (0)->setBpm (120.0);
            edit->ensureNumberOfAudioTracks (1);
            auto clip = te::getAudioTracks (*edit).getFirst()->insertWaveClip ("clip", tone, { { te::TimePosition::fromSeconds (0.5), te::TimeDuration::fromSeconds (4.0) } }, false);

            if (! c.check ("stretched file (" + who + "): a clip made", clip != nullptr))
                continue;

            clip->getLoopInfo().setBpm (100.0, te::AudioFile (engine, tone).getInfo());
            clip->setAutoTempo (true);

            auto made = [&]
            {
                for (int i = 0; i < 300 && ! clip->getPlaybackFile().isValid(); ++i)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

                return clip->getPlaybackFile().isValid();
            };

            const auto writtenBefore = engine::StretchedClips::getNumFilesWritten();
            const auto first = clip->getPlaybackFile().getFile();
            const bool firstMade = made();

            // The tempo nudged: the clip stretches a fraction differently
            edit->tempoSequence.getTempo (0)->setBpm (120.05);
            const auto nudged = clip->getPlaybackFile().getFile();
            const bool nudgedMade = made();

            // Moved along, at the same tempo: the same sound
            clip->setStart (te::TimePosition::fromSeconds (1.5), false, true);
            const auto moved = clip->getPlaybackFile().getFile();

            // And back: the file it had
            edit->tempoSequence.getTempo (0)->setBpm (120.0);
            const auto back = clip->getPlaybackFile().getFile();

            juce::Logger::writeToLog ("Stretched file (" + who + "): " + first.getFileName() + ", nudged " + nudged.getFileName()
                                        + ", moved " + moved.getFileName() + ", back " + back.getFileName());

            if (own == 1)
            {
                c.check ("stretched file: made by the engine, and written by it", firstMade && nudgedMade
                           && engine::StretchedClips::getNumFilesWritten() >= writtenBefore + 2,
                         juce::String (engine::StretchedClips::getNumFilesWritten() - writtenBefore));
                c.check ("stretched file: made again when the tempo moves by a twentieth of a beat a minute", nudged != first,
                         first.getFileName() + " then " + nudged.getFileName());
                c.check ("stretched file: not made again when the clip only moves", moved == nudged);
                c.check ("stretched file: the first one again when the tempo goes back", back == first);
            }
        }

        engine::setOwn (wasOwn);
    }

    /** What to stretch, worked out by the engine, against Tracktion's segment list, for every
        kind of stretched clip. */
    void stretchPlansAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("stretch plans");
        folder.createDirectory();
        const auto stereo48 = writeTone (folder.getChildFile ("stereo48.wav"), 48000.0, 2, 24, 6.0, 51);
        const auto mono44 = writeTone (folder.getChildFile ("mono44.wav"), 44100.0, 1, 16, 7.3, 52);
        const bool wasOwn = engine::isOwn();
        engine::setOwn (true);

        struct Case { juce::String name; juce::File file; std::function<void (te::Edit&, te::WaveAudioClip&)> make; };
        std::vector<Case> cases;

        auto follow = [] (te::WaveAudioClip& clip, double fileBpm)
        {
            clip.getLoopInfo().setBpm (fileBpm, te::AudioFile (clip.edit.engine, clip.getOriginalFile()).getInfo());
            clip.setAutoTempo (true);
        };

        auto beats = [] (double b) { return te::BeatPosition::fromBeats (b); };

        cases.push_back ({ "following a faster tempo", stereo48, [&] (te::Edit&, te::WaveAudioClip& k) { follow (k, 100.0); } });
        cases.push_back ({ "following a slower tempo, offset", stereo48, [&] (te::Edit& e, te::WaveAudioClip& k)
        {
            e.tempoSequence.getTempo (0)->setBpm (87.0);
            follow (k, 100.0);
            k.setOffset (te::TimeDuration::fromSeconds (0.37));
        } });
        cases.push_back ({ "following the tempo round a loop", mono44, [&] (te::Edit& e, te::WaveAudioClip& k)
        {
            e.tempoSequence.getTempo (0)->setBpm (80.0);
            follow (k, 104.0);
            k.setLoopRangeBeats ({ beats (1.0), beats (3.5) });
        } });
        cases.push_back ({ "following the tempo round a loop, offset into it", stereo48, [&] (te::Edit& e, te::WaveAudioClip& k)
        {
            e.tempoSequence.getTempo (0)->setBpm (133.0);
            follow (k, 96.0);
            k.setLoopRangeBeats ({ beats (0.0), beats (2.0) });
            k.setOffset (te::TimeDuration::fromSeconds (0.61));
        } });
        cases.push_back ({ "following tempo changes, stepped and curved", mono44, [&] (te::Edit& e, te::WaveAudioClip& k)
        {
            e.tempoSequence.insertTempo (beats (2.5), 140.0, 0.0f);
            e.tempoSequence.insertTempo (beats (5.0), 90.0, 0.6f);
            e.tempoSequence.insertTempo (beats (7.0), 110.0, 0.0f);
            follow (k, 110.0);
        } });
        cases.push_back ({ "following the tempo in 6/8", stereo48, [&] (te::Edit& e, te::WaveAudioClip& k)
        {
            e.tempoSequence.getTimeSig (0)->setStringTimeSig ("6/8");
            follow (k, 120.0);
            k.getLoopInfo().setNumerator (6);
            k.getLoopInfo().setDenominator (8);
        } });
        cases.push_back ({ "following the tempo, its beats where it says", mono44, [&] (te::Edit&, te::WaveAudioClip& k)
        {
            follow (k, 100.0);
            for (auto at : { 0, 20000, 47000, 61000, 99000, 150000 })
                k.getLoopInfo().addLoopPoint (at, te::LoopInfo::LoopPointType::manual);
        } });
        cases.push_back ({ "following the tempo and the key, the key changing", stereo48, [&] (te::Edit& e, te::WaveAudioClip& k)
        {
            follow (k, 100.0);
            k.getLoopInfo().setRootNote (57);
            k.setAutoPitch (true);
            k.setTranspose (2);
            e.pitchSequence.insertPitch (te::BeatPosition::fromBeats (4.0), 62);
        } });
        cases.push_back ({ "at its own speed, the key changing", stereo48, [&] (te::Edit& e, te::WaveAudioClip& k)
        {
            k.setAutoTempo (false);
            k.getLoopInfo().setRootNote (50);
            k.setAutoPitch (true);
            k.setTimeStretchMode (te::TimeStretcher::signalsmithDefault);
            e.pitchSequence.insertPitch (te::BeatPosition::fromBeats (3.4), 65);
            e.pitchSequence.insertPitch (te::BeatPosition::fromBeats (6.2), 59);
        } });
        cases.push_back ({ "transposed with its timing kept", mono44, [&] (te::Edit&, te::WaveAudioClip& k)
        {
            k.setAutoTempo (false);
            k.setPitchChange (-4.0f);
        } });
        cases.push_back ({ "slower with its pitch kept, offset", stereo48, [&] (te::Edit&, te::WaveAudioClip& k)
        {
            k.setAutoTempo (false);
            k.setTimeStretchMode (te::TimeStretcher::signalsmithCheaper);
            k.setSpeedRatio (0.7);
            k.setOffset (te::TimeDuration::fromSeconds (0.4));
        } });
        cases.push_back ({ "faster with its pitch kept, looped", mono44, [&] (te::Edit&, te::WaveAudioClip& k)
        {
            k.setAutoTempo (false);
            k.setTimeStretchMode (te::TimeStretcher::signalsmithDefault);
            k.setSpeedRatio (1.3);
            k.setLoopRange ({ te::TimePosition::fromSeconds (0.25), te::TimePosition::fromSeconds (1.4) });
            k.setOffset (te::TimeDuration::fromSeconds (0.3));
        } });

        juce::String apart;
        int compared = 0;

        for (size_t i = 0; i < cases.size(); ++i)
        {
            auto& k = cases[i];
            const auto editFile = folder.getChildFile ("plan-" + juce::String ((int) i + 1) + ".tracktionedit");
            auto edit = te::createEmptyEdit (engine, editFile);
            edit->filePathResolver = [folder] (const juce::String& path) { return folder.getChildFile (juce::File::createFileWithoutCheckingPath (path).getFileName()); };
            edit->tempoSequence.getTempo (0)->setBpm (120.0);
            edit->ensureNumberOfAudioTracks (1);
            auto clip = te::getAudioTracks (*edit).getFirst()->insertWaveClip ("clip", k.file, { { te::TimePosition::fromSeconds (0.5), te::TimeDuration::fromSeconds (4.5) } }, false);

            if (clip == nullptr)
            {
                apart << " " << k.name << ": no clip";
                continue;
            }

            k.make (*edit, *clip);
            const auto before = engine::StretchedClips::getNumPlannedDifferently();
            const auto plannedBefore = engine::StretchedClips::getNumPlanned();
            auto info = clip->createProxyRenderingInfo();
            const auto theirs = engine::StretchedClips::tracktionSegmentsOf (*info);
            engine::Stretch::Job ours;
            const bool planned = engine::StretchedClips::getNumPlanned() == plannedBefore + 1 && engine::StretchedClips::jobFor (*info, ours);

            if (! planned || theirs.empty())
                apart << " " << k.name << ": " << (planned ? "Tracktion planned nothing" : "the engine didn't plan it");
            else if (engine::StretchedClips::getNumPlannedDifferently() != before)
                apart << " " << k.name << ": " << engine::StretchedClips::getFirstDifference();
            else
                ++compared;
        }

        c.check ("stretch plans: what to stretch, worked out by the engine, the same as Tracktion's for " + juce::String ((int) cases.size())
                   + " kinds of clip", apart.isEmpty() && compared == (int) cases.size(), apart);
        engine::setOwn (wasOwn);
    }

    void stretchedClipsAgainstTracktion (Checks& c, te::Engine& engine, const juce::File& outDir)
    {
        auto folder = outDir.getChildFile ("stretched");
        folder.createDirectory();

        const auto stereo48 = writeTone (folder.getChildFile ("stereo48.wav"), 48000.0, 2, 24, 6.0, 31);
        const auto mono44 = writeTone (folder.getChildFile ("mono44.wav"), 44100.0, 1, 16, 6.0, 32);
        const auto float48 = writeTone (folder.getChildFile ("float48.wav"), 48000.0, 2, 32, 6.0, 33);

        struct Case
        {
            juce::String name;
            juce::File file;
            std::function<void (te::Edit&, te::WaveAudioClip&)> make;
        };

        auto follow = [] (te::WaveAudioClip& clip, double fileBpm)
        {
            clip.getLoopInfo().setBpm (fileBpm, te::AudioFile (clip.edit.engine, clip.getOriginalFile()).getInfo());
            clip.setAutoTempo (true);
        };

        std::vector<Case> cases;

        cases.push_back ({ "follows a faster tempo", stereo48, [&] (te::Edit&, te::WaveAudioClip& clip)
        {
            follow (clip, 100.0);
        } });

        cases.push_back ({ "follows a slower tempo, round a loop", stereo48, [&] (te::Edit& e, te::WaveAudioClip& clip)
        {
            e.tempoSequence.getTempo (0)->setBpm (80.0);
            follow (clip, 100.0);
            clip.setLoopRangeBeats ({ te::BeatPosition::fromBeats (1.0), te::BeatPosition::fromBeats (3.0) });
        } });

        cases.push_back ({ "follows a tempo that changes partway, transposed, with Signalsmith's lighter setting", mono44, [&] (te::Edit& e, te::WaveAudioClip& clip)
        {
            e.tempoSequence.insertTempo (te::BeatPosition::fromBeats (4.0), 140.0, 0.0f);
            follow (clip, 110.0);
            clip.setPitchChange (-3.0f);
            clip.setTimeStretchMode (te::TimeStretcher::signalsmithCheaper);
        } });

        cases.push_back ({ "transposed with its timing kept", float48, [&] (te::Edit&, te::WaveAudioClip& clip)
        {
            clip.setAutoTempo (false);
            clip.setPitchChange (5.0f);
        } });

        cases.push_back ({ "slower with its pitch kept", stereo48, [&] (te::Edit&, te::WaveAudioClip& clip)
        {
            clip.setAutoTempo (false);
            clip.setTimeStretchMode (te::TimeStretcher::signalsmithDefault);
            clip.setSpeedRatio (0.7);
        } });

        cases.push_back ({ "warped by markers", mono44, [&] (te::Edit&, te::WaveAudioClip& clip)
        {
            follow (clip, 120.0);
            clip.setWarpTime (true);
            auto& warp = clip.getWarpTimeManager();
            warp.insertMarker (te::WarpMarker (te::TimePosition::fromSeconds (1.0), te::TimePosition::fromSeconds (1.4)));
            warp.insertMarker (te::WarpMarker (te::TimePosition::fromSeconds (2.5), te::TimePosition::fromSeconds (2.6)));
        } });

        juce::WavAudioFormat wav;
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();

        auto read = [&] (const juce::File& f)
        {
            juce::AudioBuffer<float> b;

            if (std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f)); r != nullptr)
            {
                b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
                r->read (&b, 0, b.getNumSamples(), 0, true, true);
            }

            return b;
        };

        for (size_t index = 0; index < cases.size(); ++index)
        {
            auto& k = cases[index];
            const auto label = "stretched clip " + k.name;
            const auto stem = "stretch-" + juce::String ((int) index + 1);
            auto edit = te::createEmptyEdit (engine, folder.getChildFile (stem + ".tracktionedit"));
            edit->filePathResolver = [folder] (const juce::String& path)
            {
                return juce::File::isAbsolutePath (path) ? juce::File (path) : folder.getChildFile (juce::File::createFileWithoutCheckingPath (path).getFileName());
            };
            edit->tempoSequence.getTempo (0)->setBpm (120.0);
            edit->ensureNumberOfAudioTracks (1);
            auto track = te::getAudioTracks (*edit).getFirst();
            auto clip = track->insertWaveClip ("clip", k.file, { { te::TimePosition::fromSeconds (0.5), te::TimeDuration::fromSeconds (4.0) } }, false);

            if (clip == nullptr)
            {
                c.check (label + ": made", false);
                continue;
            }

            k.make (*edit, *clip);

            if (! c.check (label + ": is stretched", clip->usesTimeStretchedProxy()))
                continue;

            auto info = clip->createProxyRenderingInfo();

            // A warped clip's file is first made from its warp markers, as the warp render
            // makes it
            if (clip->getWarpTime())
            {
                const auto mode = clip->getTimeStretchMode();
                info = std::make_unique<te::AudioClipBase::ProxyRenderingInfo>();
                info->audioSegmentList = te::AudioSegmentList::create (*clip);
                info->clipTime = { {}, clip->getWarpTimeManager().getWarpEndMarkerTime() };
                info->speedRatio = 1.0;
                info->mode = mode != te::TimeStretcher::disabled && mode != te::TimeStretcher::ara ? mode : te::TimeStretcher::defaultMode;
            }

            const te::AudioFile source (engine, k.file);
            const auto fileInfo = source.getInfo();
            std::atomic<float> progress { 0.0f };
            juce::ThreadPoolJob* noJob = nullptr;
            bool ok[2] = {};

            for (int which = 0; which < 2; ++which)
            {
                auto out = folder.getChildFile (stem + (which == 0 ? "-tracktion.wav" : "-engine.wav"));
                out.deleteFile();
                te::AudioFileWriter writer (te::AudioFile (engine, out), &wav, fileInfo.numChannels, fileInfo.sampleRate, 32, {}, 0);

                ok[which] = writer.isOpen()
                              && (which == 0 ? info->renderWithTracktion (engine, source, writer, noJob, progress)
                                             : engine::StretchedClips::render (engine, *info, source, writer, noJob, progress));
            }

            const auto expected = read (folder.getChildFile (stem + "-tracktion.wav"));
            const auto got = read (folder.getChildFile (stem + "-engine.wav"));
            int firstDiffer = -1;
            float most = 0.0f, peak = 0.0f;

            if (expected.getNumChannels() == got.getNumChannels() && expected.getNumSamples() == got.getNumSamples())
            {
                for (int ch = 0; ch < got.getNumChannels(); ++ch)
                    for (int i = 0; i < got.getNumSamples(); ++i)
                    {
                        const auto a = expected.getSample (ch, i), b = got.getSample (ch, i);
                        peak = std::max (peak, std::abs (a));

                        if (! sameSample (a, b))
                        {
                            if (firstDiffer < 0 || i < firstDiffer)
                                firstDiffer = i;

                            most = std::max (most, std::abs (a - b));
                        }
                    }
            }
            else
            {
                firstDiffer = 0;
            }

            c.check (label + ": both make it (" + juce::String (info->audioSegmentList->getSegments().size()) + " segments)", ok[0] && ok[1]);
            c.check (label + ": the same to the bit as Tracktion's (peak " + juce::String (peak, 3) + ")",
                     ok[0] && ok[1] && firstDiffer < 0 && peak > 0.01f,
                     juce::String (got.getNumSamples()) + " vs " + juce::String (expected.getNumSamples()) + " samples"
                       + (firstDiffer >= 0 ? ", first differs at " + juce::String (firstDiffer) + ", by up to " + juce::String (most, 9) : juce::String()));
        }
    }
}

//==============================================================================
int run (te::Engine& engine, const juce::File& outDir, const juce::File& projectsDir, const juce::File& deviceBaseline)
{
    outDir.deleteRecursively();
    outDir.createDirectory();

    std::ostringstream log;
    const int coreFailures = engine::CoreTests::run (log);

    Checks c { log, outDir };

    // While working on one of them: only the songs whose names hold this
    if (auto* only = std::getenv ("ELSEWHERE_ENGINE_TEST_ONLY"))
    {
        if (juce::String ("hosted saved form").contains (only))
            hostedSavedFormAgainstTracktion (c, engine, outDir);

        if (juce::String ("own-type hosted saved").contains (only))
            hostedTypeAgainstTracktion (c, engine, outDir);

        if (juce::String ("plug-in list").contains (only))
            pluginListAgainstJuce (c);

        if (juce::String ("bounce and freeze").contains (only))
            bounceAndFreezeAgainstTracktion (c, engine, outDir);

        if (juce::String ("render plans").contains (only))
            renderPlansAgainstTracktion (c, engine, outDir);

        if (juce::String ("renders").contains (only))
            rendersAgainstTracktion (c, engine, outDir);

        if (juce::String ("audio files").contains (only))
            audioFilesAgainstTracktion (c, engine, outDir);

        if (juce::String ("stretch plans").contains (only))
            stretchPlansAgainstTracktion (c, engine, outDir);

        if (juce::String ("track states").contains (only))
            trackStatesAgainstTracktion (c, engine, outDir);

        if (juce::String ("arrangement clips").contains (only))
            arrangementClipsAgainstTracktion (c, engine, outDir);

        if (juce::String ("detail views").contains (only))
            detailViewsAgainstTracktion (c, engine, outDir);

        if (juce::String ("lanes").contains (only))
            lanesAgainstTracktion (c, engine, outDir);

        if (juce::String ("song files").contains (only))
            songFilesAgainstTracktion (c, engine, outDir);

        if (juce::String ("selection").contains (only))
            selectionAgainstTracktion (c, engine, outDir);

        if (juce::String ("track list").contains (only))
            trackListAgainstTracktion (c, engine, outDir);

        if (juce::String ("headers and mixer").contains (only))
            headersAndMixerAgainstTracktion (c, engine, outDir);

        if (juce::String ("arrangement").contains (only))
            arrangementAgainstTracktion (c, engine, outDir);

        if (juce::String ("piano roll").contains (only))
            pianoRollAgainstTracktion (c, engine, outDir);

        if (juce::String ("audio editors").contains (only))
            audioEditorsAgainstTracktion (c, engine, outDir);

        if (juce::String ("automation and take lanes").contains (only))
            automationAndTakeLanesAgainstTracktion (c, engine, outDir);

        if (juce::String ("comments").contains (only))
            commentsAgainstTracktion (c, engine, outDir);

        if (juce::String ("transport and markers").contains (only))
            transportAgainstTracktion (c, engine, outDir);

        if (juce::String ("song tempo").contains (only))
            songTempoAgainstTracktion (c, engine, outDir);

        if (juce::String ("markers").contains (only))
            markersAgainstTracktion (c, engine, outDir);

        if (juce::String ("clip edits").contains (only))
        {
            clipsMadeAgainstTracktion (c, engine, outDir);
            clipsSplitAgainstTracktion (c, engine, outDir);
            clipLevelsAgainstTracktion (c, engine, outDir);
        }

        if (juce::String ("device fingerprints").contains (only))
            deviceFingerprints (c, engine, outDir, deviceBaseline);

        if (juce::String ("pitch device").contains (only))
            pitchDeviceNotes (c, engine, outDir);

        if (juce::String ("device kinds").contains (only))
            deviceKinds (c, engine, outDir);

        if (juce::String ("live through the device layer").contains (only))
            liveThroughDeviceLayer (c, outDir);

        if (juce::String ("song transport").contains (only))
            transportThroughDeviceLayer (c, outDir);

        if (juce::String ("input through the device layer").contains (only))
            inputThroughDeviceLayer (c, outDir);

        if (juce::String ("recording stopped playing on").contains (only))
            recordingStoppedPlayingOn (c, outDir);

        if (juce::String ("recording into a slot").contains (only))
            recordingIntoSlot (c, outDir);

        if (juce::String ("MPE recorded").contains (only))
            mpeRecorded (c, outDir);

        if (juce::String ("live inputs and click").contains (only))
        {
            const auto made = engine::Recording::getNumTakePlansMade(), differing = engine::Recording::getNumTakePlansDiffering();
            const auto named = engine::Recording::getNumRecordingsNamed(), namesDiffering = engine::Recording::getNumRecordingNamesDiffering();
            liveInputsAndClick (c, outDir);
            takePlansAgainstTracktion (c, made, differing, named, namesDiffering);
            recordingNamesDoneBetter (c, engine, outDir);
            takeFilesAgainstTracktion (c, engine, outDir);
        }

        if (juce::String ("device lookup").contains (only))
            deviceLookup (c, engine, outDir);

        if (juce::String ("device controls").contains (only))
            deviceControls (c, engine, outDir);

        if (juce::String ("device host").contains (only))
            deviceHostChecks (c, engine, outDir);

        if (juce::String ("device settings").contains (only))
            deviceSettingsAgainstTheOldWay (c, engine, outDir);

        songsAgainstTracktion (c, engine, outDir);
        std::cout << log.str();
        return c.failures;
    }

    xmlAgainstJuce (c);
    pluginListAgainstJuce (c);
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
    tempoAgainstTracktion (c);
    launchAgainstTracktion (c);
    projectTempos (c, engine, files, outDir);
    midiSortAgainstTracktion (c);
    transportAgainstTracktion (c);
    deviceFingerprints (c, engine, outDir, deviceBaseline);
    pitchDeviceNotes (c, engine, outDir);
    deviceKinds (c, engine, outDir);
    deviceHostChecks (c, engine, outDir);
    deviceControls (c, engine, outDir);
    deviceLookup (c, engine, outDir);
    volumeAndPanAgainstTracktion (c, engine, outDir);
    oldEffectsOpenAsDevices (c, engine, outDir);
    importedFeaturesConvertOnOpen (c, engine, outDir);
    hostedSavedFormAgainstTracktion (c, engine, outDir);
    // Every block a hosted plug-in plays on the engine from here on, rendered or live, is told
    // where the song is by the engine, and checked against what Tracktion would have told it
    HostedTransport::setChecking (true);
    const bool haveHostedPlugins = ! findSurge (engine).empty();

    songsAgainstTracktion (c, engine, outDir);
    stretchedOnTheBeat (c, engine, outDir);
    liveChanges (c, outDir);
    liveThroughDeviceLayer (c, outDir);
    const auto plansMade = engine::Recording::getNumTakePlansMade(), plansDiffering = engine::Recording::getNumTakePlansDiffering();
    const auto named = engine::Recording::getNumRecordingsNamed(), namesDiffering = engine::Recording::getNumRecordingNamesDiffering();
    transportThroughDeviceLayer (c, outDir);
    inputThroughDeviceLayer (c, outDir);
    recordingStoppedPlayingOn (c, outDir);
    recordingIntoSlot (c, outDir);
    mpeRecorded (c, outDir);
    liveInputsAndClick (c, outDir);
    takePlansAgainstTracktion (c, plansMade, plansDiffering, named, namesDiffering);
    recordingNamesDoneBetter (c, engine, outDir);
    takeFilesAgainstTracktion (c, engine, outDir);
    audioFilesAgainstTracktion (c, engine, outDir);

    if (haveHostedPlugins)
        c.check ("hosted plug-ins: told where the song is by the engine, the same as Tracktion would have told them, "
                   + juce::String (HostedTransport::getNumChecked()) + " blocks",
                 HostedTransport::getNumChecked() > 1000 && HostedTransport::getNumDiffering() == 0,
                 juce::String (HostedTransport::getNumDiffering()) + " differ; " + HostedTransport::getFirstDifference());
    else
        log << "SKIP hosted plug-ins: Surge XT isn't installed" << std::endl;

    HostedTransport::setChecking (false);
    stretchPlansAgainstTracktion (c, engine, outDir);
    stretchedClipsAgainstTracktion (c, engine, outDir);
    stretchedFilesMadeAgain (c, engine, outDir);
    undoAgainstTracktion (c, engine, outDir);
    collaborationAgainstBefore (c, engine, outDir);
    midiClipsAgainstTracktion (c, engine, outDir);
    audioClipsAgainstTracktion (c, engine, outDir);
    routingAgainstTracktion (c, engine, outDir);
    songEditsAgainstTracktion (c, engine, outDir);
    trackMovesAgainstTracktion (c, engine, outDir);
    sendsAgainstTracktion (c, engine, outDir);
    newTracksAgainstTracktion (c, engine, outDir);
    duplicateAndDeleteAgainstTracktion (c, engine, outDir);
    namesAndColoursAgainstTracktion (c, engine, outDir);
    numbersWrittenAsJuceDoes (c);
    clipPlacesAgainstTracktion (c, engine, outDir);
    clipsMadeAgainstTracktion (c, engine, outDir);
    clipsSplitAgainstTracktion (c, engine, outDir);
    clipLevelsAgainstTracktion (c, engine, outDir);
    takesAgainstTheOldWay (c, engine, outDir);
    drumsAgainstTheOldWay (c, engine, outDir);
    devicesAgainstTracktion (c, engine, outDir);
    songSettingsAgainstTheOldWay (c, engine, outDir);
    deviceSettingsAgainstTheOldWay (c, engine, outDir);
    clipPropertiesAgainstTracktion (c, engine, outDir);
    tempoAgainstTracktion (c, engine, outDir);
    parametersAgainstTracktion (c, engine, outDir);
    outputsAgainstTracktion (c, engine, outDir);
    midiLearnAgainstTracktion (c, engine, outDir);
    mackieAgainstTracktion (c, engine, outDir);
    deskAgainstTracktion (c, engine, outDir);
    liveMidiInputAgainstTracktion (c, engine, outDir);
    midiIntakeAgainstTracktion (c, engine, outDir);
    recordedMidiAgainstTracktion (c, engine, outDir);
    midiSendingAgainstTracktion (c, engine, outDir);
    transientsAgainstTracktion (c, engine, outDir);
    waveformsAgainstTracktion (c, engine, outDir);
    bounceAndFreezeAgainstTracktion (c, engine, outDir);
    renderPlansAgainstTracktion (c, engine, outDir);
    rendersAgainstTracktion (c, engine, outDir);
    hostedTypeAgainstTracktion (c, engine, outDir);
    markersAgainstTracktion (c, engine, outDir);
    songTempoAgainstTracktion (c, engine, outDir);
    trackStatesAgainstTracktion (c, engine, outDir);
    arrangementClipsAgainstTracktion (c, engine, outDir);
    detailViewsAgainstTracktion (c, engine, outDir);
    lanesAgainstTracktion (c, engine, outDir);
    songFilesAgainstTracktion (c, engine, outDir);
    selectionAgainstTracktion (c, engine, outDir);
    trackListAgainstTracktion (c, engine, outDir);
    headersAndMixerAgainstTracktion (c, engine, outDir);
    arrangementAgainstTracktion (c, engine, outDir);
    pianoRollAgainstTracktion (c, engine, outDir);
    audioEditorsAgainstTracktion (c, engine, outDir);
    automationAndTakeLanesAgainstTracktion (c, engine, outDir);
    commentsAgainstTracktion (c, engine, outDir);
    transportAgainstTracktion (c, engine, outDir);

    const int total = coreFailures + c.failures;
    log << "ENGINE TESTS: " << total << " failures" << std::endl;

    std::cout << log.str();
    outDir.getChildFile ("engine-test.txt").replaceWithText (log.str());
    return total;
}

} // namespace elsewhere::EngineTests
