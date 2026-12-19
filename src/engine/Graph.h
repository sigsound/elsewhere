// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    What plays: nodes, each one running a processor (or just summing what comes in), and the
    connections between them. It's only a description, made and changed on the main thread;
    Plan::compile turns it into something the audio thread can run.

    A node sums everything connected to it, in the order the connections were made, then runs
    its processor on the result. A node can feed any number of others. Audio and MIDI travel
    together along each connection.

    A **send** is a connection with a level: the sound is scaled on its way along it, and the
    node it comes from carries on unchanged, so an aux send is a connection from the point on a
    track it's taken from (before or after the fader) to the return. A **sidechain** connection
    lands in the node's sidechain channels, after its own, where its processor can listen to it
    without it being part of the sound (its MIDI joins the node's own).
*/
class Graph
{
public:
    struct Node
    {
        int id = 0;                                 ///< any number but 0, unique in the graph
        std::shared_ptr<Processor> processor;       ///< null for a node that only sums
        int numChannels = 2;
        int sidechainChannels = 0;

        /** Match Level: the processor's output is brought back to the level of what went in,
            followed over about a second and a half, within ±24 dB. */
        bool matchLevel = false;
        /** Where Match Level says what gain it's applying, in dB (optional). */
        std::atomic<float>* matchLevelDb = nullptr;

        /** For a processor with automated controls: it's played in pieces of about 3 ms
            (128 samples at 44.1 or 48 kHz, twice that at 88.2 or 96), each given its own place
            in the song, so its controls follow their curves closely. Each piece gets the MIDI
            due in it, timed from the piece's start, and what it puts out is timed from the
            block's start again, so it lands where it was made. Only the first is told to let
            go of its notes (a jump comes at the start of a block). */
        bool finelyTimed = false;
    };

    struct Connection
    {
        int from = 0, to = 0;
        bool sidechain = false;

        /** A send's level, read once a block on the audio thread; empty for none. It glides
            to each new level over 15 ms, so moving it never clicks (see SendLevel). */
        std::function<float()> level;

        /** Called on the audio thread just before the level is read, with the block and the
            place in the song the sound along it belongs at (earlier by however late it is):
            for a level that moves with the song (an automated send). Empty for nothing. */
        std::function<void (const ProcessContext&, double seconds)> moveTo;
    };

    Node& add (Node);
    void connect (Connection);
    void connect (int from, int to)                 { connect (Connection { from, to, false, {} }); }

    /** The node whose output is the graph's. */
    void setOutput (int id)                         { output = id; }

    /** Another of the graph's outputs (a tap): a node whose sound and MIDI are handed out too,
        under a number of the graph's choosing (see Player::process). */
    void addTap (int key, int id)                   { taps.push_back ({ key, id }); }

    const std::vector<Node>& getNodes() const noexcept              { return nodes; }
    const std::vector<Connection>& getConnections() const noexcept  { return connections; }
    int getOutput() const noexcept                  { return output; }
    const std::vector<std::pair<int, int>>& getTaps() const noexcept    { return taps; }

    /** Called on the audio thread for each block the graph plays (each call of
        Player::process), before anything in it plays: for what moves along with the song once
        a block for the whole graph (its modulators). Mustn't allocate. Empty for nothing. */
    std::function<void (const ProcessContext&)> beforeEachBlock;

private:
    std::vector<Node> nodes;
    std::vector<Connection> connections;
    int output = 0;
    std::vector<std::pair<int, int>> taps;      // key, node
};

//==============================================================================
/** A send's level as Elsewhere has always worked it out: the send's fader position as a
    gain, upside down if its phase is inverted, and nothing at all while its track isn't
    heard. */
namespace SendLevel
{
    float gain (float faderPosition, bool invertPhase, bool trackHeard) noexcept;
}

//==============================================================================
/**
    A graph compiled to run: nodes in the order they can be processed, the buffers they work
    in, and the delays that line up their latencies.

    Each node's output is late by the most latency of anything feeding it plus its processor's
    own, and every input that reaches a node sooner than that is delayed to match, audio and
    MIDI alike, so everything arriving at a node lines up to the sample.

    Built on the main thread and never changed after; the Player swaps it in. Whatever has to
    carry on from one plan to the next (what's in a delay, a send's last level, Match Level's
    measurements) is shared with the plan it replaces, so a new plan picks up exactly where the
    old one left off.
*/
class Plan
{
public:
    ~Plan();

    /** Compiles a graph for a sample rate and largest block, preparing any processor that
        isn't already prepared for them. Refuses (with the reason in `error`) a graph that
        feeds back into itself, connects to a node it doesn't have, or has no output.

        `previous` is the plan this one will replace, whose carried-on state it shares, or
        null. `prepared` tracks which processors have been prepared (see Player); pass the
        same one for every plan of one player. */
    struct Prepared;
    static std::unique_ptr<Plan> compile (const Graph&, const ProcessSpec&, const Plan* previous,
                                          Prepared&, std::string& error);

    /** How late the graph's output is, in samples. */
    int getLatencySamples() const noexcept      { return latency; }

    /** How late a tap is, in samples, or -1 if the graph has none by that number. */
    int getTapLatencySamples (int key) const noexcept;

    /** Every tap's number and how late it is, in the order the graph has them. */
    std::vector<std::pair<int, int>> getTapLatencies() const;
    int getNumNodes() const noexcept            { return (int) order.size(); }
    const ProcessSpec& getSpec() const noexcept { return spec; }

    struct Prepared
    {
        /** Processors prepared so far and what for. Main thread only. */
        std::vector<std::pair<std::weak_ptr<Processor>, ProcessSpec>> list;
    };

    /** Prepares a processor unless it's already prepared for this rate and block size (as
        compile() does for each one in a graph), for whatever needs one prepared sooner, as
        a processor's latency can depend on it. */
    static void prepare (const std::shared_ptr<Processor>&, const ProcessSpec&, Prepared&);

private:
    friend class Player;
    struct Impl;
    struct NodeState;
    struct Input;
    struct DelayLine;
    struct SendState;
    struct MatchState;

    Plan();
    ProcessSpec spec;
    int latency = 0;
    std::vector<std::unique_ptr<NodeState>> order;
    int outputIndex = -1;

    struct TapIndex
    {
        int key = 0, index = -1, latency = 0;
    };

    std::vector<TapIndex> taps;
    std::function<void (const ProcessContext&)> beforeEachBlock;

    // Scheduling, per block
    std::unique_ptr<std::atomic<uint64_t>[]> slots;
    std::unique_ptr<std::atomic<int>[]> pending;
    // Each on a cache line of its own: every thread helping touches them for every node
    alignas (64) std::atomic<uint64_t> readIndex { 0 };
    alignas (64) std::atomic<uint64_t> writeIndex { 0 };
    alignas (64) std::atomic<int> done { 0 };

    // Heaviest first: each node's rank is the most work, measured as it plays, from it to the
    // output; a block starts with the nodes nothing feeds, highest rank first, so that what's
    // left at the end is light, and a thread slower than the rest can't hold the block up long
    std::vector<float> rank;
    std::vector<int> roots;
    int blocksUntilRanked = 0;
    void rankNodes() noexcept;

    void processNode (int index, const ProcessContext&) noexcept;
    static void processInPieces (NodeState&, ProcessContext&, const ProcessContext& block, double lateBy) noexcept;
};

//==============================================================================
/**
    Runs plans: on the audio thread (or the thread rendering offline), with worker threads
    helping on nodes that don't depend on each other.

    setPlan() hands a new plan over without the audio thread ever waiting; it starts at the
    next block. Old plans are deleted on the main thread (collectGarbage(), which setPlan()
    calls too), never on the audio thread. However many workers there are, the output is the
    same to the bit: every node always sums its inputs in the same order.

    Threads: the constructor, setPlan(), collectGarbage() and the destructor on the main
    thread; process() on one audio thread at a time.
*/
class Player
{
public:
    /** The threads that help the audio thread. */
    struct Workers
    {
        int count = 0;

        /** Run as real-time audio work, woken every block, as the audio thread is (for playing
            live; a render has no deadline). */
        bool realtime = false;


        /** Called on each worker as it starts on a block, before it helps (to join the audio
            device's work, say); empty for nothing. */
        std::function<void()> beforeEachBlock;

        /** Use however many of the workers play blocks fastest, tried as it goes (for a render,
            which has no deadline). On a machine with fast and slower cores, a song of a few
            heavy chains plays faster on the fast cores alone: a slow core that takes one holds
            the block up. A song of many plays faster with every core. */
        bool tune = false;
    };

    explicit Player (int numWorkers = 0);
    explicit Player (Workers);
    ~Player();

    /** How many workers the system agreed to run as real-time audio work, for tests. */
    int getNumRealtimeWorkers() const noexcept  { return realtimeWorkers.load(); }
    int getNumWorkers() const noexcept          { return (int) workers.size(); }

    /** Compiles a graph against the plan playing now (or about to), and hands it over. */
    bool setGraph (const Graph&, const ProcessSpec&, std::string& error);

    /** Hands a compiled plan over; it plays from the next block. */
    void setPlan (std::unique_ptr<Plan>);

    /** Deletes plans the audio thread has finished with. */
    void collectGarbage();

    /** The latest plan handed over (main thread). */
    const Plan* getLatestPlan() const noexcept  { return latest; }

    /** Where a tap's sound and MIDI go as a block plays. */
    struct Tap
    {
        int key = 0;
        AudioBlock audio;               ///< silence for channels the tap doesn't have
        MidiBuffer* midi = nullptr;     ///< cleared first; null for none
    };

    /** Plays a block: the graph's output into ctx.audio (silence for channels it doesn't
        have) and its MIDI into ctx.midi, if given, and each tap asked for into its own (silence
        for one the graph doesn't have). With no plan, silence. Blocks longer than the plan's
        largest are played in pieces. */
    void process (ProcessContext& ctx, Tap* taps = nullptr, int numTaps = 0) noexcept;

    /** How many plans have been swapped in and deleted, for tests. */
    int getSwapCount() const noexcept           { return swaps.load(); }
    int getDeletedCount() const noexcept        { return deleted; }

    Plan::Prepared& getPrepared() noexcept      { return prepared; }

private:
    static constexpr int retireSlots = 8;

    std::atomic<Plan*> next { nullptr }, active { nullptr };
    std::atomic<Plan*> retired[retireSlots] {};
    std::atomic<uint64_t> retiredAt[retireSlots] {};
    const Plan* latest = nullptr;
    Plan::Prepared prepared;
    int deleted = 0;
    std::atomic<int> swaps { 0 };

    // Workers
    Workers options;
    std::atomic<int> realtimeWorkers { 0 };
    std::atomic<int> specBlockSize { 0 };       // the latest plan's, for the workers to be real-time to
    std::atomic<double> specRate { 0.0 };
    std::vector<std::thread> workers;
    std::unique_ptr<std::atomic<uint64_t>[]> workerBlock;   // the block each worker is in, 0 when idle
    alignas (64) std::atomic<uint64_t> block { 0 };
    std::atomic<bool> quit { false };

    // Counted up for each block and whenever the workers have something to look at (a new
    // block size, quitting): idle workers wait on it, so none can miss a block and sleep through
    // it. Notifying it doesn't wait for anything, and does nothing when no worker's waiting.
    alignas (64) std::atomic<uint32_t> wakeups { 0 };
    void wakeWorkers() noexcept;

    // How many workers help with blocks (the rest sit them out), and, with tune, the trial
    // that picks it (audio thread only): blocks take turns between every worker, as many as the
    // fast cores hold, one, and none (a small song can be quicker on one thread than shared),
    // any clearly slower dropped early, and the fastest kept until the next trial
    std::atomic<int> helping { 1 << 30 };

    struct Tuning
    {
        static constexpr int most = 4;
        int counts[most] {};        // most workers first
        double seconds[most] {};
        int tried[most] {};         // blocks each has played in this trial
        bool dropped[most] {};      // clearly slower early on, so not tried again this time
        int numCounts = 1;
        int blocks = 0, next = 0;   // since the trial started, and whose turn it is
        bool trying = false;
    };

    Tuning tuning;
    void tuneBefore (int& choice) noexcept;
    void tuneAfter (int choice, double seconds) noexcept;

    enum class Help { worked, waiting, finished };

    void processPiece (Plan&, const ProcessContext&) noexcept;
    void workerLoop (int index);
    Help helpOnce (Plan&, uint64_t blockNumber) noexcept;
    ProcessContext pieceContext;    // the piece being played; read only by whoever has taken one of its nodes
};

} // namespace elsewhere::engine
