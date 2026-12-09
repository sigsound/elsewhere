// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongFromEdit.h"
#include "FileReader.h"
#include "EditHistory.h"
#include "Launching.h"
#include "ValueTreeMirror.h"
#include "../Clips.h"
#include "../FoldDown.h"
#include "../Session.h"
#include "../Song.h"
#include "../TempoMap.h"
#include "../../HostedFormat.h"
#include "../../devices/DeviceBase.h"
#include "VolumeAndPanPlugin.h"
#include "../../host/HostPlugin.h"

#include <optional>
#include <set>

namespace elsewhere::engine
{
namespace
{
    /** Where the song is for a block, as a hosted plug-in is told: the engine's time and tempo
        map, put the way plug-ins have always been given them. */
    host::Transport hostTransportFor (const ProcessContext& ctx, double sampleRate)
    {
        host::Transport t;

        if (ctx.tempo == nullptr)
            return t;

        const auto& tempo = *ctx.tempo;
        const auto seconds = ctx.startSeconds;
        const auto sig = tempo.timeSignatureAt (seconds);

        t.valid = true;
        t.playing = ctx.playing;
        t.recording = ctx.transport.recording;
        t.looping = ctx.transport.looping;
        t.bpm = tempo.bpmAt (seconds);
        t.barStartBeats = tempo.quarterNotesOfBarStart (seconds);
        t.beats = std::max (t.barStartBeats, tempo.toQuarterNotes (seconds));
        t.seconds = seconds;
        t.samples = toSamples (seconds, sampleRate);
        t.timeSigNumerator = (uint16_t) std::max (1, sig.numerator);
        t.timeSigDenominator = (uint16_t) std::max (1, sig.denominator);

        if (t.looping)
        {
            t.loopStartBeats = tempo.toQuarterNotes (ctx.transport.loopStartSeconds);
            t.loopEndBeats = tempo.toQuarterNotes (ctx.transport.loopEndSeconds);
        }

        return t;
    }

    /** The tempo map a block is given when it has none. */
    const TempoMap& steadyTempo()
    {
        static const TempoMap t;
        return t;
    }

    /** One of a modulator's own controls (an LFO's rate, say), as the engine reads it: from
        its automation where it has some, otherwise as it's set. */
    struct ModulatorControl
    {
        te::AutomatableParameter* param = nullptr;
        const std::atomic<float>* set = nullptr;
        std::shared_ptr<LiveAutomation> automation;
        AutomationReader reader;
        float lowest = 0.0f, highest = 1.0f;

        ModulatorControl (te::AutomatableParameter& p, const SongChoices& choices) : param (&p), set (&currentValueOf (p))
        {
            if (p.getCurve().getNumPoints() > 0)
            {
                automation = choices.automation ? choices.automation (p) : std::make_shared<LiveAutomation> (automationOf (p));
                const auto range = p.getValueRange();
                lowest = range.getStart();
                highest = range.getEnd();
            }
        }

        float value (double seconds, const TempoMap* tempo, bool own) noexcept
        {
            const auto* a = own && automation != nullptr ? automation->use() : nullptr;
            const auto v = a != nullptr ? std::clamp (reader.valueAtSeconds (*a, seconds, tempo), lowest, highest)
                                        : set->load (std::memory_order_relaxed);

            if (automation != nullptr)
                automation->done();

            return v;
        }
    };

    /**
        One of a track's modulators played by the engine, where Tracktion plays it in the
        track's chain: the sound and MIDI pass through untouched. An LFO moves on once a block
        (moveOn(), before anything in the block plays) and a note can start it again here; an
        envelope follower follows the sound reaching it here.
    */
    struct ModulatorDevice : Processor
    {
        ModulatorDevice (te::Modifier::Ptr m, std::shared_ptr<EngineModulator> s, const SongChoices& choices)
            : modifier (std::move (m)), state (std::move (s))
        {
            auto add = [&] (te::AutomatableParameter::Ptr& p) -> size_t
            {
                controls.emplace_back (*p, choices);
                return controls.size() - 1;
            };

            enabled = add (modifier->enabledParam);

            if (auto* lfo = dynamic_cast<te::LFOModifier*> (modifier.get()))
            {
                for (auto* p : { &lfo->waveParam, &lfo->syncTypeParam, &lfo->rateParam, &lfo->rateTypeParam,
                                 &lfo->depthParam, &lfo->bipolarParam, &lfo->phaseParam, &lfo->offsetParam })
                    add (*p);
            }
            else if (auto* f = dynamic_cast<te::EnvelopeFollowerModifier*> (modifier.get()))
            {
                for (auto* p : { &f->gainDbParam, &f->attackParam, &f->holdParam, &f->releaseParam, &f->depthParam,
                                 &f->offsetParam, &f->lowPassEnabledParam, &f->highPassEnabledParam,
                                 &f->lowPassFrequencyParam, &f->highPassFrequencyParam })
                    add (*p);
            }
        }

        void prepare (const ProcessSpec& spec) override
        {
            sampleRate = spec.sampleRate;
            auto& out = state->output();

            if (out.history.getSampleRate() != spec.sampleRate)
                out.history.prepare (spec.sampleRate);

            if (state->follower != nullptr)
                state->follower->prepare (spec.sampleRate, spec.maxBlockSize);
        }

        static bool own (te::Edit& edit) noexcept
        {
            auto& arm = edit.getAutomationRecordManager();
            return arm.isReadingAutomation() && ! arm.isWritingAutomation();
        }

        static int whole (float v) noexcept     { return (int) std::lround (v); }

        /** Its controls where a block (or piece) starts. */
        void read (double seconds, const TempoMap* tempo) noexcept
        {
            const auto o = own (modifier->edit);
            auto v = [&] (size_t i) { return controls[i].value (seconds, tempo, o); };

            isEnabled = whole (v (enabled)) == 1;
            state->output().enabled.store (isEnabled, std::memory_order_relaxed);

            if (state->lfo != nullptr)
            {
                lfo.wave = whole (v (1));
                lfo.sync = whole (v (2));
                lfo.rate = v (3);
                lfo.rateType = whole (v (4));
                lfo.depth = v (5);
                lfo.bipolar = whole (v (6)) == 1;
                lfo.phase = v (7);
                lfo.offset = v (8);
            }
            else
            {
                follower.gainDb = v (1);
                follower.attackMs = v (2);
                follower.holdMs = v (3);
                follower.releaseMs = v (4);
                follower.depth = v (5);
                follower.offset = v (6);
                follower.lowPass = whole (v (7)) == 1;
                follower.highPass = whole (v (8)) == 1;
                follower.lowPassHz = v (9);
                follower.highPassHz = v (10);
            }
        }

        /** Once a block, before anything in it plays. */
        void moveOn (const ProcessContext& block) noexcept
        {
            if (state->lfo == nullptr)
                return;

            read (block.startSeconds, block.tempo);
            state->lfo->advance (block.startSeconds, block.numSamples, sampleRate,
                                 block.tempo != nullptr ? *block.tempo : steadyTempo(), lfo);
            state->output().time.store (block.startSeconds, std::memory_order_relaxed);
        }

        void process (ProcessContext& ctx) override
        {
            auto& out = state->output();

            if (state->follower != nullptr)
            {
                read (ctx.startSeconds, ctx.tempo);

                if (! isEnabled)
                    return;

                out.time.store (ctx.startSeconds, std::memory_order_relaxed);
                state->follower->process (ctx.audio.channels, ctx.audio.numChannels, ctx.numSamples, follower);
            }
            else
            {
                if (! isEnabled)
                    return;

                if (ctx.midi != nullptr && lfo.sync == Lfo::note)
                    for (auto m : *ctx.midi)
                        if (m.size == 3 && (m.data[0] & 0xf0) == 0x90 && m.data[2] != 0)
                        {
                            state->lfo->restart (ctx.numSamples / sampleRate, lfo);
                            break;
                        }
            }

            // What it gave out over this piece, for controls read for a time before it
            out.history.add (ctx.numSamples, out.value.load (std::memory_order_relaxed));
        }

        te::Modifier::Ptr modifier;
        std::shared_ptr<EngineModulator> state;
        std::vector<ModulatorControl> controls;
        size_t enabled = 0;
        bool isEnabled = true;
        double sampleRate = 48000.0;
        Lfo::Settings lfo;
        EnvelopeFollower::Settings follower;
    };

    /**
        Which of a song's modulators the engine plays, and which controls it moves by them:
        an LFO or envelope follower that nothing moves itself, all of whose controls are
        Elsewhere's devices' moved by nothing else. Tracktion plays the rest (a modulator on a
        fader, say) until they move over.
    */
    struct ModulationPlan
    {
        te::Edit& edit;
        const SongChoices& choices;
        std::map<te::Modifier*, bool> playable;
        std::map<te::Modifier*, std::shared_ptr<ModulatorDevice>> devices;
        std::vector<std::shared_ptr<ModulatorDevice>> order;

        static bool kindPlays (te::Modifier& m)
        {
            if (dynamic_cast<te::LFOModifier*> (&m) == nullptr && dynamic_cast<te::EnvelopeFollowerModifier*> (&m) == nullptr)
                return false;

            for (auto p : m.getAutomatableParameters())
                if (! p->getAssignments().isEmpty())
                    return false;

            return true;
        }

        te::Modifier::Ptr modulatorOf (const te::AutomatableParameter::ModifierAssignment& a) const
        {
            return te::findModifierForID (edit, te::EditItemID::fromProperty (a.state, te::IDs::source));
        }

        bool controlCanPlay (te::AutomatableParameter& p) const
        {
            if (! engineMovesControl (p))
                return false;

            for (auto a : p.getAssignments())
                if (auto m = modulatorOf (*a); m == nullptr || ! kindPlays (*m))
                    return false;

            return true;
        }

        /** Whether the engine plays a modulator. */
        bool plays (te::Modifier& m)
        {
            if (auto found = playable.find (&m); found != playable.end())
                return found->second;

            bool ok = kindPlays (m);

            auto check = [&] (te::AutomatableParameter& p)
            {
                for (auto a : p.getAssignments())
                    if (a->isForModifierSource (m) && ! controlCanPlay (p))
                        ok = false;
            };

            if (ok)
                for (auto plugin : te::getAllPlugins (edit, true))
                    for (auto p : plugin->getAutomatableParameters())
                        check (*p);

            if (ok)
                for (auto other : te::getAllModifiers (edit))
                    for (auto p : other->getAutomatableParameters())
                        check (*p);

            playable[&m] = ok;
            return ok;
        }

        /** Whether the engine moves a control by its modulators. */
        bool moves (te::AutomatableParameter& p)
        {
            if (! controlCanPlay (p))
                return false;

            for (auto a : p.getAssignments())
                if (! plays (*modulatorOf (*a)))
                    return false;

            return true;
        }

        /** A modulator the engine plays, made once for the song. */
        std::shared_ptr<ModulatorDevice> deviceFor (te::Modifier& m)
        {
            auto& d = devices[&m];

            if (d == nullptr)
            {
                auto state = choices.modulator ? choices.modulator (m) : engineModulatorFor (m);
                d = std::make_shared<ModulatorDevice> (&m, std::move (state), choices);
                order.push_back (d);
            }

            return d;
        }

        std::shared_ptr<LiveAmount> amountFor (te::AutomatableParameter::ModifierAssignment& a)
        {
            if (choices.amount)
                return choices.amount (a);

            auto amount = std::make_shared<LiveAmount>();
            amount->set (amountOf (a));
            return amount;
        }
    };

    /** One of Elsewhere's devices made on the engine's interface, played directly. The engine
        moves its controls: each automated one to where its automation has it at the start of
        each block (or piece of one), and each one modulators move by the engine's modulators,
        from where it's set (or automated) to. A control a modulator Tracktion plays moves, and
        every control while automation is being written, still moves as Tracktion moves it. */
    struct EngineDevice : Processor
    {
        struct Modulation
        {
            std::shared_ptr<EngineModulator> modulator;
            std::shared_ptr<LiveAmount> amount;
        };

        struct Control
        {
            Parameter* param = nullptr;                         // one of the engine's own, or
            te::ExternalPlugin* hosted = nullptr;               // a hosted plug-in's, set as Tracktion sets it
            int hostedIndex = -1;
            te::AutomatableParameter* tracktion = nullptr;
            Parameter::Range range;
            std::shared_ptr<LiveAutomation> automation;
            AutomationReader reader;
            float lowest = 0.0f, highest = 1.0f;
            std::vector<Modulation> modulation;
            bool hostedMoved = false;

            void move (float v)
            {
                if (param != nullptr)
                {
                    param->setAutomated (v);
                }
                else if (auto* p = hostedParam())
                {
                    // Only when it's different, as Tracktion only hands a plug-in a change
                    v = tracktion->snapToState (v);

                    if (p->getValue() != v)
                        p->setValue (v);

                    hostedMoved = true;
                }
            }

            void stop()
            {
                if (param != nullptr)
                {
                    param->stopAutomating();
                }
                else if (hostedMoved)
                {
                    // Back to where it's set (or where Tracktion has it while automation's written)
                    hostedMoved = false;

                    if (auto* p = hostedParam())
                        if (const auto v = tracktion->getCurrentValue(); p->getValue() != v)
                            p->setValue (v);
                }
            }

            /** Found again each time, as Tracktion does: a plug-in can remake its list. */
            juce::AudioProcessorParameter* hostedParam() const
            {
                if (hosted != nullptr)
                    if (auto* instance = hosted->getAudioPluginInstance())
                        return instance->getParameters()[hostedIndex];

                return nullptr;
            }
        };

        struct ControlPair
        {
            te::AutomatableParameter* tracktion = nullptr;
            Parameter* engine = nullptr;
            te::ExternalPlugin* hosted = nullptr;
            int hostedIndex = -1;
        };

        using Controls = std::vector<ControlPair>;

        /** sound: what plays its sound (kept: one this owns, for a hosted plug-in). */
        EngineDevice (te::Plugin::Ptr p, Processor& s, const Controls& pairs, const SongChoices& choices, ModulationPlan& plan,
                      std::shared_ptr<Processor> kept = {})
            : plugin (std::move (p)), keptSound (std::move (kept)), sound (s)
        {
            for (const auto& pair : pairs)
            {
                auto& tracktion = *pair.tracktion;
                Control c;
                c.param = pair.engine;
                c.hosted = pair.hosted;
                c.hostedIndex = pair.hostedIndex;
                c.tracktion = &tracktion;
                const auto& r = tracktion.valueRange;
                c.range = { r.start, r.end, r.interval, r.skew, r.symmetricSkew };
                const auto modulated = ! tracktion.getAssignments().isEmpty();

                if (modulated && ! plan.moves (tracktion))
                {
                    movedByTracktion = true;
                    controls.push_back (std::move (c));
                    continue;
                }

                if (tracktion.getCurve().getNumPoints() > 0)
                {
                    c.automation = choices.automation ? choices.automation (tracktion)
                                                      : std::make_shared<LiveAutomation> (automationOf (tracktion));
                    const auto range = tracktion.getValueRange();
                    c.lowest = range.getStart();
                    c.highest = range.getEnd();
                }

                // In the order Tracktion adds them up
                for (auto a : tracktion.getAssignments())
                    if (auto m = plan.modulatorOf (*a))
                        c.modulation.push_back ({ plan.deviceFor (*m)->state, plan.amountFor (*a) });

                controls.push_back (std::move (c));
            }
        }

        /** The controls of one of Elsewhere's devices. */
        static Controls controlsOf (ElsewhereDevice& device)
        {
            Controls c;

            for (size_t i = 0; i < device.getNumControls(); ++i)
                c.push_back ({ &device.getTracktionControl (i), &device.getEngineControl (i) });

            return c;
        }

        void prepare (const ProcessSpec& spec) override
        {
            sound.prepare (spec);
            latency = juce::roundToInt (plugin->getLatencySeconds() * spec.sampleRate);
        }

        void release() override                     { sound.release(); }

        void process (ProcessContext& ctx) override
        {
            auto& arm = plugin->edit.getAutomationRecordManager();
            const auto reading = arm.isReadingAutomation();
            const auto own = reading && ! arm.isWritingAutomation();

            // Its controls moved to where this block (or piece of one) is: by the engine where
            // it can, by Tracktion (as it moves a plug-in's before playing it) where it can't
            if (reading && (movedByTracktion || ! own) && plugin->isAutomationNeeded())
            {
                auto& transport = plugin->edit.getTransport();
                const auto useTransport = ! ctx.playing && transport.isPlayContextActive() && ! ctx.rendering;
                plugin->updateParameterStreams (useTransport ? transport.getPosition()
                                                             : te::TimePosition::fromSeconds (ctx.startSeconds));
            }

            for (auto& c : controls)
            {
                const auto* a = own && c.automation != nullptr ? c.automation->use() : nullptr;

                if (! c.modulation.empty())
                {
                    // Where it's automated to (as it is, kept within its travel below), where
                    // Tracktion has it while automation's written, or where it's set
                    const auto base = a != nullptr ? c.reader.valueAtSeconds (*a, ctx.startSeconds, ctx.tempo)
                                                   : (reading && ! own ? c.tracktion->getCurrentBaseValue()
                                                                       : c.tracktion->getCurrentExplicitValue());
                    float movement = 0.0f;

                    for (auto& m : c.modulation)
                    {
                        auto& out = m.modulator->output();

                        if (out.enabled.load (std::memory_order_relaxed))
                            movement += m.amount->get().movement (out.valueFor (ctx.startSeconds));
                    }

                    c.move (modulatedValue (c.range, base, movement));
                }
                else if (a != nullptr)
                {
                    c.move (std::clamp (c.reader.valueAtSeconds (*a, ctx.startSeconds, ctx.tempo), c.lowest, c.highest));
                }
                else
                {
                    c.stop();
                }

                if (c.automation != nullptr)
                    c.automation->done();
            }

            sound.process (ctx);
        }
        void reset() override                       { sound.reset(); }
        void allNotesOff() override                 { sound.allNotesOff(); }
        int getLatencySamples() const override      { return latency; }

        te::Plugin::Ptr plugin;
        te::Track::Ptr track { plugin != nullptr ? plugin->getOwnerTrack() : nullptr };   // kept while this plays it: a fader reads its folders from it
        std::shared_ptr<Processor> keptSound;
        Processor& sound;
        int latency = 0;
        std::vector<Control> controls;
        bool movedByTracktion = false;
    };

    /** Anything else (a device still made on Tracktion's interface, a fader), played through
        Tracktion's plug-in interface exactly as Tracktion plays it, until it moves over. */
    struct TracktionDevice : Processor
    {
        explicit TracktionDevice (te::Plugin::Ptr p) : plugin (std::move (p))
        {
            midi.reserve (1024);
        }

        ~TracktionDevice() override
        {
            if (initialised && ! plugin->baseClassNeedsInitialising())
                plugin->baseClassDeinitialise();
        }

        void prepare (const ProcessSpec& spec) override
        {
            plugin->baseClassInitialise ({ te::TimePosition(), spec.sampleRate, spec.maxBlockSize });
            initialised = true;
            sampleRate = spec.sampleRate;
            latency = juce::roundToInt (plugin->getLatencySeconds() * spec.sampleRate);
        }

        void process (ProcessContext& ctx) override
        {
            juce::AudioBuffer<float> buffer (ctx.audio.channels, ctx.audio.numChannels, ctx.numSamples);
            midi.clear();

            if (ctx.midi != nullptr)
            {
                for (auto m : *ctx.midi)
                    midi.addMidiMessage (juce::MidiMessage (m.data, (int) m.size, m.time), m.source);

                midi.isAllNotesOff = ctx.midi->allNotesOff;
            }

            // A plug-in hosted by Elsewhere is told where the song is by the engine
            const auto transport = hostTransportFor (ctx, sampleRate);
            const HostedTransport::Scoped given (transport);

            const te::PluginRenderContext rc { &buffer, 0, ctx.numSamples, &midi, 0.0,
                                               { te::TimePosition::fromSeconds (ctx.startSeconds), te::TimePosition::fromSeconds (ctx.endSeconds) },
                                               ctx.playing, false, ctx.rendering, false };

            // Its controls moved by the engine already (EngineDevice), or by Tracktion now
            if (controlsMovedByEngine)
                plugin->applyToBuffer (rc);
            else
                plugin->applyToBufferWithAutomation (rc);

            if (ctx.midi != nullptr)
            {
                ctx.midi->clear();

                for (auto& m : midi)
                    ctx.midi->add (m.getRawData(), (size_t) m.getRawDataSize(), m.getTimeStamp(), m.mpeSourceID);

                ctx.midi->allNotesOff = midi.isAllNotesOff;
            }
        }

        void reset() override                       { plugin->reset(); }
        void allNotesOff() override                 { plugin->midiPanic(); }
        int getLatencySamples() const override      { return latency; }

        te::Plugin::Ptr plugin;
        te::MidiMessageArray midi;
        bool initialised = false, controlsMovedByEngine = false;
        int latency = 0;
        double sampleRate = 48000.0;
    };

    //==============================================================================
    /**
        A plug-in hosted by one of Elsewhere's own hosts, played by the engine straight through
        host::Plugin: the notes it's given (a panic asked for, and the notes still sounding let
        go at a jump; a note started twice passed on once), its channels made to fit, its dry
        and wet levels, and where the song is. Brought up and put away through Tracktion's
        plug-in (TracktionDevice), which also plays one that isn't Elsewhere's own or takes MPE.
    */
    struct HostedSound : TracktionDevice
    {
        HostedSound (te::Plugin::Ptr p, te::ExternalPlugin& e) : TracktionDevice (std::move (p)), external (e)
        {
            controlsMovedByEngine = true;
            midiIn.reserve (4096);
            midiOut.reserve (4096);
        }

        void prepare (const ProcessSpec& spec) override
        {
            TracktionDevice::prepare (spec);
            scratch.setSize (2, spec.maxBlockSize, false, false, true);
            dry.setSize (2, spec.maxBlockSize, false, false, true);
        }

        void process (ProcessContext& ctx) override
        {
            if (! external.isReadyToPlay())
                return;

            if (! external.isEnabled())
            {
                external.takeMidiPanic();
                return;
            }

            // Never waits: while the plug-in's being changed, it's silent for the block
            const juce::ScopedTryLock lock (external.getProcessLock());

            if (! lock.isLocked())
            {
                silence (ctx);
                return;
            }

            auto* instance = external.getAudioPluginInstance();
            auto* plugin = hostedPluginOf (instance);

            if (plugin == nullptr || external.takesMpe())
            {
                TracktionDevice::process (ctx);
                return;
            }

            const juce::ScopedNoDenormals noDenormals;
            const auto numSamples = ctx.numSamples;

            midiIn.clear();

            if (ctx.midi != nullptr)
                notesIn (*ctx.midi, numSamples, ctx.playing);

            const auto transport = hostTransportFor (ctx, sampleRate);

            // Its play head kept where the block is, as Tracktion's plug-in keeps it (some
            // plug-ins ask it from other threads), and in tests, checked against what's given
            const te::PluginRenderContext rc { nullptr, 0, numSamples, nullptr, 0.0,
                                               { te::TimePosition::fromSeconds (ctx.startSeconds), te::TimePosition::fromSeconds (ctx.endSeconds) },
                                               ctx.playing, false, ctx.rendering, false };
            external.updatePlayHead (rc);
            checkAgainstPlayHead (instance, transport);

            const auto destChannels = ctx.audio.numChannels;
            const auto inputs = (int) plugin->getMainInputChannels(), outputs = (int) plugin->getMainOutputChannels();
            const auto channels = std::max (std::max (1, inputs), outputs);

            if (destChannels == channels)
            {
                juce::AudioBuffer<float> buffer (ctx.audio.channels, destChannels, numSamples);
                play (*plugin, buffer, transport);
            }
            else
            {
                if (scratch.getNumChannels() < channels || scratch.getNumSamples() < numSamples)
                    scratch.setSize (channels, std::max (numSamples, scratch.getNumSamples()), false, false, true);

                juce::AudioBuffer<float> buffer (scratch.getArrayOfWritePointers(), channels, numSamples);

                for (int c = 0; c < channels; ++c)
                {
                    if (c < destChannels)
                        buffer.copyFrom (c, 0, ctx.audio.channels[c], numSamples);
                    else
                        buffer.clear (c, 0, numSamples);
                }

                // A mono input given stereo, or stereo given to a mono input
                if (destChannels == 1 && inputs == 2)
                {
                    buffer.copyFrom (1, 0, buffer, 0, 0, numSamples);
                }
                else if (destChannels == 2 && inputs == 1)
                {
                    buffer.addFrom (0, 0, ctx.audio.channels[1], numSamples);
                    buffer.applyGain (0, 0, numSamples, 0.5f);
                }

                play (*plugin, buffer, transport);

                // Back, a mono output to both sides for what follows
                for (int c = 0; c < destChannels; ++c)
                {
                    auto* out = ctx.audio.channels[c];

                    if (c < channels)
                        std::copy (buffer.getReadPointer (c), buffer.getReadPointer (c) + numSamples, out);
                    else if (c < 2)
                        std::copy (buffer.getReadPointer (0), buffer.getReadPointer (0) + numSamples, out);
                    else
                        std::fill (out, out + numSamples, 0.0f);
                }
            }

            if (ctx.midi != nullptr)
            {
                ctx.midi->clear();
                ctx.midi->allNotesOff = false;

                std::stable_sort (midiOut.begin(), midiOut.end(), [] (const auto& a, const auto& b) { return a.time < b.time; });

                for (auto& m : midiOut)
                    ctx.midi->add (m.bytes, m.size, m.time / sampleRate, external.getMidiSourceID());
            }
        }

        void silence (ProcessContext& ctx)
        {
            for (int c = 0; c < ctx.audio.numChannels; ++c)
                std::fill (ctx.audio.channels[c], ctx.audio.channels[c] + ctx.numSamples, 0.0f);

            if (ctx.midi != nullptr)
            {
                ctx.midi->clear();
                ctx.midi->allNotesOff = false;
            }
        }

        /** As Tracktion's plug-in hands notes on: what's asked for first, at the block's start. */
        void notesIn (const MidiBuffer& incoming, int numSamples, bool playing)
        {
            auto add = [this] (uint32_t time, std::initializer_list<uint8_t> bytes)
            {
                host::MidiMessage m;
                m.time = time;
                m.size = (uint8_t) bytes.size();
                std::copy (bytes.begin(), bytes.end(), m.bytes);
                midiIn.push_back (m);
            };

            if (external.takeMidiPanic())
            {
                for (int chan = 1; chan <= 16; ++chan)
                {
                    add (0, { (uint8_t) (0xb0 | (chan - 1)), 123, 0 });     // all notes off
                    add (0, { (uint8_t) (0xb0 | (chan - 1)), 0x40, 0 });    // sustain off
                }
            }

            if (incoming.allNotesOff)
            {
                uint32_t sentOnChannel = 0;

                activeNotes.iterate ([&] (int chan, int note)
                {
                    add (0, { (uint8_t) (0x80 | (chan - 1)), (uint8_t) note, 0 });

                    if ((sentOnChannel & (1u << chan)) == 0)
                    {
                        sentOnChannel |= (1u << chan);
                        add (0, { (uint8_t) (0xb0 | (chan - 1)), 66, 0 });     // sostenuto off
                        add (0, { (uint8_t) (0xb0 | (chan - 1)), 64, 0 });     // sustain off

                        // Not while playing: some plug-ins ignore the notes after one
                        if (! playing)
                            add (0, { (uint8_t) (0xb0 | (chan - 1)), 123, 0 });
                    }
                });

                activeNotes.reset();
            }

            const auto first = midiIn.size();

            for (auto m : incoming)
            {
                if (m.size < 1 || m.size > 3)
                    continue;

                const auto status = m.data[0] & 0xf0;
                const auto chan = (m.data[0] & 0x0f) + 1;
                const auto note = m.size > 1 ? m.data[1] : 0;
                const auto velocity = m.size > 2 ? m.data[2] : 0;

                if (status == 0x90 && velocity > 0)
                {
                    if (activeNotes.isNoteActive (chan, note))
                        continue;

                    activeNotes.startNote (chan, note);
                }
                else if (status == 0x80 || status == 0x90)
                {
                    activeNotes.clearNote (chan, note);
                }

                host::MidiMessage h;
                h.time = (uint32_t) std::clamp (juce::roundToInt (m.time * sampleRate), 0, numSamples - 1);
                h.size = (uint8_t) m.size;
                std::copy (m.data, m.data + m.size, h.bytes);
                midiIn.push_back (h);
            }

            // In time order, those at the same time as they came
            std::stable_sort (midiIn.begin() + (std::ptrdiff_t) first, midiIn.end(), [] (const auto& a, const auto& b) { return a.time < b.time; });
        }

        /** The plug-in played over a buffer, with its dry and wet levels. */
        void play (host::Plugin& plugin, juce::AudioBuffer<float>& buffer, const host::Transport& transport)
        {
            const auto numSamples = buffer.getNumSamples();
            const auto dryLevel = external.dryGain->getCurrentValue();
            const auto wetLevel = external.wetGain->getCurrentValue();
            const auto keepDry = dryLevel > 0.00004f;

            if (keepDry)
            {
                if (dry.getNumChannels() < buffer.getNumChannels() || dry.getNumSamples() < numSamples)
                    dry.setSize (buffer.getNumChannels(), std::max (numSamples, dry.getNumSamples()), false, false, true);

                for (int c = 0; c < buffer.getNumChannels(); ++c)
                    dry.copyFrom (c, 0, buffer, c, 0, numSamples);
            }

            midiOut.clear();
            const auto numIn = std::min ((int) plugin.getMainInputChannels(), buffer.getNumChannels());
            const auto numOut = std::min ((int) plugin.getMainOutputChannels(), buffer.getNumChannels());

            plugin.process (buffer.getArrayOfReadPointers(), (uint32_t) numIn, buffer.getArrayOfWritePointers(), (uint32_t) numOut,
                            (uint32_t) numSamples, midiIn.data(), midiIn.size(), midiOut, transport);

            for (int c = numOut; c < buffer.getNumChannels(); ++c)
                buffer.clear (c, 0, numSamples);

            te::zeroDenormalisedValuesIfNeeded (buffer);

            if (wetLevel < 0.999f)
                buffer.applyGain (0, numSamples, wetLevel);

            if (keepDry)
                for (int c = 0; c < buffer.getNumChannels(); ++c)
                    buffer.addFrom (c, 0, dry.getReadPointer (c), numSamples, dryLevel);
        }

        te::ExternalPlugin& external;
        te::ActiveNoteList activeNotes;
        std::vector<host::MidiMessage> midiIn, midiOut;
        juce::AudioBuffer<float> scratch, dry;
    };

    //==============================================================================
    /** One of a track's modulators (an LFO, say), played where Tracktion plays it in the
        track's chain: the sound and MIDI pass through untouched, and it sees them (a note
        can restart an LFO). Its value moves along once a block (see Song::beforeEachBlock). */
    struct TracktionModifier : Processor
    {
        explicit TracktionModifier (te::Modifier::Ptr m) : modifier (std::move (m))
        {
            midi.reserve (1024);
        }

        ~TracktionModifier() override
        {
            if (initialised && ! modifier->baseClassNeedsInitialising())
                modifier->baseClassDeinitialise();
        }

        void prepare (const ProcessSpec& spec) override
        {
            if (initialised)
                modifier->baseClassDeinitialise();

            modifier->baseClassInitialise (spec.sampleRate, spec.maxBlockSize);
            initialised = true;
        }

        void process (ProcessContext& ctx) override
        {
            if (! te::getBoolParamValue (*modifier->enabledParam))
                return;

            juce::AudioBuffer<float> buffer (ctx.audio.channels, ctx.audio.numChannels, ctx.numSamples);
            midi.clear();

            if (ctx.midi != nullptr)
            {
                for (auto m : *ctx.midi)
                    midi.addMidiMessage (juce::MidiMessage (m.data, (int) m.size, m.time), m.source);

                midi.isAllNotesOff = ctx.midi->allNotesOff;
            }

            modifier->baseClassApplyToBuffer ({ &buffer, 0, ctx.numSamples, &midi, 0.0,
                                                { te::TimePosition::fromSeconds (ctx.startSeconds), te::TimePosition::fromSeconds (ctx.endSeconds) },
                                                ctx.playing, false, ctx.rendering, false });
        }

        te::Modifier::Ptr modifier;
        te::MidiMessageArray midi;
        bool initialised = false;
    };

    //==============================================================================
    /** A send's level as the song plays: where its automation and the engine's modulators
        move it, otherwise as it's set (or as Tracktion moves it while automation's written). */
    struct SendLevelMoved
    {
        SendLevelMoved (te::AuxSendPlugin& s, const SongChoices& choices, ModulationPlan& plan) : send (&s)
        {
            auto& gain = *send->gain;
            const auto& r = gain.valueRange;
            range = { r.start, r.end, r.interval, r.skew, r.symmetricSkew };

            if (! gain.getAssignments().isEmpty() && ! plan.moves (gain))
            {
                movedByTracktion = true;
                return;
            }

            if (gain.getCurve().getNumPoints() > 0)
                automation = choices.automation ? choices.automation (gain) : std::make_shared<LiveAutomation> (automationOf (gain));

            for (auto a : gain.getAssignments())
                if (auto m = plan.modulatorOf (*a))
                    modulation.push_back ({ plan.deviceFor (*m)->state, plan.amountFor (*a) });
        }

        void moveTo (const ProcessContext& ctx, double seconds) noexcept
        {
            auto& arm = send->edit.getAutomationRecordManager();
            const auto reading = arm.isReadingAutomation();
            const auto own = reading && ! arm.isWritingAutomation();

            if (reading && (movedByTracktion || ! own) && send->isAutomationNeeded())
            {
                auto& transport = send->edit.getTransport();
                const auto useTransport = ! ctx.playing && transport.isPlayContextActive() && ! ctx.rendering;
                send->updateParameterStreams (useTransport ? transport.getPosition() : te::TimePosition::fromSeconds (seconds));
            }

            auto& gain = *send->gain;
            const auto* a = own && automation != nullptr ? automation->use() : nullptr;
            bool isMoved = true;
            float v = 0.0f;

            if (! modulation.empty() && ! movedByTracktion)
            {
                const auto base = a != nullptr ? reader.valueAtSeconds (*a, seconds, ctx.tempo)
                                               : (reading && ! own ? gain.getCurrentBaseValue() : gain.getCurrentExplicitValue());
                float movement = 0.0f;

                for (auto& m : modulation)
                    if (auto& out = m.modulator->output(); out.enabled.load (std::memory_order_relaxed))
                        movement += m.amount->get().movement (out.valueFor (seconds));

                v = modulatedValue (range, base, movement);
            }
            else if (a != nullptr)
            {
                v = std::clamp (reader.valueAtSeconds (*a, seconds, ctx.tempo), std::min (range.start, range.end), std::max (range.start, range.end));
            }
            else
            {
                isMoved = false;
            }

            if (automation != nullptr)
                automation->done();

            value.store (v, std::memory_order_relaxed);
            moved.store (isMoved, std::memory_order_release);
        }

        float get() const noexcept
        {
            return moved.load (std::memory_order_acquire) ? value.load (std::memory_order_relaxed)
                                                          : send->gain->getCurrentValue();
        }

        struct Modulation
        {
            std::shared_ptr<EngineModulator> modulator;
            std::shared_ptr<LiveAmount> amount;
        };

        te::AuxSendPlugin* send = nullptr;
        te::Plugin::Ptr owner { send };     // kept as long as the level is
        Parameter::Range range;
        std::shared_ptr<LiveAutomation> automation;
        AutomationReader reader;
        std::vector<Modulation> modulation;
        bool movedByTracktion = false;
        std::atomic<float> value { 0.0f };
        std::atomic<bool> moved { false };
    };

    //==============================================================================
    struct Describer
    {
        te::Edit& edit;
        Song& song;
        const SongChoices& choices;
        juce::String whyNot;
        std::map<te::Track*, int> ids;
        bool hasModulators = false;     ///< any Tracktion plays
        std::set<int> frozenTracks;
        ModulationPlan modulation { edit, choices };

        /** The tracks a render picks, with everything in a submix folder it picks (unless it
            picks something else in or around that folder too), as renders always have. */
        juce::Array<te::Track*> pickedTracks() const
        {
            auto picked = choices.tracks;

            for (auto t : choices.tracks)
            {
                auto folder = dynamic_cast<te::FolderTrack*> (t);

                if (folder == nullptr || ! folder->isSubmixFolder())
                    continue;

                bool skip = false;

                for (auto other : choices.tracks)
                    if (t->isAChildOf (*other) || other->isAChildOf (*t))
                        skip = true;

                if (! skip)
                    for (auto child : folder->getAllSubTracks (true))
                        picked.addIfNotAlreadyThere (child);
            }

            return picked;
        }

        /** Whether a track goes to another track rather than the song's output. */
        static bool goesToATrack (te::Track& t)
        {
            if (auto at = dynamic_cast<te::AudioTrack*> (&t))
                return at->getOutput().getDestinationTrack() != nullptr;

            if (auto ft = dynamic_cast<te::FolderTrack*> (&t))
                if (auto* output = ft->getOutput())
                    return output->getDestinationTrack() != nullptr;

            return false;
        }

        /** Leaves out what a render of some of the song doesn't play. */
        bool pick()
        {
            if (choices.tracks.isEmpty())
                return true;

            const auto picked = pickedTracks();
            std::map<int, te::Track*> byId;

            for (auto& [t, id] : ids)
                byId[id] = t;

            std::vector<Song::Track> kept;

            for (auto& track : song.tracks)
            {
                auto* t = byId[track.id];
                const bool isFolder = track.kind == Song::Track::Kind::folder;

                if (isFolder && ! track.submix)
                {
                    kept.push_back (std::move (track));     // no sound of its own
                    continue;
                }

                if (t->isPartOfSubmix())
                {
                    bool insidePicked = false;

                    for (auto p : picked)
                        if (t->isAChildOf (*p))
                            insidePicked = true;

                    if (insidePicked)
                    {
                        if (! picked.contains (t))
                            continue;
                    }
                    else
                    {
                        if (! picked.contains (t))
                            continue;

                        // Played on its own, out of its folder: its own sound, as any track that
                        // goes to another is when it's rendered without it
                        track.folder = 0;
                    }
                }
                else if (! goesToATrack (*t) && ! picked.contains (t))
                {
                    continue;
                }

                kept.push_back (std::move (track));
            }

            // One that isn't picked plays only for the track it goes to, so not when that
            // doesn't play either (nor what goes into it)
            for (bool more = true; more;)
            {
                more = false;
                std::set<int> keptIds;

                for (auto& track : kept)
                    keptIds.insert (track.id);

                const auto before = kept.size();

                std::erase_if (kept, [&] (const Song::Track& track)
                {
                    auto* t = byId[track.id];
                    return track.kind == Song::Track::Kind::audio && ! picked.contains (t) && ! t->isPartOfSubmix()
                             && goesToATrack (*t) && keptIds.count (track.output) == 0;
                });

                more = kept.size() != before;
            }

            song.tracks = std::move (kept);
            return true;
        }

        bool fail (const juce::String& reason)
        {
            if (whyNot.isEmpty())
                whyNot = reason;

            return false;
        }

        int idOf (te::Track* t) const
        {
            if (auto i = ids.find (t); i != ids.end())
                return i->second;

            return 0;
        }

        /** A frozen track's sound: its freeze file, from the start for as long as the track
            (and what's routed into it) lasts, as it is, in the track's channels. */
        bool frozenFrom (te::AudioTrack& at, const TempoMap& tempo, Song::Track& track)
        {
            auto reader = FileReader::open (edit.engine, te::TemporaryFileManager::getFreezeFileForTrack (at));

            if (reader == nullptr)
                return fail ("a frozen track whose sound isn't ready");

            Clips::Audio c;
            c.endSeconds = at.getLengthIncludingInputTracks().inSeconds();

            for (auto& channel : at.getChannelConfiguration())
                c.channels.push_back (channel.indexInDevice);

            if (c.channels.empty() || c.channels.size() > 2)
                return fail ("a frozen track with more than two channels");

            c.level = [] { return Clips::Audio::Level(); };
            c.reader = std::move (reader);

            auto clips = std::make_shared<Clips> (tempo);
            clips->add (std::move (c));
            track.clips = std::move (clips);
            return true;
        }

        /** Tracks routed into a frozen one (or into those) are in its frozen sound already. */
        void dropWhatGoesIntoFrozen()
        {
            if (frozenTracks.empty())
                return;

            auto gone = frozenTracks;

            for (bool more = true; more;)
            {
                more = false;

                for (auto& t : song.tracks)
                    if (t.kind == Song::Track::Kind::audio && gone.count (t.output) > 0 && gone.insert (t.id).second)
                        more = true;
            }

            std::erase_if (song.tracks, [this, &gone] (const Song::Track& t)
            {
                return gone.count (t.id) > 0 && frozenTracks.count (t.id) == 0;
            });
        }

        /** A chain of devices, as Tracktion plays it. */
        bool devicesFrom (te::PluginList& list, bool heard, std::vector<Song::Device>& devices)
        {
            for (auto p : list)
            {
                // Those before a frozen track's freeze point are in its frozen sound
                if (choices.frozen && p->isFrozen())
                    continue;

                if (dynamic_cast<te::LevelMeterPlugin*> (p) != nullptr)
                {
                    if (choices.meters && p->isEnabled())
                        devices.push_back (deviceFor (*p));

                    continue;
                }

                if (auto send = dynamic_cast<te::AuxSendPlugin*> (p))
                {
                    if (! send->isEnabled())
                        continue;

                    Song::Device d;
                    d.kind = Song::Device::Kind::send;
                    d.bus = send->busNumber;
                    auto level = std::make_shared<SendLevelMoved> (*send, choices, modulation);
                    d.level = [level, heard]
                    {
                        return SendLevel::gain (level->get(), level->send->invertPhase.get(), heard);
                    };

                    // Its level moved along with the song, where its sound belongs: by the engine,
                    // or by Tracktion while automation's being written (a return's controls
                    // change nothing it plays)
                    if (send->isAutomationNeeded())
                        d.moveTo = [level] (const ProcessContext& ctx, double seconds)  { level->moveTo (ctx, seconds); };

                    devices.push_back (std::move (d));
                    continue;
                }

                if (auto ret = dynamic_cast<te::AuxReturnPlugin*> (p))
                {
                    if (! ret->isEnabled())
                        continue;

                    Song::Device d;
                    d.kind = Song::Device::Kind::receive;
                    d.bus = ret->busNumber;
                    devices.push_back (std::move (d));
                    continue;
                }

                if (dynamic_cast<te::RackInstance*> (p) != nullptr)
                    return fail ("a rack");

                if (dynamic_cast<te::InsertPlugin*> (p) != nullptr)
                    return fail ("an insert");

                if (p->isDisabled() || ! p->isEnabled())
                    continue;

                auto d = deviceFor (*p);

                if (p->getSidechainSourceID().isValid() && ! p->isMissing())
                {
                    // Keyed by a track, wired as Elsewhere wires it: the track's two channels to
                    // the device's first two, the key's to the two after
                    std::set<std::pair<int, int>> wires;

                    for (int i = 0; i < p->getNumWires(); ++i)
                        if (auto* w = p->getWire (i))
                            wires.insert ({ w->sourceChannelIndex.get(), w->destChannelIndex.get() });

                    if (wires != std::set<std::pair<int, int>> { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 } })
                        return fail ("a sidechain into " + p->getName() + " wired another way");

                    auto* source = te::findTrackForID (edit, p->getSidechainSourceID());
                    d.keyFrom = idOf (source);

                    if (d.keyFrom == 0)
                        return fail ("a sidechain into " + p->getName() + " from something the song doesn't have");
                }

                devices.push_back (std::move (d));
            }

            return true;
        }

        /** A hosted plug-in, played by the engine (HostedSound), its controls moved by the
            engine where they're automated or modulated. */
        std::shared_ptr<Processor> hostedDevice (te::Plugin::Ptr ptr, te::ExternalPlugin& plugin)
        {
            auto sound = std::make_shared<HostedSound> (ptr, plugin);
            EngineDevice::Controls controls;

            for (auto* control : plugin.getAutomatableParameters())
                if (control->getCurve().getNumPoints() > 0 || ! control->getAssignments().isEmpty())
                    if (const auto index = plugin.getHostedParameterIndexFor (*control); index >= 0)
                        controls.push_back ({ control, nullptr, &plugin, index });

            if (controls.empty())
                return sound;

            return std::make_shared<EngineDevice> (std::move (ptr), *sound, controls, choices, modulation, sound);
        }

        Song::Device deviceFor (te::Plugin& p)
        {
            Song::Device d;
            te::Plugin::Ptr ptr (&p);

            if (auto* device = dynamic_cast<ElsewhereDevice*> (&p); device != nullptr && device->playsOnEngine())
                d.processor = std::make_shared<EngineDevice> (ptr, *device, EngineDevice::controlsOf (*device), choices, modulation);
            else if (auto* fader = dynamic_cast<VolumeAndPanPlugin*> (&p))
                d.processor = std::make_shared<EngineDevice> (ptr, fader->getPlayedByEngine(),
                                                              EngineDevice::Controls { { fader->volParam.get(), &fader->getProcessor().volume },
                                                                                       { fader->panParam.get(), &fader->getProcessor().pan } },
                                                              choices, modulation);
            else if (auto* hosted = dynamic_cast<te::ExternalPlugin*> (&p); hosted != nullptr && engineMovesControlsOf (*hosted))
                d.processor = hostedDevice (ptr, *hosted);
            else
                d.processor = std::make_shared<TracktionDevice> (ptr);

            d.matchLevel = p.isGainMatched();
            d.matchLevelDb = &p.gainMatchDb;

            // Played in fine pieces if it had automation when the song was described, as
            // Tracktion decides when it builds its graph
            d.finelyTimed = p.isAutomationNeeded();
            return d;
        }

        /** A track's (or the song output's) modulators that play at one place in its chain. */
        bool modifiersFrom (te::Track* t, te::Modifier::ProcessingPosition where, std::vector<Song::Device>& devices)
        {
            auto* list = t != nullptr ? t->getModifierList() : nullptr;

            if (list == nullptr)
                return true;

            for (auto& m : list->getModifiers())
            {
                if (m->getProcessingPosition() != where)
                    continue;

                Song::Device d;

                if (modulation.plays (*m))
                {
                    d.processor = modulation.deviceFor (*m);
                }
                else
                {
                    d.processor = std::make_shared<TracktionModifier> (m);
                    hasModulators = true;
                }

                devices.push_back (std::move (d));
            }

            return true;
        }

        bool clipsFrom (te::AudioTrack& at, const TempoMap& tempo, Song::Track& track)
        {
            auto clips = std::make_shared<Clips> (tempo);

            for (auto clip : at.getClips())
            {
                if (clip->disabled)
                    continue;

                if (auto* plugins = clip->getPluginList(); plugins != nullptr && ! plugins->getPlugins().isEmpty())
                    return fail ("effects on a clip");

                if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                {
                    if (! midiClip (*mc, *clips, tempo))
                        return false;
                }
                else if (auto* ac = dynamic_cast<te::AudioClipBase*> (clip); ac != nullptr && dynamic_cast<te::ContainerClip*> (clip) == nullptr)
                {
                    if (! audioClip (*ac, *clips, tempo))
                        return false;
                }
                else
                {
                    return fail ("a clip that isn't MIDI or audio");
                }
            }

            track.clips = std::move (clips);
            return true;
        }

        //==============================================================================
        static std::shared_ptr<te::LaunchHandle> launchHandleOf (te::Clip& c)
        {
            if (auto* acb = dynamic_cast<te::AudioClipBase*> (&c))
                return acb->getLaunchHandle();

            if (auto* mc = dynamic_cast<te::MidiClip*> (&c))
                return mc->getLaunchHandle();

            if (auto* sc = dynamic_cast<te::StepClip*> (&c))
                return sc->getLaunchHandle();

            return {};
        }

        /** A MIDI clip played in beats: a Session clip (with no range, from where it's
            launched), or one in the Arrangement whose stretched file is switched off. */
        /** A MIDI clip played in beats as the engine reads it from its own tree of the song
            (what it plays, its channel, loop, offset and quantising), if it can. */
        bool beatMidiFromTree (te::MidiClip& mc, Session::LoopingMidi::Clip& clip)
        {
            auto* history = EditHistory::of (edit);
            auto* node = history != nullptr ? history->getMirror().nodeFor (mc.state) : nullptr;

            if (node == nullptr)
                return false;

            const song::MidiClip view { { *node } };
            std::vector<song::MidiEvent> events;
            std::string notHere;
            auto* track = mc.getAudioTrack();
            auto bankFor = [track] (int bank) { return track != nullptr ? track->getIdForBank (bank) : bank; };

            if (! view.playbackInBeats (bankFor, events, notHere))
                return false;

            for (auto& e : events)
                clip.sequence.add (e.bytes.data(), e.bytes.size(), e.seconds);

            const auto tempo = TempoMap::fromSong (history->getMirror().tree().root());
            clip.firstChannel = view.channel();
            clip.endChannel = view.channel() + 1;
            clip.loop = { view.loopStartBeats(), view.loopStartBeats() + view.loopLengthBeats() };
            clip.offset = view.offsetInBeats (tempo);

            const auto q = view.quantise();
            clip.quantise.enabled = q.enabled;
            clip.quantise.fraction = q.fraction;
            clip.quantise.proportion = q.proportion;
            return true;
        }

        bool beatMidi (te::MidiClip& mc, std::optional<Session::Beats> range, std::unique_ptr<Session::LoopingMidi>& player)
        {
            Session::LoopingMidi::Clip clip;
            clip.mpe = mc.getMPEMode();

            if (auto* groove = edit.engine.getGrooveTemplateManager().getTemplateByName (mc.getGrooveTemplate());
                groove != nullptr && ! groove->isEmpty())
            {
                clip.groove.notesPerBeat = groove->getNotesPerBeat();

                for (int i = 0; i < groove->getNumberOfNotes(); ++i)
                    clip.groove.latenesses.push_back ((double) groove->getLatenessProportion (i, mc.getGrooveStrength()));
            }

            if (range)
                clip.range = *range;

            if (! beatMidiFromTree (mc, clip))
            {
                // Tracktion times an MPE clip's notes in seconds even when it's played in beats
                if (clip.mpe)
                    return fail ("a comped MPE clip played in beats");

                const auto sequence = mc.getSequence().exportToPlaybackMidiSequence (mc, te::MidiList::TimeBase::beatsRaw, false);

                for (auto* e : sequence)
                    clip.sequence.add (e->message.getRawData(), (size_t) e->message.getRawDataSize(), e->message.getTimeStamp());

                const auto channel = mc.getMidiChannel().getChannelNumber();
                clip.firstChannel = channel;
                clip.endChannel = channel + 1;

                const auto loop = mc.getLoopRangeBeats();
                clip.loop = { loop.getStart().inBeats(), loop.getEnd().inBeats() };
                clip.offset = mc.getOffsetInBeats().inBeats();

                const auto& q = mc.getQuantisation();
                clip.quantise.enabled = q.isEnabled();
                clip.quantise.fraction = q.roundBeatToNearestNonZero (te::BeatPosition()).inBeats();
                clip.quantise.proportion = q.getProportion();
            }

            clip.level = [level = mc.getLiveClipLevel()]
            {
                return Session::LoopingMidi::Level { level.getGain(), level.isMute() };
            };

            player = std::make_unique<Session::LoopingMidi> (std::move (clip), choices.session != nullptr ? choices.session->midi (mc.itemID.getRawID())
                                                                                                          : nullptr);
            return true;
        }

        /** An audio clip played in beats, stretched to the song's tempo as it plays (or at its
            own speed, if it doesn't follow the tempo): a Session clip (with no range, from where
            it's launched), or one in the Arrangement whose stretched file is switched off.
            `nothingToPlay` if it has no file to play. */
        static Speaker speakerOf (juce::AudioChannelSet::ChannelType t)
        {
            using C = juce::AudioChannelSet;

            switch (t)
            {
                case C::left: case C::leftCentre: case C::wideLeft:     return Speaker::left;
                case C::right: case C::rightCentre: case C::wideRight:  return Speaker::right;
                case C::centre:                                         return Speaker::centre;
                case C::LFE: case C::LFE2:                              return Speaker::lfe;
                case C::leftSurround: case C::leftSurroundSide: case C::leftSurroundRear:       return Speaker::leftBack;
                case C::rightSurround: case C::rightSurroundSide: case C::rightSurroundRear:    return Speaker::rightBack;
                case C::centreSurround:                                 return Speaker::centreBack;
                case C::topFrontLeft: case C::topRearLeft: case C::topSideLeft:     return Speaker::leftHigh;
                case C::topFrontRight: case C::topRearRight: case C::topSideRight:  return Speaker::rightHigh;
                case C::topMiddle: case C::topFrontCentre: case C::topRearCentre:   return Speaker::centreHigh;
                case C::ambisonicACN0:                                  return Speaker::ambisonicW;
                case C::ambisonicACN1:                                  return Speaker::ambisonicY;
                default: break;
            }

            if (t >= C::ambisonicACN2 && t <= C::ambisonicACN35 && t != C::topSideLeft && t != C::topSideRight)
                return Speaker::ambisonicOther;

            return Speaker::unknown;
        }

        /** The file's channels a clip plays: one or two as they are, more folded into stereo
            (FoldDown.h) through a reader of their own. False for none. */
        static bool channelsOf (const te::ChannelConfiguration& config, std::shared_ptr<AudioReader>& reader, std::vector<int>& channels)
        {
            std::vector<int> picked;
            std::vector<Speaker> speakers;

            for (auto& channel : config)
            {
                picked.push_back (channel.indexInDevice);
                speakers.push_back (speakerOf (channel.channel));
            }

            if (picked.empty())
                return false;

            if (picked.size() <= 2)
            {
                channels = std::move (picked);
                return true;
            }

            reader = std::make_shared<FoldedReader> (reader, std::move (picked), std::move (speakers));
            channels = { 0, 1 };
            return true;
        }

        bool beatAudio (te::AudioClipBase& ac, std::optional<BeatAudio::Beats> range, const TempoMap& tempo,
                        std::unique_ptr<BeatAudio>& player, bool& nothingToPlay)
        {
            nothingToPlay = false;

            if (dynamic_cast<te::ContainerClip*> (&ac) != nullptr)
                return fail ("a container clip");

            if (ac.canUseProxy())
                return fail ("a clip in beats played from its stretched file");

            if (ac.isUsingARA())
                return fail ("an audio clip edited in a plug-in");

            if (ac.getAutoPitch())
                return fail ("an audio clip that follows the song's key as it plays");

            if ((ac.getFadeInBehaviour() == te::AudioClipBase::speedRamp && ac.getFadeIn() > te::TimeDuration())
                 || (ac.getFadeOutBehaviour() == te::AudioClipBase::speedRamp && ac.getFadeOut() > te::TimeDuration()))
                return fail ("a fade that slows a clip down");

            if (ac.getResamplingQuality() != te::ResamplingQuality::lagrange)
                return fail ("an audio clip resampled another way");

            const auto mode = ac.getActualTimeStretchMode();

            // (One that doesn't follow the tempo can be resampled instead)
            if (mode != te::TimeStretcher::signalsmithDefault && mode != te::TimeStretcher::signalsmithCheaper
                 && ! (mode == te::TimeStretcher::disabled && ! ac.getAutoTempo()))
                return fail ("an audio clip stretched another way");

            const te::AudioFile file (ac.getPlaybackFile());

            if (file.isNull() || (! file.isValid() && ! ac.isGeneratingPlaybackFile()))
            {
                nothingToPlay = true;
                return true;
            }

            auto wi = ac.getWaveInfo();
            auto& li = ac.getLoopInfo();

            // One that doesn't follow the tempo (or has no tempo of its own to follow) plays at
            // its own speed from wherever it starts
            const bool followsTempo = ac.getAutoTempo() && li.getNumBeats() > 0 && wi.hashCode != 0;

            auto reader = FileReader::open (edit.engine, file.getFile());

            if (reader == nullptr)
                return fail ("an audio clip whose sound isn't ready (" + file.getFile().getFullPathName() + ")");

            BeatAudio::Clip clip;
            std::shared_ptr<AudioReader> fileReader = reader;

            if (! channelsOf (ac.getActiveChannelConfiguration(), fileReader, clip.channels))
                return fail ("an audio clip with no channels");

            const auto beatLength = edit.engine.getEngineBehaviour().lengthOfOneBeatDependsOnTimeSignature()
                                        ? BeatLength::followsTimeSignature : BeatLength::alwaysQuarterNote;
            if (range)
                clip.range = *range;

            if (followsTempo)
            {
                clip.fileTempo = TempoMap ({ TempoChange { 0.0, li.getBpm (wi), 1.0f } },
                                           { TimeSigChange { 0.0, li.getNumerator(), li.getDenominator(), false } },
                                           {}, beatLength);

                const auto loop = ac.getLoopRangeBeats();
                clip.loop = { loop.getStart().inBeats(), loop.getEnd().inBeats() };
                clip.offset = ac.getOffsetInBeats().inBeats();
            }
            else
            {
                // Its file's seconds, as beats at 60 BPM
                clip.fileTempo = TempoMap ({ TempoChange { 0.0, 60.0, 1.0f } }, { TimeSigChange { 0.0, 4, 4, false } }, {}, beatLength);
                clip.followsTempo = false;
                clip.songTempo = tempo;
                clip.speed = ac.getSpeedRatio() > 0.0 ? ac.getSpeedRatio() : 1.0;
                clip.keepsPitch = mode != te::TimeStretcher::disabled;

                const auto loop = ac.getLoopRange();
                clip.loop = { loop.getStart().inSeconds(), loop.getEnd().inSeconds() };
                clip.offset = ac.getPosition().getOffset().inSeconds() * clip.speed;
            }
            clip.cheaper = mode == te::TimeStretcher::signalsmithCheaper;
            clip.semitones = ac.getPitchChange();

            // Its warp markers: each a place in the file and where it lands, warped
            if (ac.getWarpTime())
                for (auto* m : ac.getWarpTimeManager().getMarkers())
                    clip.warp.push_back ({ m->sourceTime.inSeconds(), m->warpTime.inSeconds() });

            clip.level = [level = ac.getLiveClipLevel()]
            {
                return BeatAudio::Level { level.getGainIncludingMute(), level.getPan() };
            };

            // What it plays, summed up: while it's the same, it carries on from one graph to the next
            auto combine = [&clip] (auto v) { clip.hash = clip.hash * 1099511628211ull ^ (uint64_t) std::hash<std::decay_t<decltype (v)>>() (v); };
            combine ((float) clip.range.start);
            combine ((float) clip.range.end);
            combine ((float) clip.loop.start);
            combine ((float) clip.loop.end);
            combine ((float) clip.offset);
            combine (ac.itemID.getRawID());
            combine (clip.channels.size());
            combine (file.getHash());
            combine ((int) mode);
            combine (clip.semitones);
            combine (li.getBpm (wi));
            combine (li.getNumerator());
            combine (li.getDenominator());
            combine (clip.followsTempo);
            combine (clip.speed);
            combine (clip.keepsPitch);

            for (auto& m : clip.warp)
            {
                combine (m.source);
                combine (m.warped);
            }

            clip.reader = std::move (fileReader);
            player = std::make_unique<BeatAudio> (std::move (clip), choices.session != nullptr ? choices.session->audio (ac.itemID.getRawID())
                                                                                               : nullptr);
            return true;
        }

        /** A track's Session clips: played live through a switch between them and its
            clips; for a render, left out. */
        bool sessionFrom (te::AudioTrack& at, const TempoMap& tempo, Song::Track& track)
        {
            // A render plays the song's Arrangement, the same every time: what's playing in the
            // Session as it renders is a performance, kept by recording it into the Arrangement
            if (choices.session == nullptr)
                return true;

            std::vector<std::unique_ptr<Session::Slot>> slots;

            for (auto slot : at.getClipSlotList().getClipSlots())
            {
                auto* c = slot->getClip();

                if (c == nullptr || c->disabled)
                    continue;

                auto* mc = dynamic_cast<te::MidiClip*> (c);
                auto* acb = dynamic_cast<te::AudioClipBase*> (c);

                if (mc == nullptr && acb == nullptr)
                    return fail ("a Session clip that's neither MIDI nor audio");

                auto handle = Launching::engineHandleOf (launchHandleOf (*c));

                if (handle == nullptr)
                    return fail ("a Session clip launched by Tracktion");

                std::unique_ptr<Session::LoopingMidi> midiPlayer;
                std::unique_ptr<BeatAudio> audioPlayer;

                if (mc != nullptr)
                {
                    if (! beatMidi (*mc, std::nullopt, midiPlayer))
                        return false;
                }
                else
                {
                    bool nothingToPlay = false;

                    if (! beatAudio (*acb, std::nullopt, tempo, audioPlayer, nothingToPlay))
                        return false;

                    if (nothingToPlay)
                        continue;
                }

                // How long it plays before it stops by itself (and its follow action, if any,
                // starts): for ever if it loops, unless it's set to stop sooner
                std::optional<double> stopAfter;

                if (! c->isLooping())
                    stopAfter = c->getLengthInBeats().inBeats();

                switch (c->followActionDurationType.get())
                {
                    case te::Clip::FollowActionDurationType::beats:
                        if (auto afterBeats = c->followActionBeats.get(); afterBeats > te::BeatDuration())
                            stopAfter = afterBeats.inBeats();

                        break;

                    case te::Clip::FollowActionDurationType::loops:
                        if (c->isLooping())
                        {
                            if (auto afterLoops = c->followActionNumLoops.get(); afterLoops > 0.0)
                                stopAfter = ((c->getLoopLengthBeats() * afterLoops) - c->getOffsetInBeats()).inBeats();
                        }
                        else
                        {
                            stopAfter = (c->getLengthInBeats() - c->getOffsetInBeats()).inBeats();
                        }

                        break;
                }

                std::function<void (double)> followAction;

                if (auto action = te::createFollowAction (*c))
                    followAction = [action] (double beat) { action (te::MonotonicBeat { te::BeatPosition::fromBeats (beat) }); };

                slots.push_back (std::make_unique<Session::Slot> (std::move (handle), stopAfter, std::move (followAction),
                                                                  std::move (midiPlayer), std::move (audioPlayer),
                                                                  choices.session->slot (slot->itemID.getRawID())));
            }

            track.session = std::make_shared<Session::Switch> (tempo, track.clips, std::move (slots),
                                                               [t = te::AudioTrack::Ptr (&at)] { return ! t->playSlotClips.get(); },
                                                               choices.session->track (at.itemID.getRawID()));
            return true;
        }

        /** What a MIDI clip plays, read by the engine from its own tree of the song when it
            can (see song::MidiClip::playback), and from Tracktion's clip otherwise. */
        void playbackOf (te::MidiClip& mc, const TempoMap& tempo, Clips::Midi& c)
        {
            if (auto* history = EditHistory::of (edit))
            {
                if (auto* node = history->getMirror().nodeFor (mc.state))
                {
                    std::vector<song::MidiEvent> events;
                    std::string notHere;
                    auto* track = mc.getAudioTrack();
                    auto bankFor = [track] (int bank) { return track != nullptr ? track->getIdForBank (bank) : bank; };

                    if (song::MidiClip { { *node } }.playback (tempo, bankFor, events, notHere))
                    {
                        for (auto& e : events)
                            c.add (e.bytes.data(), e.bytes.size(), e.seconds);

                        return;
                    }
                }
            }

            const auto sequence = mc.getSequenceLooped().exportToPlaybackMidiSequence (mc, te::MidiList::TimeBase::seconds, mc.getMPEMode());

            for (auto* e : sequence)
                c.add (e->message.getRawData(), (size_t) e->message.getRawDataSize(), e->message.getTimeStamp());
        }

        bool midiClip (te::MidiClip& mc, Clips& clips, const TempoMap& tempo)
        {
            const auto position = mc.getPosition();

            // Played in beats as the song plays
            if (! mc.canUseProxy())
            {
                std::unique_ptr<Session::LoopingMidi> player;

                if (! beatMidi (mc, Session::Beats { mc.getStartBeat().inBeats(), mc.getEndBeat().inBeats() }, player))
                    return false;

                Clips::Midi c;
                c.startSeconds = position.getStart().inSeconds();
                c.endSeconds = position.getEnd().inSeconds();
                c.headSeconds = mc.getHead().inSeconds();
                c.tailSeconds = mc.getTail().inSeconds();
                c.inBeats = std::move (player);
                clips.add (std::move (c));
                return true;
            }

            const auto level = mc.getLiveClipLevel();
            const auto channel = mc.getMidiChannel().getChannelNumber();

            Clips::Midi c;
            c.startSeconds = position.getStart().inSeconds();
            c.endSeconds = position.getEnd().inSeconds();
            c.headSeconds = mc.getHead().inSeconds();
            c.tailSeconds = mc.getTail().inSeconds();
            c.firstChannel = channel;
            c.endChannel = channel + 1;
            c.gain = level.getGain();
            c.mute = level.isMute();
            c.mpe = mc.getMPEMode();

            playbackOf (mc, tempo, c);
            clips.add (std::move (c));
            return true;
        }

        static Clips::Curve curveOf (te::AudioFadeCurve::Type t)
        {
            switch (t)
            {
                case te::AudioFadeCurve::convex:   return Clips::Curve::convex;
                case te::AudioFadeCurve::concave:  return Clips::Curve::concave;
                case te::AudioFadeCurve::sCurve:   return Clips::Curve::sCurve;
                case te::AudioFadeCurve::linear:
                default:                           return Clips::Curve::linear;
            }
        }

        /** Where an audio clip is and how it plays: read by the engine from its own tree of the
            song when it can, and from Tracktion's clip otherwise (with the engine off, or a clip
            whose fades are worked out from the clips either side of it). */
        struct AudioTiming
        {
            double start = 0.0, end = 0.0, offset = 0.0, speed = 1.0;
            double startBeat = 0.0, endBeat = 0.0;
            double loopStart = 0.0, loopEnd = 0.0;
            double fadeIn = 0.0, fadeOut = 0.0;
            Clips::Curve fadeInCurve = Clips::Curve::linear, fadeOutCurve = Clips::Curve::linear;
            bool fadeInSlows = false, fadeOutSlows = false;
        };

        static Clips::Curve curveOf (song::AudioClip::Curve t)
        {
            switch (t)
            {
                case song::AudioClip::Curve::convex:   return Clips::Curve::convex;
                case song::AudioClip::Curve::concave:  return Clips::Curve::concave;
                case song::AudioClip::Curve::sCurve:   return Clips::Curve::sCurve;
                case song::AudioClip::Curve::linear:
                default:                               return Clips::Curve::linear;
            }
        }

        AudioTiming timingOf (te::AudioClipBase& ac, const TempoMap& tempo)
        {
            AudioTiming t;

            if (auto* history = EditHistory::of (edit))
            {
                if (auto* node = history->getMirror().nodeFor (ac.state))
                {
                    const song::AudioClip clip { { *node } };

                    if (! clip.autoCrossfade())
                    {
                        const auto loop = clip.loopRange (tempo);
                        t.start = clip.startSeconds();
                        t.end = clip.endSeconds();
                        t.offset = clip.offsetSeconds();
                        t.speed = clip.speed();
                        t.startBeat = tempo.toBeats (t.start);
                        t.endBeat = tempo.toBeats (t.end);
                        t.loopStart = loop.start;
                        t.loopEnd = loop.end;
                        t.fadeIn = clip.fadeInSeconds();
                        t.fadeOut = clip.fadeOutSeconds();
                        t.fadeInCurve = curveOf (clip.fadeInCurve());
                        t.fadeOutCurve = curveOf (clip.fadeOutCurve());
                        t.fadeInSlows = clip.fadeInSlows();
                        t.fadeOutSlows = clip.fadeOutSlows();
                        return t;
                    }
                }
            }

            const auto position = ac.getPosition();
            const auto loop = ac.getLoopRange();
            t.start = position.getStart().inSeconds();
            t.end = position.getEnd().inSeconds();
            t.offset = position.getOffset().inSeconds();
            t.speed = ac.getSpeedRatio();
            t.startBeat = ac.getStartBeat().inBeats();
            t.endBeat = ac.getEndBeat().inBeats();
            t.loopStart = loop.getStart().inSeconds();
            t.loopEnd = loop.getEnd().inSeconds();
            t.fadeIn = ac.getFadeIn().inSeconds();
            t.fadeOut = ac.getFadeOut().inSeconds();
            t.fadeInCurve = curveOf (ac.getFadeInType());
            t.fadeOutCurve = curveOf (ac.getFadeOutType());
            t.fadeInSlows = ac.getFadeInBehaviour() == te::AudioClipBase::speedRamp;
            t.fadeOutSlows = ac.getFadeOutBehaviour() == te::AudioClipBase::speedRamp;
            return t;
        }

        bool audioClip (te::AudioClipBase& ac, Clips& clips, const TempoMap& tempo)
        {
            if (! ac.canUseProxy())
                return audioClipInBeats (ac, clips, tempo);

            if (ac.isUsingARA())
                return fail ("an audio clip edited in a plug-in");

            const auto timing = timingOf (ac, tempo);

            if ((timing.fadeInSlows && timing.fadeIn > 0.0) || (timing.fadeOutSlows && timing.fadeOut > 0.0))
                return fail ("a fade that slows a clip down");

            const te::AudioFile file (ac.getPlaybackFile());

            if (file.isNull())
                return true;    // nothing to play

            auto reader = FileReader::open (edit.engine, file.getFile());

            if (reader == nullptr)
                return fail ("an audio clip whose sound isn't ready (" + file.getFile().getFullPathName() + ")");

            const auto stretched = ac.usesTimeStretchedProxy();

            Clips::Audio c;
            c.startSeconds = timing.start;
            c.endSeconds = timing.end;
            c.headSeconds = ac.getHead().inSeconds();
            c.tailSeconds = ac.getTail().inSeconds();

            if (! stretched)
            {
                c.offsetSeconds = timing.offset;
                c.loopStartSeconds = timing.loopStart;
                c.loopEndSeconds = timing.loopEnd;
                c.speed = timing.speed;
            }

            std::shared_ptr<AudioReader> fileReader = reader;

            if (! channelsOf (ac.getOutputChannelConfiguration(), fileReader, c.channels))
                return fail ("an audio clip with no channels");

            c.level = [level = ac.getLiveClipLevel()]
            {
                return Clips::Audio::Level { level.getGainIncludingMute(), level.getPan() };
            };

            if (timing.fadeIn > 0.0 || timing.fadeOut > 0.0)
            {
                c.fadeInStart = c.startSeconds;
                c.fadeInEnd = timing.start + timing.fadeIn;
                c.fadeOutStart = timing.end - timing.fadeOut;
                c.fadeOutEnd = c.endSeconds;
                c.fadeInCurve = timing.fadeInCurve;
                c.fadeOutCurve = timing.fadeOutCurve;
            }

            c.reader = std::move (fileReader);
            clips.add (std::move (c));
            return true;
        }

        /** An audio clip in the Arrangement whose stretched file is switched off (as a clip
            moved there from a slot is): stretched to the song's tempo as it plays. */
        bool audioClipInBeats (te::AudioClipBase& ac, Clips& clips, const TempoMap& tempo)
        {
            const auto timing = timingOf (ac, tempo);
            std::unique_ptr<BeatAudio> player;
            bool nothingToPlay = false;

            if (! beatAudio (ac, BeatAudio::Beats { timing.startBeat, timing.endBeat }, tempo, player, nothingToPlay))
                return false;

            if (nothingToPlay)
                return true;

            Clips::Audio c;
            c.startSeconds = timing.start;
            c.endSeconds = timing.end;
            c.headSeconds = ac.getHead().inSeconds();
            c.tailSeconds = ac.getTail().inSeconds();

            for (auto& channel : ac.getActiveChannelConfiguration())
                c.channels.push_back (channel.indexInDevice);

            // Its fades, where its beats fall in the song's seconds
            if (timing.fadeIn > 0.0 || timing.fadeOut > 0.0)
            {
                const auto from = tempo.toSeconds (timing.startBeat), to = tempo.toSeconds (timing.endBeat);
                c.fadeInStart = from;
                c.fadeInEnd = from + timing.fadeIn;
                c.fadeOutStart = to - timing.fadeOut;
                c.fadeOutEnd = to;
                c.fadeInCurve = timing.fadeInCurve;
                c.fadeOutCurve = timing.fadeOutCurve;
            }

            c.inBeats = std::move (player);
            clips.add (std::move (c));
            return true;
        }

        bool describe (const TempoMap& tempo)
        {
            if (edit.masterFadeIn > te::TimeDuration() || edit.masterFadeOut > te::TimeDuration())
                return fail ("a fade on the song's output");

            auto tracks = te::getAllTracks (edit);

            for (auto t : tracks)
                if (dynamic_cast<te::AudioTrack*> (t) != nullptr || dynamic_cast<te::FolderTrack*> (t) != nullptr)
                    ids[t] = (int) ids.size() + 1;

            // How the tracks are heard and where each one's sound goes, from the engine's tree
            // of the song when it has one
            const ValueTreeMirror* mirror = nullptr;
            std::optional<song::Routing> routing;
            std::map<const Node*, te::Track*> trackFor;

            if (auto* history = EditHistory::of (edit))
            {
                mirror = &history->getMirror();
                routing.emplace (mirror->tree().root());

                for (auto t : tracks)
                    if (auto* n = mirror->nodeFor (t->state))
                        trackFor[n] = t;
            }

            auto nodeOf = [&] (te::Track* t) -> const Node*
            {
                return routing ? mirror->nodeFor (t->state) : nullptr;
            };

            // Played live, a track sent to an audio output other than the main one goes there on its
            // own, and one sent to an output that's switched off isn't played at all, as Tracktion
            // leaves it out (a render takes every track through the song's output)
            auto otherOutputFor = [&] (te::TrackOutput* output, Song::Track& track)
            {
                if (! choices.otherOutputsTapped || output == nullptr || track.output != 0 || output->getDestinationTrack() != nullptr)
                    return;

                if (auto* device = output->getOutputDevice (false))
                {
                    if (! device->isEnabled())
                        track.plays = false;
                    else
                        track.otherOutput = otherOutputOf (edit.engine, *device);
                }
            };

            auto outputOf = [&] (const Node& n) -> int
            {
                auto* dest = routing->destination (n);
                auto i = dest != nullptr ? trackFor.find (dest) : trackFor.end();
                return i != trackFor.end() ? idOf (i->second) : 0;
            };

            for (auto t : tracks)
            {
                const auto id = idOf (t);

                if (id == 0)
                    continue;

                Song::Track track;
                track.id = id;
                track.folder = idOf (t->getParentFolderTrack());
                auto* node = nodeOf (t);
                track.heard = node != nullptr ? routing->isHeard (*node) : t->shouldBePlayed();
                track.plays = node != nullptr ? routing->isProcessing (*node) : t->isProcessing (true);
                track.keepsPlaying = choices.keepPlaying.contains (t->itemID)
                                       || t->processAudioNodesWhileMuted();     // (a track keying a device, say)

                if (auto at = dynamic_cast<te::AudioTrack*> (t))
                {
                    // Frozen, it plays its frozen sound instead of its clips (live, not in a render)
                    const bool playsFrozen = choices.frozen && at->isFrozen (te::Track::individualFreeze);

                    if (choices.frozen && at->isFrozen (te::Track::groupFreeze))
                        return fail ("a track frozen with the others going to its output");

                    if (! playsFrozen && at->getCompGroup() != -1)
                        return fail ("a comped track");

                    if (! at->createsOutput())
                        return fail ("a track that goes nowhere");

                    track.kind = Song::Track::Kind::audio;
                    track.output = node != nullptr ? outputOf (*node) : idOf (at->getOutput().getDestinationTrack());
                    otherOutputFor (&at->getOutput(), track);

                    if (playsFrozen)
                    {
                        if (! frozenFrom (*at, tempo, track))
                            return false;

                        frozenTracks.insert (track.id);
                    }
                    else
                    {
                        if (! clipsFrom (*at, tempo, track) || ! sessionFrom (*at, tempo, track))
                            return false;

                        if (choices.liveInputs)
                            choices.liveInputs (*at, track, [this] (te::Track& other) { return idOf (&other); });
                    }
                }
                else if (auto ft = dynamic_cast<te::FolderTrack*> (t))
                {
                    track.kind = Song::Track::Kind::folder;
                    if (node != nullptr)
                    {
                        track.submix = routing->isSubmix (*node);
                        track.output = outputOf (*node);
                    }
                    else
                    {
                        track.submix = ft->isSubmixFolder();

                        if (auto* output = ft->getOutput())
                            track.output = idOf (output->getDestinationTrack());
                    }

                    otherOutputFor (ft->getOutput(), track);
                }

                // Its modulators before and after its devices, as Tracktion plays them
                if (! modifiersFrom (t, te::Modifier::ProcessingPosition::preFX, track.devices)
                    || ! devicesFrom (t->pluginList, track.heard || track.keepsPlaying, track.devices)
                    || ! modifiersFrom (t, te::Modifier::ProcessingPosition::postFX, track.devices))
                    return false;

                song.tracks.push_back (std::move (track));
            }

            dropWhatGoesIntoFrozen();

            if (! pick())
                return false;

            if (choices.outputDevices)
            {
                te::Track* tempoTrack = edit.getTempoTrack();
                te::Track* masterTrack = edit.getMasterTrack();
                using Where = te::Modifier::ProcessingPosition;

                if (! modifiersFrom (tempoTrack, Where::preFX, song.output)
                    || ! modifiersFrom (masterTrack, Where::preFX, song.output)
                    || ! devicesFrom (edit.getMasterPluginList(), true, song.output)
                    || ! modifiersFrom (tempoTrack, Where::postFX, song.output)
                    || ! modifiersFrom (masterTrack, Where::postFX, song.output))
                    return false;

                if (auto master = edit.getMasterVolumePlugin(); master != nullptr && ! master->isDisabled() && master->isEnabled())
                    song.output.push_back (deviceFor (*master));
            }

            // Modulators move along once a block, wherever they are: the engine's before anything
            // in the block plays, Tracktion's as it's always moved them
            if (! modulation.order.empty())
                song.moveModulators = [modulators = modulation.order] (const ProcessContext& ctx)
                {
                    for (auto& m : modulators)
                        m->moveOn (ctx);
                };

            if (hasModulators)
                song.beforeEachBlock = [e = &edit] (double seconds, int numSamples)
                {
                    e->updateModifierTimers (te::TimePosition::fromSeconds (seconds), numSamples);
                };

            return true;
        }
    };

    TempoMap tempoMapOf (te::Edit& edit)
    {
        juce::ValueTree tree ("EDIT");

        for (auto type : { "TEMPOSEQUENCE", "PITCHSEQUENCE" })
            if (auto c = edit.state.getChildWithName (type); c.isValid())
                tree.appendChild (c.createCopy(), nullptr);

        return TempoMap::fromSong (*toNode (tree));
    }
}

int otherOutputOf (te::Engine& engine, const te::OutputDevice& device)
{
    auto& dm = engine.getDeviceManager();

    if (device.getDeviceID() == dm.getDefaultWaveOutDeviceID())
        return 0;

    for (int i = 0; i < dm.getNumWaveOutDevices(); ++i)
        if (dm.getWaveOutDevice (i) == &device)
            return i + 1;

    for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
        if (static_cast<const te::OutputDevice*> (dm.getMidiOutDevice (i)) == &device)
            return 1001 + i;

    return 0;
}

std::shared_ptr<const Automation> automationOf (te::AutomatableParameter& p)
{
    auto& curve = p.getCurve();

    if (curve.getNumPoints() == 0 || curve.bypass.get())
        return {};

    auto a = std::make_shared<Automation>();
    a->inBeats = curve.timeBase == te::AutomationCurve::TimeBase::beats;

    for (int i = 0; i < curve.getNumPoints(); ++i)
    {
        const auto point = curve.getPoint (i);
        a->points.push_back ({ te::toUnderlying (point.time), point.value, point.curve });
    }

    return a;
}

bool engineMovesControl (const te::AutomatableParameter& p)
{
    auto* plugin = p.getPlugin();

    if (auto* device = dynamic_cast<ElsewhereDevice*> (plugin))
        return device->playsOnEngine();

    if (auto* fader = dynamic_cast<VolumeAndPanPlugin*> (plugin))
        return &p == fader->volParam.get() || &p == fader->panParam.get();

    if (auto* send = dynamic_cast<te::AuxSendPlugin*> (plugin))
        return &p == send->gain.get();

    if (auto* hosted = dynamic_cast<te::ExternalPlugin*> (plugin))
        return hosted->getHostedParameterIndexFor (p) >= 0 && engineMovesControlsOf (*hosted);

    return false;
}

bool engineMovesControlsOf (te::ExternalPlugin& plugin)
{
    // Not while Tracktion moves its dry and wet levels, or something the engine doesn't play
    // (a macro, say) moves one of its controls: then Tracktion moves them all, as before
    for (auto* level : { plugin.dryGain.get(), plugin.wetGain.get() })
        if (level != nullptr && (level->getCurve().getNumPoints() > 0 || ! level->getAssignments().isEmpty()))
            return false;

    for (auto* control : plugin.getAutomatableParameters())
        for (auto a : control->getAssignments())
            if (auto m = te::findModifierForID (plugin.edit, te::EditItemID::fromProperty (a->state, te::IDs::source));
                m == nullptr || ! ModulationPlan::kindPlays (*m))
                return false;

    return true;
}

ModulationAmount amountOf (const te::AutomatableParameter::ModifierAssignment& a)
{
    // As Tracktion reads them, with nothing set as nothing
    return { (float) a.state.getProperty (te::IDs::value, 0.0f), (float) a.state.getProperty (te::IDs::offset, 0.0f),
             (float) a.state.getProperty (te::IDs::curve, 0.0f) };
}

std::shared_ptr<EngineModulator> engineModulatorFor (te::Modifier& m)
{
    auto e = std::make_shared<EngineModulator>();

    if (dynamic_cast<te::EnvelopeFollowerModifier*> (&m) != nullptr)
        e->follower = std::make_unique<EnvelopeFollower>();
    else
        e->lfo = std::make_unique<Lfo> (m.itemID.getRawID());   // its random waves the same every time

    return e;
}

bool songFromEdit (te::Edit& edit, Song& song, TempoMap& tempo, juce::String& whyNot, const SongChoices& choices)
{
    song = {};
    tempo = tempoMapOf (edit);

    Describer d { edit, song, choices, {}, {} };

    if (! d.describe (tempo))
    {
        whyNot = d.whyNot;
        song = {};
        return false;
    }

    return true;
}

TransportState transportStateOf (te::Edit& edit)
{
    auto& transport = edit.getTransport();
    const auto loop = transport.getLoopRange();

    TransportState t;
    t.recording = transport.isRecording();
    t.looping = transport.looping.get();
    t.loopStartSeconds = loop.getStart().inSeconds();
    t.loopEndSeconds = loop.getEnd().inSeconds();
    return t;
}

te::Plugin::Array hostedPluginsIn (const Song& song)
{
    te::Plugin::Array plugins;

    auto add = [&] (const std::vector<Song::Device>& devices)
    {
        for (auto& d : devices)
            if (auto* device = dynamic_cast<TracktionDevice*> (d.processor.get()))
                if (dynamic_cast<te::ExternalPlugin*> (device->plugin.get()) != nullptr)
                    plugins.addIfNotAlreadyThere (device->plugin);
    };

    for (auto& t : song.tracks)
        add (t.devices);

    add (song.output);
    return plugins;
}

HostedPluginsRendering::HostedPluginsRendering (const Song& song) : plugins (hostedPluginsIn (song))
{
    te::Renderer::RenderTask::setAllPluginsRealtime (plugins, false);
}

HostedPluginsRendering::~HostedPluginsRendering()
{
    finish();
}

void HostedPluginsRendering::finish()
{
    te::Renderer::RenderTask::setAllPluginsRealtime (plugins, true);
    plugins.clear();
}

void HostedPluginsRendering::flush (double sampleRate, int blockSize)
{
    te::Renderer::RenderTask::flushAllPlugins (plugins, sampleRate, blockSize);
}

} // namespace elsewhere::engine
