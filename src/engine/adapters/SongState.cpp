// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongState.h"
#include "EditHistory.h"
#include "../SongEdits.h"

namespace elsewhere::engine
{
namespace
{
    std::atomic<int> mirrorsMade { 0 }, routingsMade { 0 };

    /** What's kept for a song: a mirror (if the engine's history hasn't one), and its routing
        as it was after so many changes. */
    struct Kept
    {
        juce::ValueTree state;
        std::shared_ptr<ValueTreeMirror> mirror;
        const ValueTreeMirror* routedFrom = nullptr;
        size_t routedAt = 0;
        std::shared_ptr<const song::Routing> routing;
    };

    std::map<const te::Edit*, std::unique_ptr<Kept>>& kept()
    {
        static std::map<const te::Edit*, std::unique_ptr<Kept>> k;
        return k;
    }

    Kept& keptFor (const te::Edit& edit)
    {
        auto& all = kept();
        auto& k = all[&edit];

        // A new song (or another where a closed one was): start again, and let go of songs closed
        if (k == nullptr || k->state != edit.state)
        {
            k = std::make_unique<Kept>();
            k->state = edit.state;

            for (auto i = all.begin(); i != all.end();)
                i = i->first != &edit && i->second->state.getReferenceCount() <= 1 ? all.erase (i) : std::next (i);
        }

        return *k;
    }
}

std::shared_ptr<ValueTreeMirror> songMirrorOf (te::Edit& edit)
{
    auto& k = keptFor (edit);

    if (k.mirror == nullptr)
    {
        k.mirror = std::make_shared<ValueTreeMirror> (edit.state);
        ++mirrorsMade;
    }

    return k.mirror;
}

const ValueTreeMirror& mirrorOf (te::Edit& edit)
{
    return *songMirrorOf (edit);
}

const Node& songOf (te::Edit& edit)                 { return mirrorOf (edit).tree().root(); }
namespace
{
    std::atomic<int64_t> braceReads { 0 }, braceDifferences { 0 };
}

juce::String& lastBraceDifference();

song::LoopBrace loopBraceOf (te::Edit& edit)
{
    const auto ours = song::loopBraceOf (songOf (edit));
    auto& tc = edit.getTransport();
    const auto loop = tc.getLoopRange();
    const song::LoopBrace theirs { tc.looping.get(), edit.recordingPunchInOut.get(), loop.getStart().inSeconds(), loop.getEnd().inSeconds() };
    braceReads.fetch_add (1, std::memory_order_relaxed);

    // (to within a nanosecond: the song keeps each point as written, to 15 or 16 figures, as
    // the file does; Tracktion keeps the number it was given)
    auto near = [] (double a, double b) { return std::abs (a - b) <= 1.0e-9; };

    if (ours.looping != theirs.looping || ours.punching != theirs.punching || ! near (ours.start, theirs.start) || ! near (ours.end, theirs.end))
    {
        braceDifferences.fetch_add (1, std::memory_order_relaxed);
        auto say = [] (const song::LoopBrace& b)
        {
            return juce::String (b.looping ? "looping " : "") + (b.punching ? "punching " : "") + juce::String (b.start, 17) + " to " + juce::String (b.end, 17);
        };

        lastBraceDifference() = say (ours) + " against Tracktion's " + say (theirs) + " in " + edit.getName();
    }

    return ours;
}

std::pair<int64_t, int64_t> getLoopBraceReads() noexcept    { return { braceReads.load(), braceDifferences.load() }; }

namespace
{
    std::atomic<int64_t> putReads { 0 }, putDifferences { 0 };
}

double putPositionOf (te::Edit& edit)
{
    const auto ours = song::putPositionOf (songOf (edit));
    putReads.fetch_add (1, std::memory_order_relaxed);

    // (to within a nanosecond, as the brace; with Tracktion's tree, which its move reads, as
    // its cached position catches up only after the move that changes it has started)
    const double theirs = edit.getTransport().state.getProperty (te::IDs::position);

    if (std::abs (ours - theirs) > 1.0e-9)
        putDifferences.fetch_add (1, std::memory_order_relaxed);

    return ours;
}

std::pair<int64_t, int64_t> getPutPositionReads() noexcept  { return { putReads.load(), putDifferences.load() }; }
juce::String& lastBraceDifference()                         { static juce::String s; return s; }

Tree& songTreeOf (te::Edit& edit)                   { return const_cast<Tree&> (mirrorOf (edit).tree()); }  // (the mirror's tree is changed only by its source)
const Node* nodeOf (const te::Track& t)             { return mirrorOf (t.edit).nodeFor (t.state); }
const Node* nodeOf (const te::Clip& c)              { return mirrorOf (c.edit).nodeFor (c.state); }
const Node* nodeOf (te::Edit& e, const juce::ValueTree& v) { return mirrorOf (e).nodeFor (v); }

std::shared_ptr<const song::Routing> routingOf (te::Edit& edit)
{
    auto& mirror = mirrorOf (edit);
    auto& k = keptFor (edit);

    if (k.routing == nullptr || k.routedFrom != &mirror || k.routedAt != mirror.numOps())
    {
        k.routing = std::make_shared<const song::Routing> (mirror.tree().root());
        k.routedFrom = &mirror;
        k.routedAt = mirror.numOps();
        ++routingsMade;
    }

    return k.routing;
}

int getNumSongMirrorsMade() noexcept    { return mirrorsMade.load(); }
int getNumRoutingsMade() noexcept       { return routingsMade.load(); }

//==============================================================================
namespace
{
    template <typename Fn>
    bool askRouting (const te::Track& t, Fn&& fn)
    {
        auto& edit = t.edit;
        auto* node = nodeOf (t);
        return node != nullptr && fn (*routingOf (edit), *node);
    }
}

bool isMuted (const te::Track& t, bool including)
{
    return askRouting (t, [including] (const song::Routing& r, const Node& n) { return r.isMuted (n, including); });
}

bool isSoloed (const te::Track& t, bool including)
{
    return askRouting (t, [including] (const song::Routing& r, const Node& n) { return r.isSoloed (n, including); });
}

bool isSoloIsolated (const te::Track& t, bool including)
{
    return askRouting (t, [including] (const song::Routing& r, const Node& n) { return r.isSoloIsolated (n, including); });
}

bool isPartOfSubmix (const te::Track& t)
{
    return askRouting (t, [] (const song::Routing& r, const Node& n) { return r.isPartOfSubmix (n); });
}

int returnBusOf (const te::Track& t)
{
    auto* node = nodeOf (t);
    return node != nullptr ? song::returnBus (*node) : -1;
}

} // namespace elsewhere::engine
