// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "OpenSong.h"
#include "SongState.h"
#include "../InputRouting.h"

namespace elsewhere
{
/**
    A track's input and arming as they are on the song, by the track's id: which input it
    records from (an input's INPUTDEVICE in the song sending it to the track first), whether
    it's armed, and choosing, clearing and arming each as a step on the song. Which inputs this
    computer has is the device layer's (Tracktion's, until 15h); everything else is the song's.

    Choosing an input is a step of its own ("Choose input"), so undo takes back just that,
    where Tracktion's way joined whatever step came before. Arming isn't undone, as it never
    has been. An input recording can't be moved, as Tracktion refused.
*/
namespace SongInputs
{
    using engine::Node;

    /** An input on this computer, and its INPUTDEVICE in the song (null until there is one). */
    struct Input
    {
        te::InputDeviceInstance* instance = nullptr;
        const Node* node = nullptr;

        juce::String name() const       { return instance != nullptr ? instance->getInputDevice().getAliasOrName() : juce::String(); }

        bool isMidi() const
        {
            const auto type = instance != nullptr ? instance->getInputDevice().getDeviceType() : te::InputDevice::waveDevice;
            return type == te::InputDevice::physicalMidiDevice || type == te::InputDevice::virtualMidiDevice;
        }

        bool isAudio() const            { return instance != nullptr && instance->getInputDevice().getDeviceType() == te::InputDevice::waveDevice; }
    };

    /** Every input this computer has for the song, in the device layer's order. */
    inline std::vector<Input> all (engine::OpenSong& song)
    {
        std::vector<Input> inputs;
        auto& edit = song.tracktionEdit();

        for (auto* in : edit.getAllInputDevices())
            inputs.push_back ({ in, engine::nodeOf (edit, in->state) });

        return inputs;
    }

    inline std::string idText (uint64_t id)     { return std::to_string (id); }

    /** Whether an input goes to a track as its first input (as a track's input is shown). */
    inline bool isFirstOn (const Node& input, uint64_t track)
    {
        const auto id = idText (track);

        for (size_t i = 0; i < input.numChildren(); ++i)
            if (auto& d = input.child (i); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") == id
                                             && engine::Values::getInt (d, "targetIndex", 0) == 0)
                return true;

        return false;
    }

    /** The inputs a track records from. */
    inline std::vector<Input> on (engine::OpenSong& song, uint64_t track)
    {
        std::vector<Input> found;

        for (auto& in : all (song))
            if (in.node != nullptr && isFirstOn (*in.node, track))
                found.push_back (in);

        return found;
    }

    inline bool hasInput (engine::OpenSong& song, uint64_t track)      { return ! on (song, track).empty(); }

    /** Whether a track is armed: its first input armed to record onto it. */
    inline bool isArmed (engine::OpenSong& song, uint64_t track)
    {
        const auto inputs = on (song, track);
        return ! inputs.empty() && engine::inputs::isArmed (*inputs.front().node, idText (track));
    }

    /** The name of the input a track records from, or "No Input". */
    inline juce::String inputName (engine::OpenSong& song, uint64_t track)
    {
        const auto inputs = on (song, track);
        return inputs.empty() ? juce::String ("No Input") : inputs.front().name();
    }

    /** Whether a track was armed by hand (EngineHelpers::armedByHandProp). */
    inline bool isArmedByHand (engine::OpenSong& song, uint64_t track)
    {
        auto* n = song.track (track);
        return n != nullptr && engine::Values::getBool (*n, EngineHelpers::armedByHandProp().toString().toRawUTF8(), false);
    }

    namespace detail
    {
        inline std::vector<size_t> pathOf (engine::OpenSong& song, uint64_t track)
        {
            auto* n = song.track (track);
            return n != nullptr ? n->path() : std::vector<size_t>();
        }

        inline void setArmedByHand (engine::song::Writer& w, const std::vector<size_t>& trackPath, bool on)
        {
            if (trackPath.empty())
                return;

            if (auto* n = w.root().at (trackPath))
                engine::song::setProperty (w, *n, EngineHelpers::armedByHandProp().toString().toRawUTF8(), on ? "1" : "0",
                                           engine::song::Writer::Undo::no);
        }

        inline std::vector<std::vector<size_t>> pathsOf (const std::vector<Input>& inputs)
        {
            std::vector<std::vector<size_t>> paths;
            for (auto& in : inputs)
                if (in.node != nullptr)
                    paths.push_back (in.node->path());
            return paths;
        }

        inline bool recording (const Input& in)     { return in.instance != nullptr && in.instance->isRecording(); }
    }

    /** Arms (or disarms) a track: each input it records from. */
    inline void arm (engine::OpenSong& song, uint64_t track, bool armed)
    {
        const auto inputs = on (song, track);
        const auto trackPath = detail::pathOf (song, track);
        const auto paths = detail::pathsOf (inputs);

        song.change ({}, [&] (engine::song::Writer& w)
        {
            for (auto& path : paths)
                if (auto* n = w.root().at (path))
                    engine::song::setInputArmed (w, *n, idText (track), armed);

            detail::setArmedByHand (w, trackPath, armed);
        });
    }

    /** Takes every input off a track, a step. */
    inline void clear (engine::OpenSong& song, uint64_t track)
    {
        const auto inputs = on (song, track);

        for (auto& in : inputs)
            if (detail::recording (in))
                return;

        const auto trackPath = detail::pathOf (song, track);
        const auto paths = detail::pathsOf (inputs);

        song.change ("Choose input", [&] (engine::song::Writer& w)
        {
            for (auto& path : paths)
                if (auto* n = w.root().at (path))
                    engine::song::removeInputTarget (w, *n, idText (track));

            detail::setArmedByHand (w, trackPath, false);
        });
    }

    /** Has a track record from an input, and from nothing else, a step; a MIDI input chosen
        by hand stays on the track (armed by hand) when another track is selected. */
    inline void choose (engine::OpenSong& song, uint64_t track, const Input& input)
    {
        if (input.node == nullptr)
            return;

        const auto inputs = on (song, track);

        for (auto& in : inputs)
            if (detail::recording (in))
                return;

        if (detail::recording (input))
            return;

        const auto inputPath = input.node->path();

        const auto trackPath = detail::pathOf (song, track);
        const auto paths = detail::pathsOf (inputs);

        song.change ("Choose input", [&] (engine::song::Writer& w)
        {
            for (auto& path : paths)
                if (auto* n = w.root().at (path))
                    engine::song::removeInputTarget (w, *n, idText (track));

            if (auto* n = w.root().at (inputPath))
                engine::song::setInputTarget (w, *n, idText (track), true, 0);

            if (input.isMidi())
                detail::setArmedByHand (w, trackPath, true);
        });
    }

    /** Gives a new track the next free mono audio input (one going to nothing yet), as part of
        the step under way. */
    inline void giveFreeMonoInput (engine::OpenSong& song, uint64_t track)
    {
        for (auto& in : all (song))
            if (in.isAudio() && in.instance->getTargets().isEmpty() && ! in.instance->getInputDevice().getName().containsChar ('/'))
            {
                [[maybe_unused]] auto res = engine::edits::setTarget (*in.instance, te::EditItemID::fromRawID (track), true, true, 0);
                return;
            }
    }

    /** Auto arm: every MIDI input goes to a track, armed, and leaves the other tracks it was
        on, except those armed by hand (and targets that aren't tracks, such as a Session slot
        being recorded into). Not a step, as it never has been. */
    inline void routeMidiTo (engine::OpenSong& song, uint64_t track)
    {
        const auto me = idText (track);

        // Each MIDI input, its targets, and which of them let it go (tracks not armed by hand),
        // all worked out before anything changes
        struct Plan { std::vector<size_t> path; std::vector<std::string> release; bool recording = false; };
        std::vector<Plan> plans;

        for (auto& in : all (song))
        {
            if (! in.isMidi() || in.node == nullptr)
                continue;

            Plan plan { in.node->path(), {}, detail::recording (in) };

            for (size_t i = 0; i < in.node->numChildren(); ++i)
                if (auto& d = in.node->child (i); d.hasType ("INPUTDEVICEDESTINATION"))
                {
                    const auto t = std::string (d.get ("targetID"));
                    const auto id = (uint64_t) std::strtoull (t.c_str(), nullptr, 10);

                    if (t != me && song.track (id) != nullptr && ! isArmedByHand (song, id)
                         && std::find (plan.release.begin(), plan.release.end(), t) == plan.release.end())
                        plan.release.push_back (t);
                }

            plans.push_back (std::move (plan));
        }

        song.change ({}, [&] (engine::song::Writer& w)
        {
            for (auto& plan : plans)
            {
                // (an input recording keeps its targets, as Tracktion's refused to move one)
                if (! plan.recording)
                {
                    for (auto& t : plan.release)
                        if (auto* n = w.root().at (plan.path))
                            engine::song::removeInputTarget (w, *n, t, engine::song::Writer::Undo::no);

                    if (auto* n = w.root().at (plan.path); n != nullptr && ! engine::inputs::goesTo (*n, me))
                        engine::song::setInputTarget (w, *n, me, false, std::nullopt, engine::song::Writer::Undo::no);
                }

                if (auto* n = w.root().at (plan.path))
                    engine::song::setInputArmed (w, *n, me, true);
            }
        });
    }

    /** Gives an input to one track only, armed, so what it plays is heard and recorded there
        (the phone's notes, say). Not a step: it follows what's selected. */
    inline void giveOnlyTo (engine::OpenSong& song, uint64_t track, const Input& input)
    {
        if (input.node == nullptr || song.track (track) == nullptr)
            return;

        const auto me = idText (track);
        const auto path = input.node->path();

        std::vector<std::string> others;
        for (size_t i = 0; i < input.node->numChildren(); ++i)
            if (auto& d = input.node->child (i); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") != me)
                others.emplace_back (d.get ("targetID"));

        const bool goesThere = engine::inputs::goesTo (*input.node, me);
        const bool armed = engine::inputs::isArmed (*input.node, me);

        if (goesThere && armed)
            return;

        song.change ({}, [&] (engine::song::Writer& w)
        {
            if (! goesThere)
            {
                for (auto& t : others)
                    if (auto* n = w.root().at (path))
                        engine::song::removeInputTarget (w, *n, t, engine::song::Writer::Undo::no);

                if (auto* n = w.root().at (path))
                    engine::song::setInputTarget (w, *n, me, false, std::nullopt, engine::song::Writer::Undo::no);
            }

            if (auto* n = w.root().at (path); n != nullptr && ! armed)
                engine::song::setInputArmed (w, *n, me, true);
        });
    }

    //==============================================================================
    /** Whether a track is frozen on its own. */
    inline bool isFrozen (engine::OpenSong& song, uint64_t track)
    {
        auto* n = song.track (track);
        return n != nullptr && engine::Values::getBool (*n, "frozenIndividually", false);
    }

    /** Plays a MIDI message into a track right away, as if from its input (a note auditioned
        in the piano roll, say). */
    inline void playIntoTrack (engine::OpenSong& song, uint64_t track, const juce::MidiMessage& m)
    {
        if (auto* at = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (track)))
            at->injectLiveMidiMessage (m, {});
    }

    /** Freezes a track (or unfreezes it); one whose sound goes to another track can't be. */
    inline void setFrozen (engine::OpenSong& song, uint64_t track, bool frozen)
    {
        if (auto* at = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (track)))
            engine::edits::setFrozen (*at, frozen);
    }
}

//==============================================================================
/** Pops up the inputs (the audio interface's channels and MIDI devices) a track can record
    from, on the song by the track's id. */
inline void showInputMenu (engine::OpenSong& song, uint64_t track, juce::Component* target)
{
    juce::PopupMenu m;
    auto* s = &song;
    const auto current = SongInputs::on (song, track);
    auto isCurrent = [&] (const SongInputs::Input& in) { return ! current.empty() && current.front().instance == in.instance; };

    m.addItem ("No Input", true, current.empty(), [s, track] { SongInputs::clear (*s, track); });

    for (const bool midi : { false, true })
    {
        m.addSectionHeader (midi ? "MIDI Inputs" : "Audio Inputs");

        for (auto& in : SongInputs::all (song))
            if (midi ? in.isMidi() : in.isAudio())
                m.addItem (in.name(), in.node != nullptr, isCurrent (in), [s, track, instance = in.instance]
                {
                    for (auto& i : SongInputs::all (*s))
                        if (i.instance == instance)
                            SongInputs::choose (*s, track, i);
                });
    }

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target));
}

} // namespace elsewhere
