// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RecordedMidiPlacement.h"
#include "EditSongWriter.h"
#include "OwnEngine.h"
#include "../MidiRecorder.h"
#include "../RecordedMidi.h"
#include "../TempoMap.h"

#include <set>

namespace elsewhere::engine::RecordedMidiPlacement
{
namespace
{
    std::atomic<int> placed { 0 };

    std::set<te::Edit*>& leftToTracktion()
    {
        static std::set<te::Edit*> edits;
        return edits;
    }

    /** The sequence's messages as they are, each note's start with when it's let go of. */
    std::vector<song::RecordedEvent> eventsOf (const juce::MidiMessageSequence& ms)
    {
        std::vector<song::RecordedEvent> events;

        for (int i = 0; i < ms.getNumEvents(); ++i)
        {
            auto& m = ms.getEventPointer (i)->message;
            song::RecordedEvent e;
            e.time = m.getTimeStamp();
            e.bytes.assign (m.getRawData(), m.getRawData() + m.getRawDataSize());

            if (m.isNoteOn())
            {
                e.releaseTime = ms.getTimeOfMatchingKeyUp (i);

                if (auto* up = ms.getEventPointer (i)->noteOffObject)
                    e.releaseVelocity = up->message.isNoteOff (false) ? up->message.getVelocity() : 0;
            }

            events.push_back (std::move (e));
        }

        return events;
    }

    /** As recordings have always been named: the track's name, "Recording" and the first
        number no clip on the track has, in its Session slots too (as audio's are). */
    juce::String nameForNewClip (te::AudioTrack& track)
    {
        for (int index = 1; ; ++index)
        {
            const auto name = track.getName() + " " + TRANS("Recording") + " " + juce::String (index);
            bool taken = false;

            for (auto* c : track.getClips())
                if (c->getName().equalsIgnoreCase (name))
                    taken = true;

            for (auto* slot : track.getClipSlotList().getClipSlots())
                if (auto* c = slot->getClip(); c != nullptr && c->getName().equalsIgnoreCase (name))
                    taken = true;

            if (! taken)
                return name;
        }
    }

    /** The input's quantise, as the engine's. The grid's only told rounded, so it's read back
        from where a moment after a beat rounds up to. */
    RecordQuantise quantiseOf (const te::QuantisationType& q)
    {
        RecordQuantise r;
        r.proportion = q.getProportion();
        r.noteEnds = q.isQuantisingNoteOffs();

        if (q.isEnabled() && r.proportion > 0.0f)
        {
            constexpr double moment = 1.0e-6;
            const auto rounded = q.roundBeatUp (te::BeatPosition::fromBeats (moment)).inBeats();
            r.fraction = (rounded - moment) / r.proportion + moment;
        }

        return r;
    }

    /** A recorded sequence, its times from `startSeconds`, quantised by the engine. */
    void quantise (juce::MidiMessageSequence& ms, const TempoMap& tempo, double startSeconds, const RecordQuantise& q)
    {
        std::vector<MidiMessage> events;

        for (int i = 0; i < ms.getNumEvents(); ++i)
        {
            auto& m = ms.getEventPointer (i)->message;
            events.emplace_back (m.getTimeStamp(), m.getRawData(), (size_t) m.getRawDataSize());
        }

        quantiseRecorded (events, tempo, startSeconds, q);
        ms.clear();

        for (auto& e : events)
            ms.addEvent (juce::MidiMessage (e.bytes.data(), (int) e.bytes.size(), e.time));

        ms.updateMatchedPairs();
    }

    std::optional<te::Clip*> addMidi (te::MidiInputDevice& mi, te::Edit& edit, te::EditItemID targetID, te::Clip* takeClip,
                                      juce::MidiMessageSequence& ms, te::TimeRange position,
                                      te::MidiInputDevice::MergeMode merge, te::MidiChannel channel)
    {
        if (! isOwn() || leftToTracktion().count (&edit) > 0)
            return std::nullopt;

        auto* track = te::findAudioTrackForID (edit, targetID);
        auto* slot = track != nullptr ? nullptr : te::findClipSlotForID (edit, targetID);

        if ((track == nullptr && slot == nullptr) || mi.recordToNoteAutomation)
            return std::nullopt;

        ++placed;
        const auto colour = edit.engine.getEngineBehaviour().getDefaultNoteColour();
        EditSongWriter w (edit);
        const auto tempo = TempoMap::fromSong (w.root());

        if (mi.quantisation.isEnabled())
            quantise (ms, tempo, position.getStart().inSeconds(), quantiseOf (mi.quantisation));
        te::Clip* made = nullptr;
        bool needToAddClip = true;

        // Into a clip slot: a new clip in place of what's there, never merged or a take
        if (slot != nullptr)
        {
            ms.updateMatchedPairs();

            if (auto* old = slot->getClip())
                edits::removeClip (*old);

            auto* slotTrack = dynamic_cast<te::AudioTrack*> (&slot->track);
            const auto name = slotTrack != nullptr ? nameForNewClip (*slotTrack) : TRANS("Recording");

            if (auto mc = edits::insertMIDIClip (*slot, name, position))
            {
                if (auto* n = w.nodeFor (mc->state))
                {
                    song::mergeRecorded (w, tempo, *n, eventsOf (ms), mc->getPosition().getStart().inSeconds(), colour);
                    song::setClipChannel (w, *n, channel.getChannelNumber());

                    if (mi.getProgramToUse() > 0)
                        song::addClipProgram (w, *n, mi.getProgramToUse());
                }

                return mc.get();
            }

            return nullptr;
        }

        // Into a MIDI clip it overlaps, if it's to be merged
        if ((merge == te::MidiInputDevice::MergeMode::optional && mi.mergeRecordings) || merge == te::MidiInputDevice::MergeMode::always)
        {
            const auto start = ms.getStartTime() + position.getStart().inSeconds();
            const auto end = ms.getEndTime() + position.getStart().inSeconds();

            if (auto* trackNode = w.nodeFor (*track))
            {
                if (auto* clip = song::midiClipOverlapping (*trackNode, start, end))
                {
                    song::mergeRecorded (w, tempo, *clip, eventsOf (ms), position.getStart().inSeconds(), colour);
                    needToAddClip = false;
                }
            }
        }

        auto finish = [&] (te::Clip& clip)
        {
            if (auto* n = w.nodeFor (clip.state))
                song::setClipChannel (w, *n, channel.getChannelNumber());

            if (mi.getProgramToUse() > 0)
                if (auto* n = w.nodeFor (clip.state))
                    song::addClipProgram (w, *n, mi.getProgramToUse());
        };

        if (takeClip != nullptr)
        {
            // Another take of the clip before it
            if (auto* midiClip = dynamic_cast<te::MidiClip*> (takeClip))
            {
                ms.addTimeToMessages (midiClip->getPosition().getStart().inSeconds());
                ms.updateMatchedPairs();

                if (auto* n = w.nodeFor (midiClip->state))
                    song::addRecordedTake (w, tempo, *n, eventsOf (ms), colour);

                finish (*midiClip);
            }
        }
        else if (needToAddClip)
        {
            ms.updateMatchedPairs();

            if (mi.replaceExistingClips && merge == te::MidiInputDevice::MergeMode::optional)
                edits::deleteRegion (*track, position);

            if (auto mc = edits::insertMIDIClip (*track, nameForNewClip (*track), position))
            {
                if (auto* n = w.nodeFor (mc->state))
                    song::mergeRecorded (w, tempo, *n, eventsOf (ms), mc->getPosition().getStart().inSeconds(), colour);

                // (back to the length it was made, which merging in may have changed)
                edits::setClipLength (*mc, position.getLength(), true);
                finish (*mc);
                made = mc.get();
            }
        }

        return made;
    }
}

void install (te::Engine&)
{
    te::MidiInputDevice::hostAddsMidi = addMidi;
}

void leaveToTracktion (te::Edit& edit, bool leave)
{
    if (leave)
        leftToTracktion().insert (&edit);
    else
        leftToTracktion().erase (&edit);
}

int getNumPlaced()
{
    return placed.load();
}

} // namespace elsewhere::engine::RecordedMidiPlacement
