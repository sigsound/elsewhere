// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongTempo.h"
#include "EditSongWriter.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine
{
namespace
{
    std::atomic<int> numMade { 0 };

    bool aboutTempo (const juce::ValueTree& v)
    {
        for (auto t = v; t.isValid(); t = t.getParent())
            if (t.hasType ("TEMPOSEQUENCE") || t.hasType ("PITCHSEQUENCE"))
                return true;

        return false;
    }

    /** One song's tempo, made again when its tempo or key changes. */
    struct Kept final : private juce::ValueTree::Listener
    {
        explicit Kept (const juce::ValueTree& s) : state (s)    { state.addListener (this); }
        ~Kept() override                                        { state.removeListener (this); }

        std::shared_ptr<const TempoMap> get()
        {
            if (map == nullptr)
            {
                auto song = std::make_unique<Node> ("EDIT");

                for (auto type : { "TEMPOSEQUENCE", "PITCHSEQUENCE" })
                    if (auto c = state.getChildWithName (type); c.isValid())
                        song->insert (toNode (c));

                map = std::make_shared<const TempoMap> (TempoMap::fromSong (*song));
                ++numMade;
            }

            return map;
        }

        juce::ValueTree state;
        std::shared_ptr<const TempoMap> map;

    private:
        void changed (const juce::ValueTree& v)     { if (map != nullptr && aboutTempo (v)) map = nullptr; }

        void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier&) override   { changed (v); }
        void valueTreeChildAdded (juce::ValueTree& p, juce::ValueTree& c) override            { changed (p); changed (c); }
        void valueTreeChildRemoved (juce::ValueTree& p, juce::ValueTree& c, int) override     { changed (p); if (map != nullptr && aboutTempo (c)) map = nullptr; }
        void valueTreeChildOrderChanged (juce::ValueTree& p, int, int) override               { changed (p); }
        void valueTreeRedirected (juce::ValueTree&) override                                  { map = nullptr; }
    };

    std::map<const te::Edit*, std::unique_ptr<Kept>>& kept()
    {
        static std::map<const te::Edit*, std::unique_ptr<Kept>> k;
        return k;
    }
}

std::shared_ptr<const TempoMap> tempoOf (const te::Edit& edit)
{
    auto& all = kept();
    auto& k = all[&edit];

    // A new song (or another where a closed one was): start again, and let go of songs closed
    if (k == nullptr || k->state != edit.state)
    {
        k = std::make_unique<Kept> (edit.state);

        for (auto i = all.begin(); i != all.end();)
            i = i->first != &edit && i->second->state.getReferenceCount() <= 1 ? all.erase (i) : std::next (i);
    }

    return k->get();
}

juce::String barsBeatsText (const te::Edit& edit, te::TimePosition t)
{
    return barsBeatsText (*tempoOf (edit), t.inSeconds());
}

juce::String barsBeatsText (const TempoMap& tempo, double seconds)
{
    // A place a hair before a sixteenth (a clip that keeps its beats, placed again in seconds
    // after a tempo change) reads as that sixteenth, not the one before it
    const auto bb = tempo.toBarsAndBeats (seconds + 1.0e-6);
    const auto beat = (int) std::floor (bb.beats);
    const auto sixteenths = (int) std::floor ((bb.beats - beat) * 4.0);
    return juce::String (bb.bars + 1) + "." + juce::String (beat + 1) + "." + juce::String (sixteenths + 1);
}

int getNumTempoMapsMade() noexcept     { return numMade.load(); }

void setSongBpm (te::Edit& edit, double bpm)
{
    if (auto* t = edit.tempoSequence.getTempo (0))
        edits::setBpm (*t, bpm);
}

void setSongTimeSignature (te::Edit& edit, int numerator, int denominator)
{
    if (auto* t = edit.tempoSequence.getTimeSig (0))
        edits::setTimeSignature (*t, juce::String (numerator) + "/" + juce::String (denominator));
}

} // namespace elsewhere::engine
