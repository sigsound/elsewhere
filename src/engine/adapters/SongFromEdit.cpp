// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongFromEdit.h"
#include "ValueTreeMirror.h"
#include "../MidiClips.h"
#include "../../devices/DeviceBase.h"

namespace elsewhere::engine
{
namespace
{
    /** One of Elsewhere's devices made on the engine's interface, played directly. */
    struct EngineDevice : Processor
    {
        EngineDevice (te::Plugin::Ptr p, Processor& s) : plugin (std::move (p)), sound (s) {}

        void prepare (const ProcessSpec& spec) override
        {
            sound.prepare ({ spec.sampleRate, spec.maxBlockSize });
            latency = juce::roundToInt (plugin->getLatencySeconds() * spec.sampleRate);
        }

        void release() override                     { sound.release(); }
        void process (ProcessContext& ctx) override { sound.process (ctx); }
        void reset() override                       { sound.reset(); }
        void allNotesOff() override                 { sound.allNotesOff(); }
        int getLatencySamples() const override      { return latency; }

        te::Plugin::Ptr plugin;
        Processor& sound;
        int latency = 0;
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

            plugin->applyToBufferWithAutomation ({ &buffer, 0, ctx.numSamples, &midi, 0.0,
                                                   { te::TimePosition::fromSeconds (ctx.startSeconds), te::TimePosition::fromSeconds (ctx.endSeconds) },
                                                   ctx.playing, false, ctx.rendering, false });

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
        bool initialised = false;
        int latency = 0;
    };

    //==============================================================================
    struct Describer
    {
        te::Edit& edit;
        Song& song;
        juce::String whyNot;
        std::map<te::Track*, int> ids;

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

        static bool hasModifiers (te::Track& t)
        {
            auto* list = t.getModifierList();
            return list != nullptr && ! list->getModifiers().isEmpty();
        }

        /** A chain of devices, as Tracktion plays it. */
        bool devicesFrom (te::PluginList& list, bool heard, std::vector<Song::Device>& devices)
        {
            for (auto p : list)
            {
                if (dynamic_cast<te::LevelMeterPlugin*> (p) != nullptr)
                    continue;

                if (p->isAutomationNeeded())
                    return fail ("automation on " + p->getName());

                if (p->getSidechainSourceID().isValid())
                    return fail ("a sidechain into " + p->getName());

                if (auto send = dynamic_cast<te::AuxSendPlugin*> (p))
                {
                    if (! send->isEnabled())
                        continue;

                    Song::Device d;
                    d.kind = Song::Device::Kind::send;
                    d.bus = send->busNumber;
                    d.level = [ptr = te::Plugin::Ptr (send), send, heard]
                    {
                        return SendLevel::gain (send->gain->getCurrentValue(), send->invertPhase.get(), heard);
                    };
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

                if (dynamic_cast<te::ExternalPlugin*> (p) != nullptr)
                    return fail ("a hosted plug-in (" + p->getName() + ")");

                if (p->isDisabled() || ! p->isEnabled())
                    continue;

                devices.push_back (deviceFor (*p));
            }

            return true;
        }

        static Song::Device deviceFor (te::Plugin& p)
        {
            Song::Device d;
            te::Plugin::Ptr ptr (&p);

            if (auto* device = dynamic_cast<ElsewhereDevice*> (&p); device != nullptr && device->playsOnEngine())
                d.processor = std::make_shared<EngineDevice> (ptr, *device);
            else
                d.processor = std::make_shared<TracktionDevice> (ptr);

            d.matchLevel = p.isGainMatched();
            d.matchLevelDb = &p.gainMatchDb;
            return d;
        }

        bool clipsFrom (te::AudioTrack& at, const TempoMap& tempo, Song::Track& track)
        {
            std::vector<MidiClips::Clip> clips;

            for (auto clip : at.getClips())
            {
                if (clip->disabled)
                    continue;

                auto* mc = dynamic_cast<te::MidiClip*> (clip);

                if (mc == nullptr)
                    return fail ("a clip that isn't MIDI");

                if (! mc->canUseProxy())
                    return fail ("a MIDI clip played in beats");

                if (mc->getMPEMode())
                    return fail ("an MPE clip");

                if (auto* plugins = mc->getPluginList(); plugins != nullptr && ! plugins->getPlugins().isEmpty())
                    return fail ("effects on a clip");

                const auto position = mc->getPosition();
                const auto level = mc->getLiveClipLevel();
                const auto channel = mc->getMidiChannel().getChannelNumber();

                MidiClips::Clip c;
                c.startSeconds = position.getStart().inSeconds();
                c.endSeconds = position.getEnd().inSeconds();
                c.headSeconds = mc->getHead().inSeconds();
                c.tailSeconds = mc->getTail().inSeconds();
                c.firstChannel = channel;
                c.endChannel = channel + 1;
                c.gain = level.getGain();
                c.mute = level.isMute();

                const auto sequence = mc->getSequenceLooped().exportToPlaybackMidiSequence (*mc, te::MidiList::TimeBase::seconds, false);

                for (auto* e : sequence)
                    c.add (e->message.getRawData(), (size_t) e->message.getRawDataSize(), e->message.getTimeStamp());

                clips.push_back (std::move (c));
            }

            track.clips = std::make_shared<MidiClips> (std::move (clips), tempo);
            return true;
        }

        bool describe (const TempoMap& tempo)
        {
            if (edit.masterFadeIn > te::TimeDuration() || edit.masterFadeOut > te::TimeDuration())
                return fail ("a fade on the song's output");

            for (auto* t : { static_cast<te::Track*> (edit.getTempoTrack()), static_cast<te::Track*> (edit.getMasterTrack()) })
                if (t != nullptr && hasModifiers (*t))
                    return fail ("modulation on the song's output");

            auto tracks = te::getAllTracks (edit);

            for (auto t : tracks)
                if (dynamic_cast<te::AudioTrack*> (t) != nullptr || dynamic_cast<te::FolderTrack*> (t) != nullptr)
                    ids[t] = (int) ids.size() + 1;

            for (auto t : tracks)
            {
                const auto id = idOf (t);

                if (id == 0)
                    continue;

                if (hasModifiers (*t))
                    return fail ("modulation on " + t->getName());

                Song::Track track;
                track.id = id;
                track.folder = idOf (t->getParentFolderTrack());
                track.heard = t->shouldBePlayed();
                track.plays = t->isProcessing (true);

                if (auto at = dynamic_cast<te::AudioTrack*> (t))
                {
                    if (at->isFrozen (te::Track::individualFreeze) || at->isFrozen (te::Track::groupFreeze))
                        return fail ("a frozen track");

                    if (at->getCompGroup() != -1)
                        return fail ("a comped track");

                    if (! at->createsOutput())
                        return fail ("a track that goes nowhere");

                    if (at->playSlotClips.get())
                        return fail ("clips playing from slots");

                    for (auto slot : at->getClipSlotList().getClipSlots())
                        if (slot->getClip() != nullptr)
                            return fail ("clips in slots");

                    track.kind = Song::Track::Kind::audio;
                    track.output = idOf (at->getOutput().getDestinationTrack());

                    if (! clipsFrom (*at, tempo, track))
                        return false;
                }
                else if (auto ft = dynamic_cast<te::FolderTrack*> (t))
                {
                    track.kind = Song::Track::Kind::folder;
                    track.submix = ft->isSubmixFolder();

                    if (auto* output = ft->getOutput())
                        track.output = idOf (output->getDestinationTrack());
                }

                if (! devicesFrom (t->pluginList, track.heard, track.devices))
                    return false;

                song.tracks.push_back (std::move (track));
            }

            if (! devicesFrom (edit.getMasterPluginList(), true, song.output))
                return false;

            if (auto master = edit.getMasterVolumePlugin(); master != nullptr && ! master->isDisabled() && master->isEnabled())
            {
                if (master->isAutomationNeeded())
                    return fail ("automation on the song's output");

                song.output.push_back (deviceFor (*master));
            }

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

bool songFromEdit (te::Edit& edit, Song& song, TempoMap& tempo, juce::String& whyNot)
{
    song = {};
    tempo = tempoMapOf (edit);

    Describer d { edit, song, {}, {} };

    if (! d.describe (tempo))
    {
        whyNot = d.whyNot;
        song = {};
        return false;
    }

    return true;
}

} // namespace elsewhere::engine
