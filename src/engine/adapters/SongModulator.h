// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "OpenSong.h"
#include "SongControl.h"
#include "SongDevice.h"
#include "LivePlayback.h"
#include "../Modulation.h"

namespace elsewhere
{
/**
    One of the song's modulators (an LFO) as its panel works it: known by its id, its controls
    worked as SongControls, and what it moves read from the song and changed on it, each
    change a step to undo.

    The modulator that runs is still Tracktion's until 15h: tracktion() finds it, for where its
    wave is now (the panel's display) and the knobs a mapping picks.
*/
class SongModulator
{
public:
    SongModulator (engine::OpenSong& s, uint64_t modulatorId) : song (&s), id (modulatorId), running (tracktion()) {}

    uint64_t getId() const noexcept                 { return id; }
    engine::OpenSong& getSong() const noexcept      { return *song; }

    /** The modulator in the song, or null once it's gone. */
    const engine::Node* node() const
    {
        const engine::Node* found = nullptr;
        const auto text = std::to_string (id);

        song->root().visit ([&] (const engine::Node& n)
        {
            if (found == nullptr && engine::song::isModulator (n) && n.get ("id") == text
                 && n.parent() != nullptr && n.parent()->hasType ("MODIFIERS"))
                found = &n;
        });

        return found;
    }

    bool exists() const                             { return node() != nullptr; }

    /** The track it's on, by id (0 if it's gone). */
    uint64_t track() const
    {
        if (auto* n = node(); n != nullptr && n->parent() != nullptr && n->parent()->parent() != nullptr)
            return (uint64_t) engine::Values::getInt (*n->parent()->parent(), "id", 0);

        return 0;
    }

    /** The modulator running (Tracktion's, until 15h), or null. */
    te::Modifier* tracktion() const
    {
        for (auto m : te::getAllModifiers (song->tracktionEdit()))
            if (m->itemID.getRawID() == id)
                return m;

        return nullptr;
    }

    /** Where it is now: its place in its cycle (0 to 1) and its output, as the engine plays
        it live, or as Tracktion's runs when the engine isn't playing it (0, 0 if it's gone). */
    std::pair<float, float> now() const
    {
        if (auto* m = tracktion())
        {
            if (const auto shown = engine::LivePlayback::shownModulator (*m))
                return *shown;

            if (auto* lfo = dynamic_cast<te::LFOModifier*> (m))
                return { lfo->getCurrentPhase(), lfo->getCurrentValue() };

            return { 0.0f, m->getCurrentValue() };
        }

        return { 0.0f, 0.0f };
    }

    /** One of its own controls ("wave", "rate", "rateType", "syncType", "depth", "biopolar",
        "phase", "offset", "enabled"). */
    SongControl control (const std::string& controlId) const    { return SongControl (song->tracktionEdit(), id, controlId); }

    /** Something it moves: a control of a device on its track, and how far (-1 to 1). */
    struct Target
    {
        uint64_t device = 0;
        std::string control;
        float amount = 0.0f;
    };

    /** What it moves, in the order the song keeps them: each device's in turn, in the order
        they were mapped (a new one at the end of its device's). */
    std::vector<Target> targets() const
    {
        std::vector<Target> out;

        for (auto* a : engine::song::assignmentsOf (song->root(), std::to_string (id)))
            if (auto* owner = a->parent() != nullptr ? a->parent()->parent() : nullptr; owner != nullptr && owner->hasType ("PLUGIN"))
                out.push_back ({ (uint64_t) engine::Values::getInt (*owner, "id", 0), std::string (a->get ("paramID")),
                                 (float) engine::Values::getDouble (*a, "value", 0.0) });

        return out;
    }

    /** Whether it can move a device's control: a device on its own track. */
    bool canMove (uint64_t device) const
    {
        auto* d = SongDevice::find (song->root(), device);
        auto* t = song->track (track());
        return d != nullptr && t != nullptr && (d->parent() == t);
    }

    /** Has it move a device's control by `amount`, a step to undo. Nothing if it already does. */
    void move (uint64_t device, const std::string& controlId, float amount = 0.5f) const
    {
        auto* d = SongDevice::find (song->root(), device);
        auto* m = node();

        if (d == nullptr || m == nullptr || engine::song::assignmentFor (*d, std::to_string (id), controlId) != nullptr)
            return;

        song->change ("Modulate " + describe (device, controlId), [&] (engine::song::Writer& w)
        {
            engine::song::modulate (w, *d, *m, controlId, engine::toText (juce::var (amount)));
        });
    }

    /** How far it moves a control, as part of whatever step is under way (see beginAmount). */
    void setAmount (uint64_t device, const std::string& controlId, float amount) const
    {
        if (auto* a = assignment (device, controlId))
        {
            const auto text = engine::toText (juce::var (amount));

            if (a->get ("value") != text)
                song->change ({}, [&] (engine::song::Writer& w) { engine::song::setProperty (w, *a, "value", text); });
        }
    }

    /** A change of how far it moves a control starts, on its own step to undo. */
    void beginAmount() const                        { song->newStep ("Change Modulation Amount"); }

    /** Stops it moving a control, a step to undo. */
    void stopMoving (uint64_t device, const std::string& controlId) const
    {
        if (auto* a = assignment (device, controlId))
            song->change ("Stop Modulating " + describe (device, controlId), [&] (engine::song::Writer& w) { engine::song::removeDevice (w, *a); });
    }

    /** Takes it away, and what it moves with it, a step to undo. */
    void remove() const
    {
        auto* m = node();

        if (m == nullptr)
            return;

        if (auto* t = song->tracktionTrack (track()))
            for (auto tt : te::getAllTracks (t->edit))
                tt->hideAutomatableParametersForSource (te::EditItemID::fromRawID (id));

        song->change ("Delete LFO", [&] (engine::song::Writer& w) { engine::song::removeModulator (w, *m); });
    }

    /** A device's control as the panel names it ("Filter: Cutoff"). */
    juce::String describe (uint64_t device, const std::string& controlId) const
    {
        const SongDevice d (*song, device);
        const SongControl c (song->tracktionEdit(), device, controlId);
        return d.name().replace ("Elsewhere ", "") + ": " + (c ? c.name() : juce::String (controlId));
    }

private:
    engine::OpenSong* song;
    uint64_t id;

    // Tracktion's modulator, kept while this is, so its controls (a panel's knobs) stay safe
    // to read after it's taken out of the song, until whatever shows it lets go (until 15h)
    te::Modifier::Ptr running;

    const engine::Node* assignment (uint64_t device, const std::string& controlId) const
    {
        auto* d = SongDevice::find (song->root(), device);
        return d != nullptr ? engine::song::assignmentFor (*d, std::to_string (id), controlId) : nullptr;
    }
};

} // namespace elsewhere
