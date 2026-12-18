// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Takes.h"

namespace elsewhere
{
//==============================================================================
/**
    Takes on Tracktion's tracks, as the app kept them before it worked on the song by id:
    kept for the checks that compare against them, and that build songs with them.
*/
namespace Takes
{
    inline juce::ValueTree getTree (te::Track& track)
    {
        return track.state.getChildWithName (takesType);
    }

    inline std::vector<Take> getTakes (te::Track& track)
    {
        std::vector<Take> takes;

        for (auto t : getTree (track))
        {
            if (! t.hasType (takeType))
                continue;

            Take take;
            take.state = t;
            take.number = t[numberProp];
            take.file = te::SourceFileReference::findFileFromString (track.edit, t[sourceProp].toString());
            take.range = { (double) t[startProp], (double) t[startProp] + (double) t[lengthProp] };
            take.offset = (double) t[offsetProp];
            takes.push_back (take);
        }

        return takes;
    }

    inline int getNumTakes (te::Track& track)
    {
        int n = 0;
        for (auto t : getTree (track))
            n += t.hasType (takeType) ? 1 : 0;
        return n;
    }

    inline Take addTake (te::Track& track, const juce::File& file, engine::TimeRange range, double offset)
    {
        engine::EditSongWriter w (track.edit);
        auto* n = w.nodeFor (track);

        if (n == nullptr)
            return {};

        auto* added = engine::song::addTake (w, *n, juce::Uuid().toDashedString().toStdString(),
                                             te::SourceFileReference::findPathFromFile (track.edit, file, true).toStdString(),
                                             range.start, range.length(), offset);

        if (added == nullptr)
            return {};

        return { w.stateFor (*added), std::string (added->get ("cid")), engine::Values::getInt (*added, "number", 0), file, range, offset };
    }

    /** Removes the take from the list. Its audio file is left alone, as a comp may still use it. */
    inline void removeTake (te::Track& track, const Take& take)
    {
        engine::EditSongWriter w (track.edit);

        if (auto* n = w.nodeFor (take.state))
            engine::song::removeTake (w, *n);
    }

    inline int getNumLanes (te::Track& track)
    {
        int n = 0;
        packLanes (getTakes (track), n);
        return n;
    }

    /** The parts of a take that are on the track now (clips playing the same file, lined up with it). */
    inline std::vector<engine::TimeRange> getUsedRanges (te::ClipTrack& track, const Take& take)
    {
        std::vector<engine::TimeRange> used;

        for (auto c : track.getClips())
        {
            auto wc = dynamic_cast<te::WaveAudioClip*> (c);

            if (wc == nullptr || wc->getOriginalFile() != take.file || wc->getSpeedRatio() != 1.0)
                continue;

            auto pos = wc->getPosition();

            if (std::abs ((pos.getStart() - pos.getOffset()).inSeconds() - take.origin()) > 0.001)
                continue;

            if (auto r = engine::TimeRange (pos.getStart().inSeconds(), pos.getEnd().inSeconds()).intersection (take.range); r.length() > 0.001)
                used.push_back (r);
        }

        return used;
    }

    /** Puts part of a take on the track, replacing whatever was there. */
    inline te::Clip* comp (te::AudioTrack& track, const Take& take, engine::TimeRange range, engine::EditSelection* sm = nullptr)
    {
        range = range.intersection (take.range);

        if (range.length() < 0.01 || ! take.file.existsAsFile())
            return nullptr;

        const te::TimeRange time { te::TimePosition::fromSeconds (range.start), te::TimePosition::fromSeconds (range.end) };
        engine::edits::deleteRegion (track, time, sm);

        auto clip = engine::edits::insertWaveClip (track, "Take " + juce::String (take.number), take.file,
                                                  { time, te::TimeDuration::fromSeconds (take.offset + (range.start - take.range.start)) });
        return clip.get();
    }

    inline te::Clip* useWholeTake (te::AudioTrack& track, const Take& take, engine::EditSelection* sm = nullptr)
    {
        return comp (track, take, take.range, sm);
    }

    /** Takes no part of which is on the track. */
    inline std::vector<Take> getUnusedTakes (te::AudioTrack& track)
    {
        std::vector<Take> unused;

        for (auto& take : getTakes (track))
            if (getUsedRanges (track, take).empty())
                unused.push_back (take);

        return unused;
    }

    inline int absorbRecording (te::AudioTrack& track, te::WaveAudioClip& clip)
    {
        auto& edit = track.edit;
        auto pos = clip.getPosition();
        juce::Array<juce::File> files;

        // A loop recording comes back as one clip holding a take per pass
        for (auto t : clip.state.getChildWithName (te::IDs::TAKES))
            if (auto f = te::SourceFileReference::findFileFromString (edit, t[te::IDs::source].toString()); f.existsAsFile())
                files.addIfNotAlreadyThere (f);

        if (files.isEmpty())
            files.add (clip.getOriginalFile());

        Take newest;

        for (auto& f : files)
        {
            // The last pass can be cut short when recording stops part way round
            auto fileLength = te::TimeDuration::fromSeconds (engine::FileInfo::of (edit.engine, f)->lengthInSeconds());
            auto length = juce::jmin (pos.getLength(), fileLength - pos.getOffset());

            if (length > 0.1s)
                newest = addTake (track, f, { pos.getStart().inSeconds(), (pos.getStart() + length).inSeconds() }, pos.getOffset().inSeconds());
        }

        if (! newest.state.isValid())
            return 0;

        engine::edits::removeClip (clip);
        useWholeTake (track, newest);
        return (int) files.size();
    }

}

} // namespace elsewhere
