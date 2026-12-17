// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiLearn.h"
#include "EditSongWriter.h"
#include "OwnEngine.h"

#include <atomic>

namespace elsewhere::engine::midiLearn
{
namespace
{
    //==============================================================================
    // Controls moved on the MIDI inputs, read as each message comes in and handed to the
    // message thread in order
    struct Inbox
    {
        std::mutex lock;
        std::vector<midi::ControlMove> moves;
        bool posted = false;
    };

    Inbox& inbox()
    {
        static Inbox box;
        return box;
    }

    // The engine listened to, so moves still queued as it goes are let go
    std::atomic<te::Engine*> listening { nullptr };

    struct InputListener final : te::PhysicalMidiInputDevice::Listener
    {
        InputListener (te::Engine& e, std::shared_ptr<te::MidiInputDevice> d)
            : engine (e), device (d), physical (dynamic_cast<te::PhysicalMidiInputDevice*> (d.get()))
        {
            physical->addListener (this);
        }

        ~InputListener() override
        {
            if (device.lock() != nullptr)
                physical->removeListener (this);
        }

        void handleIncomingMidiMessage (const juce::MidiMessage& m) override
        {
            // A control surface takes every message from its own inputs
            if (physical->isUsedForExternalControl())
                return;

            auto move = parser.read (m.getRawData(), (std::size_t) m.getRawDataSize());

            if (! move)
                return;

            auto& box = inbox();
            std::lock_guard<std::mutex> sl (box.lock);
            box.moves.push_back (*move);

            if (! std::exchange (box.posted, true))
            {
                juce::MessageManager::callAsync ([&e = engine]
                {
                    std::vector<midi::ControlMove> moves;

                    {
                        auto& b = inbox();
                        std::lock_guard<std::mutex> l (b.lock);
                        moves.swap (b.moves);
                        b.posted = false;
                    }

                    if (listening.load() == &e)
                        for (auto& mv : moves)
                            controlMoved (e, mv);
                });
            }
        }

        te::Engine& engine;
        std::weak_ptr<te::MidiInputDevice> device;
        te::PhysicalMidiInputDevice* physical;
        midi::ControlParser parser;     // only ever read on this input's thread
    };

    //==============================================================================
    // Every physical MIDI input listened to, kept up as they come and go, with Tracktion's own
    // reading of controls turned off on each. Tracktion saves that setting as an input closes,
    // so with its engine (own false) it's turned back on, and nothing's listened to.
    struct Inputs final : juce::ChangeListener
    {
        Inputs (te::Engine& e, bool ownLearning) : engine (e), own (ownLearning)
        {
            engine.getDeviceManager().addChangeListener (this);
            refresh();
        }

        void changeListenerCallback (juce::ChangeBroadcaster*) override    { refresh(); }

        void refresh()
        {
            auto current = engine.getDeviceManager().getMidiInDevices();

            std::erase_if (listeners, [&] (auto& l)
            {
                auto d = l->device.lock();
                return d == nullptr || std::find (current.begin(), current.end(), d) == current.end();
            });

            for (auto& d : current)
            {
                auto* physical = dynamic_cast<te::PhysicalMidiInputDevice*> (d.get());

                if (physical == nullptr || physical->isTrackDevice())
                    continue;

                physical->isTakingControllerMessages = ! own;

                if (own && std::none_of (listeners.begin(), listeners.end(), [&] (auto& l) { return l->device.lock() == d; }))
                    listeners.push_back (std::make_unique<InputListener> (engine, d));
            }
        }

        te::Engine& engine;
        const bool own;
        std::vector<std::unique_ptr<InputListener>> listeners;
    };

    //==============================================================================
    // MIDI Map mode: on or off, the song it's on, and the parameter picked last in it
    struct Learning final : te::ParameterChangeHandler::Listener
    {
        void pluginParameterChanged (te::AutomatableParameter& p, bool followingAutomation) override
        {
            if (! followingAutomation)
                pick (SongControl (p));
        }

        void pick (const SongControl& c)
        {
            std::lock_guard<std::mutex> sl (lock);
            picked = c;
        }

        SongControl takePicked()
        {
            std::lock_guard<std::mutex> sl (lock);
            return std::exchange (picked, SongControl());
        }

        bool active = false;
        te::Edit* edit = nullptr;       // whose parameters' changes are picked up

        std::mutex lock;
        SongControl picked;
    };

    Learning& learning()
    {
        static Learning l;
        return l;
    }

    bool isLive (te::Engine& engine, te::Edit* edit)
    {
        return edit != nullptr && engine.getActiveEdits().getEdits().contains (edit);
    }

    //==============================================================================
    std::string ownerOf (const te::AutomatableParameter& p)
    {
        return p.getOwnerID().toString().toStdString();
    }

    /** A mapping as it's kept for a control: its full name, what it belongs to, its own id. */
    midi::Mapping mappingFor (const SongControl& c)
    {
        auto& p = c.tracktion();
        return { 0, 1, p.getFullName().toStdString(), ownerOf (p), c.id() };
    }

    const Node* songOf (EditSongWriter& w, te::Edit& edit)
    {
        return w.nodeFor (edit.state);
    }

    void afterChange (te::Edit& edit)
    {
        // Tracktion still writes its list out as the song's saved
        edit.getParameterControlMappings().loadFromEdit();
        te::SelectionManager::refreshAllPropertyPanels();
    }
}

//==============================================================================
std::unique_ptr<Inputs>& inputs()
{
    static std::unique_ptr<Inputs> i;
    return i;
}

void start (te::Engine& engine)
{
    if (isOwn())
        listening = &engine;

    inputs() = std::make_unique<Inputs> (engine, isOwn());
}

void stop (te::Engine& engine)
{
    if (auto& i = inputs(); i != nullptr && &i->engine == &engine)
    {
        engine.getDeviceManager().removeChangeListener (i.get());
        i.reset();
    }

    listening = nullptr;

    setActive (engine, false);
}

bool isActive (te::Engine& engine)
{
    if (! isOwn())
        return engine.getMidiLearnState().isActive();

    return learning().active;
}

void setActive (te::Engine& engine, bool on)
{
    if (! isOwn())
        return engine.getMidiLearnState().setActive (on);

    auto& l = learning();

    if (l.active == on)
        return;

    if (isLive (engine, l.edit))
        l.edit->getParameterChangeHandler().removeListener (l);

    l.edit = nullptr;
    l.takePicked();
    l.active = on;

    if (on)
    {
        if (auto* edit = engine.getUIBehaviour().getCurrentlyFocusedEdit())
        {
            l.edit = edit;
            edit->getParameterChangeHandler().addListener (l);
        }
    }
}

void pick (const SongControl& c)
{
    if (! c)
        return;

    if (! isOwn())
        return c.tracktion().getEdit().getParameterChangeHandler().parameterChanged (c.tracktion(), false);

    if (learning().active)
        learning().pick (c);
}

bool isMapped (const SongControl& c)
{
    if (! c)
        return false;

    auto& edit = c.tracktion().getEdit();

    if (! isOwn())
        return edit.getParameterControlMappings().isParameterMapped (c.tracktion());

    EditSongWriter w (edit);

    if (auto* song = songOf (w, edit))
    {
        const auto m = mappingFor (c);

        for (auto& mapping : midi::mappingsOf (*song))
            if (midi::isFor (mapping, m.parameter, m.ownerId, m.controlId))
                return true;
    }

    return false;
}

void removeMapping (const SongControl& c)
{
    if (! c)
        return;

    auto& edit = c.tracktion().getEdit();

    if (! isOwn())
    {
        edit.getParameterControlMappings().removeParameterMapping (c.tracktion());
        return;
    }

    EditSongWriter w (edit);

    if (auto* song = songOf (w, edit))
        if (const auto m = mappingFor (c); midi::edits::removeMapping (w, *song, m.parameter, m.ownerId, m.controlId))
            afterChange (edit);
}

void saveMappings (te::Edit& edit)
{
    edit.getParameterControlMappings().saveToEdit();

    // Tracktion writes each by its name and what it belongs to: each given its control's id
    auto maps = edit.state.getChildWithName (te::IDs::CONTROLLERMAPPINGS);
    const auto params = edit.getAllAutomatableParams (true);

    for (auto map : maps)
        for (auto* p : params)
            if (p->getFullName() == map[te::IDs::param].toString()
                 && midi::isFor ({ 1, 1, map[te::IDs::param].toString().toStdString(), map[te::IDs::pluginID].toString().toStdString() },
                                 p->getFullName().toStdString(), ownerOf (*p)))
            {
                map.setProperty ("controlId", p->paramID, nullptr);
                break;
            }
}

void controlMoved (te::Engine& engine, const midi::ControlMove& move)
{
    auto* edit = engine.getUIBehaviour().getLastFocusedEdit();

    if (edit == nullptr)
        return;

    auto& l = learning();

    // MIDI Map mode: the control maps to the parameter picked last in the song in front
    if (l.active && engine.getUIBehaviour().getCurrentlyFocusedEdit() == edit)
    {
        auto picked = l.takePicked();

        if (! picked || &picked.tracktion().getEdit() != edit)
            return;

        EditSongWriter w (*edit);

        if (auto* song = songOf (w, *edit))
        {
            auto m = mappingFor (picked);
            m.control = move.control;
            m.channel = move.channel;
            midi::edits::addMapping (w, *song, m);
            afterChange (*edit);
        }

        return;
    }

    std::vector<midi::Mapping> moved;

    {
        EditSongWriter w (*edit);

        if (auto* song = songOf (w, *edit))
            for (auto& m : midi::mappingsOf (*song))
                if (m.control == move.control && m.channel == move.channel)
                    moved.push_back (m);
    }

    if (moved.empty())
        return;

    // Each mapping moves the control it's for: by what it belongs to and its own id where it
    // keeps them, otherwise the first by name, as the song was read
    auto params = edit->getAllAutomatableParams (true);

    for (auto& m : moved)
    {
        for (auto* p : params)
        {
            if (midi::isFor (m, p->getFullName().toStdString(), ownerOf (*p), p->paramID.toStdString()))
            {
                elsewhere::SongControl (*p).set (p->snapToState (p->valueRange.convertFrom0to1 (move.value)));
                break;
            }
        }
    }
}

} // namespace elsewhere::engine::midiLearn
