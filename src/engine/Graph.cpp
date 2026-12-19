// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Graph.h"
#include <unordered_map>
#include "NoDenormals.h"
#include "RealtimeThread.h"
#include "TempoMap.h"
#include "VolumeAndPan.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#if defined (__x86_64__) || defined (_M_X64)
 #include <immintrin.h>
#endif

namespace elsewhere::engine
{
//==============================================================================
Graph::Node& Graph::add (Node n)
{
    nodes.push_back (std::move (n));
    return nodes.back();
}

void Graph::connect (Connection c)
{
    connections.push_back (std::move (c));
}

float SendLevel::gain (float faderPosition, bool invertPhase, bool trackHeard) noexcept
{
    if (! trackHeard)
        return 0.0f;

    auto g = Fader::gainFromPosition (faderPosition);
    return invertPhase ? -g : g;
}

//==============================================================================
namespace
{
    void pause() noexcept
    {
       #if defined (__x86_64__) || defined (_M_X64)
        _mm_pause();
       #elif defined (__aarch64__)
        asm volatile ("yield");
       #endif
    }

    /** Audio for a number of channels, each maxBlockSize long. */
    struct Channels
    {
        std::vector<float> storage;
        std::vector<float*> pointers;
        int size = 0;

        void allocate (int numChannels, int maxBlockSize)
        {
            size = numChannels;
            storage.assign ((size_t) std::max (0, numChannels) * (size_t) maxBlockSize, 0.0f);
            pointers.resize ((size_t) std::max (0, numChannels));

            for (int c = 0; c < numChannels; ++c)
                pointers[(size_t) c] = storage.data() + (size_t) c * (size_t) maxBlockSize;
        }

        void clear (int numSamples) noexcept
        {
            for (auto* p : pointers)
                std::fill (p, p + numSamples, 0.0f);
        }
    };

    void copyMidi (MidiBuffer& to, const MidiBuffer& from)
    {
        to.clear();
        to.append (from);
    }

    constexpr size_t midiEventsToReserve = 512, midiBytesToReserve = 4096;
}

//==============================================================================
/** Delays audio and MIDI by a whole number of samples. */
struct Plan::DelayLine
{
    int delay = 0, numChannels = 0, maxBlockSize = 0;
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> rings;
    int writePos = 0;
    MidiBuffer pending, spare;      // MIDI on its way, timed from the start of the next block

    DelayLine (int d, int channels, int maxBlock, double rate)
        : delay (d), numChannels (channels), maxBlockSize (maxBlock), sampleRate (rate)
    {
        rings.assign ((size_t) channels, std::vector<float> ((size_t) (d + maxBlock), 0.0f));
        pending.reserve (midiEventsToReserve, midiBytesToReserve);
        spare.reserve (midiEventsToReserve, midiBytesToReserve);
    }

    bool sameAs (int d, int channels, int maxBlock, double rate) const noexcept
    {
        return d == delay && channels == numChannels && maxBlock == maxBlockSize && rate == sampleRate;
    }

    /** Delays a block in place. */
    void process (float* const* audio, int channels, int numSamples, MidiBuffer& midi) noexcept
    {
        const auto size = (int) (rings.empty() ? 0 : rings[0].size());

        for (int c = 0; c < std::min (channels, numChannels); ++c)
        {
            auto& ring = rings[(size_t) c];
            auto* d = audio[c];
            int w = writePos;
            int r = writePos - delay;
            if (r < 0) r += size;

            for (int i = 0; i < numSamples; ++i)
            {
                ring[(size_t) w] = d[i];
                d[i] = ring[(size_t) r];
                if (++w == size) w = 0;
                if (++r == size) r = 0;
            }
        }

        if (size > 0)
            writePos = (writePos + numSamples) % size;

        // MIDI: what came in goes on its way, and what's due this block comes out (anything
        // due by the very end of it), latest first, as delayed MIDI always has. Whether it
        // came with allNotesOff isn't passed on.
        const auto delaySeconds = (double) delay / sampleRate;
        const auto blockSeconds = (double) numSamples / sampleRate;
        pending.append (midi, delaySeconds);
        pending.allNotesOff = false;
        midi.clear();
        spare.clear();

        for (auto i = pending.size(); i-- > 0;)
            if (auto m = pending[i]; m.time <= blockSeconds)
                midi.add (m);

        for (auto m : pending)
            if (m.time > blockSeconds)
                spare.add (m.data, m.size, m.time - blockSeconds, m.source);

        pending.swapWith (spare);
    }
};

/** A send's level, gliding to each new one over 15 ms, the same on every channel. A new
    send starts at the level it reads first. */
struct Plan::SendState
{
    SendState (int numChannels, double rate) : sampleRate (rate)
    {
        gains.resize ((size_t) std::max (1, numChannels));
    }

    void setLevel (float gain) noexcept
    {
        for (auto& g : gains)
        {
            g.setTarget (gain);

            if (! started)
                g.reset (sampleRate, 0.015);
        }

        started = true;
    }

    bool suits (int numChannels, double rate) const noexcept
    {
        return (int) gains.size() == std::max (1, numChannels) && sampleRate == rate;
    }

    std::vector<SmoothedGain> gains;
    double sampleRate;
    bool started = false;
};

/** Match Level's measurements. */
struct Plan::MatchState
{
    float in = 0.0f, out = 0.0f, gain = 1.0f;
};

struct Plan::Input
{
    int source = -1;
    int fromId = 0, ordinal = 0;    // which connection it is, to find it again in the next plan
    bool sidechain = false;
    std::function<float()> level;
    std::function<void (const ProcessContext&, double)> moveTo;
    std::shared_ptr<SendState> send;
    int delay = 0;
    std::shared_ptr<DelayLine> delayLine;
    Channels scratch;
    MidiBuffer scratchMidi;
};

struct Plan::NodeState
{
    int id = 0;
    std::shared_ptr<Processor> processor;
    int numChannels = 0, sidechainChannels = 0;
    bool matchLevel = false;
    std::atomic<float>* matchLevelDb = nullptr;
    std::shared_ptr<MatchState> match;
    int pieceSamples = 0;   // for a node played in pieces; 0 for whole blocks
    MidiBuffer pieceInput, pieceMidi;
    std::vector<float*> piecePointers;

    Channels audio;     // its own channels, then its sidechain channels
    MidiBuffer midi;
    std::vector<std::unique_ptr<Input>> inputs;
    std::vector<int> dependents;
    int numSources = 0;
    int latency = 0;
    std::atomic<float> cost { 0.0f };   // seconds it takes a block, on average, as it plays
};

Plan::Plan() = default;
Plan::~Plan() = default;

std::vector<std::pair<int, int>> Plan::getTapLatencies() const
{
    std::vector<std::pair<int, int>> all;

    for (auto& t : taps)
        all.emplace_back (t.key, t.latency);

    return all;
}

int Plan::getTapLatencySamples (int key) const noexcept
{
    for (auto& t : taps)
        if (t.key == key)
            return t.latency;

    return -1;
}

//==============================================================================
void Plan::prepare (const std::shared_ptr<Processor>& processor, const ProcessSpec& spec, Prepared& prepared)
{
    auto& list = prepared.list;
    list.erase (std::remove_if (list.begin(), list.end(), [] (auto& e) { return e.first.expired(); }), list.end());

    auto it = std::find_if (list.begin(), list.end(), [&] (auto& e) { return e.first.lock() == processor; });

    auto sameSpec = [&spec] (const ProcessSpec& s) { return s.sampleRate == spec.sampleRate && s.maxBlockSize == spec.maxBlockSize; };

    if (it != list.end() && sameSpec (it->second))
        return;

    // What it wraps already prepared for this, through another that still holds it (the same
    // device, wrapped for the graph before): only its own part is set up, so what's playing
    // isn't reset under the graph still playing it
    const auto* key = processor->preparationKey();
    const bool shared = key != static_cast<const void*> (processor.get())
                          && std::any_of (list.begin(), list.end(), [&] (auto& e)
                             {
                                 auto other = e.first.lock();
                                 return other != nullptr && other != processor && other->preparationKey() == key && sameSpec (e.second);
                             });

    if (shared)
        processor->adopt (spec);
    else
        processor->prepare (spec);

    if (it != list.end())
        it->second = spec;
    else
        list.push_back ({ processor, spec });
}

std::unique_ptr<Plan> Plan::compile (const Graph& graph, const ProcessSpec& spec, const Plan* previous,
                                     Prepared& prepared, std::string& error)
{
    error.clear();
    const auto& nodes = graph.getNodes();
    const auto n = (int) nodes.size();

    auto indexOf = [&] (int id)
    {
        for (int i = 0; i < n; ++i)
            if (nodes[(size_t) i].id == id)
                return i;

        return -1;
    };

    for (int i = 0; i < n; ++i)
    {
        if (nodes[(size_t) i].id == 0)
            return error = "a node has no id", nullptr;

        if (indexOf (nodes[(size_t) i].id) != i)
            return error = "two nodes have the id " + std::to_string (nodes[(size_t) i].id), nullptr;
    }

    if (indexOf (graph.getOutput()) < 0)
        return error = "the graph has no output", nullptr;

    for (auto& [key, id] : graph.getTaps())
        if (indexOf (id) < 0)
            return error = "a tap on a node it doesn't have (" + std::to_string (id) + ")", nullptr;

    for (auto& c : graph.getConnections())
    {
        if (indexOf (c.from) < 0 || indexOf (c.to) < 0)
            return error = "a connection from " + std::to_string (c.from) + " to " + std::to_string (c.to) + " has nowhere to go", nullptr;

        if (c.from == c.to)
            return error = "node " + std::to_string (c.from) + " feeds back into itself", nullptr;

        if (c.sidechain && nodes[(size_t) indexOf (c.to)].sidechainChannels <= 0)
            return error = "node " + std::to_string (c.to) + " has no sidechain to connect to", nullptr;
    }

    // Order: whatever's ready first, and among those the one added first, so the same graph
    // always compiles the same way
    std::vector<std::vector<int>> sourcesOf ((size_t) n), dependentsOf ((size_t) n);

    for (auto& c : graph.getConnections())
    {
        const auto from = indexOf (c.from), to = indexOf (c.to);
        auto& s = sourcesOf[(size_t) to];

        if (std::find (s.begin(), s.end(), from) == s.end())
        {
            s.push_back (from);
            dependentsOf[(size_t) from].push_back (to);
        }
    }

    std::vector<int> waiting ((size_t) n), order, positionOf ((size_t) n, -1);

    for (int i = 0; i < n; ++i)
        waiting[(size_t) i] = (int) sourcesOf[(size_t) i].size();

    std::vector<bool> placed ((size_t) n, false);

    while ((int) order.size() < n)
    {
        int next = -1;

        for (int i = 0; i < n && next < 0; ++i)
            if (! placed[(size_t) i] && waiting[(size_t) i] == 0)
                next = i;

        if (next < 0)
        {
            for (int i = 0; i < n; ++i)
                if (! placed[(size_t) i])
                    return error = "the graph feeds back into itself (through node " + std::to_string (nodes[(size_t) i].id) + ")", nullptr;
        }

        placed[(size_t) next] = true;
        positionOf[(size_t) next] = (int) order.size();
        order.push_back (next);

        for (auto d : dependentsOf[(size_t) next])
            --waiting[(size_t) d];
    }

    // Prepare processors that aren't prepared for this rate and block size
    for (auto& node : nodes)
        if (node.processor != nullptr)
            prepare (node.processor, spec, prepared);

    // Build
    std::unique_ptr<Plan> plan (new Plan());
    plan->spec = spec;
    plan->outputIndex = positionOf[(size_t) indexOf (graph.getOutput())];
    plan->beforeEachBlock = graph.beforeEachBlock;

    auto previousNode = [&] (int id) -> const NodeState*
    {
        if (previous != nullptr)
            for (auto& p : previous->order)
                if (p->id == id)
                    return p.get();

        return nullptr;
    };

    for (auto i : order)
    {
        const auto& node = nodes[(size_t) i];
        auto state = std::make_unique<NodeState>();
        state->id = node.id;
        state->processor = node.processor;
        state->numChannels = std::max (0, node.numChannels);
        state->sidechainChannels = std::max (0, node.sidechainChannels);
        state->matchLevel = node.matchLevel && node.processor != nullptr;
        state->matchLevelDb = node.matchLevelDb;
        state->audio.allocate (state->numChannels + state->sidechainChannels, spec.maxBlockSize);
        state->midi.reserve (midiEventsToReserve, midiBytesToReserve);

        if (node.finelyTimed && node.processor != nullptr)
        {
            state->pieceSamples = std::max (128, 128 * (int) std::lround (spec.sampleRate / 44100.0));
            state->pieceInput.reserve (midiEventsToReserve, midiBytesToReserve);
            state->pieceMidi.reserve (midiEventsToReserve, midiBytesToReserve);
            state->piecePointers.resize ((size_t) (state->numChannels + state->sidechainChannels));
        }

        state->numSources = (int) sourcesOf[(size_t) i].size();

        for (auto d : dependentsOf[(size_t) i])
            state->dependents.push_back (positionOf[(size_t) d]);

        std::sort (state->dependents.begin(), state->dependents.end());

        const auto* before = previousNode (node.id);

        if (state->matchLevel)
            state->match = before != nullptr && before->match != nullptr ? before->match : std::make_shared<MatchState>();

        // Inputs, in the order they were connected
        int maxLatency = 0;

        for (auto& c : graph.getConnections())
        {
            if (c.to != node.id)
                continue;

            auto input = std::make_unique<Input>();
            input->source = positionOf[(size_t) indexOf (c.from)];
            input->fromId = c.from;
            input->sidechain = c.sidechain;
            input->level = c.level;
            input->moveTo = c.moveTo;

            for (auto& other : state->inputs)
                if (other->fromId == c.from && other->sidechain == c.sidechain)
                    ++input->ordinal;

            maxLatency = std::max (maxLatency, plan->order[(size_t) input->source]->latency);
            state->inputs.push_back (std::move (input));
        }

        state->latency = maxLatency + (node.processor != nullptr ? std::max (0, node.processor->getLatencySamples()) : 0);

        for (auto& input : state->inputs)
        {
            const auto& source = *plan->order[(size_t) input->source];
            input->delay = maxLatency - source.latency;

            const Input* was = nullptr;

            if (before != nullptr)
                for (auto& b : before->inputs)
                    if (b->fromId == input->fromId && b->sidechain == input->sidechain && b->ordinal == input->ordinal)
                        was = b.get();

            if (input->level)
            {
                if (was != nullptr && was->send != nullptr && was->send->suits (source.numChannels, spec.sampleRate))
                    input->send = was->send;
                else
                    input->send = std::make_shared<SendState> (source.numChannels, spec.sampleRate);
            }

            if (input->delay > 0)
            {
                if (was != nullptr && was->delayLine != nullptr && was->delayLine->sameAs (input->delay, source.numChannels, spec.maxBlockSize, spec.sampleRate))
                    input->delayLine = was->delayLine;
                else
                    input->delayLine = std::make_shared<DelayLine> (input->delay, source.numChannels, spec.maxBlockSize, spec.sampleRate);
            }

            if (input->level || input->delayLine != nullptr)
            {
                input->scratch.allocate (source.numChannels, spec.maxBlockSize);
                input->scratchMidi.reserve (midiEventsToReserve, midiBytesToReserve);
            }
        }

        plan->order.push_back (std::move (state));
    }

    plan->latency = plan->order[(size_t) plan->outputIndex]->latency;

    for (auto& [key, id] : graph.getTaps())
    {
        Plan::TapIndex tap;
        tap.key = key;
        tap.index = positionOf[(size_t) indexOf (id)];
        tap.latency = plan->order[(size_t) tap.index]->latency;
        plan->taps.push_back (tap);
    }
    plan->slots.reset (new std::atomic<uint64_t>[(size_t) std::max (1, n)]);
    plan->pending.reset (new std::atomic<int>[(size_t) std::max (1, n)]);
    plan->rank.assign ((size_t) n, 0.0f);

    for (int i = 0; i < n; ++i)
        if (plan->order[(size_t) i]->numSources == 0)
            plan->roots.push_back (i);

    // What each node cost in the plan before, so the first blocks of this one are ordered well
    if (previous != nullptr)
    {
        std::unordered_map<int, float> costs;

        for (auto& node : previous->order)
            costs[node->id] = node->cost.load (std::memory_order_relaxed);

        for (auto& node : plan->order)
            if (auto it = costs.find (node->id); it != costs.end())
                node->cost.store (it->second, std::memory_order_relaxed);
    }

    for (int i = 0; i < n; ++i)
    {
        plan->slots[(size_t) i].store (0);
        plan->pending[(size_t) i].store (0);
    }

    return plan;
}

//==============================================================================
static float meanSquare (const float* const* audio, int numChannels, int numSamples) noexcept
{
    double sum = 0.0;

    for (int c = 0; c < numChannels; ++c)
        for (int i = 0; i < numSamples; ++i)
            sum += (double) audio[c][i] * audio[c][i];

    const auto n = (double) numSamples * numChannels;
    return n > 0 ? (float) (sum / n) : 0.0f;
}

void Plan::processInPieces (NodeState& node, ProcessContext& ctx, const ProcessContext& block, double lateBy) noexcept
{
    // Cut up and timed exactly as automated devices always have been, so their sound comes out
    // the same to the bit
    const auto blockNumSamples = ctx.numSamples;
    const auto length = block.endSeconds - block.startSeconds;
    auto** channels = node.audio.pointers.data();
    const auto numChannels = (int) node.piecePointers.size();

    auto& input = node.pieceInput;
    auto& piece = node.pieceMidi;
    input.clear();
    input.swapWith (node.midi);

    bool allNotesOff = input.allNotesOff;
    size_t next = 0;
    int done = 0;

    for (int pieceNum = 0;; ++pieceNum)
    {
        const auto num = std::min (node.pieceSamples, blockNumSamples - done);
        const auto propStart = done / (double) blockNumSamples;
        const auto propEnd = (done + num) / (double) blockNumSamples;
        const auto relStart = length * propStart, relEnd = length * propEnd;

        piece.clear();
        piece.allNotesOff = allNotesOff;

        for (; next < input.size(); ++next)
        {
            const auto m = input[next];

            // While stopped (no length) everything goes to the first piece
            if (relEnd > relStart && m.time >= relEnd)
                break;

            piece.add (m.data, m.size, m.time - relStart, m.source);
        }

        for (int c = 0; c < numChannels; ++c)
            node.piecePointers[(size_t) c] = channels[c] + done;

        ProcessContext p = ctx;
        p.audio = { node.piecePointers.data(), numChannels, num };
        p.midi = &piece;
        p.numSamples = num;
        p.startSample = block.startSample + done;
        p.startSeconds = (block.startSeconds + relStart) + lateBy;
        p.endSeconds = (block.startSeconds + relEnd) + lateBy;

        if (block.tempo != nullptr)
            p.musical = { true, block.tempo->bpmAt (p.startSeconds), block.tempo->toBeats (p.startSeconds) };

        node.processor->process (p);

        // What it puts out is timed from the block's start, where the piece is in it
        if (pieceNum == 0)
            node.midi.swapWith (piece);
        else
            node.midi.append (piece, relStart);

        done += num;

        if (done >= blockNumSamples)
            break;

        allNotesOff = false;
    }
}

void Plan::processNode (int index, const ProcessContext& block) noexcept
{
    auto& node = *order[(size_t) index];
    const auto numSamples = block.numSamples;
    auto** channels = node.audio.pointers.data();

    node.audio.clear (numSamples);
    node.midi.clear();
    int inputsWithMidi = 0;

    // Sum the inputs, in the order they were connected
    for (auto& input : node.inputs)
    {
        auto& source = *order[(size_t) input->source];
        const float* const* audio = source.audio.pointers.data();
        const MidiBuffer* midi = &source.midi;
        const auto sourceChannels = source.numChannels;

        if (input->level || input->delayLine != nullptr)
        {
            auto** scratch = input->scratch.pointers.data();

            for (int c = 0; c < sourceChannels; ++c)
                std::copy (audio[c], audio[c] + numSamples, scratch[c]);

            copyMidi (input->scratchMidi, source.midi);

            if (input->level)
            {
                // A send's level glides to each new one, once it's moved to where its sound belongs
                if (input->moveTo)
                    input->moveTo (block, block.startSeconds + (source.latency > 0 ? (double) -source.latency / spec.sampleRate : 0.0));

                const auto gain = input->level();
                input->send->setLevel (gain);
                auto& gains = input->send->gains;

                const auto& first = gains.front();

                if (! first.isMoving() && first.getTarget() == 0.0f)
                {
                    for (int c = 0; c < sourceChannels; ++c)
                        std::fill (scratch[c], scratch[c] + numSamples, 0.0f);
                }
                else if (first.isMoving() || first.getTarget() != 1.0f)
                {
                    for (int c = 0; c < sourceChannels; ++c)
                        gains[(size_t) c].apply (scratch[c], numSamples);
                }
            }

            if (input->delayLine != nullptr)
                input->delayLine->process (scratch, sourceChannels, numSamples, input->scratchMidi);

            audio = scratch;
            midi = &input->scratchMidi;
        }

        const auto first = input->sidechain ? node.numChannels : 0;
        const auto count = std::min (sourceChannels, input->sidechain ? node.sidechainChannels : node.numChannels);

        for (int c = 0; c < count; ++c)
        {
            auto* d = channels[first + c];
            const auto* s = audio[c];

            for (int i = 0; i < numSamples; ++i)
                d[i] += s[i];
        }

        // (a sidechain's MIDI joins the node's own, as it always has)
        inputsWithMidi += midi->empty() ? 0 : 1;
        node.midi.append (*midi);
    }

    // MIDI from more than one place is put in time order (from one, it's already in order)
    if (inputsWithMidi > 1)
        node.midi.sortForMixing();

    if (node.processor == nullptr)
        return;

    if (block.jumped)
        node.midi.allNotesOff = true;

    const float inputMeanSquare = node.matchLevel ? meanSquare (channels, node.numChannels, numSamples) : 0.0f;

    ProcessContext ctx = block;
    ctx.audio = { channels, node.numChannels + node.sidechainChannels, numSamples };
    ctx.midi = &node.midi;
    ctx.numSamples = numSamples;

    // Where in the song this output belongs: earlier by however late it is. (The end is
    // measured from the start, as it always has been, so times come out the same to the bit.)
    const auto lateBy = node.latency > 0 ? (double) -node.latency / spec.sampleRate : 0.0;
    ctx.startSeconds = block.startSeconds + lateBy;
    ctx.endSeconds = (block.startSeconds + (block.endSeconds - block.startSeconds)) + lateBy;

    if (node.pieceSamples <= 0)
    {
        if (block.tempo != nullptr)
            ctx.musical = { true, block.tempo->bpmAt (ctx.startSeconds), block.tempo->toBeats (ctx.startSeconds) };

        node.processor->process (ctx);
    }
    else
    {
        processInPieces (node, ctx, block, lateBy);
    }

    // Match Level: brought back to the level of what went in, as it has always been
    if (node.matchLevel && numSamples > 0 && spec.sampleRate > 0)
    {
        auto& m = *node.match;
        const auto blockSeconds = numSamples / spec.sampleRate;
        const auto keep = (float) std::exp (-blockSeconds / 1.5);
        m.in  = m.in  * keep + inputMeanSquare * (1.0f - keep);
        m.out = m.out * keep + meanSquare (channels, node.numChannels, numSamples) * (1.0f - keep);

        constexpr float floor = 1.0e-7f;
        auto target = m.gain;

        if (m.in > floor && m.out > floor)
            target = std::clamp (std::sqrt (m.in / m.out), 0.063f, 15.85f);

        const auto start = m.gain;
        m.gain = target;

        for (int c = 0; c < node.numChannels; ++c)
            for (int i = 0; i < numSamples; ++i)
                channels[c][i] *= start + (target - start) * ((float) i / (float) numSamples);

        if (node.matchLevelDb != nullptr)
            node.matchLevelDb->store (target > 0.0f ? std::max (-100.0f, std::log10 (target) * 20.0f) : -100.0f, std::memory_order_relaxed);
    }
}

//==============================================================================
Player::Player (int numWorkers) : Player (Workers { numWorkers, false, {} })
{
}

Player::Player (Workers w) : options (std::move (w))
{
    const auto numWorkers = options.count;
    workerBlock.reset (new std::atomic<uint64_t>[(size_t) std::max (1, numWorkers)]);

    for (int i = 0; i < std::max (1, numWorkers); ++i)
        workerBlock[(size_t) i].store (0);

    for (int i = 0; i < numWorkers; ++i)
        workers.emplace_back ([this, i] { workerLoop (i); });

    tuning.counts[0] = numWorkers;

    for (auto c : { std::min (numWorkers, std::max (0, numFastThreads() - 1)), std::min (numWorkers, 1), 0 })
        if (c < tuning.counts[tuning.numCounts - 1])
            tuning.counts[tuning.numCounts++] = c;
}

Player::~Player()
{
    quit.store (true);
    block.fetch_add (1);
    wakeWorkers();

    for (auto& w : workers)
        w.join();

    delete next.exchange (nullptr);
    delete active.exchange (nullptr);

    for (auto& r : retired)
        delete r.exchange (nullptr);
}

bool Player::setGraph (const Graph& graph, const ProcessSpec& spec, std::string& error)
{
    collectGarbage();
    auto plan = Plan::compile (graph, spec, latest, prepared, error);

    if (plan == nullptr)
        return false;

    setPlan (std::move (plan));
    return true;
}

void Player::setPlan (std::unique_ptr<Plan> plan)
{
    collectGarbage();
    latest = plan.get();
    specRate.store (plan->spec.sampleRate, std::memory_order_relaxed);
    specBlockSize.store (plan->spec.maxBlockSize, std::memory_order_release);
    wakeWorkers();      // so they're real-time for the block size before its first block

    // A plan handed over before that never started is the main thread's to delete
    delete next.exchange (plan.release(), std::memory_order_acq_rel);
}

void Player::collectGarbage()
{
    for (int s = 0; s < retireSlots; ++s)
    {
        auto* plan = retired[s].load (std::memory_order_acquire);

        if (plan == nullptr)
            continue;

        // A worker still in a block from before the plan was retired might be using it
        const auto at = retiredAt[s].load();
        bool inUse = false;

        for (size_t w = 0; w < workers.size(); ++w)
        {
            const auto b = workerBlock[w].load();
            inUse = inUse || (b != 0 && b < at);
        }

        if (inUse)
            continue;

        retired[s].store (nullptr, std::memory_order_release);
        delete plan;
        ++deleted;
    }
}

//==============================================================================
void Player::process (ProcessContext& ctx, Tap* taps, int numTaps) noexcept
{
    const NoDenormals noDenormals;

    // Take a new plan if there is one and somewhere to put the old
    if (next.load (std::memory_order_acquire) != nullptr)
    {
        auto* current = active.load (std::memory_order_relaxed);
        int slot = -1;

        for (int s = 0; s < retireSlots && slot < 0 && current != nullptr; ++s)
            if (retired[s].load (std::memory_order_acquire) == nullptr)
                slot = s;

        if (current == nullptr || slot >= 0)
        {
            if (auto* plan = next.exchange (nullptr, std::memory_order_acq_rel))
            {
                active.store (plan, std::memory_order_release);
                swaps.fetch_add (1, std::memory_order_relaxed);

                if (current != nullptr)
                {
                    retiredAt[slot].store (block.load() + 1);
                    retired[slot].store (current, std::memory_order_release);
                }
            }
        }
    }

    auto* plan = active.load (std::memory_order_relaxed);

    auto silence = [&ctx] (AudioBlock& audio, int from)
    {
        for (int c = 0; c < audio.numChannels && audio; ++c)
            std::fill (audio.channel (c) + from, audio.channel (c) + ctx.numSamples, 0.0f);
    };

    for (int t = 0; t < numTaps; ++t)
        if (taps[t].midi != nullptr)
            taps[t].midi->clear();

    if (plan == nullptr || plan->outputIndex < 0)
    {
        silence (ctx.audio, 0);

        for (int t = 0; t < numTaps; ++t)
            silence (taps[t].audio, 0);

        if (ctx.midi != nullptr)
            ctx.midi->clear();

        return;
    }

    if (ctx.midi != nullptr)
        ctx.midi->clear();

    // Each tap asked for, as the plan has it (or none)
    constexpr int mostTaps = 32;
    int tapIndex[mostTaps];

    for (int t = 0; t < numTaps && t < mostTaps; ++t)
    {
        tapIndex[t] = -1;

        for (auto& pt : plan->taps)
            if (pt.key == taps[t].key)
                tapIndex[t] = pt.index;

        if (tapIndex[t] < 0)
            silence (taps[t].audio, 0);
    }

    numTaps = std::min (numTaps, mostTaps);

    if (plan->beforeEachBlock && ! ctx.movedOn)
        plan->beforeEachBlock (ctx);

    const auto maxBlock = std::max (1, plan->spec.maxBlockSize);
    const auto rate = plan->spec.sampleRate;

    for (int done = 0; done < ctx.numSamples;)
    {
        const auto numSamples = std::min (maxBlock, ctx.numSamples - done);
        ProcessContext piece = ctx;

        // A block played in pieces: each piece's place, worked out from the block's
        if (numSamples < ctx.numSamples)
        {
            piece.numSamples = numSamples;
            piece.startSeconds = ctx.startSeconds + done / rate;
            piece.endSeconds = piece.startSeconds + numSamples / rate;
            piece.startSample = ctx.startSample + done;
            piece.jumped = ctx.jumped && done == 0;
            piece.firstOfLoop = ctx.firstOfLoop && done == 0;
            piece.lastOfLoop = ctx.lastOfLoop && done + numSamples == ctx.numSamples;

            if (ctx.musical.valid)
                piece.musical.beats = ctx.musical.beats + (done / rate) * ctx.musical.bpm / 60.0;

            if (ctx.tempo != nullptr)
                piece.monotonicBeat = ctx.monotonicBeat + (ctx.tempo->toBeats (piece.startSeconds) - ctx.tempo->toBeats (ctx.startSeconds));
        }

        piece.audio = {};
        piece.midi = nullptr;
        processPiece (*plan, piece);

        // The output node's sound and MIDI, and each tap's
        auto copyOut = [&] (const Plan::NodeState& from, AudioBlock& audio, MidiBuffer* midi)
        {
            for (int c = 0; c < audio.numChannels && audio; ++c)
            {
                auto* d = audio.channel (c) + done;

                if (c < from.numChannels)
                    std::copy (from.audio.pointers[(size_t) c], from.audio.pointers[(size_t) c] + numSamples, d);
                else
                    std::fill (d, d + numSamples, 0.0f);
            }

            if (midi != nullptr)
                midi->append (from.midi, done / rate);
        };

        copyOut (*plan->order[(size_t) plan->outputIndex], ctx.audio, ctx.midi);

        for (int t = 0; t < numTaps; ++t)
            if (tapIndex[t] >= 0)
                copyOut (*plan->order[(size_t) tapIndex[t]], taps[t].audio, taps[t].midi);

        done += numSamples;
    }
}

void Plan::rankNodes() noexcept
{
    // The order is one every node's sources come before it in, so its dependents come after
    for (auto i = (int) order.size(); --i >= 0;)
    {
        float below = 0.0f;

        for (auto d : order[(size_t) i]->dependents)
            below = std::max (below, rank[(size_t) d]);

        rank[(size_t) i] = order[(size_t) i]->cost.load (std::memory_order_relaxed) + below;
    }

    std::sort (roots.begin(), roots.end(), [this] (int a, int b)
    {
        return rank[(size_t) a] != rank[(size_t) b] ? rank[(size_t) a] > rank[(size_t) b] : a < b;
    });
}

namespace
{
    // Long enough a trial that what's played in it doesn't decide it; fewer workers kept only
    // if they're clearly faster, as more workers are the better bet when it's close. A few
    // blocks each first: any half as slow again as the best is dropped, so a heavy song
    // doesn't spend long on one thread
    constexpr int trialBlocksEach = 128, firstLook = 8, trialEvery = 4096;
    constexpr double fewerMustBeFaster = 0.97, clearlySlower = 1.5;
}

void Player::tuneBefore (int& choice) noexcept
{
    choice = -1;
    auto& t = tuning;

    if (! options.tune || t.numCounts < 2)
        return;

    if (t.blocks == 0)
    {
        for (int c = 0; c < t.numCounts; ++c)
            t.seconds[c] = 0.0, t.tried[c] = 0, t.dropped[c] = false;

        t.trying = true;
        t.next = 0;
    }

    if (! t.trying)
        return;

    // The next still in it (taking turns, so whatever's played affects them alike)
    for (int k = 0; k < t.numCounts; ++k, t.next = (t.next + 1) % t.numCounts)
        if (! t.dropped[t.next] && t.tried[t.next] < trialBlocksEach)
            break;

    choice = t.next;
    t.next = (t.next + 1) % t.numCounts;
    helping.store (t.counts[choice], std::memory_order_relaxed);
}

void Player::tuneAfter (int choice, double seconds) noexcept
{
    auto& t = tuning;

    if (! options.tune || t.numCounts < 2)
        return;

    ++t.blocks;

    if (choice >= 0)
    {
        t.seconds[choice] += seconds;
        ++t.tried[choice];

        auto mean = [&t] (int c) { return t.seconds[c] / std::max (1, t.tried[c]); };
        int best = -1;
        bool allLooked = true, allDone = true;

        for (int c = 0; c < t.numCounts; ++c)
            if (! t.dropped[c])
            {
                allLooked = allLooked && t.tried[c] >= firstLook;
                allDone = allDone && t.tried[c] >= trialBlocksEach;

                if (best < 0 || mean (c) < mean (best))
                    best = c;
            }

        if (allLooked && ! allDone)
            for (int c = 0; c < t.numCounts; ++c)
                if (! t.dropped[c] && t.tried[c] < trialBlocksEach && mean (c) > mean (best) * clearlySlower)
                    t.dropped[c] = true;

        if (allDone)
        {
            // Most workers unless fewer are clearly faster
            int keep = -1;

            for (int c = 0; c < t.numCounts; ++c)
                if (! t.dropped[c] && (keep < 0 || mean (c) < mean (keep) * fewerMustBeFaster))
                    keep = c;

            helping.store (t.counts[keep], std::memory_order_relaxed);
            t.trying = false;
        }
    }

    if (t.blocks >= trialEvery)
        t.blocks = 0;
}

void Player::processPiece (Plan& plan, const ProcessContext& piece) noexcept
{
    const auto n = plan.getNumNodes();

    if (workers.empty() || n < 2)
    {
        for (int i = 0; i < n; ++i)
            plan.processNode (i, piece);

        return;
    }

    if (--plan.blocksUntilRanked <= 0)
    {
        plan.rankNodes();
        plan.blocksUntilRanked = 16;
    }

    // Set the block up: nodes with nothing to wait for are ready, heaviest first
    plan.writeIndex.store (0, std::memory_order_relaxed);
    plan.done.store (0, std::memory_order_relaxed);

    for (int i = 0; i < n; ++i)
    {
        plan.slots[(size_t) i].store (0, std::memory_order_relaxed);
        plan.pending[(size_t) i].store (plan.order[(size_t) i]->numSources, std::memory_order_relaxed);
    }

    for (auto i : plan.roots)
        plan.slots[(size_t) plan.writeIndex.fetch_add (1, std::memory_order_relaxed)].store ((uint64_t) i + 1, std::memory_order_relaxed);

    // How many help with this one (before the workers see it)
    int choice;
    tuneBefore (choice);
    const auto started = std::chrono::steady_clock::now();

    // None: straight through on this thread, in order, waking no one
    if (helping.load (std::memory_order_relaxed) == 0)
    {
        for (int i = 0; i < n; ++i)
            plan.processNode (i, piece);

        tuneAfter (choice, std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count());
        return;
    }

    const auto number = block.load (std::memory_order_relaxed) + 1;
    pieceContext = piece;
    plan.readIndex.store ((number & 0xffffffffu) << 32, std::memory_order_release);
    block.store (number, std::memory_order_seq_cst);
    wakeWorkers();

    // Help until every node is done
    while (plan.done.load (std::memory_order_acquire) < n)
        if (helpOnce (plan, number) != Help::worked)
            pause();

    tuneAfter (choice, std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count());
}

Player::Help Player::helpOnce (Plan& plan, uint64_t number) noexcept
{
    const auto n = (uint64_t) plan.getNumNodes();
    auto r = plan.readIndex.load (std::memory_order_acquire);

    if ((r >> 32) != (number & 0xffffffffu))
        return Help::finished;

    const auto index = r & 0xffffffffu;

    if (index >= n)
        return Help::finished;

    if (index >= plan.writeIndex.load (std::memory_order_acquire))
        return Help::waiting;

    if (! plan.readIndex.compare_exchange_weak (r, r + 1, std::memory_order_acq_rel))
        return Help::waiting;

    uint64_t slot;

    while ((slot = plan.slots[(size_t) index].load (std::memory_order_acquire)) == 0)
        pause();

    const auto node = (int) slot - 1;
    const auto started = std::chrono::steady_clock::now();
    plan.processNode (node, pieceContext);

    auto& cost = plan.order[(size_t) node]->cost;
    const auto took = std::chrono::duration<float> (std::chrono::steady_clock::now() - started).count();
    cost.store (cost.load (std::memory_order_relaxed) * 0.875f + took * 0.125f, std::memory_order_relaxed);

    for (auto d : plan.order[(size_t) node]->dependents)
        if (plan.pending[(size_t) d].fetch_sub (1, std::memory_order_acq_rel) == 1)
            plan.slots[(size_t) plan.writeIndex.fetch_add (1, std::memory_order_acq_rel)].store ((uint64_t) d + 1, std::memory_order_release);

    plan.done.fetch_add (1, std::memory_order_acq_rel);
    return Help::worked;
}

void Player::wakeWorkers() noexcept
{
    wakeups.fetch_add (1, std::memory_order_seq_cst);
    wakeups.notify_all();
}

void Player::workerLoop (int index)
{
    const NoDenormals noDenormals;
    uint64_t seen = 0;
    int realtimeBlockSize = 0;
    double realtimeRate = 0.0;
    bool isRealtime = false;

    // Real-time, woken every block, as soon as it knows how long a block is (and again if that
    // changes): checked each time round, so a worker that's yet to be handed a block is ready
    // for its first
    auto keepRealtime = [&]
    {
        if (! options.realtime)
            return;

        const auto size = specBlockSize.load (std::memory_order_acquire);
        const auto rate = specRate.load (std::memory_order_relaxed);

        if (size > 0 && rate > 0.0)
        {
            if (size != realtimeBlockSize || std::abs (rate - realtimeRate) > 0.5)
            {
                realtimeBlockSize = size;
                realtimeRate = rate;
                const bool ok = makeThisThreadRealtime ((double) size / rate);

                if (ok != isRealtime)
                    realtimeWorkers.fetch_add (ok ? 1 : -1);

                isRealtime = ok;
            }
        }
    };

    auto lastWakeups = wakeups.load (std::memory_order_seq_cst);

    while (! quit.load())
    {
        keepRealtime();
        auto number = block.load (std::memory_order_seq_cst);

        if (number == seen)
        {
            // Spin a little (blocks come every few milliseconds), then sleep until woken
            for (int i = 0; i < 4000 && number == seen; ++i)
            {
                pause();
                number = block.load (std::memory_order_acquire);
            }

            if (number == seen)
            {
                // Waits for the count to move from what it was before looking at the block
                // number, so a block started in between isn't missed
                wakeups.wait (lastWakeups, std::memory_order_seq_cst);
                lastWakeups = wakeups.load (std::memory_order_seq_cst);
                continue;
            }
        }

        seen = number;

        if (index >= helping.load (std::memory_order_relaxed))
            continue;

        workerBlock[(size_t) index].store (number);

        if (options.beforeEachBlock)
            options.beforeEachBlock();

        if (! quit.load() && block.load() == number)
            if (auto* plan = active.load (std::memory_order_acquire))
                for (;;)
                {
                    const auto h = helpOnce (*plan, number);

                    if (h == Help::finished)
                        break;

                    if (h == Help::waiting)
                        pause();
                }

        workerBlock[(size_t) index].store (0);
    }
}

} // namespace elsewhere::engine
