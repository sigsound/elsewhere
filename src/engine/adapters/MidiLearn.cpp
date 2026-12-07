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
                pick (p);
        }

        void pick (te::AutomatableParameter& p)
        {
            std::lock_guard<std::mutex> sl (lock);
            picked = &p;
        }

        te::AutomatableParameter::Ptr takePicked()
        {
            std::lock_guard<std::mutex> sl (lock);
            return std::exchange (picked, nullptr);
        }

        bool active = false;
        te::Edit* edit = nullptr;       // whose parameters' changes are picked up

        std::mutex lock;
        te::AutomatableParameter::Ptr picked;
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

void pick (te::AutomatableParameter& p)
{
    if (! isOwn())
        return p.getEdit().getParameterChangeHandler().parameterChanged (p, false);

    if (learning().active)
        learning().pick (p);
}

bool isMapped (te::AutomatableParameter& p)
{
    auto& edit = p.getEdit();

    if (! isOwn())
        return edit.getParameterControlMappings().isParameterMapped (p);

    EditSongWriter w (edit);

    if (auto* song = songOf (w, edit))
    {
        auto name = p.getFullName().toStdString();
        auto owner = ownerOf (p);

        for (auto& m : midi::mappingsOf (*song))
            if (midi::isFor (m, name, owner))
                return true;
    }

    return false;
}

void removeMapping (te::AutomatableParameter& p)
{
    auto& edit = p.getEdit();

    if (! isOwn())
    {
        edit.getParameterControlMappings().removeParameterMapping (p);
        return;
    }

    EditSongWriter w (edit);

    if (auto* song = songOf (w, edit))
        if (midi::edits::removeMapping (w, *song, p.getFullName().toStdString(), ownerOf (p)))
            afterChange (edit);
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

        if (picked == nullptr || &picked->getEdit() != edit)
            return;

        EditSongWriter w (*edit);

        if (auto* song = songOf (w, *edit))
        {
            midi::edits::addMapping (w, *song, { move.control, move.channel,
                                                 picked->getFullName().toStdString(), ownerOf (*picked) });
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

    // Each mapping moves the first parameter it's for, as the song was read
    auto params = edit->getAllAutomatableParams (true);

    for (auto& m : moved)
    {
        for (auto* p : params)
        {
            if (p->getFullName().toStdString() == m.parameter && midi::isFor (m, m.parameter, ownerOf (*p)))
            {
                edits::setParameter (*p, p->snapToState (p->valueRange.convertFrom0to1 (move.value)));
                break;
            }
        }
    }
}

} // namespace elsewhere::engine::midiLearn
