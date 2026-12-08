// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongGraph.h"

#include <algorithm>
#include <climits>
#include <map>
#include <optional>
#include <set>
#include <unordered_set>

namespace elsewhere::engine
{
namespace
{
    /** A device on a track that isn't heard: passed by, though its lateness still counts. */
    struct PassedBy : Processor
    {
        explicit PassedBy (int l) : latency (l) {}
        int getLatencySamples() const override  { return latency; }
        int latency;
    };

    /** A track that isn't heard. */
    struct Silence : Processor
    {
        void process (ProcessContext& ctx) override
        {
            for (int c = 0; c < ctx.audio.numChannels; ++c)
                std::fill (ctx.audio.channel (c), ctx.audio.channel (c) + ctx.numSamples, 0.0f);

            if (ctx.midi != nullptr)
                ctx.midi->clear();
        }
    };

    /** A mono sound in both channels, for a device that takes two. */
    struct Widen : Processor
    {
        void process (ProcessContext& ctx) override
        {
            if (ctx.audio.numChannels >= 2)
                std::copy (ctx.audio.channel (0), ctx.audio.channel (0) + ctx.numSamples, ctx.audio.channel (1));
        }
    };

    //==============================================================================
    /**
        The song's wiring as a tree of steps, worked on (sends found for their returns, sums
        within sums taken as one, late inputs delayed) in the same order songs always have
        been, so the sums end up in the same order, before it becomes a Graph.
    */
    struct Step
    {
        enum class Kind
        {
            clips,      // a track's clips
            gate,       // a processor a track's clips play through on their own
            source,     // something played live into a track: a processor making its own sound
            device,     // a device (passed by on a track that isn't heard)
            pass,       // passes its input on as it is
            silence,    // a track that isn't heard
            send,       // an aux send: passes its input on, and is found by its bus's returns
            receive,    // an aux return: its input, and what's sent to its bus
            sum,        // its inputs added together, in order
            gain,       // a send's sound on its way to a return, at the send's level
            delay,      // its input, late by a number of samples
            widen,      // a mono input copied to both channels, for a stereo device
            outputs     // every output the graph has, its inputs (never a node of its own)
        };

        Kind kind = Kind::pass;
        Step* input = nullptr;
        std::vector<Step*> inputs;              // a sum's

        const Song::Device* device = nullptr;
        bool heard = true;
        int ownLatency = 0;
        std::shared_ptr<Clips> clips;
        std::shared_ptr<Session::Switch> session;
        std::shared_ptr<Processor> processor;   // a gate's or source's
        int sourceChannels = 0;                 // a source's
        int bus = 0;
        enum class Bus { aux, track, key };     // a send's or return's: an aux bus, or (numbered by a track's id) one track played into another, or a track keying a device
        Bus busKind = Bus::aux;
        bool key = false;                       // one of a join's inputs that goes to its device's sidechain
        bool join = false;                      // a sum into a device with a key input: what joins there, its key into the device's sidechain
        std::function<float()> level;
        std::function<void (const ProcessContext&, double)> moveTo;     // a send's
        bool receiveWired = false;
        int delay = 0;

        std::optional<int> knownLatency;        // a sum remembers its lateness once asked

        std::vector<Step*> directInputs() const
        {
            if (kind == Kind::sum || kind == Kind::outputs)     return inputs;
            if (kind == Kind::clips || kind == Kind::source)    return {};
            if (input != nullptr)       return { input };
            return {};
        }
    };

    /** How many channels a step's sound has. */
    int channelsOf (const Step& s)
    {
        switch (s.kind)
        {
        case Step::Kind::clips:     return s.session != nullptr ? s.session->getNumChannels()
                                                                : (s.clips != nullptr ? s.clips->getNumChannels() : 0);
        case Step::Kind::gate:      return channelsOf (*s.input);
        case Step::Kind::source:    return s.sourceChannels;
        case Step::Kind::device:
            case Step::Kind::widen:     return 2;
        case Step::Kind::receive:   return s.input != nullptr ? channelsOf (*s.input) : 0;
        case Step::Kind::sum:
        {
            int c = 0;

            for (auto* in : s.inputs)
            c = std::max (c, channelsOf (*in));

            return c;
        }
        case Step::Kind::pass:
        case Step::Kind::silence:
        case Step::Kind::send:
        case Step::Kind::gain:
        case Step::Kind::delay:     return channelsOf (*s.input);
        case Step::Kind::outputs:   return 0;
        }

        return 0;
    }

    struct Builder
    {
        const Song& song;
        ProcessSpec spec;
        Plan::Prepared* prepared = nullptr;
        std::vector<std::unique_ptr<Step>> steps;
        std::map<int, const Song::Track*> tracks;
        std::string error;

        std::set<int> playedIntoOthers;         // tracks another plays live
        std::set<int> keyingOthers;             // tracks keying a device

        explicit Builder (const Song& s) : song (s)
        {
            for (auto& t : song.tracks)
            {
                tracks[t.id] = &t;

                for (auto& in : t.liveInputs)
                    if (in.fromTrack != 0)
                        playedIntoOthers.insert (in.fromTrack);

                for (auto& d : t.devices)
                    if (d.keyFrom != 0)
                        keyingOthers.insert (d.keyFrom);
            }

            for (auto& d : song.output)
                if (d.keyFrom != 0)
                    keyingOthers.insert (d.keyFrom);
        }

        Step* make (Step::Kind k, Step* input = nullptr)
        {
            steps.push_back (std::make_unique<Step>());
            steps.back()->kind = k;
            steps.back()->input = input;
            return steps.back().get();
        }

        //==============================================================================
        /** How late a step's output is. A sum works it out once and remembers it, even if
            what feeds it changes later (as it always has). */
        static int latencyOf (Step& s)
        {
            switch (s.kind)
            {
                case Step::Kind::clips:
                case Step::Kind::source:    return 0;
                case Step::Kind::device:    return std::max (0, latencyOf (*s.input) + s.ownLatency);
                case Step::Kind::delay:     return latencyOf (*s.input) + s.delay;
                case Step::Kind::receive:   return s.input != nullptr ? std::max (0, latencyOf (*s.input)) : 0;
                case Step::Kind::sum:
                {
                    if (s.knownLatency)
                        return *s.knownLatency;

                    int l = s.inputs.empty() ? 0 : INT_MIN;

                    for (auto* in : s.inputs)
                        l = std::max (l, latencyOf (*in));

                    s.knownLatency = l;
                    return l;
                }
                case Step::Kind::pass:
                case Step::Kind::gate:
                case Step::Kind::silence:
                case Step::Kind::send:
                case Step::Kind::gain:
                case Step::Kind::widen:     return latencyOf (*s.input);
            }

            return 0;
        }

        /** The same, worked out afresh all the way through. */
        static int freshLatencyOf (const Step& s)
        {
            switch (s.kind)
            {
                case Step::Kind::sum:
                {
                    int l = s.inputs.empty() ? 0 : INT_MIN;

                    for (auto* in : s.inputs)
                        l = std::max (l, freshLatencyOf (*in));

                    return l;
                }
                case Step::Kind::clips:
                case Step::Kind::source:    return 0;
                case Step::Kind::device:    return std::max (0, freshLatencyOf (*s.input) + s.ownLatency);
                case Step::Kind::delay:     return freshLatencyOf (*s.input) + s.delay;
                case Step::Kind::receive:   return s.input != nullptr ? std::max (0, freshLatencyOf (*s.input)) : 0;
                case Step::Kind::pass:
                case Step::Kind::gate:
                case Step::Kind::silence:
                case Step::Kind::send:
                case Step::Kind::gain:
                case Step::Kind::widen:     return freshLatencyOf (*s.input);
            }

            return 0;
        }

        //==============================================================================
        const Song::Track* trackWithId (int id) const
        {
            auto i = tracks.find (id);
            return i != tracks.end() ? i->second : nullptr;
        }

        bool isPartOfSubmix (const Song::Track& t) const
        {
            for (auto* f = trackWithId (t.folder); f != nullptr; f = trackWithId (f->folder))
                if (f->kind == Song::Track::Kind::folder && f->submix)
                    return true;

            return false;
        }

        bool isInside (const Song::Track& t, const Song::Track& folder) const
        {
            for (auto* f = trackWithId (t.folder); f != nullptr; f = trackWithId (f->folder))
                if (f == &folder)
                    return true;

            return false;
        }

        /** Whether a track has sound to send anywhere: every track that plays clips does, and a
            submix folder with any such track inside it. */
        bool hasOutput (const Song::Track& t) const
        {
            if (t.kind == Song::Track::Kind::audio)
                return true;

            if (! t.submix)
                return false;

            for (auto& other : song.tracks)
                if (other.kind == Song::Track::Kind::audio && isInside (other, t))
                    return true;

            return false;
        }

        //==============================================================================
        Step* devicesOf (const std::vector<Song::Device>& devices, bool heard, Step* node)
        {
            for (auto& d : devices)
            {
                if (d.kind == Song::Device::Kind::send)
                {
                    auto* s = make (Step::Kind::send, node);
                    s->bus = d.bus;
                    s->level = d.level;
                    s->moveTo = d.moveTo;
                    node = s;
                }
                else if (d.kind == Song::Device::Kind::receive)
                {
                    auto* r = make (Step::Kind::receive, node);
                    r->bus = d.bus;
                    node = r;
                }
                else
                {
                    if (d.processor == nullptr)
                        continue;

                    // Asking how late what comes in is (as setting a device up always has)
                    // is when a sum first works out its own
                    latencyOf (*node);

                    // A mono sound is copied to both channels for a device, which takes two
                    if (const auto channels = channelsOf (*node); channels > 0 && channels < 2)
                        node = make (Step::Kind::widen, node);

                    // Keyed by another track: its key joins what comes in, into the device's
                    // sidechain, and the join works out how late it is as the device is set up
                    // (before the key's wired, as it always has)
                    if (d.keyFrom != 0)
                    {
                        auto* key = make (Step::Kind::receive);
                        key->bus = d.keyFrom;
                        key->busKind = Step::Bus::key;
                        key->key = true;

                        auto* join = make (Step::Kind::sum);
                        join->join = true;
                        join->inputs = { node, key };
                        node = join;
                        latencyOf (*node);
                    }

                    Plan::prepare (d.processor, spec, *prepared);

                    auto* p = make (Step::Kind::device, node);
                    p->device = &d;
                    p->heard = heard;
                    p->ownLatency = d.processor->getLatencySamples();
                    node = p;
                }
            }

            return node;
        }

        Step* silencedUnless (bool heard, Step* node)
        {
            return make (heard ? Step::Kind::pass : Step::Kind::silence, node);
        }

        Step* nodeForTrack (const Song::Track& t)
        {
            if (t.kind == Song::Track::Kind::audio)
            {
                if (! t.plays || isPartOfSubmix (t))
                    return nullptr;

                return nodeForAudioTrack (t);
            }

            if (! t.submix || isPartOfSubmix (t) || ! hasOutput (t))
                return nullptr;

            return nodeForSubmix (t);
        }

        Step* nodeForAudioTrack (const Song::Track& t)
        {
            // Its clips, silenced if it isn't heard (unless it keeps playing)
            const bool plays = t.heard || t.keepsPlaying;
            auto* clips = make (Step::Kind::clips);
            clips->clips = t.clips;
            clips->session = t.session;
            Step* node = silencedUnless (plays, clips);

            // What its clips play through on their own, then what's played live into it
            if (t.clipsGate != nullptr)
            {
                node = make (Step::Kind::gate, node);
                node->processor = t.clipsGate;
            }

            if (! t.liveInputs.empty())
            {
                auto* sum = make (Step::Kind::sum);
                sum->inputs.push_back (node);

                for (auto& in : t.liveInputs)
                {
                    if (in.fromTrack != 0)
                    {
                        // Another track: what it sends, as a return gets it
                        auto* r = make (Step::Kind::receive);
                        r->bus = in.fromTrack;
                        r->busKind = Step::Bus::track;
                        sum->inputs.push_back (in.monitored ? r : make (Step::Kind::silence, r));
                        continue;
                    }

                    auto* source = make (Step::Kind::source);
                    source->processor = in.processor;
                    source->sourceChannels = in.channels;
                    sum->inputs.push_back (source);
                }

                node = sum;
            }

            // Tracks sending their sound to this one: tracks playing clips, then submix folders
            std::vector<const Song::Track*> inputs;

            for (auto& other : song.tracks)
                if (other.kind == Song::Track::Kind::audio && ! isPartOfSubmix (other) && &other != &t && other.output == t.id)
                    inputs.push_back (&other);

            for (auto& other : song.tracks)
                if (other.kind == Song::Track::Kind::folder && ! isPartOfSubmix (other) && hasOutput (other) && other.output == t.id)
                    inputs.push_back (&other);

            if (! inputs.empty())
            {
                auto* sum = make (Step::Kind::sum);
                sum->inputs.push_back (node);

                for (auto* in : inputs)
                    if (auto* n = nodeForTrack (*in))
                        sum->inputs.push_back (n);

                node = sum;
            }

            node = devicesOf (t.devices, plays, node);

            // Sent on to the devices it keys, before it's muted, as it always has been
            if (keyingOthers.count (t.id) != 0)
            {
                node = make (Step::Kind::send, node);
                node->bus = t.id;
                node->busKind = Step::Bus::key;
            }

            node = silencedUnless (t.heard, node);

            // Sent on, as it is, to the tracks it's played into
            if (playedIntoOthers.count (t.id) != 0)
            {
                node = make (Step::Kind::send, node);
                node->bus = t.id;
                node->busKind = Step::Bus::track;
            }

            return node;
        }

        Step* nodeForSubmix (const Song::Track& folder)
        {
            std::vector<const Song::Track*> audio, folders;

            for (auto& t : song.tracks)
            {
                if (t.folder != folder.id)
                    continue;

                (t.kind == Song::Track::Kind::audio ? audio : folders).push_back (&t);
            }

            if (audio.empty() && folders.empty())
                return nullptr;

            auto* sum = make (Step::Kind::sum);

            // Folders inside it first: a submix in its own right, or the tracks directly in it
            for (auto* f : folders)
            {
                if (! f->plays)
                    continue;

                if (f->submix)
                {
                    if (auto* n = nodeForSubmix (*f))
                        sum->inputs.push_back (n);
                }
                else
                {
                    for (auto& t : song.tracks)
                        if (t.folder == f->id && t.kind == Song::Track::Kind::audio)
                            sum->inputs.push_back (nodeForAudioTrack (t));
                }
            }

            // Then the tracks directly in it
            for (auto* t : audio)
                if (t->plays)
                    sum->inputs.push_back (nodeForAudioTrack (*t));

            if (sum->inputs.empty())
                return nullptr;

            auto* node = devicesOf (folder.devices, folder.heard || folder.keepsPlaying, sum);
            return silencedUnless (folder.heard, node);
        }

        Step* nodeForSong()
        {
            auto* sum = make (Step::Kind::sum);

            for (auto& t : song.tracks)
            {
                if (! hasOutput (t) || trackWithId (t.output) != nullptr || t.otherOutput != 0)
                    continue;

                if (auto* n = nodeForTrack (t))
                    sum->inputs.push_back (n);
            }

            return devicesOf (song.output, true, sum);
        }

        /** The other outputs the song's tracks go to, in order, each with what's sent there. */
        std::vector<std::pair<int, Step*>> nodesForOtherOutputs()
        {
            std::vector<std::pair<int, Step*>> outputs;

            for (auto& t : song.tracks)
            {
                if (! hasOutput (t) || trackWithId (t.output) != nullptr || t.otherOutput == 0)
                    continue;

                auto* n = nodeForTrack (t);

                if (n == nullptr)
                    continue;

                auto o = std::find_if (outputs.begin(), outputs.end(), [&] (auto& p) { return p.first == t.otherOutput; });

                if (o == outputs.end())
                    o = outputs.insert (std::upper_bound (outputs.begin(), outputs.end(), t.otherOutput,
                                                          [] (int k, auto& p) { return k < p.first; }),
                                        { t.otherOutput, make (Step::Kind::sum) });

                o->second->inputs.push_back (n);
            }

            return outputs;
        }

        //==============================================================================
        static std::vector<Step*> postOrder (Step& root)
        {
            std::vector<Step*> order;
            std::unordered_set<Step*> visited;

            std::function<void (Step&)> visit = [&] (Step& s)
            {
                if (! visited.insert (&s).second)
                    return;

                for (auto* in : s.directInputs())
                    visit (*in);

                order.push_back (&s);
            };

            visit (root);
            return order;
        }

        static bool reaches (Step& from, const Step& target)
        {
            std::unordered_set<Step*> visited;
            std::function<bool (Step&)> visit = [&] (Step& s)
            {
                if (&s == &target)
                    return true;

                if (! visited.insert (&s).second)
                    return false;

                for (auto* in : s.directInputs())
                    if (visit (*in))
                        return true;

                return false;
            };

            return visit (from);
        }

        enum class Changed { nothing, wiring, stepsRemoved };

        /** Sums within a sum are taken into it: their inputs go on the end. */
        bool takeInSums (Step& sum)
        {
            std::vector<Step*> added, removed;

            for (auto* in : sum.inputs)
            {
                if (in->kind == Step::Kind::sum)
                {
                    added.insert (added.end(), in->inputs.begin(), in->inputs.end());
                    removed.push_back (in);
                }
            }

            if (removed.empty())
                return false;

            sum.inputs.insert (sum.inputs.end(), added.begin(), added.end());
            sum.inputs.erase (std::remove_if (sum.inputs.begin(), sum.inputs.end(),
                                              [&] (Step* s) { return std::find (removed.begin(), removed.end(), s) != removed.end(); }),
                              sum.inputs.end());
            return true;
        }

        /** Inputs that arrive sooner than the latest are delayed to match, and go on the end. */
        bool delayEarlyInputs (Step& sum)
        {
            const auto latest = latencyOf (sum);
            std::vector<Step*> delayed;

            for (auto& in : sum.inputs)
            {
                const auto l = latencyOf (*in);
                const auto toAdd = latest - l;

                if (toAdd <= 0)
                    continue;

                auto* d = make (Step::Kind::delay, in);
                d->delay = toAdd;
                d->key = in->key;
                delayed.push_back (d);
                in = nullptr;
                sum.knownLatency.reset();
            }

            if (delayed.empty())
                return false;

            sum.inputs.insert (sum.inputs.end(), delayed.begin(), delayed.end());
            sum.inputs.erase (std::remove (sum.inputs.begin(), sum.inputs.end(), nullptr), sum.inputs.end());
            return true;
        }

        /** A return gets what's sent to its bus: its own input first, then each send, the
            latest first. A send fed by the return itself is left out. */
        void wireReturn (Step& r, const std::vector<Step*>& all)
        {
            std::vector<Step*> sends;

            for (auto* s : all)
                if (s->kind == Step::Kind::send && s->bus == r.bus && s->busKind == r.busKind)
                    sends.push_back (s);

            sends.erase (std::remove_if (sends.begin(), sends.end(), [&] (Step* s) { return reaches (*s, r); }), sends.end());

            if (! sends.empty())
            {
                latencyOf (r);

                auto* sum = make (Step::Kind::sum);

                if (r.input != nullptr)
                    sum->inputs.push_back (r.input);

                for (auto i = sends.size(); i-- > 0;)
                {
                    auto* g = make (Step::Kind::gain, sends[i]);
                    g->level = sends[i]->level;
                    g->moveTo = sends[i]->moveTo;
                    sum->inputs.push_back (g);
                }

                r.input = sum;
            }

            r.receiveWired = true;
        }

        void workOn (Step& root)
        {
            for (;;)
            {
                bool again = false;
                const auto all = postOrder (root);

                for (auto* s : all)
                {
                    auto changed = Changed::nothing;

                    if (s->kind == Step::Kind::sum)
                    {
                        const bool tookIn = takeInSums (*s);
                        const bool delayed = delayEarlyInputs (*s);
                        changed = tookIn ? Changed::stepsRemoved : (delayed ? Changed::wiring : Changed::nothing);
                    }
                    else if (s->kind == Step::Kind::receive && ! s->receiveWired)
                    {
                        wireReturn (*s, all);
                        changed = Changed::wiring;
                    }

                    if (changed == Changed::nothing)
                        continue;

                    again = true;

                    if (changed == Changed::stepsRemoved)
                        break;
                }

                if (! again)
                    return;
            }
        }

        /** Whether every sum's remembered lateness is still right, so everything lines up. */
        bool linesUp (Step& root)
        {
            for (auto* s : postOrder (root))
                if (s->kind == Step::Kind::sum && s->knownLatency && *s->knownLatency != freshLatencyOf (*s))
                    return false;

            return true;
        }

        //==============================================================================
        Graph graph;
        std::map<Step*, int> ids;
        int nextId = 1;

        Graph::Node& addNode (std::shared_ptr<Processor> p, int channels)
        {
            Graph::Node n;
            n.id = nextId++;
            n.processor = std::move (p);
            n.numChannels = channels;
            return graph.add (std::move (n));
        }

        void connectInto (Step& s, int target)
        {
            if (s.kind == Step::Kind::gain)
                graph.connect (Graph::Connection { idOf (*s.input), target, false, s.level, s.moveTo });
            else
                graph.connect (idOf (s), target);
        }

        int idOf (Step& s)
        {
            if (auto i = ids.find (&s); i != ids.end())
                return i->second;

            int id = 0;

            switch (s.kind)
            {
                case Step::Kind::clips:
                    id = s.session != nullptr ? addNode (s.session, channelsOf (s)).id
                                              : addNode (s.clips, channelsOf (s)).id;
                    break;

                case Step::Kind::device:
                {
                    // Keyed, what joins it comes straight in, its key into its sidechain
                    const bool keyed = s.input->kind == Step::Kind::sum && s.input->join;
                    std::vector<std::pair<Step*, int>> joined;

                    if (keyed)
                        for (auto* in : s.input->inputs)
                            joined.emplace_back (in, in->kind == Step::Kind::gain ? idOf (*in->input) : idOf (*in));

                    const auto in = keyed ? 0 : idOf (*s.input);
                    Graph::Node* n = nullptr;

                    if (s.heard)
                    {
                        n = &addNode (s.device->processor, 2);
                        n->matchLevel = s.device->matchLevel;
                        n->matchLevelDb = s.device->matchLevelDb;
                        n->finelyTimed = s.device->finelyTimed;
                    }
                    else
                    {
                        n = &addNode (std::make_shared<PassedBy> (s.ownLatency), 2);
                    }

                    id = n->id;

                    if (! keyed)
                    {
                        graph.connect (in, id);
                        break;
                    }

                    n->sidechainChannels = s.device->keyChannels;

                    for (auto& [step, from] : joined)
                    {
                        if (step->key)
                            graph.connect (Graph::Connection { from, id, true });
                        else
                            connectInto (*step, id);
                    }

                    break;
                }

                case Step::Kind::gate:
                    id = addNode (s.processor, channelsOf (s)).id;
                    connectInto (*s.input, id);
                    break;

                case Step::Kind::source:
                    id = addNode (s.processor, channelsOf (s)).id;
                    break;

                case Step::Kind::silence:
                    id = addNode (std::make_shared<Silence>(), channelsOf (*s.input)).id;
                    connectInto (*s.input, id);
                    break;

                case Step::Kind::delay:
                    id = addNode (std::make_shared<Delay> (s.delay), channelsOf (*s.input)).id;
                    connectInto (*s.input, id);
                    break;

                case Step::Kind::widen:
                    id = addNode (std::make_shared<Widen>(), 2).id;
                    connectInto (*s.input, id);
                    break;

                case Step::Kind::receive:
                    id = s.input != nullptr ? idOf (*s.input) : addNode ({}, 0).id;
                    break;

                case Step::Kind::sum:
                    id = addNode ({}, channelsOf (s)).id;

                    for (auto* in : s.inputs)
                        connectInto (*in, id);

                    break;

                case Step::Kind::pass:
                case Step::Kind::send:
                case Step::Kind::gain:
                    id = idOf (*s.input);
                    break;
            }

            ids[&s] = id;
            return id;
        }
    };
}

//==============================================================================
std::unique_ptr<Graph> SongGraph::build (const Song& song, const ProcessSpec& spec, Plan::Prepared& prepared, std::string& error)
{
    error.clear();

    for (auto& t : song.tracks)
    {
        if (t.id == 0)
        {
            error = "a track has no id";
            return {};
        }
    }

    Builder b (song);
    b.spec = spec;
    b.prepared = &prepared;
    auto* main = b.nodeForSong();
    const auto others = b.nodesForOtherOutputs();

    // Everything is worked on together (a track going to another output can still send to a
    // return on the song's), from one step above every output
    auto* root = main;

    if (! others.empty())
    {
        root = b.make (Step::Kind::outputs);
        root->inputs.push_back (main);

        for (auto& o : others)
            root->inputs.push_back (o.second);
    }

    b.workOn (*root);

    if (! b.linesUp (*root))
    {
        error = "what's late in this song doesn't line up the way it always has";
        return {};
    }

    if (root->kind == Step::Kind::outputs)
    {
        b.graph.setOutput (b.idOf (*root->inputs[0]));

        for (size_t i = 0; i < others.size(); ++i)
            b.graph.addTap (others[i].first, b.idOf (*root->inputs[i + 1]));
    }
    else
    {
        b.graph.setOutput (b.idOf (*root));
    }

    return std::make_unique<Graph> (std::move (b.graph));
}

//==============================================================================
Delay::Delay (int samples) : delay (std::max (0, samples))
{
    pending.reserve (512, 4096);
    spare.reserve (512, 4096);
}

void Delay::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    rings.assign (8, std::vector<float> ((size_t) delay + (size_t) spec.maxBlockSize, 0.0f));
    writePos = 0;
    pending.clear();
}

void Delay::reset()
{
    for (auto& r : rings)
        std::fill (r.begin(), r.end(), 0.0f);

    pending.clear();
}

void Delay::process (ProcessContext& ctx)
{
    const auto numSamples = ctx.numSamples;
    const auto size = (int) (rings.empty() ? 0 : rings[0].size());

    if (size > 0)
    {
        for (int c = 0; c < std::min (ctx.audio.numChannels, (int) rings.size()); ++c)
        {
            auto& ring = rings[(size_t) c];
            auto* d = ctx.audio.channel (c);
            int w = writePos, r = writePos - delay;

            if (r < 0)
                r += size;

            for (int i = 0; i < numSamples; ++i)
            {
                ring[(size_t) w] = d[i];
                d[i] = ring[(size_t) r];

                if (++w == size) w = 0;
                if (++r == size) r = 0;
            }
        }

        writePos = (writePos + numSamples) % size;
    }

    if (ctx.midi == nullptr)
        return;

    auto& midi = *ctx.midi;
    const auto blockSeconds = (double) numSamples / sampleRate;
    pending.append (midi, (double) delay / sampleRate);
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

} // namespace elsewhere::engine
