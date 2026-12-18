// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Theme.h"
#include "engine/Values.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/Waveform.h"
#include "engine/adapters/FileInfo.h"

namespace elsewhere
{
//==============================================================================
/**
    Takes and comping.

    Every recording on an audio track is kept as a take, and so is every pass of a loop
    recording. Takes live with the track, in its state:

        TRACK
          ELSEWHERE_TAKES  cid="takes" next="4"
            TAKE  cid="..." number="1" source="Samples/Recorded/Vox_Take_1.wav" start="8.0" length="4.0" offset="0"
            TAKE  ...

    so they're saved, undone and synced to collaborators like everything else. The newest take
    goes on the track. Comping copies part of a take onto the track as an ordinary clip,
    replacing what was there, so a comp is just clips: it plays, edits, exports and syncs
    exactly as any other audio does, and the takes stay on hand to change your mind.

    A take's `start` and `length` are where it was recorded on the timeline; `offset` is how far
    into its file that is.
*/
namespace Takes
{
    inline const juce::Identifier takesType { "ELSEWHERE_TAKES" }, takeType { "TAKE" },
                                  numberProp { "number" }, nextProp { "next" }, sourceProp { "source" },
                                  startProp { "start" }, lengthProp { "length" }, offsetProp { "offset" };
    inline const juce::Identifier cidProp { "cid" };     // Collab's string IDs for Elsewhere's own items

    struct Take
    {
        juce::ValueTree state;
        std::string cid;        // (from the song: how it's found again)
        int number = 0;
        juce::File file;
        engine::TimeRange range;        // on the timeline, in seconds
        double offset = 0.0;            // how far into the file it starts, in seconds

        /** Where the start of the file sits on the timeline. */
        double origin() const               { return range.start - offset; }
    };

    //==============================================================================
    /** A track's takes as the song has them (each found again by its cid). The files are found
        as Tracktion finds them, until 15f-9c-5. */
    inline std::vector<Take> getTakes (engine::OpenSong& song, uint64_t trackId)
    {
        std::vector<Take> takes;
        auto* track = song.track (trackId);

        if (track == nullptr)
            return takes;

        if (auto* list = track->firstChild (takesType.toString().toStdString()))
        {
            for (size_t i = 0; i < list->numChildren(); ++i)
            {
                auto* t = &list->child (i);

                if (! t->hasType (takeType.toString().toStdString()))
                    continue;

                Take take;
                take.cid = std::string (t->get ("cid"));
                take.number = engine::Values::getInt (*t, "number", 0);
                take.file = engine::edits::fileFromSource (song, t->get ("source"));
                const auto start = engine::Values::getDouble (*t, "start", 0.0);
                take.range = { start, start + engine::Values::getDouble (*t, "length", 0.0) };
                take.offset = engine::Values::getDouble (*t, "offset", 0.0);
                takes.push_back (take);
            }
        }

        return takes;
    }

    inline int getNumTakes (engine::OpenSong& song, uint64_t trackId)
    {
        return (int) getTakes (song, trackId).size();
    }

    /** The song's TAKE with a cid on a track, or null. */
    inline const engine::Node* findTake (engine::OpenSong& song, uint64_t trackId, const std::string& cid)
    {
        const engine::Node* found = nullptr;

        if (auto* track = song.track (trackId))
            track->visit ([&] (const engine::Node& n)
            {
                if (found == nullptr && n.hasType (takeType.toString().toStdString()) && n.get ("cid") == cid)
                    found = &n;
            });

        return found;
    }

    /** Takes a take off its track's list, as the song has it. Its file is left alone. */
    inline void removeTake (engine::OpenSong& song, uint64_t trackId, const Take& take)
    {
        if (auto* n = findTake (song, trackId, take.cid))
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::removeTake (w, *n); });
    }

    /** Adds a take to a track's list (a step's part), numbered after the others; it, or an
        empty take if there's no such track. */
    inline Take addTake (engine::OpenSong& song, uint64_t trackId, const juce::File& file, engine::TimeRange range, double offset)
    {
        Take take;
        auto* track = song.track (trackId);

        if (track == nullptr)
            return take;

        const auto path = track->path();
        const auto source = engine::edits::sourceForFile (song, file);
        const auto cid = juce::Uuid().toDashedString().toStdString();

        song.change ({}, [&] (engine::song::Writer& w)
        {
            if (auto* t = w.root().at (path))
                if (auto* added = engine::song::addTake (w, *t, cid, source, range.start, range.length(), offset))
                    take = { {}, std::string (added->get ("cid")), engine::Values::getInt (*added, "number", 0), file, range, offset };
        });

        return take;
    }

    /** The parts of a take on the track now, from the song's clips: audio clips playing the same
        file at its own speed, lined up with it. */
    inline std::vector<engine::TimeRange> getUsedRanges (engine::OpenSong& song, uint64_t trackId, const Take& take)
    {
        std::vector<engine::TimeRange> used;
        auto* track = song.track (trackId);

        if (track == nullptr)
            return used;

        for (auto* c : engine::song::Track { *track }.clips())
        {
            engine::song::Clip clip { *c };

            if (clip.kind() != engine::song::Clip::Kind::audio || clip.speed() != 1.0
                 || engine::edits::fileFromSource (song, c->get ("source")) != take.file)
                continue;

            if (std::abs (clip.startSeconds() - clip.offsetSeconds() - take.origin()) > 0.001)
                continue;

            if (auto r = engine::TimeRange (clip.startSeconds(), clip.endSeconds()).intersection (take.range); r.length() > 0.001)
                used.push_back (r);
        }

        return used;
    }

    inline std::vector<Take> getUnusedTakes (engine::OpenSong& song, uint64_t trackId)
    {
        std::vector<Take> unused;

        for (auto& take : getTakes (song, trackId))
            if (getUsedRanges (song, trackId, take).empty())
                unused.push_back (take);

        return unused;
    }

    //==============================================================================
    /** Lays takes out in lanes: each goes in the first lane where it doesn't overlap another, so
        the passes of one loop recording stack up while takes in different places share a lane.
        Returns the lane of each take (in the order given) and sets numLanes. */
    inline std::vector<int> packLanes (const std::vector<Take>& takes, int& numLanes)
    {
        std::vector<std::vector<engine::TimeRange>> lanes;
        std::vector<int> laneOf;

        for (auto& take : takes)
        {
            size_t lane = 0;

            for (; lane < lanes.size(); ++lane)
                if (std::none_of (lanes[lane].begin(), lanes[lane].end(), [&] (auto r) { return r.overlaps (take.range); }))
                    break;

            if (lane == lanes.size())
                lanes.emplace_back();

            lanes[lane].push_back (take.range);
            laneOf.push_back ((int) lane);
        }

        numLanes = (int) lanes.size();
        return laneOf;
    }

    inline int getNumLanes (engine::OpenSong& song, uint64_t trackId)
    {
        int n = 0;
        packLanes (getTakes (song, trackId), n);
        return n;
    }

    //==============================================================================
    /** Puts part of a take on a track, replacing whatever was there: the region cleared and
        the clip made by the engine. The new clip's id, or 0. */
    inline uint64_t comp (engine::OpenSong& song, uint64_t trackId, const Take& take, engine::TimeRange range,
                          engine::EditSelection* sm = nullptr)
    {
        range = range.intersection (take.range);

        if (range.length() < 0.01 || ! take.file.existsAsFile() || song.track (trackId) == nullptr)
            return 0;

        engine::edits::deleteRegion (song, trackId, range.start, range.end, sm);
        return engine::edits::insertWaveClip (song, trackId, "Take " + juce::String (take.number), take.file,
                                              range.start, range.end, take.offset + (range.start - take.range.start));
    }

    inline uint64_t useWholeTake (engine::OpenSong& song, uint64_t trackId, const Take& take, engine::EditSelection* sm = nullptr)
    {
        return comp (song, trackId, take, take.range, sm);
    }

    //==============================================================================
    /** Turns what the engine just recorded onto a track into takes: one per loop pass, or one for
        an ordinary recording. The newest goes on the track, replacing what was under it (the
        earlier passes and recordings stay in the take lanes). Returns the number of takes made. */
    inline int absorbRecording (engine::OpenSong& song, uint64_t trackId, uint64_t clipId)
    {
        auto* node = song.clip (clipId);

        if (node == nullptr || ! node->hasType ("AUDIOCLIP"))
            return 0;

        const engine::song::Clip clip { *node };
        const double start = clip.startSeconds(), length = clip.endSeconds() - start, offset = clip.offsetSeconds();
        juce::Array<juce::File> files;

        // A loop recording comes back as one clip holding a take per pass
        if (auto* list = node->firstChild ("TAKES"))
            for (size_t i = 0; i < list->numChildren(); ++i)
                if (auto f = engine::edits::fileFromSource (song, list->child (i).get ("source")); f.existsAsFile())
                    files.addIfNotAlreadyThere (f);

        if (files.isEmpty())
            files.add (engine::edits::fileFromSource (song, node->get ("source")));

        Take newest;

        for (auto& f : files)
        {
            // The last pass can be cut short when recording stops part way round
            const auto fileLength = engine::FileInfo::of (song.tracktionEdit().engine, f)->lengthInSeconds();
            const auto taken = juce::jmin (length, fileLength - offset);

            if (taken > 0.1)
                newest = addTake (song, trackId, f, { start, start + taken }, offset);
        }

        if (newest.cid.empty())
            return 0;

        engine::edits::removeClip (song, clipId);
        useWholeTake (song, trackId, newest);
        return (int) files.size();
    }

    //==============================================================================
    /** Listens for recordings finishing and makes them into takes. */
    class Recorder
    {
    public:
        Recorder (EditViewState& evs) : viewState (evs)
        {
            watch.onRecordingFinished = [this] (te::EditItemID targetID, const juce::ReferenceCountedArray<te::Clip>& clips)
            {
                recordingFinished (targetID, clips);
            };
        }

    private:
        EditViewState& viewState;
        Playback::Watch watch { viewState.edit, nullptr };

        void recordingFinished (te::EditItemID targetID, const juce::ReferenceCountedArray<te::Clip>& clips)
        {
            const auto trackId = targetID.getRawID();
            auto* track = viewState.song().track (trackId);

            if (track == nullptr || ! track->hasType ("TRACK"))
                return;     // recorded into a Session slot: those stay as they are

            std::vector<uint64_t> ids;
            for (auto c : clips)
                ids.push_back (c->itemID.getRawID());

            // After the engine has finished with its new clips
            juce::MessageManager::callAsync ([this, alive = std::weak_ptr<bool> (alive), trackId, ids]
            {
                if (alive.expired())
                    return;

                auto& song = viewState.song();

                for (auto id : ids)
                {
                    // An audio clip right on the track
                    auto* c = song.clip (id);

                    if (c == nullptr || ! c->hasType ("AUDIOCLIP") || c->parent() != song.track (trackId))
                        continue;

                    // Several passes: open the lanes so they're there to comp
                    if (absorbRecording (song, trackId, id) > 1)
                    {
                        viewState.takeLanes.insert (trackId);
                        viewState.sendChangeMessage();
                    }
                }
            });
        }

        std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    };

    //==============================================================================
    /** The left-hand header beside a track's take lanes. */
    class LaneHeader : public juce::Component
    {
    public:
        LaneHeader (engine::OpenSong& s, uint64_t track, int laneIndex) : song (s), trackId (track), lane (laneIndex) {}

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Theme::lift (Colours::panelDark, 0.015f));
            g.setColour (Colours::outline);
            g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

            if (lane == 0)
            {
                auto n = getNumTakes (song, trackId);
                g.setColour (Colours::textDim);
                g.setFont (juce::FontOptions (10.0f).withKerningFactor (0.2f));
                g.drawText ("takes  " + juce::String (n), getLocalBounds().withTrimmedLeft (34), juce::Justification::centredLeft);
            }

            // A thread down the left edge ties the lanes to their track
            if (auto* t = song.track (trackId))
            {
                g.setColour (Theme::ofTrack (*t).withAlpha (0.6f));
                g.fillRect (juce::Rectangle<float> (20.0f, 0.0f, 1.5f, (float) getHeight()));
            }
        }

    private:
        engine::OpenSong& song;
        const uint64_t trackId;
        int lane;
    };

    //==============================================================================
    /**
        One take lane. Each take shows as a quiet waveform with its number in a circle; the parts
        on the track now are drawn in the track's colour.

        Drag across a take to comp that part onto the track (snapping to the grid when it's on).
        Click a take to use all of it. Right-click for the rest.

        Holds its track by id and reads the takes, and the parts of them in use, from the song.
        Comping puts clips on the track Tracktion's way (deleting what's under them and
        inserting the take's file), until 15f-9c-5.
    */
    class Lane : public juce::Component,
                 private engine::OpenSong::Listener,
                 private juce::AsyncUpdater
    {
    public:
        Lane (EditViewState& evs, uint64_t track, int laneIndex) : viewState (evs), song (evs.song()), trackId (track), lane (laneIndex)
        {
            song.addListener (this);
            refreshTakes();
        }

        ~Lane() override    { song.removeListener (this); }

        /** For tests: each take shown in this lane (its number), and the parts of it in use. */
        std::vector<std::pair<int, std::vector<engine::TimeRange>>> describe() const
        {
            std::vector<std::pair<int, std::vector<engine::TimeRange>>> out;

            for (auto& item : items)
                out.emplace_back (item.take.number, getUsedRanges (song, trackId, item.take));

            return out;
        }

        /** Uses a take, or part of it, as a click or swipe does (a null range for all of it). */
        void use (int takeNumber, std::optional<engine::TimeRange> range)
        {
            for (auto& item : items)
                if (item.take.number == takeNumber)
                    return useTake (item.take, range);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Theme::lift (Colours::background, 0.015f));
            g.setColour (Colours::outline);
            g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

            auto* t = song.track (trackId);

            if (t == nullptr)
                return;

            auto colour = Theme::ofTrack (*t);

            for (auto& item : items)
            {
                auto body = rangeToRect (item.take.range);

                if (body.getRight() < 0.0f || body.getX() > (float) getWidth())
                    continue;

                // The take, quietly
                g.setColour (Theme::tint (colour).withMultipliedAlpha (0.55f));
                g.fillRoundedRectangle (body, 5.0f);

                auto wave = body.reduced (0.0f, 4.0f);
                drawWave (g, item, wave, item.take.range, Colours::textDim.withAlpha (0.5f));

                // ...and the parts in the comp, in the track's colour
                for (auto used : getUsedRanges (song, trackId, item.take))
                {
                    auto u = rangeToRect (used).getIntersection (body);
                    g.setColour (Theme::tint (colour));
                    g.fillRoundedRectangle (u, 5.0f);
                    g.saveState();
                    g.reduceClipRegion (u.toNearestInt());
                    drawWave (g, item, wave, item.take.range, Theme::contentOn (colour));
                    g.restoreState();
                }

                // The take's number, in an Orbit circle
                auto disc = juce::Rectangle<float> (13.0f, 13.0f).withCentre ({ body.getX() + 10.0f, body.getCentreY() });
                g.setColour (Colours::background);
                g.fillEllipse (disc);
                g.setColour (Colours::text);
                g.drawEllipse (disc, 1.0f);
                g.setFont (juce::FontOptions (8.5f, juce::Font::bold));
                g.drawText (juce::String (item.take.number), disc, juce::Justification::centred);
            }

            // The swipe, as it's being made
            if (swipe)
            {
                auto r = rangeToRect (*swipe);
                g.setColour (Colours::text.withAlpha (0.12f));
                g.fillRoundedRectangle (r, 5.0f);
                g.setColour (Colours::text);
                g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            swipeTake = findItemAt ((float) e.x);
            swipe.reset();

            if (swipeTake == nullptr)
                return;

            if (e.mods.isPopupMenu())
            {
                showMenu (swipeTake->take);
                swipeTake = nullptr;
                return;
            }

            swipeStart = timeAt ((float) e.x);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (swipeTake == nullptr || e.getDistanceFromDragStartX() == 0)
                return;

            auto now = timeAt ((float) e.x);
            swipe = engine::TimeRange (swipeStart, now).intersection (swipeTake->take.range);
            repaint();
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (swipeTake == nullptr)
                return;

            auto take = swipeTake->take;

            if (! e.mouseWasDraggedSinceMouseDown())
                useTake (take, std::nullopt);
            else if (swipe && swipe->length() > 0.01)
                useTake (take, *swipe);

            swipe.reset();
            swipeTake = nullptr;
            repaint();
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            setMouseCursor (findItemAt ((float) e.x) != nullptr ? juce::MouseCursor::IBeamCursor : juce::MouseCursor::NormalCursor);
        }

    private:
        struct Item
        {
            Take take;
            std::unique_ptr<engine::Waveform> thumbnail;
        };

        EditViewState& viewState;
        engine::OpenSong& song;
        const uint64_t trackId;
        int lane;
        std::vector<Item> items;
        Item* swipeTake = nullptr;
        double swipeStart = 0.0;
        std::optional<engine::TimeRange> swipe;

        juce::Rectangle<float> rangeToRect (engine::TimeRange r) const
        {
            auto x1 = viewState.timeToX (r.start), x2 = viewState.timeToX (r.end);
            return { x1, 2.0f, juce::jmax (2.0f, x2 - x1), (float) getHeight() - 4.0f };
        }

        double timeAt (float x) const
        {
            return viewState.beatToTime (viewState.snapBeat (viewState.xToBeat (x)));
        }

        Item* findItemAt (float x)
        {
            for (auto& item : items)
                if (rangeToRect (item.take.range).getHorizontalRange().contains (x))
                    return &item;

            return nullptr;
        }

        void drawWave (juce::Graphics& g, Item& item, juce::Rectangle<float> area, engine::TimeRange range, juce::Colour colour)
        {
            if (item.thumbnail == nullptr || item.thumbnail->isGeneratingProxy())
                return;

            // The file's own time for the visible part of the take
            const auto start = item.take.offset;
            g.setColour (colour);
            item.thumbnail->drawChannels (g, area.toNearestInt(), start, start + range.length(), 1.0f);
        }

        void useTake (const Take& take, std::optional<engine::TimeRange> range)
        {
            if (song.track (trackId) == nullptr)
                return;

            song.newStep ((range ? "Comp Take " : "Use Take ") + juce::String (take.number));

            if (range)
                comp (song, trackId, take, *range, &viewState.selectionManager);
            else
                useWholeTake (song, trackId, take, &viewState.selectionManager);
        }

        /** The menu's choices, by take number (for tests as for the menu). */
    public:
        void deleteTake (int takeNumber)
        {
            for (auto& take : getTakes (song, trackId))
                if (take.number == takeNumber)
                {
                    song.newStep ("Delete take");
                    removeTake (song, trackId, take);
                    return;
                }
        }

        void deleteUnusedTakes()
        {
            auto unused = getUnusedTakes (song, trackId);

            if (unused.empty())
                return;

            song.newStep ("Delete unused takes");

            for (auto& u : unused)
                removeTake (song, trackId, u);
        }

    private:
        void showMenu (const Take& take)
        {
            juce::PopupMenu m;
            juce::Component::SafePointer<Lane> safe (this);
            const int number = take.number;

            m.addItem ("Use Take " + juce::String (number), [safe, number] { if (safe != nullptr) safe->use (number, std::nullopt); });
            m.addSeparator();
            m.addItem ("Delete Take " + juce::String (number), [safe, number] { if (safe != nullptr) safe->deleteTake (number); });
            m.addItem ("Delete Unused Takes", ! getUnusedTakes (song, trackId).empty(), false,
                       [safe] { if (safe != nullptr) safe->deleteUnusedTakes(); });

            m.showMenuAsync ({});
        }

        void refreshTakes()
        {
            auto takes = getTakes (song, trackId);
            int numLanes = 0;
            auto laneOf = packLanes (takes, numLanes);

            std::vector<Item> next;

            for (size_t i = 0; i < takes.size(); ++i)
            {
                if (laneOf[i] != lane)
                    continue;

                Item item { takes[i], nullptr };

                // Keep the thumbnail when it's the same file
                for (auto& old : items)
                    if (old.take.file == item.take.file && old.thumbnail != nullptr)
                        item.thumbnail = std::move (old.thumbnail);

                if (item.thumbnail == nullptr && item.take.file.existsAsFile())
                    item.thumbnail = engine::waveformOfFile (song, item.take.file, *this);
                next.push_back (std::move (item));
            }

            swipeTake = nullptr;
            items = std::move (next);
            repaint();
        }

        void handleAsyncUpdate() override   { refreshTakes(); }

        // Takes coming and going, and clips changing on the track (what's used), all need a repaint
        void songChanged (const engine::Op& op) override
        {
            auto* track = song.track (trackId);

            if (track == nullptr)
                return;

            const auto path = track->path();

            if (op.path.size() < path.size() || ! std::equal (path.begin(), path.end(), op.path.begin()))
                return;

            if (op.kind == engine::Op::Kind::set || op.kind == engine::Op::Kind::remove)
                repaint();
            else
                triggerAsyncUpdate();
        }

        void songReset() override   { triggerAsyncUpdate(); }
    };
}

} // namespace elsewhere
