// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "CoreTests.h"
#include "Graph.h"
#include "VolumeAndPan.h"

#include <chrono>
#include <cmath>
#include <map>
#include <random>
#include <thread>

namespace elsewhere::engine::GraphTests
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

    constexpr double rate = 48000.0;

    //==============================================================================
    /** Makes a different, repeatable sound on each channel, and optionally a note at a set sample. */
    struct Source : Processor
    {
        int seed = 0;
        int64_t position = 0;
        int64_t impulseAt = -1;     ///< with this set, silence but for one sample (and a note there)

        explicit Source (int s, int64_t impulse = -1) : seed (s), impulseAt (impulse) {}

        void prepare (const ProcessSpec&) override      { ++prepares; }

        void process (ProcessContext& ctx) override
        {
            for (int c = 0; c < ctx.audio.numChannels; ++c)
                for (int i = 0; i < ctx.numSamples; ++i)
                {
                    const auto n = position + i;

                    if (impulseAt >= 0)
                        ctx.audio.channel (c)[i] = n == impulseAt ? 1.0f : 0.0f;
                    else
                    {
                        auto x = (uint32_t) (n * 2654435761u) ^ (uint32_t) (seed * 40503 + c * 9973);
                        x ^= x >> 13; x *= 0x5bd1e995u; x ^= x >> 15;
                        ctx.audio.channel (c)[i] = (float) (x & 0xffff) / 32768.0f - 1.0f;
                    }
                }

            if (ctx.midi != nullptr)
            {
                const int64_t noteAt = impulseAt >= 0 ? impulseAt : (int64_t) (seed * 997 % 4000);

                if (noteAt >= position && noteAt < position + ctx.numSamples)
                {
                    const uint8_t on[] = { 0x90, (uint8_t) (seed & 0x7f), 100 };
                    ctx.midi->add (on, 3, (double) (noteAt - position) / rate);
                }
            }

            position += ctx.numSamples;
        }

        int prepares = 0;
    };

    /** Multiplies by a set gain. */
    struct Gain : Processor
    {
        float gain;
        explicit Gain (float g) : gain (g) {}

        void process (ProcessContext& ctx) override
        {
            for (int c = 0; c < ctx.audio.numChannels; ++c)
                for (int i = 0; i < ctx.numSamples; ++i)
                    ctx.audio.channel (c)[i] *= gain;
        }
    };

    /** Delays audio and MIDI by its latency, as something that looks ahead would. */
    struct Lookahead : Processor
    {
        int latency;
        std::vector<std::vector<float>> rings;
        int64_t position = 0;
        MidiBuffer pending, spare;

        explicit Lookahead (int l) : latency (l) {}

        int getLatencySamples() const override         { return latency; }

        void prepare (const ProcessSpec&) override
        {
            rings.assign (8, std::vector<float> ((size_t) latency + 1, 0.0f));
            position = 0;
        }

        void process (ProcessContext& ctx) override
        {
            const auto size = (int64_t) latency + 1;

            for (int c = 0; c < ctx.audio.numChannels; ++c)
                for (int i = 0; i < ctx.numSamples; ++i)
                {
                    auto& ring = rings[(size_t) c];
                    const auto n = position + i;
                    ring[(size_t) (n % size)] = ctx.audio.channel (c)[i];
                    ctx.audio.channel (c)[i] = n >= latency ? ring[(size_t) ((n - latency) % size)] : 0.0f;
                }

            if (ctx.midi != nullptr)
            {
                const auto blockSeconds = ctx.numSamples / rate;
                pending.mergeFrom (*ctx.midi, latency / rate);
                ctx.midi->clear();
                spare.clear();

                for (auto m : pending)
                {
                    if (m.time < blockSeconds) ctx.midi->add (m);
                    else                       spare.add (m.data, m.size, m.time - blockSeconds, m.source);
                }

                pending.swapWith (spare);
            }

            position += ctx.numSamples;
        }
    };

    /** Puts its sidechain's first channel on its second channel. */
    struct SidechainToRight : Processor
    {
        void process (ProcessContext& ctx) override
        {
            if (ctx.audio.numChannels >= 3)
                std::copy (ctx.audio.channel (2), ctx.audio.channel (2) + ctx.numSamples, ctx.audio.channel (1));
        }
    };

    //==============================================================================
    struct Render
    {
        std::vector<std::vector<float>> audio;
        std::vector<std::pair<int64_t, int>> notes;     // sample, note

        bool operator== (const Render& o) const         { return audio == o.audio && notes == o.notes; }
    };

    Render render (Player& player, int numBlocks, int blockSize, int numChannels = 2, std::function<void (int)> beforeBlock = {})
    {
        Render r;
        r.audio.assign ((size_t) numChannels, {});
        std::vector<std::vector<float>> buffer ((size_t) numChannels, std::vector<float> ((size_t) blockSize));
        std::vector<float*> pointers;

        for (auto& b : buffer)
            pointers.push_back (b.data());

        MidiBuffer midi;
        midi.reserve (1024, 8192);

        for (int b = 0; b < numBlocks; ++b)
        {
            if (beforeBlock)
                beforeBlock (b);

            ProcessContext ctx;
            ctx.audio = { pointers.data(), numChannels, blockSize };
            ctx.midi = &midi;
            ctx.numSamples = blockSize;
            ctx.startSeconds = (double) b * blockSize / rate;
            ctx.endSeconds = (double) (b + 1) * blockSize / rate;
            ctx.playing = true;
            player.process (ctx);

            for (int c = 0; c < numChannels; ++c)
                r.audio[(size_t) c].insert (r.audio[(size_t) c].end(), buffer[(size_t) c].begin(), buffer[(size_t) c].end());

            for (auto m : midi)
                r.notes.push_back ({ (int64_t) b * blockSize + (int64_t) std::llround (m.time * rate), m.byte (1) });
        }

        return r;
    }

    ProcessSpec spec (int maxBlock = 256)       { return { rate, maxBlock, 0.0 }; }

    //==============================================================================
    void basicChecks (Checks& c)
    {
        // Two sources (one mono) into a bus, through a gain, to the output
        auto s1 = std::make_shared<Source> (1), s2 = std::make_shared<Source> (2);
        Graph g;
        g.add ({ 1, s1, 2 });
        g.add ({ 2, s2, 1 });
        g.add ({ 3, nullptr, 2 });
        g.add ({ 4, std::make_shared<Gain> (0.5f), 2 });
        g.connect (1, 3);
        g.connect (2, 3);
        g.connect (3, 4);
        g.setOutput (4);

        Player p;
        std::string error;
        const bool ok = p.setGraph (g, spec(), error);
        const auto r = render (p, 4, 256);

        Source a (1), b (2);
        std::vector<float> l (1024), rr (1024), m (1024);
        float* ab[] = { l.data(), rr.data() };
        float* bb[] = { m.data() };
        ProcessContext ca; ca.audio = { ab, 2, 1024 }; ca.numSamples = 1024; a.process (ca);
        ProcessContext cb; cb.audio = { bb, 1, 1024 }; cb.numSamples = 1024; b.process (cb);
        bool exact = true;

        for (int i = 0; i < 1024; ++i)
        {
            exact = exact && r.audio[0][(size_t) i] == ((0.0f + l[(size_t) i]) + m[(size_t) i]) * 0.5f;
            exact = exact && r.audio[1][(size_t) i] == (0.0f + rr[(size_t) i]) * 0.5f;
        }

        c.check ("graph: sources sum into a bus in order, a mono one into its first channel only, then through a processor",
                 ok && exact && p.getLatestPlan()->getLatencySamples() == 0, error);
        c.check ("graph: MIDI travels with the sound", r.notes.size() == 1 && r.notes[0] == std::pair<int64_t, int> (997, 1));   // (the second source's is at 1994, past the end)
        for (int i = 0; i < 5; ++i)
            p.setGraph (g, spec(), error);

        c.check ("graph: a processor is prepared once, however many plans use it", s1->prepares == 1, std::to_string (s1->prepares));

        auto g2 = [] { Graph x; x.add ({ 1, std::make_shared<Source> (3), 2 }); x.add ({ 2, std::make_shared<Lookahead> (37), 2 }); x.connect (1, 2); x.setOutput (2); return x; };

        {
            Player w, s;
            w.setGraph (g2(), spec (64), error);
            s.setGraph (g2(), spec (64), error);
            const auto big = render (w, 4, 300);        // 300 = 4 pieces of 64 and 44
            const auto small = render (s, 4 * 300 / 60, 60);
            c.check ("graph: blocks of any length line up the same", big.audio == small.audio && big.notes == small.notes);
        }
    }

    void errorChecks (Checks& c)
    {
        auto refuses = [] (std::function<void (Graph&)> build, const std::string& expect)
        {
            Graph g;
            build (g);
            Plan::Prepared prepared;
            std::string error;
            auto plan = Plan::compile (g, spec(), nullptr, prepared, error);
            return plan == nullptr && error.find (expect) != std::string::npos;
        };

        c.check ("graph: feedback is refused", refuses ([] (Graph& g) {
            for (int i = 1; i <= 4; ++i) g.add ({ i, nullptr, 2 });
            g.connect (1, 2); g.connect (2, 3); g.connect (3, 4); g.connect (4, 2); g.setOutput (4); }, "feeds back"));
        c.check ("graph: so is a node feeding itself", refuses ([] (Graph& g) { g.add ({ 1, nullptr, 2 }); g.connect (1, 1); g.setOutput (1); }, "feeds back"));
        c.check ("graph: and a send that comes back round through its return", refuses ([] (Graph& g) {
            for (int i = 1; i <= 3; ++i) g.add ({ i, nullptr, 2 });
            g.connect (1, 2); g.connect ({ 2, 3, false, [] { return 0.5f; } }); g.connect (3, 1); g.setOutput (2); }, "feeds back"));
        c.check ("graph: a connection to a node that isn't there", refuses ([] (Graph& g) { g.add ({ 1, nullptr, 2 }); g.connect (1, 9); g.setOutput (1); }, "nowhere"));
        c.check ("graph: no output", refuses ([] (Graph& g) { g.add ({ 1, nullptr, 2 }); }, "no output"));
        c.check ("graph: two nodes with one id", refuses ([] (Graph& g) { g.add ({ 1, nullptr, 2 }); g.add ({ 1, nullptr, 2 }); g.setOutput (1); }, "two nodes"));
        c.check ("graph: a sidechain into a node without one", refuses ([] (Graph& g) {
            g.add ({ 1, nullptr, 2 }); g.add ({ 2, nullptr, 2 }); g.connect ({ 1, 2, true, {} }); g.setOutput (2); }, "no sidechain"));
    }

    //==============================================================================
    /** A random graph with no feedback: sources, lookaheads, summing nodes, gains and sends. */
    struct RandomGraph
    {
        Graph graph;
        std::vector<std::shared_ptr<Processor>> processors;
        int pathLatency = 0;    // the most latency from any source to the output, worked out on its own

        RandomGraph (uint32_t seed, int numNodes, bool impulses, bool withSends, std::atomic<float>* sendGain = nullptr)
        {
            std::mt19937 rng (seed);
            auto below = [&] (int n) { return std::uniform_int_distribution<int> (0, n - 1) (rng); };
            std::vector<int> latencyTo ((size_t) numNodes + 1, -1);
            std::vector<int> channels ((size_t) numNodes + 1, 2);

            for (int id = 1; id <= numNodes; ++id)
            {
                std::shared_ptr<Processor> p;
                int ownLatency = 0;
                const bool isSource = id <= 3 || below (6) == 0;

                if (isSource)
                    p = std::make_shared<Source> (id, impulses ? 1000 : -1);
                else
                    switch (below (4))
                    {
                        case 0:  ownLatency = 1 + below (300); p = std::make_shared<Lookahead> (ownLatency); break;
                        case 1:  p = std::make_shared<Gain> (impulses ? 1.0f : 0.25f + 0.5f * (float) below (4)); break;
                        default: break;     // just sums
                    }

                channels[(size_t) id] = below (5) == 0 ? 1 : 2;
                graph.add ({ id, p, channels[(size_t) id] });
                processors.push_back (p);

                int in = 0;
                bool any = false;

                if (! isSource)
                    for (int k = 0, numInputs = 1 + below (3); k < numInputs; ++k)
                    {
                        const int from = 1 + below (id - 1);
                        Graph::Connection con { from, id, false, {} };

                        if (withSends && below (3) == 0)
                            con.level = [sendGain] { return sendGain != nullptr ? sendGain->load() : 0.5f; };

                        graph.connect (con);
                        in = std::max (in, latencyTo[(size_t) from]);
                        any = true;
                    }

                latencyTo[(size_t) id] = (any ? in : 0) + ownLatency;
            }

            // The output takes in every node nothing else does
            const int out = numNodes + 1;
            graph.add ({ out, nullptr, 2 });
            std::vector<bool> used ((size_t) numNodes + 1, false);

            for (auto& con : graph.getConnections())
                used[(size_t) con.from] = true;

            for (int id = 1; id <= numNodes; ++id)
                if (! used[(size_t) id])
                {
                    graph.connect (id, out);
                    pathLatency = std::max (pathLatency, latencyTo[(size_t) id]);
                }

            graph.setOutput (out);
        }
    };

    void latencyChecks (Checks& c)
    {
        bool allLinedUp = true, latencyRight = true, notesLinedUp = true;
        std::string detail;

        for (uint32_t seed = 1; seed <= 40; ++seed)
        {
            RandomGraph rg (seed, 25, true, false);
            Player p;
            std::string error;

            if (! p.setGraph (rg.graph, spec (128), error))
            {
                allLinedUp = false;
                detail = error;
                continue;
            }

            const auto latency = p.getLatestPlan()->getLatencySamples();
            latencyRight = latencyRight && latency == rg.pathLatency;

            // Every source's impulse and note, at sample 1000, must come out together
            const auto r = render (p, 3000 / 128 + 4, 128);
            const auto at = (size_t) (1000 + latency);

            for (size_t ch = 0; ch < r.audio.size(); ++ch)
                for (size_t i = 0; i < r.audio[ch].size(); ++i)
                {
                    const auto v = r.audio[ch][i];
                    const bool right = i == at ? (ch == 1 || v >= 1.0f) : v == 0.0f;

                    if (! right && allLinedUp)
                    {
                        allLinedUp = false;
                        detail = "seed " + std::to_string (seed) + ": " + std::to_string (v) + " at " + std::to_string (i) + ", expected sound only at " + std::to_string (at);
                    }
                }

            for (auto& n : r.notes)
                notesLinedUp = notesLinedUp && n.first == (int64_t) at;

            notesLinedUp = notesLinedUp && ! r.notes.empty();
        }

        c.check ("graph: in 40 random graphs with latencies, the output is as late as the slowest path", latencyRight);
        c.check ("graph: and every path's sound lines up to the sample", allLinedUp, detail);
        c.check ("graph: and so does every path's MIDI", notesLinedUp);

        // A sidechain arrives in step with the node's own input
        auto build = [] (int scLatency)
        {
            Graph g;
            g.add ({ 1, std::make_shared<Source> (1, 500), 2 });
            g.add ({ 2, std::make_shared<Source> (2, 500), 1 });
            g.add ({ 3, std::make_shared<Lookahead> (scLatency), 1 });
            Graph::Node duck { 4, std::make_shared<SidechainToRight>(), 2 };
            duck.sidechainChannels = 1;
            g.add (duck);
            g.connect (1, 4);
            g.connect (2, 3);
            g.connect ({ 3, 4, true, {} });
            g.setOutput (4);
            return g;
        };

        Player p;
        std::string error;
        p.setGraph (build (64), spec (128), error);
        const auto r = render (p, 8, 128);
        c.check ("graph: a sidechain lands after the node's own channels, lined up with its input, and isn't summed into the sound",
                 r.audio[0][564] == 1.0f && r.audio[1][564] == 1.0f && r.audio[0][500] == 0.0f && r.audio[1][500] == 0.0f
                   && p.getLatestPlan()->getLatencySamples() == 64, error);
    }

    //==============================================================================
    void sendChecks (Checks& c)
    {
        std::atomic<float> level { 0.5f };
        auto source = std::make_shared<Source> (5);
        Graph g;
        g.add ({ 1, source, 2 });
        g.add ({ 2, nullptr, 2 });     // the return
        g.connect ({ 1, 2, false, [&level] { return level.load(); } });
        g.setOutput (2);

        Player p;
        std::string error;
        p.setGraph (g, spec (64), error);

        // 0.5 to start with, then upside down at a quarter from 128, then nothing from 1024
        const auto r = render (p, 32, 64, 2, [&] (int b) { level = b < 2 ? 0.5f : (b < 16 ? -0.25f : 0.0f); });

        Source ref (5);
        std::vector<float> l (2048), rr (2048);
        float* ch[] = { l.data(), rr.data() };
        ProcessContext ctx; ctx.audio = { ch, 2, 2048 }; ctx.numSamples = 2048; ref.process (ctx);
        const int glide = 720;      // 15 ms at 48 kHz
        bool startsAtFirst = true, settles = true, silent = true, gentle = true;
        float lastGain = 0.5f;
        int lastAt = 0;

        for (int i = 0; i < 2048; ++i)
        {
            const auto out = r.audio[0][(size_t) i], in = l[(size_t) i];

            if (i < 128)                                startsAtFirst = startsAtFirst && out == in * 0.5f;
            else if (i >= 128 + glide && i < 1024)      settles = settles && out == in * -0.25f;
            else if (i >= 1024 + glide)                 silent = silent && out == 0.0f;

            // Never more than an even glide's step from one sample to the next
            if (std::abs (in) > 0.05f)
            {
                const auto gain = out / in;
                gentle = gentle && std::abs (gain - lastGain) <= (float) (i - lastAt) * 0.75f / glide * 1.01f + 1.0e-4f;
                lastGain = gain;
                lastAt = i;
            }
        }

        c.check ("graph: a send scales what it sends, starting at the first level it reads", startsAtFirst);
        c.check ("graph: a new level glides in over 15 ms, without a jump, upside down if inverted", gentle && settles);
        c.check ("graph: and a send glided down to nothing is silent", silent);

        const auto zeroDb = Fader::positionFromDecibels (0.0f);
        c.check ("graph: a send's level is its fader as a gain, inverted with its phase, and nothing while its track isn't heard",
                 std::abs (SendLevel::gain (zeroDb, false, true) - 1.0f) < 1.0e-5f && SendLevel::gain (zeroDb, true, true) < -0.99f
                   && SendLevel::gain (zeroDb, false, false) == 0.0f && SendLevel::gain (0.0f, false, true) == 0.0f);

        // A send is a connection: the track carries on unchanged
        Graph t;
        t.add ({ 1, std::make_shared<Source> (6), 2 });
        t.add ({ 2, nullptr, 2 });          // the return
        t.add ({ 3, nullptr, 2 });          // the song's output
        t.connect ({ 1, 2, false, [] { return 0.25f; } });
        t.connect (1, 3);
        t.connect (2, 3);
        t.setOutput (3);
        Player q;
        q.setGraph (t, spec (64), error);
        const auto rt = render (q, 2, 64);
        Source six (6);
        std::vector<float> l6 (128), r6 (128);
        float* c6[] = { l6.data(), r6.data() };
        ProcessContext x; x.audio = { c6, 2, 128 }; x.numSamples = 128; six.process (x);
        bool carriesOn = true;

        for (int i = 0; i < 128; ++i)
            carriesOn = carriesOn && rt.audio[0][(size_t) i] == (0.0f + l6[(size_t) i]) + (0.0f + l6[(size_t) i] * 0.25f);

        c.check ("graph: a track sending to a return carries on unchanged, and both reach the output", carriesOn);
    }

    void matchLevelChecks (Checks& c)
    {
        auto run = [] (float processorGain, float& outRms, float& inRms, float& db)
        {
            std::atomic<float> reported { 0.0f };
            Graph g;
            g.add ({ 1, std::make_shared<Source> (7), 2 });
            Graph::Node n { 2, std::make_shared<Gain> (processorGain), 2 };
            n.matchLevel = true;
            n.matchLevelDb = &reported;
            g.add (n);
            g.connect (1, 2);
            g.setOutput (2);
            Player p;
            std::string error;
            p.setGraph (g, spec (512), error);
            const auto r = render (p, (int) (8.0 * rate / 512), 512);

            Source ref (7);
            double in = 0, out = 0;
            const size_t last = (size_t) rate;     // the final second
            std::vector<float> l (r.audio[0].size()), rr (r.audio[0].size());
            float* ch[] = { l.data(), rr.data() };
            ProcessContext ctx; ctx.audio = { ch, 2, (int) l.size() }; ctx.numSamples = (int) l.size(); ref.process (ctx);

            for (size_t i = l.size() - last; i < l.size(); ++i)
            {
                in += (double) l[i] * l[i];
                out += (double) r.audio[0][i] * r.audio[0][i];
            }

            inRms = (float) std::sqrt (in / last);
            outRms = (float) std::sqrt (out / last);
            db = reported.load();
        };

        float out, in, db;
        run (0.5f, out, in, db);
        c.check ("graph: Match Level brings a processor that halves the sound back to the level that went in, and says it's adding 6 dB",
                 std::abs (20.0f * std::log10 (out / in)) < 0.1f && std::abs (db - 6.02f) < 0.1f,
                 std::to_string (20.0f * std::log10 (out / in)) + " dB off, reporting " + std::to_string (db));
        run (0.001f, out, in, db);
        c.check ("graph: but never by more than 24 dB", std::abs (db - 24.0f) < 0.01f, std::to_string (db));
    }

    //==============================================================================
    void fineTimingChecks (Checks& c)
    {
        // Notes at samples 10, 130 and 299 of each 300-sample block, asking for all notes off
        // in the first
        struct Notes : Processor
        {
            int block = 0;

            void process (ProcessContext& ctx) override
            {
                for (int at : { 10, 130, 299 })
                {
                    const uint8_t on[] = { 0x90, (uint8_t) (at % 100), 100 };   // notes 10, 30 and 99
                    ctx.midi->add (on, 3, at / rate);
                }

                ctx.midi->allNotesOff = block++ == 0;
            }
        };

        struct Piece { int numSamples; double start, end; std::vector<double> times; bool allNotesOff; };

        // Notes down each piece it's given, and marks its first sample
        struct Recorder : Processor
        {
            std::vector<Piece> pieces;

            void process (ProcessContext& ctx) override
            {
                Piece p { ctx.numSamples, ctx.startSeconds, ctx.endSeconds, {}, ctx.midi->allNotesOff };

                for (auto m : *ctx.midi)
                    p.times.push_back (m.time);

                pieces.push_back (p);
                ctx.audio.channel (0)[0] = (float) pieces.size();
            }
        };

        auto recorder = std::make_shared<Recorder>();
        Graph g;
        g.add ({ 1, std::make_shared<Notes>(), 2 });
        Graph::Node n { 2, recorder, 2 };
        n.finelyTimed = true;
        g.add (n);
        g.connect (1, 2);
        g.setOutput (2);

        Player p;
        std::string error;
        p.setGraph (g, spec (512), error);
        const auto r = render (p, 2, 300);
        const auto& ps = recorder->pieces;

        auto near = [] (double a, double b) { return std::abs (a - b) < 1.0e-12; };
        bool cut = ps.size() == 6;

        for (size_t i = 0; cut && i < ps.size(); ++i)
        {
            const auto block = (double) (i / 3) * 300.0;
            const int from = (int) (i % 3) * 128;
            cut = ps[i].numSamples == std::min (128, 300 - from)
                    && near (ps[i].start, (block + from) / rate)
                    && near (ps[i].end, (block + from + ps[i].numSamples) / rate)
                    && r.audio[0][(size_t) (block + from)] == (float) (i + 1);
        }

        c.check ("graph: a finely timed processor is played in pieces of 128 samples at 48 kHz, each at its own place in the song", cut);

        const bool midiSplit = cut
            && ps[0].times.size() == 1 && near (ps[0].times[0], 10 / rate)
            && ps[1].times.size() == 1 && near (ps[1].times[0], 2 / rate)
            && ps[2].times.size() == 1 && near (ps[2].times[0], 43 / rate)
            && ps[0].allNotesOff && ! ps[1].allNotesOff && ! ps[2].allNotesOff && ! ps[3].allNotesOff;

        c.check ("graph: each piece gets the MIDI due in it, timed from its start; only the first is told to let go of its notes", midiSplit);

        // What it puts out lands where it was made: each piece's times, from where the piece is in the block
        const std::vector<std::pair<int64_t, int>> expected { { 10, 10 }, { 130, 30 }, { 299, 99 }, { 310, 10 }, { 430, 30 }, { 599, 99 } };
        std::string got;

        for (auto& e : r.notes)
            got += std::to_string (e.first) + ":" + std::to_string (e.second) + " ";

        c.check ("graph: and what comes out is timed from the block's start, where it was made", r.notes == expected, got);
    }

    //==============================================================================
    void threadChecks (Checks& c)
    {
        bool same = true;
        std::string detail;

        for (uint32_t seed = 100; seed < 110; ++seed)
        {
            std::atomic<float> sendGain { 0.7f };
            Render results[3];
            const int workerCounts[] = { 0, 1, 4 };

            for (int k = 0; k < 3; ++k)
            {
                RandomGraph rg (seed, 60, false, true, &sendGain);
                Player p (workerCounts[k]);
                std::string error;
                p.setGraph (rg.graph, spec (256), error);
                results[k] = render (p, 200, 256, 2, [&] (int b) { sendGain = 0.7f - 0.003f * (float) b; });
            }

            if (! (results[0] == results[1] && results[0] == results[2]))
            {
                same = false;
                detail = "seed " + std::to_string (seed);
            }
        }

        c.check ("graph: 10 random graphs of 60 nodes play the same to the bit with no workers, one or four", same, detail);
    }

    void tunedWorkerChecks (Checks& c)
    {
        // A player that tries how many of its workers play fastest (as a render's does) changes
        // that as it goes, through two trials and the blocks between; what it plays mustn't
        bool same = true;
        std::string detail;

        for (uint32_t seed = 200; seed < 203; ++seed)
        {
            std::atomic<float> sendGain { 0.7f };
            Render results[2];

            for (int k = 0; k < 2; ++k)
            {
                RandomGraph rg (seed, 60, false, true, &sendGain);
                Player::Workers w;
                w.count = k == 0 ? 0 : 4;
                w.tune = k == 1;
                Player p (std::move (w));
                std::string error;
                p.setGraph (rg.graph, spec (64), error);
                results[k] = render (p, 4500, 64, 2, [&] (int b) { sendGain = 0.7f - 0.00015f * (float) b; });
            }

            if (! (results[0] == results[1]))
            {
                same = false;
                detail = "seed " + std::to_string (seed);
            }
        }

        c.check ("graph: a player trying how many workers play fastest plays the same to the bit as one with none, "
                 "through its trials", same, detail);
    }

    void swapChecks (Checks& c)
    {
        // Two graphs that sound the same but are built differently: one adds its nodes in another
        // order and has a node that goes nowhere. Swapping between them as fast as the main
        // thread can while the audio plays must sound exactly as playing either one throughout.
        auto build = [] (std::vector<std::shared_ptr<Processor>>& p, bool other)
        {
            Graph g;
            std::vector<Graph::Node> nodes {
                { 1, p[0], 2 }, { 2, p[1], 2 }, { 3, p[2], 2 }, { 4, p[3], 2 }, { 5, nullptr, 2 }, { 6, p[4], 2 } };

            if (other)
            {
                std::reverse (nodes.begin(), nodes.end());
                nodes.push_back ({ 99, std::make_shared<Gain> (2.0f), 2 });
            }

            for (auto& n : nodes)
                g.add (n);

            g.connect (1, 3);                                   // source → lookahead
            g.connect (2, 4);                                   // source → gain
            g.connect (3, 5);
            g.connect (4, 5);
            g.connect ({ 1, 5, false, [] { return 0.3f; } });   // a send
            g.connect (5, 6);                                   // → lookahead
            g.setOutput (6);
            return g;
        };

        auto processors = [] { return std::vector<std::shared_ptr<Processor>> {
            std::make_shared<Source> (11), std::make_shared<Source> (12), std::make_shared<Lookahead> (100),
            std::make_shared<Gain> (0.5f), std::make_shared<Lookahead> (33) }; };

        const int blocks = 3000, blockSize = 64;
        Render reference;
        {
            auto p = processors();
            Player player (2);
            std::string error;
            player.setGraph (build (p, false), spec (blockSize), error);
            reference = render (player, blocks, blockSize);
        }

        auto p = processors();
        Player player (2);
        std::string error;
        player.setGraph (build (p, false), spec (blockSize), error);

        std::atomic<bool> finished { false };
        Render swapped;
        std::thread audio ([&]
        {
            swapped = render (player, blocks, blockSize, 2, [] (int) { std::this_thread::sleep_for (std::chrono::microseconds (20)); });
            finished = true;
        });

        int handedOver = 1;

        while (! finished.load())
        {
            player.setGraph (build (p, handedOver % 2 == 1), spec (blockSize), error);
            ++handedOver;
            std::this_thread::sleep_for (std::chrono::microseconds (150));
        }

        audio.join();
        player.collectGarbage();

        c.check ("graph: swapping plans while playing sounds exactly as not swapping",
                 swapped == reference && player.getSwapCount() > 50,
                 std::to_string (player.getSwapCount()) + " swaps of " + std::to_string (handedOver) + " plans");
        c.check ("graph: every plan the audio thread let go of is deleted on the main thread",
                 player.getDeletedCount() >= player.getSwapCount() - 1 - 8,
                 std::to_string (player.getDeletedCount()) + " deleted");
    }
}

int run (std::ostream& log)
{
    Checks c { log };
    basicChecks (c);
    errorChecks (c);
    latencyChecks (c);
    sendChecks (c);
    matchLevelChecks (c);
    fineTimingChecks (c);
    threadChecks (c);
    tunedWorkerChecks (c);
    swapChecks (c);
    return c.failures;
}

} // namespace elsewhere::engine::GraphTests
