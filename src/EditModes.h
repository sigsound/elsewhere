// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Theme.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/SongTempo.h"

namespace elsewhere
{
//==============================================================================
/** What Shuffle and Spot do to clips (see EditViewState::EditMode). */
namespace EditModes
{
    inline juce::Array<te::Clip*> getOtherClips (te::ClipTrack& track, const te::Clip* except)
    {
        juce::Array<te::Clip*> list;

        for (auto c : track.getClips())
            if (c != except)
                list.add (c);

        std::sort (list.begin(), list.end(), [] (auto a, auto b) { return a->getPosition().getStart() < b->getPosition().getStart(); });
        return list;
    }

    /** Moves every clip on the track that starts at or after `from` by `delta`. */
    inline void shiftClipsFrom (te::ClipTrack& track, te::TimePosition from, te::TimeDuration delta, const te::Clip* except = nullptr)
    {
        if (delta == te::TimeDuration())
            return;

        auto clips = getOtherClips (track, except);

        // Moving right, go from the end so clips never pass over each other
        if (delta > te::TimeDuration())
            std::reverse (clips.begin(), clips.end());

        for (auto c : clips)
            if (c->getPosition().getStart() >= from - te::TimeDuration::fromSeconds (1.0e-6))
                engine::edits::setClipStart (*c, juce::jmax (te::TimePosition(), c->getPosition().getStart() + delta), false, true);
    }

    /** Closes the gap a clip leaves behind (after it's deleted or moved away). */
    inline void closeGap (te::ClipTrack& track, te::TimeRange removed, const te::Clip* except = nullptr)
    {
        shiftClipsFrom (track, removed.getEnd(), te::TimeDuration() - removed.getLength(), except);
    }

    /** Shuffle drop: the clip slots in at the clip boundary nearest where it was dropped, and the
        clips after it move along to make room. `from` is where it came from (on `fromTrack`). */
    inline void shuffleDrop (te::Clip& clip, te::ClipTrack* fromTrack, te::TimeRange from)
    {
        auto track = dynamic_cast<te::ClipTrack*> (clip.getTrack());

        if (track == nullptr)
            return;

        // The hole it left closes up first
        if (fromTrack != nullptr)
            closeGap (*fromTrack, from, &clip);

        auto others = getOtherClips (*track, &clip);

        if (others.isEmpty())
            return;

        auto dropped = clip.getPosition().getStart();
        auto len = clip.getPosition().getLength();

        // Boundaries: every other clip's start and end
        auto best = others.getFirst()->getPosition().getStart();

        for (auto c : others)
            for (auto b : { c->getPosition().getStart(), c->getPosition().getEnd() })
                if (std::abs ((b - dropped).inSeconds()) < std::abs ((best - dropped).inSeconds()))
                    best = b;

        shiftClipsFrom (*track, best, len, &clip);
        engine::edits::setClipStart (clip, best, false, true);
    }

    /** Deletes clips; in Shuffle the clips after each one close up. */
    inline void deleteClips (const juce::Array<te::Clip*>& clips, bool shuffle)
    {
        struct Removed { te::ClipTrack::Ptr track; te::TimeRange range; };
        std::vector<Removed> removed;

        for (auto c : clips)
        {
            if (shuffle && c->getClipSlot() == nullptr)
                if (auto ct = dynamic_cast<te::ClipTrack*> (c->getTrack()))
                    removed.push_back ({ ct, c->getPosition().time });

            engine::edits::removeClip (*c);
        }

        // Latest first, so each gap closes with the earlier ones still in place
        std::sort (removed.begin(), removed.end(), [] (auto& a, auto& b) { return a.range.getStart() > b.range.getStart(); });

        for (auto& r : removed)
            closeGap (*r.track, r.range);
    }

    //==============================================================================
    // The same on the song, by id: the clips moved by the song's own edits, joining the step
    // being made. (A clip taken out goes through the clip Tracktion plays until 15h, which
    // drops what Tracktion keeps for it.)

    /** A track's clips in the Arrangement but one, by id, earliest first. */
    inline std::vector<uint64_t> otherClips (const engine::OpenSong& song, uint64_t trackId, uint64_t except)
    {
        std::vector<std::pair<double, uint64_t>> list;

        if (auto* t = song.track (trackId))
            for (auto* c : engine::song::Track { *t }.clips())
                if (const engine::song::Clip clip { *c }; clip.id() != except)
                    list.push_back ({ clip.startSeconds(), clip.id() });

        std::stable_sort (list.begin(), list.end(), [] (auto& a, auto& b) { return a.first < b.first; });
        std::vector<uint64_t> ids;

        for (auto& [start, id] : list)
            ids.push_back (id);

        return ids;
    }

    /** Moves every clip on the track that starts at or after `from` (seconds) by `delta`. */
    inline void shiftClipsFrom (engine::OpenSong& song, uint64_t trackId, double from, double delta, uint64_t except = 0)
    {
        if (delta == 0.0)
            return;

        auto clips = otherClips (song, trackId, except);

        // Moving right, from the end, as clips have always moved (so none passes over another)
        if (delta > 0.0)
            std::reverse (clips.begin(), clips.end());

        std::vector<std::pair<std::vector<size_t>, double>> moves;

        for (auto id : clips)
            if (auto* c = song.clip (id))
                if (const auto start = engine::song::Clip { *c }.startSeconds(); start >= from - 1.0e-6)
                    moves.push_back ({ c->path(), std::max (0.0, start + delta) });

        if (moves.empty())
            return;

        song.change ({}, [&] (engine::song::Writer& w)
        {
            for (auto& [path, start] : moves)
                if (auto* c = w.root().at (path))
                    engine::song::setClipStart (w, *c, start, false, true);
        });
    }

    /** Closes the gap a clip left behind (after it's deleted or moved away): `start` to `end`. */
    inline void closeGap (engine::OpenSong& song, uint64_t trackId, double start, double end, uint64_t except = 0)
    {
        shiftClipsFrom (song, trackId, end, -(end - start), except);
    }

    /** Shuffle drop, by id: the clip slots in at the clip boundary nearest where it was dropped,
        and the clips after it move along to make room. It came from `fromStart` to `fromEnd`
        on `fromTrack` (0: nowhere to close up). */
    inline void shuffleDrop (engine::OpenSong& song, uint64_t clipId, uint64_t fromTrack, double fromStart, double fromEnd)
    {
        auto* n = song.clip (clipId);
        auto* track = n != nullptr ? n->parent() : nullptr;

        if (track == nullptr || ! engine::song::Track::isTrack (*track))
            return;

        const auto trackId = engine::OpenSong::idOf (*track);

        // The hole it left closes up first
        if (fromTrack != 0)
            closeGap (song, fromTrack, fromStart, fromEnd, clipId);

        const auto others = otherClips (song, trackId, clipId);

        if (others.empty() || song.clip (clipId) == nullptr)
            return;

        const engine::song::Clip clip { *song.clip (clipId) };
        const auto dropped = clip.startSeconds(), length = clip.lengthSeconds();

        // Boundaries: every other clip's start and end
        auto best = engine::song::Clip { *song.clip (others.front()) }.startSeconds();

        for (auto id : others)
        {
            const engine::song::Clip other { *song.clip (id) };

            for (auto b : { other.startSeconds(), other.endSeconds() })
                if (std::abs (b - dropped) < std::abs (best - dropped))
                    best = b;
        }

        shiftClipsFrom (song, trackId, best, length, clipId);

        if (auto* c = song.clip (clipId))
        {
            const auto path = c->path();
            song.change ({}, [&] (engine::song::Writer& w)
            {
                if (auto* m = w.root().at (path))
                    engine::song::setClipStart (w, *m, best, false, true);
            });
        }
    }

    /** Deletes clips by id; in Shuffle the clips after each one close up. */
    inline void deleteClips (engine::OpenSong& song, const std::vector<uint64_t>& clipIds, bool shuffle)
    {
        struct Removed { uint64_t track; double start, end; };
        std::vector<Removed> removed;

        for (auto id : clipIds)
        {
            auto* n = song.clip (id);

            if (n == nullptr)
                continue;

            // Only a clip right on a track closes up (not one in a Session slot)
            if (shuffle && n->parent() != nullptr && engine::song::Track::isTrack (*n->parent()))
                removed.push_back ({ engine::OpenSong::idOf (*n->parent()), engine::song::Clip { *n }.startSeconds(), engine::song::Clip { *n }.endSeconds() });

            if (auto* c = song.tracktionClip (id))
                engine::edits::removeClip (*c);
        }

        // Latest first, so each gap closes with the earlier ones still in place
        std::stable_sort (removed.begin(), removed.end(), [] (auto& a, auto& b) { return a.start > b.start; });

        for (auto& r : removed)
            closeGap (song, r.track, r.start, r.end);
    }

    //==============================================================================
    inline juce::String formatSpotBars (te::Edit& edit, te::TimePosition t)
    {
        auto bb = engine::toBarsAndBeats (edit, t);
        auto wholeBeats = (int) std::floor (bb.beats);
        auto sixteenths = (bb.beats - wholeBeats) * 4.0;
        auto rounded = std::round (sixteenths * 100.0) / 100.0;

        return juce::String (bb.bars + 1) + "." + juce::String (wholeBeats + 1) + "."
                 + (std::abs (rounded - std::round (rounded)) < 0.001 ? juce::String ((int) std::round (rounded) + 1)
                                                                       : juce::String (rounded + 1.0, 2));
    }

    /** "5.1.3" (bar, beat, sixteenth; the beat and sixteenth are optional) to a time. */
    inline std::optional<te::TimePosition> parseSpotBars (te::Edit& edit, const juce::String& text)
    {
        auto parts = juce::StringArray::fromTokens (text.trim(), ".", {});
        parts.removeEmptyStrings();

        if (parts.isEmpty() || parts.size() > 3 || ! parts[0].containsOnly ("0123456789"))
            return {};

        auto bar = parts[0].getIntValue();
        auto beat = parts.size() > 1 ? parts[1].getDoubleValue() : 1.0;
        auto sixteenth = parts.size() > 2 ? parts[2].getDoubleValue() : 1.0;

        if (bar < 1 || beat < 1.0 || sixteenth < 1.0)
            return {};

        engine::BarsAndBeats bb;
        bb.bars = bar - 1;
        bb.beats = (beat - 1.0) + (sixteenth - 1.0) / 4.0;
        return engine::toTime (edit, bb);
    }

    /** "1:23.456", "83.456" or "1:23" to a time. */
    inline std::optional<te::TimePosition> parseSpotTime (const juce::String& text)
    {
        auto t = text.trim();

        if (t.isEmpty() || ! t.containsOnly ("0123456789:."))
            return {};

        double secs = 0.0;

        for (auto& part : juce::StringArray::fromTokens (t, ":", {}))
            secs = secs * 60.0 + part.getDoubleValue();

        return te::TimePosition::fromSeconds (secs);
    }

    /** Spot: asks for a clip's exact start (by id), in bars or in minutes and seconds, and
        moves it there as a step. */
    inline void showSpotDialog (engine::OpenSong& song, uint64_t clipId)
    {
        auto* n = song.clip (clipId);

        if (n == nullptr)
            return;

        auto& edit = song.tracktionEdit();
        const auto start = te::TimePosition::fromSeconds (engine::song::Clip { *n }.startSeconds());
        const auto name = n->get ("name");
        auto barsText = formatSpotBars (edit, start);
        auto timeText = EngineHelpers::formatTime (start.inSeconds());

        auto* aw = Theme::newAlertWindow ("Spot Clip", "Move \"" + juce::String::fromUTF8 (name.data(), (int) name.size()) + "\" to start at:");
        Theme::addTextField (*aw, "bars", barsText, "Bar.Beat.16th");
        Theme::addTextField (*aw, "time", timeText, "Min:Sec");
        aw->addButton ("Move", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

        aw->enterModalState (true, juce::ModalCallbackFunction::create ([aw, &song, clipId, barsText, timeText] (int result)
        {
            if (result != 1)
                return;

            auto bars = aw->getTextEditorContents ("bars");
            auto time = aw->getTextEditorContents ("time");

            // Whichever field was changed wins; the time is the more exact one
            auto newStart = time != timeText ? parseSpotTime (time)
                          : bars != barsText ? parseSpotBars (song.tracktionEdit(), bars)
                          : std::optional<te::TimePosition>();

            if (! newStart)
            {
                if (time != timeText || bars != barsText)
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Spot Clip",
                                                            "That isn't a position Elsewhere understands. Try a bar like 5.1.1 or a time like 1:23.456.");
                return;
            }

            if (auto* c = song.clip (clipId))
            {
                const auto path = c->path();
                song.change ("Spot clip", [&] (engine::song::Writer& w)
                {
                    if (auto* m = w.root().at (path))
                        engine::song::setClipStart (w, *m, newStart->inSeconds(), false, true);
                });
            }
        }), true);
    }
}

} // namespace elsewhere
