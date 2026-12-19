// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <map>

#include "../../Common.h"
#include "../Automation.h"
#include "../Modulation.h"
#include "../SongFromTree.h"
#include "../SongGraph.h"
#include "../TempoMap.h"

namespace elsewhere::engine
{
    /**
        The song in a Tracktion edit as the engine plays it, while Tracktion still holds songs:
        its tracks and folders, their MIDI and audio clips, devices, sends and returns, what's
        muted and soloed, and the song's output, sharing the devices themselves. An audio clip
        plays the file Tracktion would play for it (its own, or one Tracktion made for it).

        Returns false, with the reason, for a song with anything the engine doesn't play yet
        (sidechains, racks, clips in slots, automated sends and the like), which Tracktion plays
        instead. Hosted plug-ins play through Tracktion's plug-in interface, as it plays them.

        Main thread. A song's devices can only be played by one thing at a time, so a song made
        from an edit is played while that edit isn't.
    */
    /** One of a track's modulators as the engine plays it (an LFO or an envelope follower),
        kept between a live song's graphs so it carries on where it was. */
    struct EngineModulator
    {
        std::unique_ptr<Lfo> lfo;                       ///< one or the other
        std::unique_ptr<EnvelopeFollower> follower;

        ModulatorOutput& output() noexcept              { return lfo != nullptr ? lfo->output : follower->output; }
    };

    /** How far a modulator moves a control, kept where it can change as the song plays. */
    struct LiveAmount
    {
        std::atomic<float> amount { 0.0f }, offset { 0.0f }, curve { 0.0f };

        void set (const ModulationAmount& a) noexcept
        {
            amount.store (a.amount, std::memory_order_relaxed);
            offset.store (a.offset, std::memory_order_relaxed);
            curve.store (a.curve, std::memory_order_relaxed);
        }

        ModulationAmount get() const noexcept
        {
            return { amount.load (std::memory_order_relaxed), offset.load (std::memory_order_relaxed), curve.load (std::memory_order_relaxed) };
        }
    };

    /** Whether the engine moves a control as the song plays (by its automation and the
        engine's modulators): those of Elsewhere's devices, the faders' volume and pan, the
        sends' levels, and hosted plug-ins' (see engineMovesControlsOf). */
    bool engineMovesControl (const te::AutomatableParameter&);

    /** Whether the engine moves a hosted plug-in's automated and modulated controls (rather
        than Tracktion moving them all, as it does while it moves the plug-in's dry and wet
        levels, or anything the engine doesn't play moves one of them). */
    bool engineMovesControlsOf (te::ExternalPlugin&);

    /** How far an assignment moves its control, as it is in the edit. */
    ModulationAmount amountOf (const te::AutomatableParameter::ModifierAssignment&);

    /** A modulator (one the engine can play) as it starts. */
    std::shared_ptr<EngineModulator> engineModulatorFor (te::Modifier&);

    /** What a render plays of a song, if not all of it. */
    struct SongChoices
    {
        /** The tracks it plays (with what's routed into them), as a render picks them;
            empty for all. A track in a submix folder picked without the folder plays on its
            own, without the folder's devices. */
        juce::Array<te::Track*> tracks;

        /** Tracks muted for the render that still play everything up to their own output,
            so what they send reaches the tracks being rendered. */
        juce::Array<te::EditItemID> keepPlaying;

        /** Whether the song's own output chain plays (its devices and fader). */
        bool outputDevices = true;

        /** Whether the tracks' devices play (their instruments, effects, faders and sends):
            without them a track is its clips as they are, MIDI and all. */
        bool devices = true;

        /** If any, the only clips that play. */
        juce::Array<te::Clip*> clips;

        /** If given, filled with the track each of the song's track ids stands for. */
        std::map<int, te::Track*>* tracksById = nullptr;

        /** Whether the tracks' level meters play too, so they move while the song plays live
            (a render leaves them out, as it always has). */
        bool meters = false;

        /** Called for each track that plays clips as the song is made, to give it what's
            played live into it (Song::Track::liveInputs); empty for nothing live. It's given
            the song's id for any track, for one track played into another (0 for a track
            that isn't in the song). */
        std::function<void (te::AudioTrack&, Song::Track&, const std::function<int (te::Track&)>& songIdOf)> liveInputs;

        /** Whether frozen tracks play their frozen sound (with the devices after their freeze
            point), as a song played live does, rather than all they're made of, as a render
            does. Tracks routed into a frozen track then don't play. */
        bool frozen = false;

        /** For a song played live: its Session clips play, launched as they're launched, with
            what carries on between its graphs kept here. Null for a render, which plays the
            Arrangement alone, whatever's playing in the Session. */
        Session::Memory* session = nullptr;

        /** For a song played live: the automation of each of Elsewhere's devices' controls,
            kept by whoever plays the song so it can change as the song plays. Empty for a
            render, which takes each as it is. */
        std::function<std::shared_ptr<LiveAutomation> (te::AutomatableParameter&)> automation;

        /** For a song played live: each modulator the engine plays, and how far each moves the
            controls it's assigned to, kept by whoever plays the song so they carry on between
            graphs and change as the song plays. Empty for a render, which starts each afresh. */
        std::function<std::shared_ptr<EngineModulator> (te::Modifier&)> modulator;
        std::function<std::shared_ptr<LiveAmount> (te::AutomatableParameter::ModifierAssignment&)> amount;

        /** For a song played live: each clip's level as it plays (ClipLevel, SongFromTree.h),
            given its state and its node in the song's tree, kept by whoever plays the song so it
            changes as the song plays. Empty for a render, which takes each as it is. */
        std::function<std::shared_ptr<ClipLevel> (const juce::ValueTree& clip, const Node& node)> clipLevel;

        /** Whether tracks sent to another output go there, each output one of the graph's taps
            (as the song plays live, each output played on its own; one switched off is left
            out), rather than through the song's output with every other track (as a render
            takes them, wherever they're sent). */
        bool otherOutputsTapped = false;
    };

    /** Which of the song's other outputs a device is, as Song::Track::otherOutput numbers them:
        the audio outputs from 1, the MIDI outputs from 1001 (a MIDI output's tap carries the
        MIDI sent there); 0 for the main output, or for a device that's neither. */
    int otherOutputOf (te::Engine&, const te::OutputDevice&);

    /** The device that's one of the song's other outputs, by its number (see otherOutputOf),
        or null. */
    te::OutputDevice* otherOutputFor (te::Engine&, int key);

    bool songFromEdit (te::Edit&, Song&, TempoMap&, juce::String& whyNot, const SongChoices& = {});

    /** A control's automation as it is in the edit (null for none, or one switched off). */
    std::shared_ptr<const Automation> automationOf (te::AutomatableParameter&);

    /** The hosted plug-ins a song made by songFromEdit() plays. */
    te::Plugin::Array hostedPluginsIn (const Song&);

    /** What an edit's transport is set to do now (recording, its loop), as hosted plug-ins are
        told. Safe to call on the audio thread, as Tracktion does. */
    TransportState transportStateOf (te::Edit&);

    /** The song's tempo and time signatures, as the engine reads them. */
    TempoMap songTempoOf (te::Edit&);

    /**
        Hosted plug-ins set up for an offline render as Tracktion sets them up for its own:
        told they're not playing in real time from before they're prepared until the render's
        over, and once prepared, cleared and played silence until they're quiet (or 20
        seconds), so nothing from before sounds in the render.
    */
    class HostedPluginsRendering
    {
    public:
        /** Before the render's prepared. A render in real time leaves them working in real
            time, as they would playing live. */
        explicit HostedPluginsRendering (const Song&, bool realTime = false);
        ~HostedPluginsRendering();

        /** Once it's prepared. */
        void flush (double sampleRate, int blockSize);

        /** Once it's over (if not before it's deleted): back to real time. */
        void finish();

    private:
        te::Plugin::Array plugins;
        JUCE_DECLARE_NON_COPYABLE (HostedPluginsRendering)
    };
}
