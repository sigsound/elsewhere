// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "EditModes.h"
#include "Normalise.h"
#include "Theme.h"
#include "engine/adapters/Waveform.h"

namespace elsewhere
{
//==============================================================================
/** Editing part of an audio track, as Logic does with a selection in its audio editor: what's
    inside a time range is split off into clips of its own, which are then normalized, reversed,
    deleted or kept, leaving the rest as it was. */
namespace AudioEdits
{
    /** Where a clip of the song is, in seconds, if it's there. */
    inline std::optional<std::pair<double, double>> placeOf (engine::OpenSong& song, uint64_t clip)
    {
        if (auto* n = song.clip (clip))
        {
            const engine::song::Clip c { *n };
            return std::pair { c.startSeconds(), c.endSeconds() };
        }

        return {};
    }

    /** A track's audio clips (playing ones only, if asked) that overlap a range, by id, in the
        song's order. */
    inline std::vector<uint64_t> audioClipsOver (engine::OpenSong& song, uint64_t track, te::TimeRange range, bool playingOnly = false)
    {
        std::vector<uint64_t> ids;

        if (auto* t = song.track (track))
            for (auto* node : engine::song::Track { *t }.clips())
            {
                engine::song::Clip::Kind kind;

                if (! engine::song::Clip::kindOf (*node, kind) || kind != engine::song::Clip::Kind::audio)
                    continue;

                const engine::song::Clip c { *node };

                if (playingOnly && c.disabled())
                    continue;

                if (c.startSeconds() < range.getEnd().inSeconds() && range.getStart().inSeconds() < c.endSeconds())
                    ids.push_back (c.id());
            }

        return ids;
    }

    /** Splits a clip of the song at a time (the engine splitting it, through the clip Tracktion
        still plays until 15h); the second half's id, or 0 if it wasn't split. */
    inline uint64_t split (engine::OpenSong& song, uint64_t clip, te::TimePosition time)
    {
        if (auto* tc = song.tracktionClip (clip))
            if (auto* second = engine::edits::splitClip (*tc, time))
                return second->itemID.getRawID();

        return 0;
    }

    /** Splits the track's audio clips at the range's edges; returns the clips now inside it, by id. */
    inline std::vector<uint64_t> isolate (engine::OpenSong& song, uint64_t track, te::TimeRange range)
    {
        const auto from = range.getStart().inSeconds(), to = range.getEnd().inSeconds();
        std::vector<uint64_t> inside;

        for (auto piece : audioClipsOver (song, track, range))
        {
            if (auto p = placeOf (song, piece); p && from > p->first)
                if (auto right = split (song, piece, range.getStart()))
                    piece = right;

            if (auto p = placeOf (song, piece); p && to < p->second)
                split (song, piece, range.getEnd());

            // A split within a millisecond of a clip's edge doesn't happen; that clip counts as inside
            if (auto p = placeOf (song, piece); p && p->first >= from - 0.002 && p->second <= to + 0.002)
                inside.push_back (piece);
        }

        return inside;
    }

    inline void reverse (engine::OpenSong& song, uint64_t track, te::TimeRange range)
    {
        for (auto id : isolate (song, track, range))
            if (auto* n = song.clip (id))
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (id)))
                    engine::edits::setReversed (*ac, ! engine::song::AudioClip { *n }.reversed());
    }

    /** Removes the audio in the range, leaving a gap (or, in Shuffle mode, closing it up). */
    inline void remove (engine::OpenSong& song, uint64_t track, te::TimeRange range, bool shuffle)
    {
        EditModes::deleteClips (song, isolate (song, track, range), shuffle);
    }

    /** Keeps only the range of what's in `span`. */
    inline void trim (engine::OpenSong& song, uint64_t track, te::TimeRange span, te::TimeRange keep)
    {
        for (auto outside : { te::TimeRange (span.getStart(), keep.getStart()), te::TimeRange (keep.getEnd(), span.getEnd()) })
            if (outside.getLength() > 0.001s)
                remove (song, track, outside, false);
    }

    /** Adds to the gain of the pieces of a track now inside a range, each by the change for the
        part it's the middle of; part of whatever step is under way. */
    inline void addGain (engine::OpenSong& song, const std::vector<uint64_t>& pieces,
                         const std::vector<Normalise::Part>& parts, const std::vector<float>& changes)
    {
        song.change ({}, [&] (engine::song::Writer& w)
        {
            for (auto piece : pieces)
            {
                auto p = placeOf (song, piece);
                auto* n = song.clip (piece);

                if (! p || n == nullptr)
                    continue;

                const auto middle = te::TimePosition::fromSeconds ((p->first + p->second) * 0.5);

                for (size_t i = 0; i < parts.size(); ++i)
                    if (parts[i].range.contains (middle) && changes[i] != 0.0f)
                        engine::song::setClipGain (w, *n, (float) engine::song::AudioClip { *n }.gainDb() + changes[i]);
            }
        });
    }
}

//==============================================================================
/**
    The clip editor's waveform (when warp markers are off): the clip's stretch of its track. Drag
    to select part of it, then right-click to normalize, reverse, delete or trim it, or comment on
    it; Delete removes it too. It starts with the whole clip selected. Edits split the clip at the
    selection's edges, and the pieces stay in view here.
*/
class AudioSelectionEditor : public juce::Component, private juce::Timer
{
public:
    /** For an audio clip of the song, by id: its stretch of its track. */
    AudioSelectionEditor (EditViewState& evs, uint64_t clip)
        : viewState (evs), song (evs.song())
    {
        if (auto* n = song.clip (clip))
        {
            const engine::song::Clip c { *n };
            span = { te::TimePosition::fromSeconds (c.startSeconds()), te::TimePosition::fromSeconds (c.endSeconds()) };

            if (auto* t = engine::OpenSong::trackOf (*n))
                trackId = engine::OpenSong::idOf (*t);
        }

        selection = span;

        setWantsKeyboardFocus (true);
        startTimerHz (15);
    }

    bool hasSelection() const       { return selection.has_value() && selection->getLength() > 0.001s; }

    /** For tests: the clips drawn last, by id, and the stretch of the track shown. */
    const std::vector<uint64_t>& getDrawnClips() const  { return lastDrawn; }
    te::TimeRange getSpan() const                       { return span; }
    void selectAll()                { selection = span; repaint(); }
    void setSelection (std::optional<te::TimeRange> r)  { selection = r; repaint(); }

    //==============================================================================
    void normalizeSelection()
    {
        if (! hasSelection())
            return;

        auto range = *selection;
        std::vector<Normalise::Part> parts;

        // (each part's audio read through the clip Tracktion plays, until 15h)
        for (auto id : AudioEdits::audioClipsOver (song, trackId, range, true))
            if (auto* ac = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (id)))
                if (auto p = AudioEdits::placeOf (song, id))
                    parts.push_back ({ ac, range.getIntersectionWith ({ te::TimePosition::fromSeconds (p->first), te::TimePosition::fromSeconds (p->second) }) });

        if (parts.empty())
            return;

        auto what = range == span ? juce::String ("The whole clip") : "The selection, " + describe (range);
        juce::Component::SafePointer<AudioSelectionEditor> sp (this);

        Normalise::showDialog (song, parts, what, [sp, range] (const std::vector<Normalise::Part>& ps, const std::vector<float>& changes)
        {
            if (sp != nullptr)
                sp->normalizeSelection (range, ps, changes);
        }, Normalise::Process::together);
    }

    /** What the Normalize dialog does once it's applied: the range split off and each piece's
        gain changed by its part's change, one step to undo. */
    void normalizeSelection (te::TimeRange range, const std::vector<Normalise::Part>& parts, const std::vector<float>& changes)
    {
        song.newStep ("Normalize selection");
        AudioEdits::addGain (song, AudioEdits::isolate (song, trackId, range), parts, changes);
        repaint();
    }

    void reverseSelection()     { edit ("Reverse selection", [this] { AudioEdits::reverse (song, trackId, *selection); }); }
    void splitSelection()       { edit ("Split at selection", [this] { AudioEdits::isolate (song, trackId, *selection); }); }

    void deleteSelection()
    {
        edit ("Delete selection", [this]
        {
            AudioEdits::remove (song, trackId, *selection, viewState.editMode == EditViewState::EditMode::shuffle);
            selection.reset();
        });
    }

    void trimToSelection()
    {
        edit ("Trim to selection", [this]
        {
            AudioEdits::trim (song, trackId, span, *selection);
            span = *selection;
        });
    }

    void commentOnSelection()
    {
        if (auto* t = song.track (trackId); t != nullptr && hasSelection() && viewState.addComment)
            viewState.addComment (trackId, { selection->getStart().inSeconds(), selection->getEnd().inSeconds() },
                                  juce::String::fromUTF8 (std::string (engine::song::Track { *t }.name()).c_str()));
    }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);
        auto* trackNode = song.track (trackId);

        if (trackNode == nullptr)
            return;

        auto r = getLocalBounds().toFloat();
        paintRuler (g, r.removeFromTop ((float) rulerH));
        auto hint = r.removeFromBottom (18.0f);
        auto lane = r.reduced (0.0f, 4.0f);
        laneArea = lane;

        juce::StringArray stillUsed;
        auto colour = Theme::ofTrack (*trackNode);
        lastDrawn.clear();

        // The track's audio clips as the song has them; each one's waveform from its file,
        // through Tracktion's clip, until 15f-9c-5
        for (auto* node : engine::song::Track { *trackNode }.clips())
        {
            engine::song::Clip::Kind kind;

            if (! engine::song::Clip::kindOf (*node, kind) || kind != engine::song::Clip::Kind::audio)
                continue;

            const engine::song::Clip c { *node };
            auto clipRange = te::TimeRange (te::TimePosition::fromSeconds (c.startSeconds()), te::TimePosition::fromSeconds (c.endSeconds()));
            auto ac = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (c.id()));

            if (ac == nullptr || ! clipRange.overlaps (span))
                continue;

            const bool disabled = c.disabled();
            lastDrawn.push_back (c.id());

            auto visible = clipRange.getIntersectionWith (span);
            auto x1 = timeToX (clipRange.getStart()), x2 = timeToX (clipRange.getEnd());
            auto body = juce::Rectangle<float> (x1, lane.getY(), x2 - x1, lane.getHeight()).reduced (0.5f, 0.0f);

            g.saveState();
            g.reduceClipRegion (juce::Rectangle<float> (timeToX (visible.getStart()), lane.getY(),
                                                        timeToX (visible.getEnd()) - timeToX (visible.getStart()), lane.getHeight()).toNearestInt());
            g.setColour (Theme::tint (colour).withMultipliedAlpha (disabled ? 0.4f : 1.0f));
            g.fillRoundedRectangle (body, 8.0f);
            g.setColour (colour.withMultipliedAlpha (disabled ? 0.4f : 1.0f));
            drawWaveform (g, *ac, visible, body.reduced (0.0f, 8.0f), stillUsed);
            g.restoreState();
        }

        forgetThumbnailsExcept (stillUsed);

        // The selection: lighter, with an ink edge and a dot at each end
        if (hasSelection())
        {
            auto sx1 = timeToX (selection->getStart()), sx2 = timeToX (selection->getEnd());
            g.setColour (Colours::text.withAlpha (0.09f));
            g.fillRect (juce::Rectangle<float> (sx1, lane.getY(), sx2 - sx1, lane.getHeight()));
            g.setColour (Colours::text);

            for (auto x : { sx1, sx2 })
            {
                g.fillRect (x - 0.5f, lane.getY(), 1.0f, lane.getHeight());
                g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ x, lane.getY() + 3.5f }));
            }
        }

        // Playhead
        const auto pos = te::TimePosition::fromSeconds (Playback (song.tracktionEdit()).getPosition());

        if (span.contains (pos))
        {
            g.setColour (Colours::playhead);
            g.fillRect (timeToX (pos) - 0.5f, lane.getY(), 1.0f, lane.getHeight());
        }

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (11.0f));
        g.drawText (hasSelection() ? describe (*selection) + " selected. Right-click to normalize, reverse, delete or trim it, or comment on it."
                                   : "Drag to select part of the audio. Double-click selects all of it.",
                    hint.reduced (pad, 0.0f), juce::Justification::centredLeft, true);
    }

    //==============================================================================
    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (edgeAt ((float) e.x) != 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::IBeamCursor);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();

        if (e.mods.isPopupMenu())
            return showMenu();

        auto t = xToTime ((float) e.x);

        if (auto edge = edgeAt ((float) e.x); edge != 0)
            anchor = edge < 0 ? selection->getEnd() : selection->getStart();   // drag the other way from the fixed end
        else
            anchor = t;
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || ! anchor)
            return;

        auto t = xToTime ((float) e.x);
        selection = te::TimeRange (std::min (*anchor, t), std::max (*anchor, t));
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        // A click puts the playhead there
        if (! e.mods.isPopupMenu() && ! e.mouseWasDraggedSinceMouseDown() && edgeAt ((float) e.x) == 0)
        {
            selection.reset();
            Playback (song.tracktionEdit()).setPosition (xToTime ((float) e.x).inSeconds());
            repaint();
        }

        anchor.reset();
    }

    void mouseDoubleClick (const juce::MouseEvent&) override    { selectAll(); }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if ((k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) && hasSelection())
        {
            deleteSelection();
            return true;
        }

        if (k == juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0))
        {
            selectAll();
            return true;
        }

        return false;
    }

private:
    static constexpr int rulerH = 16;
    static constexpr float pad = 10.0f;
    EditViewState& viewState;
    engine::OpenSong& song;
    uint64_t trackId = 0;
    te::TimeRange span;
    std::vector<uint64_t> lastDrawn;    // the clips drawn last, by id
    std::optional<te::TimeRange> selection;
    std::optional<te::TimePosition> anchor;
    juce::Rectangle<float> laneArea;
    std::map<juce::String, std::unique_ptr<engine::Waveform>> thumbnails;

    float timeToX (te::TimePosition t) const
    {
        auto len = juce::jmax (0.001, span.getLength().inSeconds());
        return pad + (float) ((t - span.getStart()).inSeconds() / len) * ((float) getWidth() - 2.0f * pad);
    }

    te::TimePosition xToTime (float x) const
    {
        // Near either end counts as the end, so selecting to the edge is easy
        if (x < pad + 4.0f)                     return span.getStart();
        if (x > (float) getWidth() - pad - 4.0f) return span.getEnd();

        auto len = span.getLength().inSeconds();
        auto t = span.getStart().inSeconds() + (double) (x - pad) / juce::jmax (1.0f, (float) getWidth() - 2.0f * pad) * len;
        return te::TimePosition::fromSeconds (juce::jlimit (span.getStart().inSeconds(), span.getEnd().inSeconds(), t));
    }

    /** -1 or 1 when x is on the selection's start or end, else 0. */
    int edgeAt (float x) const
    {
        if (! hasSelection())
            return 0;

        if (std::abs (x - timeToX (selection->getStart())) < 5.0f)  return -1;
        if (std::abs (x - timeToX (selection->getEnd())) < 5.0f)    return 1;
        return 0;
    }

    juce::String describe (te::TimeRange r) const
    {
        auto& e = viewState.edit;
        return EngineHelpers::formatBarsBeats (e, r.getStart().inSeconds()) + juce::String::fromUTF8 (" \xe2\x80\x93 ")
             + EngineHelpers::formatBarsBeats (e, r.getEnd().inSeconds()) + " (" + juce::String (r.getLength().inSeconds(), 2) + " s)";
    }

    /** Runs an edit on the selection as one undoable step; if it removed the clip the details
        were showing, shows one of what's left. */
    void edit (const juce::String& name, std::function<void()> fn)
    {
        if (song.track (trackId) == nullptr || ! hasSelection())
            return;

        song.newStep (name);
        fn();

        // If the clip showing went, one of what's left shows, by id
        auto& selected = viewState.selectionManager.getSelection();
        const auto stillThere = [&]
        {
            for (auto& item : selected.ofKind (engine::Selection::Kind::clip))
                if (song.clip (item.id) != nullptr)
                    return true;
            return false;
        };

        if (auto* t = song.track (trackId); t != nullptr && ! stillThere())
            for (auto* node : engine::song::Track { *t }.clips())
                if (const engine::song::Clip c { *node }; c.startSeconds() < span.getEnd().inSeconds() && c.endSeconds() > span.getStart().inSeconds())
                {
                    selected.selectOnly ({ engine::Selection::Kind::clip, c.id() });
                    break;
                }

        repaint();
    }

    void showMenu()
    {
        auto has = hasSelection();
        juce::Component::SafePointer<AudioSelectionEditor> sp (this);
        auto run = [sp] (void (AudioSelectionEditor::*fn)()) { return [sp, fn] { if (sp != nullptr) (sp.getComponent()->*fn)(); }; };

        juce::PopupMenu m;
        m.addItem ("Normalize...", has, false, run (&AudioSelectionEditor::normalizeSelection));
        m.addItem ("Reverse", has, false, run (&AudioSelectionEditor::reverseSelection));

        juce::PopupMenu::Item del ("Delete");
        del.setEnabled (has).setAction (run (&AudioSelectionEditor::deleteSelection));
        del.shortcutKeyDescription = juce::String::fromUTF8 ("\xe2\x8c\xab");
        m.addItem (del);

        m.addItem ("Trim to Selection", has, false, run (&AudioSelectionEditor::trimToSelection));
        m.addItem ("Split at Selection", has, false, run (&AudioSelectionEditor::splitSelection));

        if (viewState.addComment)
        {
            m.addSeparator();
            m.addItem ("Comment on Selection...", has, false, run (&AudioSelectionEditor::commentOnSelection));
        }

        m.addSeparator();
        m.addItem ("Select All", run (&AudioSelectionEditor::selectAll));
        m.showMenuAsync ({});
    }

    void paintRuler (juce::Graphics& g, juce::Rectangle<float> r)
    {
        auto beatsPerBar = juce::jmax (1, juce::roundToInt (viewState.getBeatsPerBar()));
        auto firstBar = (int) std::floor (viewState.timeToBeat (span.getStart().inSeconds()) / beatsPerBar);
        auto lastBar = (int) std::ceil (viewState.timeToBeat (span.getEnd().inSeconds()) / beatsPerBar);
        float lastX = -1000.0f;

        g.setFont (juce::FontOptions (10.0f));

        for (int bar = firstBar; bar <= lastBar; ++bar)
        {
            auto t = te::TimePosition::fromSeconds (viewState.beatToTime ((double) bar * beatsPerBar));
            if (! span.contains (t) || timeToX (t) - lastX < 36.0f)
                continue;

            auto x = timeToX (t);
            g.setColour (Theme::control());
            g.fillRect (x, r.getBottom() - 4.0f, 1.0f, 4.0f);
            g.setColour (Colours::textDim);
            g.drawText (juce::String (bar + 1), juce::Rectangle<float> (x + 3.0f, r.getY(), 40.0f, r.getHeight() - 2.0f).toNearestInt(),
                        juce::Justification::centredLeft);
            lastX = x;
        }
    }

    /** The visible part of a clip's waveform, the way the arrangement draws it (with its gain). */
    void drawWaveform (juce::Graphics& g, te::AudioClipBase& ac, te::TimeRange visible, juce::Rectangle<float> area, juce::StringArray& used)
    {
        auto file = ac.getPlaybackFile();
        auto key = ac.itemID.toString() + file.getFile().getFullPathName();
        used.add (key);

        auto& th = thumbnails[key];
        if (th == nullptr)
            th = std::make_unique<engine::Waveform> (ac.edit.engine, file, *this, &ac.edit);

        if (th->isGeneratingProxy() || th->getTotalLength() <= 0.0)
            return;

        auto offset = ac.getPosition().getOffset().inSeconds();
        auto speed = (ac.usesTimeStretchedProxy() || ac.isLooping()) ? 1.0 : ac.getSpeedRatio();
        auto from = (visible.getStart() - ac.getPosition().getStart()).inSeconds();
        auto to = (visible.getEnd() - ac.getPosition().getStart()).inSeconds();
        te::TimeRange source (te::TimePosition::fromSeconds ((offset + from) * speed), te::TimePosition::fromSeconds ((offset + to) * speed));

        auto x1 = timeToX (visible.getStart()), x2 = timeToX (visible.getEnd());
        auto rect = juce::Rectangle<float> (x1, area.getY(), x2 - x1, area.getHeight()).toNearestInt();

        if (th->getNumChannels() > 1 && rect.getHeight() > 60)
        {
            th->drawChannel (g, rect.removeFromTop (rect.getHeight() / 2), source, 0, ac.getGain());
            th->drawChannel (g, rect, source, 1, ac.getGain());
        }
        else
        {
            th->drawChannels (g, rect, source, ac.getGain());
        }
    }

    void forgetThumbnailsExcept (const juce::StringArray& keep)
    {
        for (auto it = thumbnails.begin(); it != thumbnails.end();)
            it = keep.contains (it->first) ? std::next (it) : thumbnails.erase (it);
    }

    void timerCallback() override
    {
        if (isShowing())
            repaint();
    }
};

} // namespace elsewhere
