// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "TrackHeader.h"
#include "AutomationLane.h"
#include "EditModes.h"
#include "Markers.h"
#include "Comments.h"
#include "CollabPresence.h"
#include "drums/DrumTrack.h"
#include "engine/adapters/Waveform.h"
#include "engine/adapters/SongTempo.h"
#include "engine/adapters/SongState.h"

namespace elsewhere
{
    /** A beat folder sent from Somewhere (SomewhereBeat.h), which imports as tracks. */
    inline bool isSomewhereBeat (const juce::String& path)
    {
        return juce::File (path).getChildFile ("beat.somewhere.json").existsAsFile();
    }
}

namespace elsewhere
{
//==============================================================================
/** Files dragged from the Browser panel carry this description; the file is the tree's selection. */
inline constexpr const char* browserDragDescription = "elsewhere-file";

/** The id of a clip dragged from the clip list ("elsewhere-clip:<id>"), or 0 if that's not what this is. */
inline uint64_t getDraggedClipId (const juce::DragAndDropTarget::SourceDetails& d)
{
    auto desc = d.description.toString();

    if (! desc.startsWith ("elsewhere-clip:"))
        return 0;

    return (uint64_t) desc.fromFirstOccurrenceOf (":", false, false).getLargeIntValue();
}

inline juce::File getDraggedFile (const juce::DragAndDropTarget::SourceDetails& d)
{
    if (d.description.toString() == browserDragDescription)
        if (auto ft = dynamic_cast<juce::FileTreeComponent*> (d.sourceComponent.get()))
            return ft->getSelectedFile();

    return {};
}

//==============================================================================
/** Draws the notes of a MIDI clip, as the song has them, scaled into the given rectangle. */
inline void drawMidiNotes (juce::Graphics& g, const engine::Node& clip, const engine::song::ClipBeats& beats, juce::Rectangle<float> r, juce::Colour colour)
{
    struct N { double start, end; int pitch; };
    std::vector<N> notes;

    if (auto* seq = engine::song::MidiClip { clip }.sequence())
        for (size_t i = 0; i < seq->numChildren(); ++i)
            if (auto& n = seq->child (i); n.hasType ("NOTE"))
            {
                const engine::song::Note note { n };
                notes.push_back ({ note.startBeat(), note.startBeat() + note.lengthBeats(), note.pitch() });
            }

    const auto clipLen = beats.end - beats.start;

    if (notes.empty() || clipLen <= 0.0)
        return;

    int lo = 127, hi = 0;
    for (auto& n : notes) { lo = juce::jmin (lo, n.pitch); hi = juce::jmax (hi, n.pitch); }
    lo = juce::jmax (0, lo - 2); hi = juce::jmin (127, hi + 2);
    auto range = (float) juce::jmax (8, hi - lo + 1);
    auto noteH = juce::jmax (1.5f, r.getHeight() / range);

    const auto loopLen = beats.loopLength, loopStart = beats.loopStart, offset = beats.offset;

    g.setColour (colour);

    auto drawNote = [&] (double s, double e, int noteNum)
    {
        if (e <= 0.0 || s >= clipLen) return;
        s = juce::jmax (0.0, s); e = juce::jmin (clipLen, e);
        auto x1 = r.getX() + (float) (s / clipLen) * r.getWidth();
        auto x2 = r.getX() + (float) (e / clipLen) * r.getWidth();
        auto y = r.getBottom() - ((float) (noteNum - lo) + 1.0f) * (r.getHeight() / range);
        g.fillRect (juce::Rectangle<float> (x1, y, juce::jmax (1.0f, x2 - x1 - 0.5f), noteH));
    };

    if (loopLen > 0.0)
    {
        for (double loopOffset = -offset; loopOffset < clipLen; loopOffset += loopLen)
            for (auto& n : notes)
            {
                auto s = n.start - loopStart;
                auto e = juce::jmin (n.end - loopStart, loopLen);
                if (s < 0.0 || s >= loopLen) continue;
                drawNote (loopOffset + s, loopOffset + e, n.pitch);
            }
    }
    else
    {
        for (auto& n : notes)
            drawNote (n.start - offset, n.end - offset, n.pitch);
    }
}

//==============================================================================
/** A clip on the timeline. Handles selection, move, trim and waveform drawing. */
class ArrangementClip : public juce::Component, public juce::SettableTooltipClient, private juce::ChangeListener
{
public:
    /** The clip on the timeline for one of the song's clips, by id. */
    ArrangementClip (EditViewState& evs, uint64_t id)
        : viewState (evs), song (evs.song()), clipId (id), clip (song.tracktionClip (id))
    {
        jassert (clip != nullptr);

        thumbnail = engine::waveformOf (song, clipId, *this);

        viewState.selectionManager.addChangeListener (this);
    }

    ~ArrangementClip() override
    {
        viewState.selectionManager.removeChangeListener (this);
    }

    uint64_t getClipId() const noexcept     { return clipId; }

    /** Where it is on the timeline, in seconds, as the song has it. */
    std::pair<double, double> getTimes() const
    {
        if (auto* n = node())
            return { engine::song::Clip { *n }.startSeconds(), engine::song::Clip { *n }.endSeconds() };

        return {};
    }

    //==============================================================================
    /** What a drag changes. */
    enum class DragZone { body, leftEdge, rightEdge, fadeIn, fadeOut, loopEnd };

    /** A drag starting (on a mouse down): notes where the clip is. */
    void startDrag (DragZone zone)
    {
        dragZone = zone;

        if (auto* n = node())
        {
            const auto beats = beatsOf (*n);
            dragStartBeat = beats.start;
            dragStartEndBeat = beats.end;
            dragStartOffset = beats.offset;
            dragStartLoopStart = engine::song::Clip { *n }.loopStartBeats();
            dragStartLoopLength = engine::song::Clip { *n }.loopLengthBeats();
            dragStartSeconds = engine::song::Clip { *n }.startSeconds();
            dragStartEndSeconds = engine::song::Clip { *n }.endSeconds();
        }

        // The track it's on (not a Session slot's), by id
        auto* on = node() != nullptr ? node()->parent() : nullptr;
        dragStartTrack = on != nullptr && engine::song::Track::isTrack (*on) ? engine::OpenSong::idOf (*on) : 0;
        dragged = false;
    }

    /** The drag so far: so many beats along (and, for a fade, at x in the clip). */
    void dragBy (double deltaBeats, bool bypassSnap, float x)
    {
        dragged = true;
        auto* n = node();

        if (n == nullptr)
            return;

        const engine::song::Clip c { *n };
        const auto tempo = song.tempo();
        auto toSeconds = [&tempo] (double beat) { return tempo->toSeconds (beat); };
        auto change = [&] (auto&& fn) { song.change ({}, [&] (engine::song::Writer& w) { fn (w, *n); }); };

        switch (dragZone)
        {
            case DragZone::body:
            {
                auto newStartBeat = viewState.snapBeat (dragStartBeat + deltaBeats, bypassSnap);
                change ([&] (auto& w, auto& node) { engine::song::setClipStart (w, node, toSeconds (newStartBeat), false, true); });
                break;
            }
            case DragZone::leftEdge:
            {
                auto newStartBeat = viewState.snapBeat (dragStartBeat + deltaBeats, bypassSnap);
                newStartBeat = juce::jmin (newStartBeat, dragStartEndBeat - 1.0 / 16.0);
                change ([&] (auto& w, auto& node) { engine::song::setClipStart (w, node, toSeconds (newStartBeat), true, false); });
                break;
            }
            case DragZone::rightEdge:
            {
                auto newEndBeat = viewState.snapBeat (dragStartEndBeat + deltaBeats, bypassSnap);
                newEndBeat = juce::jmax (newEndBeat, dragStartBeat + 1.0 / 16.0);
                const auto length = toSeconds (newEndBeat) - c.startSeconds();
                change ([&] (auto& w, auto& node) { engine::song::setClipLength (w, node, length, true); });
                break;
            }
            case DragZone::loopEnd:
            {
                // The loop keeps its start; the handle sets its length, on the grid unless Cmd is
                // held. Past the clip's end it lengthens the loop and the clip shows one pass
                const auto loopStart = dragStartLoopStart;
                const auto handleStart = dragStartBeat + dragStartLoopLength - dragStartOffset;
                auto beat = viewState.snapBeat (handleStart + deltaBeats, bypassSnap);
                auto length = juce::jmax (1.0 / 16.0, beat - dragStartBeat + dragStartOffset);

                if (n->hasType ("MIDICLIP"))
                {
                    const auto clipBeats = beatsOf (*n).end - beatsOf (*n).start;
                    change ([&] (auto& w, auto& node) { engine::song::setMidiLoop (w, node, loopStart, length, clipBeats); });
                }
                else if (auto* acb = dynamic_cast<te::AudioClipBase*> (clip.get()))
                {
                    const auto loopBeats = acb->getLoopInfo().getNumBeats();     // (what the file says of itself)
                    change ([&] (auto& w, auto& node) { engine::song::setAudioLoop (w, node, loopStart, length, loopBeats); });
                }

                repaint();
                break;
            }
            case DragZone::fadeIn:
            case DragZone::fadeOut:
            {
                if (! isAudio())
                    break;

                auto len = c.lengthSeconds();
                auto secs = juce::jlimit (0.0, len, (double) x / getWidth() * len);

                if (dragZone == DragZone::fadeIn)
                    change ([&] (auto& w, auto& node) { engine::song::setFadeIn (w, node, secs); });
                else
                    change ([&] (auto& w, auto& node) { engine::song::setFadeOut (w, node, len - secs); });
                break;
            }
        }
    }

    /** Called by the lane when the clip's audio source may have changed. */
    void updateThumbnail()
    {
        if (thumbnail != nullptr)
            engine::followClipFile (*thumbnail, song, clipId);
    }

    void paint (juce::Graphics& g) override
    {
        if (DrumTrack::isSection (*clip))
            return paintDrumSection (g);

        auto* node = this->node();

        if (node == nullptr)
            return;

        const auto beats = beatsOf (*node);
        auto colour = getColour (*node);
        bool selected = isSelected();
        bool muted = engine::song::Clip { *node }.disabled();

        if (muted)
            colour = colour.withSaturation (0.0f).withMultipliedBrightness (0.6f);

        // Orbit's tint: a quiet wash of the track's colour, with what's in it in the full colour
        auto r = paintTintBody (g, colour);
        auto title = r.removeFromTop (juce::jmin (16.0f, r.getHeight() * 0.35f));

        g.setColour (Theme::tintLabel (colour));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        const auto name = node->get ("name");
        g.drawText (juce::String::fromUTF8 (name.data(), (int) name.size()), title.withTrimmedLeft (6.0f).withTrimmedRight (4.0f).toNearestInt(),
                    juce::Justification::centredLeft, true);

        auto content = r.reduced (4.0f, 2.0f);

        if (node->hasType ("MIDICLIP"))
        {
            drawMidiNotes (g, *node, beats, content, colour);
        }
        else if (node->hasType ("AUDIOCLIP"))
        {
            drawWaveform (g, *node, content, colour);
        }

        // A looped clip: the first pass in full, the repeats after it faded, and a handle where
        // the first repeat begins (drag it to change how long the loop is)
        if (auto loopX = getLoopHandleX (beats))
        {
            auto body = getLocalBounds().toFloat().reduced (1.0f, 1.5f);
            juce::Path shape;
            shape.addRoundedRectangle (body, 6.0f);

            g.saveState();
            g.reduceClipRegion (shape);
            g.setColour (Colours::background.withAlpha (0.5f));
            g.fillRect (body.withLeft (*loopX));

            // Where each later repeat starts, quietly
            const auto loopLen = beats.loopLength;
            g.setColour (Theme::tintLabel (colour).withAlpha (0.18f));

            for (double b = beats.start + 2.0 * loopLen - beats.offset; b < beats.end; b += loopLen)
                g.fillRect (juce::Rectangle<float> (viewState.beatToX (b) - (float) getX(), body.getY(), 1.0f, body.getHeight()));

            g.restoreState();

            const bool active = dragZone == DragZone::loopEnd && dragged;
            g.setColour (Theme::tintLabel (colour).withAlpha (active || hoverLoopHandle ? 1.0f : 0.55f));
            g.fillRect (juce::Rectangle<float> (*loopX - 0.75f, body.getY() + 3.0f, 1.5f, body.getHeight() - 3.0f));
            g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ *loopX, body.getY() + 3.5f }));
        }

        if (selected)
            paintSelection (g);

        // Fade handles
        if (node->hasType ("AUDIOCLIP"))
            drawFades (g, *node);

        // Comment badge
        if (viewState.getCommentCount)
        {
            if (auto n = viewState.getCommentCount (clipId); n > 0)
            {
                auto badge = juce::Rectangle<float> ((float) getWidth() - 22.0f, 1.0f, 20.0f, 13.0f);
                g.setColour (Colours::text);
                g.fillRoundedRectangle (badge, 3.0f);
                g.setColour (Colours::background);
                g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
                g.drawText (juce::String::fromUTF8 ("\xf0\x9f\x92\xac") + juce::String (n), badge.toNearestInt(), juce::Justification::centred);
            }
        }
    }

    juce::String getTooltip() override
    {
        return viewState.getCommentText ? viewState.getCommentText (clipId) : juce::String();
    }

    /** Drum sections: named and coloured like song sections, with their hits in three rows. */
    void paintDrumSection (juce::Graphics& g)
    {
        const auto label = DrumTrack::getLabel (clip->state);
        auto* node = this->node();

        if (node == nullptr)
            return;

        auto colour = getColour (*node);
        const bool selected = isSelected();

        if (engine::song::Clip { *node }.disabled())
            colour = colour.withSaturation (0.0f).withMultipliedBrightness (0.6f);

        auto r = paintTintBody (g, colour);
        auto title = r.removeFromTop (juce::jmin (16.0f, r.getHeight() * 0.35f));

        const auto settings = DrumTrack::readSettings (clip->state);
        g.setColour (Theme::tintLabel (colour));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText (label.toLowerCase() + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (drums::styleName (settings.style)).toLowerCase(),
                    title.withTrimmedLeft (6.0f).withTrimmedRight (4.0f).toNearestInt(), juce::Justification::centredLeft, true);

        // The hits as dots in three rows, bigger and stronger the harder they're played
        auto* seq = engine::song::MidiClip { *node }.sequence();

        if (seq != nullptr && clip->getTrack() != nullptr && r.getHeight() > 12.0f)
        {
            const auto map = DrumTrack::noteMapFor (*clip->getTrack());
            const auto startBeat = beatsOf (*node).start;
            const float rowH = (r.getHeight() - 4.0f) / 3.0f;

            for (size_t i = 0; i < seq->numChildren(); ++i)
            {
                if (! seq->child (i).hasType ("NOTE")) continue;
                const engine::song::Note n { seq->child (i) };
                auto piece = DrumTrack::pieceForNote (map, n.pitch());
                if (! piece) continue;

                const int row = (int) drums::partOf (*piece);
                const float x = viewState.beatToX (startBeat + n.startBeat()) - (float) getX();
                const float y = r.getY() + 2.0f + rowH * ((float) row + 0.5f);
                const float v = (float) n.velocity() / 127.0f;
                const float d = juce::jlimit (2.5f, 7.0f, rowH * (0.35f + 0.35f * v));
                g.setColour (colour.withAlpha (0.45f + 0.55f * v));
                g.fillEllipse (juce::Rectangle<float> (d, d).withCentre ({ x + d * 0.5f, y }));
            }
        }

        if (selected)
            paintSelection (g);
    }

    /** The clip's rounded body in its track's tint. Returns the area inside it. */
    juce::Rectangle<float> paintTintBody (juce::Graphics& g, juce::Colour colour)
    {
        auto body = getLocalBounds().toFloat().reduced (1.0f, 1.5f);
        g.setColour (Colours::background);
        g.fillRoundedRectangle (body, 6.0f);
        g.setColour (Theme::tint (colour));
        g.fillRoundedRectangle (body, 6.0f);
        return body;
    }

    /** Selected: thin ink lines at both ends with a dot on top, like Somewhere's trim handles. */
    void paintSelection (juce::Graphics& g)
    {
        auto r = getLocalBounds().toFloat().reduced (1.0f, 1.5f);
        g.setColour (Colours::text);

        for (auto x : { r.getX(), r.getRight() - 1.5f })
        {
            g.fillRect (juce::Rectangle<float> (x, r.getY() + 3.0f, 1.5f, r.getHeight() - 3.0f));
            g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ x + 0.75f, r.getY() + 3.5f }));
        }
    }

    //==============================================================================
    void mouseMove (const juce::MouseEvent& e) override
    {
        auto zone = getDragZone (e.x);
        setMouseCursor (zone == DragZone::body ? juce::MouseCursor::NormalCursor : juce::MouseCursor::LeftRightResizeCursor);
        setHoverLoopHandle (zone == DragZone::loopEnd);
    }

    void mouseExit (const juce::MouseEvent&) override  { setHoverLoopHandle (false); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        auto& sm = viewState.selectionManager.getSelection();

        if (e.mods.isShiftDown() || e.mods.isCommandDown())
            sm.add (item());
        else if (! isSelected())
            sm.selectOnly (item());

        if (auto* n = node())
            if (auto* t = engine::OpenSong::trackOf (*n))
                viewState.focusTrack (engine::OpenSong::idOf (*t));

        if (e.mods.isPopupMenu())
        {
            showClipMenu();
            return;
        }

        song.newStep ("Edit clip");
        startDrag (getDragZone (e.x));

        // Alt-drag duplicates, leaving the original in place
        if (e.mods.isAltDown() && dragZone == DragZone::body)
            if (auto* n = node())
                song.change ({}, [&] (engine::song::Writer& w) { engine::song::duplicateClip (w, *n); });
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;

        if (! dragged && std::abs (e.getDistanceFromDragStartX()) < 3 && std::abs (e.getDistanceFromDragStartY()) < 3)
            return;

        dragBy (e.getDistanceFromDragStartX() / viewState.pixelsPerBeat, e.mods.isCommandDown(), (float) e.getPosition().x);

        // Show vertical drag to another track by nudging the component; applied on mouse up
        if (dragZone == DragZone::body)
            setTopLeftPosition (getX(), e.getDistanceFromDragStartY());
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragZone == DragZone::body && dragged && onDropOnTrackAt != nullptr)
        {
            auto posInParent = e.getEventRelativeTo (getParentComponent()).getPosition();
            onDropOnTrackAt (*this, posInParent.y);
        }

        if (dragged && viewState.editMode == EditViewState::EditMode::shuffle)
            applyShuffle();

        // Spot: a click (not a drag) asks where the clip should start
        if (! dragged && dragZone == DragZone::body && ! e.mods.isPopupMenu() && ! e.mods.isAnyModifierKeyDown()
             && viewState.editMode == EditViewState::EditMode::spot && e.getNumberOfClicks() == 1)
            EditModes::showSpotDialog (viewState.song(), clip->itemID.getRawID());

        dragged = false;

        if (auto p = getParentComponent())
            p->resized();
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        viewState.detailMode = EditViewState::DetailMode::clip;
        viewState.sendChangeMessage();
    }

    /** Set by the lane: moves the clip to the track under the given y (relative to the lane). */
    std::function<void (ArrangementClip&, int)> onDropOnTrackAt;

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t clipId;
    te::Clip::Ptr clip;     // Tracktion's, for its file, drum sections and the menu's audio actions (until 15f-9c-5)
    std::unique_ptr<engine::Waveform> thumbnail;

    const engine::Node* node() const        { return song.clip (clipId); }
    engine::Selection::Item item() const    { return { engine::Selection::Kind::clip, clipId }; }
    bool isSelected() const                 { return viewState.selectionManager.getSelection().isSelected (item()); }
    bool isAudio() const                    { auto* n = node(); return n != nullptr && (n->hasType ("AUDIOCLIP") || n->hasType ("WAVECLIP")); }

    /** Clips show their track's colour: tracks (and groups) are the only things you colour. */
    static juce::Colour getColour (const engine::Node& clip)
    {
        auto* t = engine::OpenSong::trackOf (clip);
        return t != nullptr ? Theme::ofTrack (*t) : Colours::accent;
    }

    /** The clip in beats, as the song has it now. */
    engine::song::ClipBeats beatsOf (const engine::Node& node) const    { return engine::song::beatsOf (node, *song.tempo()); }

    DragZone dragZone = DragZone::body;
    double dragStartSeconds = 0, dragStartEndSeconds = 0;
    uint64_t dragStartTrack = 0;
    double dragStartBeat = 0.0, dragStartEndBeat = 0.0, dragStartOffset = 0.0, dragStartLoopStart = 0.0, dragStartLoopLength = 0.0;
    bool dragged = false, hoverLoopHandle = false;

    /** Where the first repeat of a looped clip starts, if it starts inside the clip. */
    std::optional<float> getLoopHandleX (const engine::song::ClipBeats& beats) const
    {
        const auto loopLen = beats.loopLength;

        if (loopLen <= 0.0)
            return {};

        const auto b = beats.start + loopLen - beats.offset;

        if (b <= beats.start || b >= beats.end)
            return {};

        return viewState.beatToX (b) - (float) getX();
    }

    void setHoverLoopHandle (bool h)
    {
        if (h != hoverLoopHandle)
        {
            hoverLoopHandle = h;
            repaint();
        }
    }

    /** Shuffle, after a drag: the track closes up around the change. */
    void applyShuffle()
    {
        auto& song = viewState.song();
        const auto id = clipId;
        const auto fromStart = dragStartSeconds, fromEnd = dragStartEndSeconds;
        const auto fromTrack = dragStartTrack;
        auto* n = song.clip (id);

        if (n == nullptr)
            return;

        if (dragZone == DragZone::body)
        {
            // After any move to another track, which the lane does asynchronously
            juce::MessageManager::callAsync ([&song, id, fromTrack, fromStart, fromEnd]
            {
                EditModes::shuffleDrop (song, id, fromTrack, fromStart, fromEnd);
            });
        }
        else if (dragZone == DragZone::rightEdge && fromTrack != 0)
        {
            EditModes::shiftClipsFrom (song, fromTrack, fromEnd, engine::song::Clip { *n }.endSeconds() - fromEnd, id);
        }
        else if (dragZone == DragZone::leftEdge && fromTrack != 0)
        {
            // The clip keeps its start; what was trimmed off comes out of the clips after it
            const auto trimmed = engine::song::Clip { *n }.startSeconds() - fromStart;
            const auto path = n->path();
            song.change ({}, [&] (engine::song::Writer& w)
            {
                if (auto* c = w.root().at (path))
                    engine::song::setClipStart (w, *c, fromStart, false, true);
            });
            EditModes::shiftClipsFrom (song, fromTrack, fromEnd, -trimmed, id);
        }
    }

    DragZone getDragZone (int x) const
    {
        const int edge = juce::jmin (6, getWidth() / 4);

        if (isAudio() && getHeight() > 30)
        {
            // Small squares at the top corners set the fades
            if (x < 8 && juce::Desktop::getMousePosition().y - getScreenY() < 14) return DragZone::fadeIn;
            if (x > getWidth() - 8 && juce::Desktop::getMousePosition().y - getScreenY() < 14) return DragZone::fadeOut;
        }

        if (x < edge)                return DragZone::leftEdge;
        if (x > getWidth() - edge)   return DragZone::rightEdge;

        auto* node = this->node();

        if (auto loopX = node != nullptr ? getLoopHandleX (beatsOf (*node)) : std::nullopt; loopX && std::abs ((float) x - *loopX) <= 4.0f)
            return DragZone::loopEnd;

        return DragZone::body;
    }

    void drawWaveform (juce::Graphics& g, const engine::Node& node, juce::Rectangle<float> r, juce::Colour colour)
    {
        if (thumbnail == nullptr)
            return;

        if (thumbnail->isGeneratingProxy())
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (11.0f));
            g.drawText ("Analysing... " + juce::String (juce::roundToInt (thumbnail->getProxyProgress() * 100.0f)) + "%",
                        r.toNearestInt(), juce::Justification::centred);
            return;
        }

        g.setColour (colour);
        const engine::song::AudioClip clip { node };
        const auto gain = juce::Decibels::decibelsToGain ((float) clip.gainDb());

        // A stretched or looped clip's file is already laid out as it plays; for a plain one
        // the part of the file it plays is found from its offset and speed
        const auto length = clip.lengthSeconds(), offset = clip.offsetSeconds();

        if (engine::showsClipAtSongSpeed (song, clipId))
        {
            const auto end = juce::jmin (thumbnail->getTotalLength(), length + offset);
            drawChannels (g, r, { te::TimePosition::fromSeconds (offset), te::TimePosition::fromSeconds (end) }, gain);
        }
        else
        {
            const auto speed = clip.speed();
            drawChannels (g, r, { te::TimePosition::fromSeconds (offset * speed), te::TimePosition::fromSeconds ((offset + length) * speed) }, gain);
        }
    }

    void drawChannels (juce::Graphics& g, juce::Rectangle<float> r, te::TimeRange range, float gain)
    {
        auto area = r.toNearestInt();

        if (thumbnail->getNumChannels() > 1 && area.getHeight() > 30)
        {
            thumbnail->drawChannel (g, area.removeFromTop (area.getHeight() / 2), range, 0, gain);
            thumbnail->drawChannel (g, area, range, 1, gain);
        }
        else
        {
            thumbnail->drawChannels (g, area, range, gain);
        }
    }

    void drawFades (juce::Graphics& g, const engine::Node& node)
    {
        const engine::song::AudioClip clip { node };
        const auto len = clip.lengthSeconds();
        if (len <= 0.0) return;

        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::text.withAlpha (0.8f));

        const auto fadeIn = clip.fadeInSeconds();
        const auto fadeOut = clip.fadeOutSeconds();

        if (fadeIn > 0.0)
        {
            auto x = (float) (fadeIn / len) * r.getWidth();
            g.drawLine (r.getX(), r.getBottom(), r.getX() + x, r.getY() + 14.0f, 1.0f);
        }

        if (fadeOut > 0.0)
        {
            auto x = r.getRight() - (float) (fadeOut / len) * r.getWidth();
            g.drawLine (x, r.getY() + 14.0f, r.getRight(), r.getBottom(), 1.0f);
        }
    }

    void showClipMenu()
    {
        juce::PopupMenu m;
        auto clipRef = clip;
        auto& edit = clip->edit;
        auto* evs = &viewState;

        m.addItem ("Split at Playhead", [clipRef, &edit]
        {
            if (dynamic_cast<te::ClipTrack*> (clipRef->getTrack()) != nullptr)
                engine::edits::splitClip (*clipRef, te::TimePosition::fromSeconds (Playback (edit).getPosition()));
        });
        m.addItem ("Duplicate", [&s = song, id = clipId]
        {
            if (auto* n = s.clip (id))
            {
                const auto end = engine::song::Clip { *n }.endSeconds();
                s.change ({}, [&] (engine::song::Writer& w)
                {
                    if (auto* dup = engine::song::duplicateClip (w, *n))
                        engine::song::setClipStart (w, *dup, end, false, true);
                });
            }
        });
        const bool muted = node() != nullptr && engine::song::Clip { *node() }.disabled();
        m.addItem (muted ? "Unmute Clip" : "Mute Clip", [&s = song, id = clipId, muted]
        {
            if (auto* n = s.clip (id))
                s.change ({}, [&] (engine::song::Writer& w) { engine::song::setClipMuted (w, *n, ! muted); });
        });

        if (viewState.addComment)
            m.addItem ("Add Comment...", [id = clipId, evs]
            {
                if (auto* n = evs->song().clip (id))
                {
                    const engine::song::Clip c { *n };
                    evs->addComment (c.id(), { c.startSeconds(), c.endSeconds() }, juce::String::fromUTF8 (std::string (n->get ("name")).c_str()));
                }
            });

        if (clip->canLoop())
            m.addItem ("Loop", true, clip->isLooping(), [clipRef]
            {
                if (clipRef->isLooping())
                    engine::edits::disableLooping (*clipRef);
                else
                    engine::edits::setLoopRangeBeats (*clipRef, { te::BeatPosition() + clipRef->getOffsetInBeats(), clipRef->getLengthInBeats() });
            });

        if (auto* n = node(); n != nullptr && n->hasType ("AUDIOCLIP"))
        {
            const engine::song::AudioClip audio { *n };
            auto set = [&s = song, id = clipId] (auto&& fn)
            {
                return [&s, id, fn]
                {
                    if (auto* c = s.clip (id))
                        s.change ({}, [&] (engine::song::Writer& w) { fn (w, *c); });
                };
            };

            m.addItem ("Warp (follow tempo)", true, audio.autoTempo(),
                       set ([on = ! audio.autoTempo()] (auto& w, auto& c) { engine::song::setAutoTempo (w, c, on); }));
            m.addItem ("Reverse", true, audio.reversed(),
                       set ([on = ! audio.reversed()] (auto& w, auto& c) { engine::song::setReversed (w, c, on); }));

            // This clip, plus the other audio clips selected with it
            std::vector<uint64_t> ids { clipId };
            const auto& selected = viewState.selectionManager.getSelection();

            if (selected.isSelected (item()))
                for (auto& other : selected.ofKind (engine::Selection::Kind::clip))
                    if (auto* o = song.clip (other.id); o != nullptr && other.id != clipId && o->hasType ("AUDIOCLIP"))
                        ids.push_back (other.id);

            m.addItem (ids.size() > 1 ? "Normalize " + juce::String ((int) ids.size()) + " Clips..." : "Normalize...", [&song = viewState.song(), ids]
            {
                Normalise::showForClips (song, ids);
            });
        }

        // Clips take their track's colour; this colours the track (or its whole group)
        if (auto t = clip->getTrack())
            m.addSubMenu (t->getParentFolderTrack() != nullptr ? "Group Colour" : "Track Colour", colourMenu (*t));

        m.addSeparator();
        m.addItem ("Delete", [id = clipId, evs]
        {
            evs->selectionManager.deselectAll();
            evs->song().newStep ("Delete");
            EditModes::deleteClips (evs->song(), { id }, evs->editMode == EditViewState::EditMode::shuffle);
        });

        m.showMenuAsync ({}, [clipRef] (int result)
        {
            if (auto t = clipRef->getTrack())
                applyColourChoice (*t, result);
        });
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override    { repaint(); }
};

//==============================================================================
/** A group's lane: everything the group plays as one combined waveform in the group's colour, so
    you can still see what's in a group when it's closed. Audio clips add their waveforms and MIDI
    clips the notes they play (by velocity), as powers, the way signals mix. When the group is open
    it's drawn quietly, as its tracks are right below it. */
class GroupOverview
{
public:
    explicit GroupOverview (juce::Component& c) : owner (c) {}

    void paint (juce::Graphics& g, engine::OpenSong& song, uint64_t groupId, EditViewState& vs, juce::Rectangle<float> area, bool closed)
    {
        auto* group = song.track (groupId);

        if (group == nullptr)
            return;

        // The clips of every track in it (folders within it too) that's heard and switched on
        const engine::song::Routing routing (song.root());
        std::vector<const engine::Node*> clips;

        std::function<void (const engine::Node&)> collect = [&] (const engine::Node& folder)
        {
            for (size_t i = 0; i < folder.numChildren(); ++i)
            {
                auto& t = folder.child (i);

                if (! engine::song::Track::isTrack (t))
                    continue;

                if (t.hasType ("FOLDERTRACK"))
                {
                    collect (t);
                    continue;
                }

                if (routing.isMuted (t, true))
                    continue;

                for (size_t k = 0; k < t.numChildren(); ++k)
                    if (auto& c = t.child (k); engine::song::Clip::isClip (c) && ! engine::song::Clip { c }.disabled())
                        clips.push_back (&c);
            }
        };

        collect (*group);
        forgetThumbnailsExcept (clips);

        if (clips.empty())
            return;

        constexpr float step = 2.0f;
        const auto colour = Theme::ofTrack (*group);
        const int n = juce::jmax (1, (int) std::ceil (area.getWidth() / step));
        std::vector<float> power ((size_t) n, 0.0f);
        juce::Array<juce::Range<float>> spans;
        const auto tempo = song.tempo();

        for (auto* c : clips)
        {
            const engine::song::Clip clip { *c };
            const auto x1 = vs.timeToX (clip.startSeconds()), x2 = vs.timeToX (clip.endSeconds());

            if (x2 < area.getX() || x1 > area.getRight())
                continue;

            spans.add ({ x1, x2 });
            const int i1 = juce::jlimit (0, n, (int) std::floor ((x1 - area.getX()) / step));
            const int i2 = juce::jlimit (0, n, (int) std::ceil ((x2 - area.getX()) / step));

            if (clip.kind() == engine::song::Clip::Kind::audio)
                addAudio (power, song, *c, vs, area.getX(), step, i1, i2);
            else if (clip.kind() == engine::song::Clip::Kind::midi && tempo != nullptr)
                addNotes (power, *c, engine::song::beatsOf (*c, *tempo), vs, area.getX(), step, i1, i2);
        }

        // The clips' extent, merged, as rounded bodies
        std::sort (spans.begin(), spans.end(), [] (auto a, auto b) { return a.getStart() < b.getStart(); });
        juce::Array<juce::Range<float>> merged;
        for (auto s : spans)
            if (! merged.isEmpty() && s.getStart() <= merged.getLast().getEnd() + 1.0f)
                merged.getReference (merged.size() - 1).setEnd (juce::jmax (merged.getLast().getEnd(), s.getEnd()));
            else
                merged.add (s);

        auto bodyArea = area.reduced (0.0f, 1.5f);
        for (auto s : merged)
        {
            auto body = juce::Rectangle<float> (s.getStart() + 1.0f, bodyArea.getY(), s.getLength() - 2.0f, bodyArea.getHeight());
            g.setColour (closed ? Theme::tint (colour) : Colours::panel);
            g.fillRoundedRectangle (body, 6.0f);
        }

        // The combined waveform, mirrored about the middle
        auto wave = bodyArea.reduced (0.0f, 5.0f);
        const float mid = wave.getCentreY(), half = wave.getHeight() * 0.5f;
        juce::Path columns;

        for (int i = 0; i < n; ++i)
            if (const float level = juce::jmin (1.0f, std::sqrt (power[(size_t) i])); level > 0.004f)
                columns.addRectangle (area.getX() + (float) i * step, mid - level * half, step, juce::jmax (1.0f, level * half * 2.0f));

        g.setColour (closed ? colour : colour.withAlpha (0.75f));
        g.fillPath (columns);
    }

private:
    juce::Component& owner;
    std::map<uint64_t, std::unique_ptr<engine::Waveform>> thumbnails;

    engine::Waveform* thumbnailFor (engine::OpenSong& song, uint64_t clip)
    {
        auto& t = thumbnails[clip];

        if (t == nullptr)
            t = engine::waveformOf (song, clip, owner);

        return t.get();
    }

    void forgetThumbnailsExcept (const std::vector<const engine::Node*>& clips)
    {
        for (auto it = thumbnails.begin(); it != thumbnails.end();)
        {
            bool used = false;
            for (auto* c : clips)
                used = used || engine::song::Clip { *c }.id() == it->first;

            it = used ? std::next (it) : thumbnails.erase (it);
        }
    }

    void addAudio (std::vector<float>& power, engine::OpenSong& song, const engine::Node& node, EditViewState& vs,
                   float x0, float step, int i1, int i2)
    {
        const engine::song::Clip clip { node };
        auto* th = thumbnailFor (song, clip.id());

        if (th == nullptr || th->getNumChannels() == 0 || th->isGeneratingProxy())
            return;

        // The same mapping from the timeline onto the file as the clip's own waveform
        const auto clipStart = clip.startSeconds();
        const auto offset = clip.offsetSeconds();
        const auto speed = engine::showsClipAtSongSpeed (song, clip.id()) ? 1.0 : clip.speed();
        const auto gain = juce::Decibels::decibelsToGain ((float) clip.gainDb());

        for (int i = i1; i < i2; ++i)
        {
            const auto t0 = vs.xToTime (x0 + (float) i * step), t1 = vs.xToTime (x0 + (float) (i + 1) * step);
            const auto s0 = (offset + (t0 - clipStart)) * speed, s1 = (offset + (t1 - clipStart)) * speed;
            float level = 0.0f;

            for (int ch = 0; ch < th->getNumChannels(); ++ch)
            {
                float lo = 0.0f, hi = 0.0f;
                th->getApproximateMinMax (s0, s1, ch, lo, hi);
                level = juce::jmax (level, std::abs (lo), std::abs (hi));
            }

            level *= gain;
            power[(size_t) i] += level * level;
        }
    }

    static void addNotes (std::vector<float>& power, const engine::Node& clip, const engine::song::ClipBeats& beats,
                          EditViewState& vs, float x0, float step, int i1, int i2)
    {
        const auto clipStart = beats.start, clipEnd = beats.end;
        const auto offset = beats.offset;
        const auto loopLen = beats.loopLength;
        const auto loopStart = beats.loopStart;
        const auto decayPx = (float) vs.pixelsPerBeat * 0.6f;

        auto addNote = [&] (double startBeat, double endBeat, float velocity)
        {
            startBeat = juce::jmax (startBeat, clipStart);
            endBeat = juce::jmin (endBeat, clipEnd);
            if (endBeat <= startBeat) return;

            const auto xs = vs.beatToX (startBeat), xe = vs.beatToX (endBeat);
            const int a = juce::jmax (i1, (int) std::floor ((xs - x0) / step)), b = juce::jmin (i2, (int) std::ceil ((xe - x0) / step));

            for (int i = a; i < b; ++i)
            {
                const float since = x0 + (float) i * step - xs;
                const float level = 0.7f * velocity * (0.35f + 0.65f * std::exp (-juce::jmax (0.0f, since) / decayPx));
                power[(size_t) i] += level * level * 0.5f;
            }
        };

        auto* seq = engine::song::MidiClip { clip }.sequence();

        if (seq == nullptr)
            return;

        for (size_t k = 0; k < seq->numChildren(); ++k)
        {
            auto& nn = seq->child (k);

            if (! nn.hasType ("NOTE"))
                continue;

            const engine::song::Note note { nn };
            const float v = (float) note.velocity() / 127.0f;
            const auto noteStart = note.startBeat(), noteEnd = note.startBeat() + note.lengthBeats();

            if (loopLen > 0.0)
            {
                const auto s = noteStart - loopStart, e = juce::jmin (noteEnd - loopStart, loopLen);
                if (s < 0.0 || s >= loopLen) continue;

                for (double rep = clipStart - offset; rep < clipEnd; rep += loopLen)
                    addNote (rep + s, rep + e, v);
            }
            else
            {
                addNote (clipStart + noteStart - offset, clipStart + noteEnd - offset, v);
            }
        }
    }
};

//==============================================================================
/** The horizontal strip where a track's clips live. */
class TrackLane : public juce::Component,
                  public juce::FileDragAndDropTarget,
                  public juce::DragAndDropTarget,
                  private engine::OpenSong::Listener,
                  private juce::AsyncUpdater
{
public:
    /** The lane for one of the song's tracks, by id. */
    TrackLane (EditViewState& evs, uint64_t id)
        : viewState (evs), song (evs.song()), trackId (id)
    {
        jassert (song.track (id) != nullptr);
        song.addListener (this);
        rebuildClips();
    }

    ~TrackLane() override
    {
        song.removeListener (this);
    }

    uint64_t getTrackId() const noexcept    { return trackId; }

    /** Whether it's a track that holds clips (an audio track, which plays MIDI too), as the song has it. */
    bool isAudioTrack() const
    {
        auto* n = song.track (trackId);
        return n != nullptr && n->hasType ("TRACK");
    }

    bool isDrumTrack() const
    {
        auto* n = song.track (trackId);
        return n != nullptr && n->hasType ("TRACK") && DrumTrack::isDrumTrack (*n);
    }

    /** For tests: the clips it shows, by id, in the song's order. */
    std::vector<uint64_t> getShownClips() const
    {
        std::vector<uint64_t> ids;

        for (auto* c : clips)
            ids.push_back (c->getClipId());

        return ids;
    }

    ArrangementClip* getClipComponent (uint64_t clipId) const
    {
        for (auto* c : clips)
            if (c->getClipId() == clipId)
                return c;

        return nullptr;
    }

    /** Set by the parent: moves a clip onto whichever track is at a y position relative to this lane. */
    std::function<void (uint64_t clipId, int yInLane)> onMoveClipToY;
    std::function<void (const juce::File&, uint64_t track, double seconds)> onFileDropped;
    std::function<void (const juce::StringArray&, double seconds)> onFilesDroppedAsNewTracks;

    void paint (juce::Graphics& g) override
    {
        auto isSelected = viewState.isFocused (trackId);
        g.fillAll (isSelected ? Theme::lift (Colours::background, 0.04f) : Colours::background);
        paintGrid (g);

        if (auto* n = song.track (trackId); n != nullptr && engine::OpenSong::isFolder (*n))
            overview.paint (g, song, trackId, viewState, getLocalBounds().toFloat(), viewState.collapsedGroups.count (te::EditItemID::fromRawID (trackId)) > 0);

        if (isDragOver)
        {
            g.setColour (Colours::accent.withAlpha (0.15f));
            g.fillRect (getLocalBounds());
        }

        // Recording in progress on this track
        if (isAudioTrack())
        {
            Playback transport (song);

            if (transport.isRecording() && SongInputs::isArmed (viewState.song(), trackId))
            {
                auto x1 = viewState.timeToX (transport.getTimeWhenStarted());
                auto x2 = viewState.timeToX (transport.getPosition());
                g.setColour (Colours::record.withAlpha (0.35f));
                g.fillRoundedRectangle (juce::Rectangle<float> (x1, 1.5f, juce::jmax (1.0f, x2 - x1), (float) getHeight() - 3.0f), 6.0f);
            }
        }
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        // A drum section being dragged out
        if (newSection)
        {
            auto x1 = viewState.beatToX (newSection->first), x2 = viewState.beatToX (newSection->second);
            auto box = juce::Rectangle<float> (x1, 1.0f, x2 - x1, (float) getHeight() - 2.0f);
            g.setColour (Colours::accent.withAlpha (0.25f));
            g.fillRect (box);
            g.setColour (Theme::readable (Colours::accent));
            g.drawRect (box, 1.5f);
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText (juce::String (juce::roundToInt ((newSection->second - newSection->first) / viewState.getBeatsPerBar())) + " bars",
                        box.reduced (4).toNearestInt(), juce::Justification::topLeft);
        }

        // Playing Session clips: the Arrangement clips on this track are silent, so they're greyed out
        if (auto* n = song.track (trackId); n != nullptr && isAudioTrack() && engine::song::Track { *n }.playsSessionClips())
        {
            g.setColour (Colours::background.withAlpha (0.6f));
            g.fillRect (getLocalBounds());
            g.setColour (Theme::readable (Colours::accent));
            g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
            g.drawText (juce::String::fromUTF8 ("Playing Session clips \xe2\x80\x94 click \xe2\x86\xa9 on the track header (or Back to Arrangement) to hear these clips"),
                        getLocalBounds().reduced (8, 4), juce::Justification::topLeft, true);
        }

        // Frozen tracks: tint and label, clips stay visible underneath
        if (SongInputs::isFrozen (viewState.song(), trackId))
        {
            g.setColour (Colours::solo.withAlpha (0.18f));
            g.fillRect (getLocalBounds());
            g.setColour (Theme::readable (Colours::solo));
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText ("FROZEN", getLocalBounds().reduced (6, 2), juce::Justification::topRight);
        }
    }

    void paintGrid (juce::Graphics& g)
    {
        auto beatsPerBar = viewState.getBeatsPerBar();
        auto grid = viewState.getEffectiveGrid();
        auto start = std::floor (viewState.viewStartBeat / grid) * grid;
        auto end = viewState.xToBeat ((float) getWidth());

        // Orbit: barely-there lines, a little firmer on bars
        for (double b = start; b < end; b += grid)
        {
            bool isBar = std::abs (std::fmod (b, beatsPerBar)) < 1e-6;
            g.setColour (isBar ? Colours::panel : Colours::gridLine);
            g.drawVerticalLine (juce::roundToInt (viewState.beatToX (b)), 0.0f, (float) getHeight());
        }
    }

    void resized() override
    {
        for (auto* c : clips)
        {
            const auto [start, end] = c->getTimes();
            auto x1 = viewState.timeToX (start);
            auto x2 = viewState.timeToX (end);
            c->setBounds (juce::roundToInt (x1), 1, juce::jmax (4, juce::roundToInt (x2 - x1)), getHeight() - 2);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        viewState.focusTrack (trackId);

        if (! e.mods.isShiftDown())
            viewState.selectionManager.getSelection().selectOnly ({ engine::Selection::Kind::track, trackId });

        auto t = viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) e.x)));
        Playback (song).setPosition (t);
    }

    // Drum tracks: drag across empty bars to create a section
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! isDrumTrack() || e.mods.isPopupMenu())
            return;

        auto bar = viewState.getBeatsPerBar();
        auto a = std::floor (viewState.xToBeat ((float) e.getMouseDownX()) / bar) * bar;
        auto b = std::ceil (viewState.xToBeat ((float) e.x) / bar) * bar;
        newSection = { juce::jmin (a, b - bar), juce::jmax (a + bar, b) };
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (! newSection)
            return;

        auto range = *newSection;
        newSection.reset();
        repaint();

        if (auto at = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (trackId)))
            createDrumSection (*at, range.first, range.second);
    }

    void createDrumSection (te::AudioTrack& at, double startBeat, double endBeat)
    {
        at.edit.getUndoManager().beginNewTransaction ("Create drum section");

        // Carry on in the style of the previous section, if there is one
        auto style = drums::Style::rock;
        for (auto c : at.getClips())
            if (DrumTrack::isSection (*c) && c->getStartBeat().inBeats() < startBeat)
                style = DrumTrack::readSettings (c->state).style;

        if (auto mc = DrumTrack::createSection (at, startBeat, endBeat, "Verse", style))
        {
            viewState.selectionManager.selectOnly (mc);
            viewState.detailMode = EditViewState::DetailMode::clip;
            viewState.sendChangeMessage();
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        // Drum tracks: double-click makes a 4-bar section
        if (auto at = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (trackId)); at != nullptr && isDrumTrack())
        {
            auto bar = viewState.getBeatsPerBar();
            auto startBeat = std::floor (viewState.xToBeat ((float) e.x) / bar) * bar;
            createDrumSection (*at, startBeat, startBeat + bar * 4);
            return;
        }

        // Double-click on an empty lane creates a one-bar MIDI clip
        if (auto at = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (trackId)))
        {
            auto bar = viewState.getBeatsPerBar();
            auto startBeat = std::floor (viewState.xToBeat ((float) e.x) / bar) * bar;
            auto range = te::TimeRange (engine::toTime (at->edit, startBeat), engine::toTime (at->edit, startBeat + bar));

            at->edit.getUndoManager().beginNewTransaction ("Create MIDI clip");

            if (auto mc = engine::edits::insertMIDIClip (*at, "MIDI Clip", range))
            {
                viewState.selectionManager.selectOnly (mc.get());
                viewState.detailMode = EditViewState::DetailMode::clip;
                viewState.sendChangeMessage();
            }
        }
    }

    // External files (Finder)
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        if (! isAudioTrack())
            return false;

        for (auto& f : files)
            if (juce::File (f).hasFileExtension (FileTypes::audioAndMidi) || isSomewhereBeat (f))
                return true;

        return false;
    }

    void fileDragEnter (const juce::StringArray&, int, int) override   { isDragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override              { isDragOver = false; repaint(); }

    void filesDropped (const juce::StringArray& files, int x, int) override
    {
        isDragOver = false;
        auto t = viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) x)));

        // Several files at once (e.g. stems) -> one new track each, all lined up
        if ((files.size() > 1 || isSomewhereBeat (files[0])) && onFilesDroppedAsNewTracks)
            onFilesDroppedAsNewTracks (files, t);
        else if (onFileDropped && ! files.isEmpty())
            onFileDropped (juce::File (files[0]), trackId, t);

        repaint();
    }

    // Internal drags (from the browser panel)
    bool isInterestedInDragSource (const SourceDetails& d) override
    {
        if (! isAudioTrack())
            return false;

        auto f = getDraggedFile (d);
        return f.existsAsFile() || isSomewhereBeat (f.getFullPathName()) || song.clip (getDraggedClipId (d)) != nullptr;
    }

    void itemDragEnter (const SourceDetails&) override { isDragOver = true; repaint(); }
    void itemDragExit (const SourceDetails&) override  { isDragOver = false; repaint(); }

    void itemDropped (const SourceDetails& d) override
    {
        isDragOver = false;
        auto t = viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) d.localPosition.x)));

        // A clip from the clip list: a copy of it goes here
        if (auto* source = song.clip (getDraggedClipId (d)))
        {
            const auto name = source->get ("name");
            const auto seconds = t;
            const auto* from = engine::OpenSong::trackOf (*source);

            song.change ("Place " + juce::String::fromUTF8 (name.data(), (int) name.size()), [&] (engine::song::Writer& w)
            {
                if (auto* dup = engine::song::duplicateClip (w, *source))
                {
                    engine::song::setClipStart (w, *dup, seconds, false, true);

                    if (auto* target = song.track (trackId); target != nullptr && target != from)
                        if (auto* there = w.root().at (target->path()))
                            engine::song::moveClip (w, *dup, *there);
                }
            });

            repaint();
            return;
        }

        if (onFileDropped)
            onFileDropped (getDraggedFile (d), trackId, t);

        repaint();
    }

    void updateLayout()
    {
        resized();
        repaint();
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t trackId;
    juce::OwnedArray<ArrangementClip> clips;
    GroupOverview overview { *this };
    bool isDragOver = false;
    std::optional<std::pair<double, double>> newSection;     // drum section being dragged out (beats)

    void rebuildClips()
    {
        clips.clear();

        if (auto* n = song.track (trackId))
        {
            for (auto* c : engine::song::Track { *n }.clips())
            {
                const auto clipId = engine::song::Clip { *c }.id();

                if (song.tracktionClip (clipId) == nullptr)
                    continue;   // (one Tracktion doesn't show, as it never did)

                auto* cc = clips.add (new ArrangementClip (viewState, clipId));
                cc->onDropOnTrackAt = [this] (ArrangementClip& comp, int y)
                {
                    if (onMoveClipToY && (y < 0 || y >= getHeight()))
                        onMoveClipToY (comp.getClipId(), y);
                };
                addAndMakeVisible (cc);
            }
        }

        resized();
    }

    void handleAsyncUpdate() override
    {
        rebuildClips();
        repaint();
    }

    /** Clips come, go or move on it; it or a clip on it changes. */
    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;
        auto* mine = song.track (trackId);
        auto* changed = song.root().at (op.path);

        if (mine == nullptr || changed == nullptr)
            return;

        if (changed == mine)
        {
            if (op.kind == Kind::set || op.kind == Kind::remove)
                juce::MessageManager::callAsync ([sp = SafePointer<TrackLane> (this)] { if (sp) sp->repaint(); });
            else if (op.kind != Kind::insert || (op.node != nullptr && engine::song::Clip::isClip (*op.node)))
                triggerAsyncUpdate();   // (a clip removed isn't there to look at)

            return;
        }

        // Something in one of its clips (or, for a group, its tracks' clips)
        const engine::Node* clipChanged = nullptr;

        for (auto* p = changed; p != nullptr && clipChanged == nullptr; p = p->parent())
            if (engine::song::Clip::isClip (*p))
                clipChanged = p;

        if (clipChanged == nullptr)
        {
            // A group's lane shows what its tracks play: a clip coming or going on one of them
            bool under = false;

            for (auto* p = changed->parent(); p != nullptr && ! under; p = p->parent())
                under = p == mine;

            if (under && op.kind != Kind::set && op.kind != Kind::remove)
                juce::MessageManager::callAsync ([sp = SafePointer<TrackLane> (this)] { if (sp) sp->repaint(); });

            return;
        }

        auto* owner = engine::OpenSong::trackOf (*clipChanged);
        bool inMine = false;

        for (auto* p = owner; p != nullptr && ! inMine; p = p->parent())
            inMine = p == mine;

        if (! inMine)
            return;

        {
            const auto id = op.name;

            if (changed == clipChanged && (op.kind == Kind::set || op.kind == Kind::remove)
                 && (id == "start" || id == "length" || id == "offset"))
                juce::MessageManager::callAsync ([sp = SafePointer<TrackLane> (this)] { if (sp) sp->resized(); });

            juce::MessageManager::callAsync ([sp = SafePointer<TrackLane> (this)]
            {
                if (sp)
                {
                    for (auto* c : sp->clips)
                    {
                        c->updateThumbnail();
                        c->repaint();
                    }

                    if (auto* n = sp->song.track (sp->trackId); n != nullptr && engine::OpenSong::isFolder (*n))
                        sp->repaint();
                }
            });
        }
    }

    void songReset() override       { triggerAsyncUpdate(); }
};

//==============================================================================
/** Bar numbers + loop region at the top of the arrangement. Click to move the playhead,
    drag in the lower half to set the loop. */
class TimelineRuler : public juce::Component, private juce::Timer
{
public:
    /*  Two bands. The bar numbers, most of the ruler, are the playhead's: click anywhere in them
        to jump there, or drag to scrub, whatever's set over them. The slim lane along the foot is
        the brace's (the loop, or with punch on where recording happens): drag inside it to move
        it, click it to turn it on or off, drag outside it to draw a new one, and drag either end's
        dot to move that end. */
    static constexpr int numbersHeight = 22, laneHeight = 12, height = numbersHeight + laneHeight;

    TimelineRuler (EditViewState& evs) : viewState (evs) { startTimerHz (15); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);
        Playback transport (viewState.edit);
        const bool punch = transport.isPunching(), active = isBraceActive();

        // Where the brace is, tinted faintly behind the numbers (they move the playhead all the same)
        auto brace = braceBounds();

        if (active)
        {
            g.setColour ((punch ? Colours::record : Colours::text).withAlpha (0.07f));
            g.fillRect (juce::Rectangle<float> (brace.getX(), 0.0f, brace.getWidth(), (float) numbersHeight));
        }

        // The lane, and the brace in it: raised with a dot at each end when on; the dot under the
        // mouse grows, as it's the handle for that end
        g.setColour (Colours::panel.withAlpha (0.5f));
        g.fillRect (getLocalBounds().removeFromBottom (laneHeight).toFloat());
        g.setColour (punch ? Colours::record.withAlpha (0.28f) : active ? Colours::panelLight : Colours::panel);
        g.fillRoundedRectangle (brace, brace.getHeight() * 0.5f);

        if (active)
        {
            g.setColour (punch ? Colours::record : Colours::text);
            for (auto end : { -1, 1 })
            {
                auto size = end == activeEnd ? 8.0f : 5.0f;
                g.fillEllipse (juce::Rectangle<float> (size, size).withCentre ({ endDotX (end), brace.getCentreY() }));
            }
        }

        auto beatsPerBar = viewState.getBeatsPerBar();
        auto end = viewState.xToBeat ((float) getWidth());

        // Pick a bar label spacing that doesn't overlap
        int barStep = 1;
        while (barStep * beatsPerBar * viewState.pixelsPerBeat < 40.0)
            barStep *= 2;

        g.setFont (juce::FontOptions (10.0f));

        auto firstBar = (int) std::floor (viewState.viewStartBeat / beatsPerBar);

        for (int bar = firstBar; bar * beatsPerBar < end; ++bar)
        {
            if (bar % barStep != 0)
                continue;

            auto x = viewState.beatToX (bar * beatsPerBar);
            g.setColour (bar % (barStep * 4) == 0 ? Colours::textDim : Theme::indicator (Colours::gridBar));
            g.drawText (juce::String (bar + 1), juce::Rectangle<float> (x + 4.0f, 0.0f, 40.0f, (float) numbersHeight).toNearestInt(),
                        juce::Justification::centredLeft);
        }

        // Where the mouse would put the playhead
        if (hoverX >= 0.0f)
        {
            g.setColour (Colours::playhead.withAlpha (0.35f));
            g.fillRect (juce::Rectangle<float> (hoverX - 0.5f, 0.0f, 1.0f, (float) numbersHeight));
        }

        // Playhead: an ink dot at the foot of the numbers, on its line
        auto px = viewState.timeToX (transport.getPosition());
        g.setColour (Colours::playhead);
        g.fillRect (juce::Rectangle<float> (px, 0.0f, 1.0f, (float) getHeight()));
        g.fillEllipse (juce::Rectangle<float> (9.0f, 9.0f).withCentre ({ px + 0.5f, (float) numbersHeight - 5.0f }));
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const bool inLane = isInLane (e.y);
        auto end = inLane ? loopEndAt ((float) e.x) : 0;
        auto overBrace = inLane && braceBounds().getHorizontalRange().contains ((float) e.x);

        setMouseCursor (end != 0   ? juce::MouseCursor::LeftRightResizeCursor
                        : overBrace ? juce::MouseCursor::DraggingHandCursor
                                    : juce::MouseCursor::NormalCursor);
        setActiveEnd (end);
        setHover (inLane ? -1.0f : (float) viewState.beatToX (viewState.snapBeat (viewState.xToBeat ((float) e.x))));
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (! isMouseButtonDown())
            setActiveEnd (0);

        setHover (-1.0f);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        Playback transport (viewState.edit);
        auto beat = viewState.snapBeat (viewState.xToBeat ((float) e.x));
        dragStartBeat = beat;
        loopDragStart = transport.getLoopRange();

        if (! isInLane (e.y))
        {
            drag = Drag::playhead;
            transport.setPosition (viewState.beatToTime (beat));
            setHover (-1.0f);
        }
        else if (auto end = loopEndAt ((float) e.x); end != 0)
        {
            drag = end < 0 ? Drag::loopStart : Drag::loopEnd;
            grabOffset = (float) e.x - viewState.timeToX (end < 0 ? loopDragStart.start : loopDragStart.end);
        }
        else
        {
            auto inside = (float) e.x >= viewState.timeToX (loopDragStart.start)
                       && (float) e.x <= viewState.timeToX (loopDragStart.end);
            drag = inside && e.getNumberOfClicks() == 1 ? Drag::moveLoop : Drag::newLoop;
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        Playback transport (viewState.edit);
        auto beat = viewState.snapBeat (viewState.xToBeat ((float) e.x));
        auto startB = viewState.timeToBeat (loopDragStart.start);
        auto endB = viewState.timeToBeat (loopDragStart.end);

        switch (drag)
        {
            case Drag::playhead:
                transport.setPosition (viewState.beatToTime (juce::jmax (0.0, beat)));
                break;

            case Drag::moveLoop:
            {
                auto delta = viewState.snapBeat (e.getDistanceFromDragStartX() / viewState.pixelsPerBeat);
                auto newStart = juce::jmax (0.0, startB + delta);
                Playback (viewState.edit).setLoopRange ({ viewState.beatToTime (newStart), viewState.beatToTime (newStart + endB - startB) });
                break;
            }

            case Drag::newLoop:
                if (std::abs (beat - dragStartBeat) > 0.0)
                {
                    Playback (viewState.edit).setLoopRange ({ viewState.beatToTime (juce::jmax (0.0, juce::jmin (beat, dragStartBeat))),
                                              viewState.beatToTime (juce::jmax (beat, dragStartBeat)) });
                    if (! Playback (viewState.edit).isPunching())
                        engine::edits::setLooping (viewState.edit, true);
                }
                break;

            case Drag::loopStart:
            case Drag::loopEnd:
            {
                // The end follows the mouse, keeping where on the dot it was grabbed; dragged past
                // the other end, the two swap rather than the loop vanishing
                auto moved = juce::jmax (0.0, viewState.snapBeat (viewState.xToBeat ((float) e.x - grabOffset)));
                auto fixed = drag == Drag::loopStart ? endB : startB;

                if (std::abs (moved - fixed) > 1.0e-6)
                    Playback (viewState.edit).setLoopRange ({ viewState.beatToTime (juce::jmin (moved, fixed)),
                                              viewState.beatToTime (juce::jmax (moved, fixed)) });
                break;
            }
        }

        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        // A click on the brace turns it off when it's on (looping or punching) and loops when it's off
        if (drag == Drag::moveLoop && ! e.mouseWasDraggedSinceMouseDown())
        {
            Playback playback (viewState.edit);

            if (playback.isPunching())  playback.setPunching (false);
            else                        playback.setLooping (! playback.isLooping());
        }

        drag = Drag::playhead;
        setActiveEnd (isMouseOver() && isInLane (e.y) ? loopEndAt ((float) e.x) : 0);
        repaint();
    }

private:
    EditViewState& viewState;
    enum class Drag { playhead, newLoop, moveLoop, loopStart, loopEnd };
    Drag drag = Drag::playhead;
    double dragStartBeat = 0.0;
    engine::TimeRange loopDragStart;
    float grabOffset = 0.0f, hoverX = -1.0f;
    int activeEnd = 0;                              // the loop end under the mouse or being dragged: -1 start, 1 end
    static constexpr float endGrabRadius = 7.0f;

    bool isInLane (int y) const      { return y >= getHeight() - laneHeight; }

    juce::Rectangle<float> braceBounds() const
    {
        auto loop = Playback (viewState.edit).getLoopRange();
        auto lx1 = viewState.timeToX (loop.start);
        auto lx2 = viewState.timeToX (loop.end);
        return { lx1 + 1.0f, (float) (getHeight() - laneHeight) + 2.0f, juce::jmax (2.0f, lx2 - lx1 - 2.0f), (float) laneHeight - 4.0f };
    }

    float endDotX (int end) const
    {
        auto brace = braceBounds();
        return end < 0 ? brace.getX() + brace.getHeight() * 0.5f : brace.getRight() - brace.getHeight() * 0.5f;
    }

    bool isBraceActive() const      { Playback p (viewState.edit); return p.isLooping() || p.isPunching(); }

    /** The brace end whose dot is at x while looping or punching: -1 the start, 1 the end, 0 neither. */
    int loopEndAt (float x) const
    {
        if (! isBraceActive())
            return 0;

        auto toStart = std::abs (x - endDotX (-1)), toEnd = std::abs (x - endDotX (1));

        if (juce::jmin (toStart, toEnd) > endGrabRadius)
            return 0;

        return toStart <= toEnd ? -1 : 1;
    }

    void setActiveEnd (int end)
    {
        if (drag == Drag::loopStart || drag == Drag::loopEnd || end == activeEnd)
            return;

        activeEnd = end;
        repaint();
    }

    void setHover (float x)
    {
        if (x != hoverX)
        {
            hoverX = x;
            repaint();
        }
    }

    void timerCallback() override { repaint(); }
};

//==============================================================================
/** Thin vertical line drawn over all lanes. */
class PlayheadOverlay : public juce::Component, private juce::Timer
{
public:
    PlayheadOverlay (EditViewState& evs) : viewState (evs)
    {
        setInterceptsMouseClicks (false, false);
        startTimerHz (60);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Colours::playhead.withAlpha (0.9f));
        g.fillRect ((float) x, 0.0f, 1.0f, (float) getHeight());
    }

    std::function<void (float)> onPlayheadMoved;

private:
    EditViewState& viewState;
    int x = -10;

    void timerCallback() override
    {
        auto newX = juce::roundToInt (viewState.timeToX (Playback (viewState.edit).getPosition()));

        if (newX != x)
        {
            repaint (x - 1, 0, 3, getHeight());
            x = newX;
            repaint (x - 1, 0, 3, getHeight());

            if (onPlayheadMoved)
                onPlayheadMoved ((float) x);
        }
    }
};

//==============================================================================
class ArrangementView : public juce::Component,
                        private juce::ChangeListener,
                        private engine::OpenSong::Listener,
                        private juce::AsyncUpdater
{
public:
    static constexpr int normalHeaderWidth = 200, wideHeaderWidth = 300;
    static constexpr int rulerHeight = TimelineRuler::height;

    /** Record & Mix's Edit view has wider headers, with room for the input and output. */
    void setHeaderWidth (int w)
    {
        if (w == headerWidth)
            return;

        headerWidth = w;
        content.headerWidth = w;
        resized();
        repaint();
    }

    int getHeaderWidth() const      { return headerWidth; }

    void setTitle (const juce::String& t)   { title = t; repaint(); }

    ArrangementView (EditViewState& evs) : viewState (evs), markers (evs), ruler (evs), playhead (evs), commentMarks (evs), presence (evs)
    {
        addAndMakeVisible (markers);
        addAndMakeVisible (ruler);
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (10);

        addAndMakeVisible (hScroll);
        hScroll.setAutoHide (false);
        hScroll.addListener (&scrollListener);
        scrollListener.onScroll = [this] (double start)
        {
            viewState.viewStartBeat = start;
            viewState.sendChangeMessage();
        };

        content.addAndMakeVisible (commentMarks);
        content.addAndMakeVisible (playhead);
        content.addAndMakeVisible (presence);

        playhead.onPlayheadMoved = [this] (float x) { followPlayhead (x); };

        viewState.revealTime = [this] (double t)
        {
            auto x = viewState.timeToX (t);
            auto laneWidth = (float) (getWidth() - headerWidth - viewport.getScrollBarThickness());

            if (x < 0.0f || x > laneWidth * 0.9f)
            {
                viewState.viewStartBeat = juce::jmax (0.0, viewState.timeToBeat (t) - (laneWidth * 0.15f) / viewState.pixelsPerBeat);
                viewState.sendChangeMessage();
            }
        };

        viewState.addChangeListener (this);
        viewState.song().addListener (this);
        rebuildTracks();
    }

    ~ArrangementView() override
    {
        viewState.revealTime = nullptr;
        viewState.song().removeListener (this);
        viewState.removeChangeListener (this);
    }

    std::function<void (const juce::File&, uint64_t track, double seconds)> onFileDropped;
    std::function<void (const juce::StringArray&, double seconds)> onFilesDroppedAsNewTracks;
    bool followPlayback = true;

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.0f).withKerningFactor (0.2f));
        g.drawText (title.toLowerCase(), juce::Rectangle<int> (16, MarkerStrip::height, headerWidth - 16, rulerHeight), juce::Justification::centredLeft);
        g.drawText ("markers", juce::Rectangle<int> (16, 0, headerWidth - 16, MarkerStrip::height), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto markerRow = r.removeFromTop (MarkerStrip::height);
        markers.setBounds (markerRow.withTrimmedLeft (headerWidth).withTrimmedRight (viewport.getScrollBarThickness()));
        auto top = r.removeFromTop (rulerHeight);
        top.removeFromLeft (headerWidth);
        ruler.setBounds (top.withTrimmedRight (viewport.getScrollBarThickness()));

        auto bottom = r.removeFromBottom (12);
        hScroll.setBounds (bottom.withTrimmedLeft (headerWidth).withTrimmedRight (viewport.getScrollBarThickness()));
        viewport.setBounds (r);
        layoutContent();
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        handleWheel (e, w);
    }

    void handleWheel (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
    {
        auto laneX = (float) (e.getEventRelativeTo (this).x - headerWidth);

        if (e.mods.isCommandDown() || e.mods.isAltDown())
        {
            auto factor = std::pow (1.15, (double) (w.deltaY * 8.0f));
            viewState.setZoom (viewState.pixelsPerBeat * factor, laneX);
        }
        else if (std::abs (w.deltaX) > std::abs (w.deltaY) || e.mods.isShiftDown())
        {
            auto d = std::abs (w.deltaX) > 0.0f ? w.deltaX : w.deltaY;
            viewState.scrollBy (-d * 400.0 / viewState.pixelsPerBeat);
        }
        else
        {
            viewport.setViewPosition (viewport.getViewPositionX(),
                                      juce::jmax (0, viewport.getViewPositionY() - juce::roundToInt (w.deltaY * 300.0f)));
        }
    }

    void mouseMagnify (const juce::MouseEvent& e, float scale) override
    {
        viewState.setZoom (viewState.pixelsPerBeat * scale, (float) (e.x - headerWidth));
    }

    /** Zoom so the whole song fits. */
    void zoomToFit()
    {
        auto lenBeats = juce::jmax (16.0, viewState.timeToBeat (viewState.edit.getLength().inSeconds()) + 4.0);
        viewState.viewStartBeat = 0.0;
        viewState.pixelsPerBeat = juce::jmax (1.0, (getWidth() - headerWidth - 20) / lenBeats);
        viewState.sendChangeMessage();
    }

private:
    //==============================================================================
    /** Holds the rows; the empty space below the tracks accepts files to create new tracks. */
    struct Content : public juce::Component, public juce::FileDragAndDropTarget
    {
        std::function<void (const juce::MouseEvent&, const juce::MouseWheelDetails&)> onWheel;
        std::function<void (const juce::StringArray&, int x)> onFilesDropped;
        int tracksBottom = 0, headerWidth = normalHeaderWidth;
        bool dragOver = false;

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { if (onWheel) onWheel (e, w); }

        void paint (juce::Graphics& g) override
        {
            auto empty = getLocalBounds().withTop (tracksBottom);

            if (dragOver)
            {
                g.setColour (Colours::accent.withAlpha (0.12f));
                g.fillRect (empty);
            }

            g.setColour (dragOver ? Colours::text : Colours::textDim);
            g.setFont (juce::FontOptions (12.0f));
            g.drawText ("Drop audio or MIDI files here to create new tracks (select several to import stems)",
                        empty.withHeight (60).withTrimmedLeft (headerWidth), juce::Justification::centred);
        }

        bool isInterestedInFileDrag (const juce::StringArray& files) override
        {
            for (auto& f : files)
                if (juce::File (f).hasFileExtension (FileTypes::audioAndMidi) || isSomewhereBeat (f))
                    return true;
            return false;
        }

        void fileDragMove (const juce::StringArray&, int, int y) override       { setDragOver (y >= tracksBottom); }
        void fileDragExit (const juce::StringArray&) override                   { setDragOver (false); }

        void filesDropped (const juce::StringArray& files, int x, int y) override
        {
            setDragOver (false);
            if (y >= tracksBottom && onFilesDropped)
                onFilesDropped (files, x - headerWidth);
        }

        void setDragOver (bool b) { if (b != dragOver) { dragOver = b; repaint(); } }
    };

    struct ScrollListener : public juce::ScrollBar::Listener
    {
        std::function<void (double)> onScroll;
        void scrollBarMoved (juce::ScrollBar*, double newStart) override { if (onScroll) onScroll (newStart); }
    };

    struct Row
    {
        std::unique_ptr<TrackHeader> header;
        std::unique_ptr<TrackLane> lane;
        std::unique_ptr<AutomationLaneHeader> automationHeader;
        std::unique_ptr<AutomationLane> automationLane;
        std::vector<std::unique_ptr<Takes::LaneHeader>> takeHeaders;
        std::vector<std::unique_ptr<Takes::Lane>> takeLanes;
    };

    /** Rows need rebuilding when lanes are shown/hidden or groups collapse. */
    juce::String getStructureSignature() const
    {
        juce::String sig;
        for (auto& [id, choice] : viewState.automationLanes) sig << id.toString() << ":" << juce::String ((juce::int64) choice.device) << "/" << choice.param << ",";
        sig << "|";
        for (auto& id : viewState.collapsedGroups) sig << id.toString() << ",";
        sig << "|";
        for (auto& id : viewState.takeLanes)
            if (viewState.song().track (id.getRawID()) != nullptr)
                sig << id.toString() << ":" << Takes::getNumLanes (viewState.song(), id.getRawID()) << ",";
        return sig;
    }

    juce::String lastStructure;

    EditViewState& viewState;
    int headerWidth = normalHeaderWidth;
    juce::String title { "Arrangement" };
    MarkerStrip markers;
    TimelineRuler ruler;
    juce::Viewport viewport;
    Content content;
    PlayheadOverlay playhead;
    Comments::Overlay commentMarks;     // the notes along each track, and marking out a new one
    CollabPresence::ArrangementOverlay presence;    // collaborators' pointers
    juce::ScrollBar hScroll { false };
    ScrollListener scrollListener;
    std::vector<Row> rows;

    void followPlayhead (float x)
    {
        Playback transport (viewState.edit);

        if (! followPlayback || ! transport.isPlaying() || transport.isUserDragging())
            return;

        auto laneWidth = (float) (getWidth() - headerWidth - viewport.getScrollBarThickness());

        if (x > laneWidth * 0.9f || x < 0.0f)
        {
            viewState.viewStartBeat = juce::jmax (0.0, viewState.timeToBeat (transport.getPosition()) - (laneWidth * 0.1f) / viewState.pixelsPerBeat);
            viewState.sendChangeMessage();
        }
    }

    void rebuildTracks()
    {
        rows.clear();
        content.onWheel = [this] (auto& e, auto& w) { handleWheel (e, w); };
        content.onFilesDropped = [this] (const juce::StringArray& files, int x)
        {
            if (onFilesDroppedAsNewTracks)
                onFilesDroppedAsNewTracks (files, viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) juce::jmax (0, x)))));
        };

        auto& song = viewState.song();

        for (auto* t : song.tracks())
        {
            if (viewState.isHiddenByCollapsedGroup (*t) || EditViewState::isTrackHidden (*t))
                continue;

            addRow (engine::OpenSong::idOf (*t));
        }

        lastStructure = getStructureSignature();

        if (auto* master = song.master())
            addRow (engine::OpenSong::idOf (*master));

        commentMarks.toFront (false);
        playhead.toFront (false);
        presence.toFront (false);
        layoutContent();
    }

    void addRow (uint64_t id)
    {
        auto* tracktionTrack = viewState.song().tracktionTrack (id);

        if (tracktionTrack == nullptr)
            return;

        auto& t = *tracktionTrack;  // (for the automation and take lanes until 15f-9c-4)
        Row row;
        row.header = std::make_unique<TrackHeader> (viewState, id);
        row.lane = std::make_unique<TrackLane> (viewState, id);
        row.lane->onFileDropped = [this] (const juce::File& f, uint64_t track, double time)
        {
            if (onFileDropped)
                onFileDropped (f, track, time);
        };
        row.lane->onFilesDroppedAsNewTracks = [this] (const juce::StringArray& files, double time)
        {
            if (onFilesDroppedAsNewTracks)
                onFilesDroppedAsNewTracks (files, time);
        };

        auto* lanePtr = row.lane.get();
        row.lane->onMoveClipToY = [this, lanePtr] (uint64_t clipId, int yInLane)
        {
            auto yInContent = lanePtr->getY() + yInLane;

            for (auto& r : rows)
            {
                if (r.lane->getY() <= yInContent && yInContent < r.lane->getBottom())
                {
                    moveClipToTrack (clipId, r.lane->getTrackId());
                    return;
                }
            }
        };

        auto trackRef = te::Track::Ptr (&t);
        row.header->onToggleAutomation = [this, trackRef]
        {
            auto& lanes = viewState.automationLanes;

            if (lanes.count (trackRef->itemID))
                lanes.erase (trackRef->itemID);
            else if (auto p = Automation::getDefaultParameter (*trackRef))
                lanes[trackRef->itemID] = EditViewState::choiceOf (*p);

            viewState.sendChangeMessage();
        };

        content.addAndMakeVisible (*row.header);
        content.addAndMakeVisible (*row.lane);

        if (dynamic_cast<te::AudioTrack*> (&t) != nullptr && viewState.takeLanes.count (t.itemID))
        {
            const auto id = t.itemID.getRawID();

            for (int i = 0, n = Takes::getNumLanes (viewState.song(), id); i < n; ++i)
            {
                content.addAndMakeVisible (*row.takeHeaders.emplace_back (std::make_unique<Takes::LaneHeader> (viewState.song(), id, i)));
                content.addAndMakeVisible (*row.takeLanes.emplace_back (std::make_unique<Takes::Lane> (viewState, id, i)));
            }
        }

        if (viewState.automationLanes.count (t.itemID))
        {
            row.automationHeader = std::make_unique<AutomationLaneHeader> (viewState, t.itemID.getRawID());
            row.automationLane = std::make_unique<AutomationLane> (viewState, t.itemID.getRawID());
            content.addAndMakeVisible (*row.automationHeader);
            content.addAndMakeVisible (*row.automationLane);
        }

        rows.push_back (std::move (row));
    }

    void layoutContent()
    {
        int y = 0;
        auto width = juce::jmax (headerWidth + 1, viewport.getMaximumVisibleWidth());
        std::vector<Comments::Overlay::Lane> lanes;

        for (auto& r : rows)
        {
            auto h = viewState.getTrackHeight (te::EditItemID::fromRawID (r.header->getTrackId()));

            if (r.header->isMasterTrack())
                y += 6; // small gap above master

            r.header->setBounds (0, y, headerWidth, h);
            r.lane->setBounds (headerWidth, y, width - headerWidth, h);
            r.lane->updateLayout();
            lanes.push_back ({ r.header->getTrackId(), y, h, r.header->isMasterTrack() });
            y += h;

            for (size_t i = 0; i < r.takeLanes.size(); ++i)
            {
                auto th = EditViewState::takeLaneHeight;
                r.takeHeaders[i]->setBounds (0, y, headerWidth, th);
                r.takeLanes[i]->setBounds (headerWidth, y, width - headerWidth, th);
                r.takeLanes[i]->repaint();
                y += th;
            }

            if (r.automationLane != nullptr)
            {
                auto ah = EditViewState::automationLaneHeight;
                r.automationHeader->setBounds (0, y, headerWidth, ah);
                r.automationHeader->refresh();
                r.automationLane->setBounds (headerWidth, y, width - headerWidth, ah);
                r.automationLane->repaint();
                y += ah;
            }
        }

        auto totalH = juce::jmax (y + 80, viewport.getMaximumVisibleHeight());
        content.tracksBottom = y;
        content.setSize (width, totalH);
        content.repaint();
        playhead.setBounds (headerWidth, 0, width - headerWidth, totalH);
        commentMarks.setBounds (playhead.getBounds());
        presence.setBounds (playhead.getBounds());
        presence.setLanes (lanes);
        commentMarks.setLanes (std::move (lanes));
        updateScrollBar();
        ruler.repaint();
    }

    void updateScrollBar()
    {
        // Before the first real layout the view can be narrower than the headers
        auto visibleBeats = juce::jmax (1.0, (getWidth() - headerWidth) / viewState.pixelsPerBeat);
        auto songBeats = viewState.timeToBeat (viewState.edit.getLength().inSeconds());
        auto total = juce::jmax (songBeats + visibleBeats, viewState.viewStartBeat + visibleBeats * 1.5);
        hScroll.setRangeLimits (0.0, total, juce::dontSendNotification);
        hScroll.setCurrentRange (viewState.viewStartBeat, visibleBeats, juce::dontSendNotification);
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (getStructureSignature() != lastStructure)
            return rebuildTracks();

        layoutContent();
        repaint();
    }

    void handleAsyncUpdate() override { rebuildTracks(); }

public:
    /** Moves a clip onto another track (not the master), after the drag that does it has finished. */
    void moveClipToTrack (uint64_t clipId, uint64_t trackId)
    {
        juce::MessageManager::callAsync ([s = &viewState.song(), clipId, trackId]
        {
            auto* clip = s->clip (clipId);
            auto* track = s->track (trackId);

            if (clip == nullptr || track == nullptr || engine::OpenSong::isMaster (*track) || engine::OpenSong::isFolder (*track)
                 || engine::OpenSong::trackOf (*clip) == track)
                return;

            // (as one step with the drag: no name of its own)
            if (auto* c = s->tracktionClip (clipId))
                if (auto* ct = dynamic_cast<te::ClipTrack*> (s->tracktionTrack (trackId)))
                    engine::edits::moveClip (*c, *ct);
        });
    }

    /** Rebuilt when tracks or takes come, go or move, or a track's hidden; repainted when a
        track's colour changes (a group's shows on all its tracks and their clips). */
    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;
        auto* changed = viewState.song().root().at (op.path);

        if (changed == nullptr)
            return;

        switch (op.kind)
        {
            case Kind::insert:
                if (op.node != nullptr && (engine::song::Track::isTrack (*op.node) || op.node->hasType (Takes::takeType.toString().toStdString())))
                    triggerAsyncUpdate();
                break;

            case Kind::erase:   // (what went isn't there to look at)
                if (changed->parent() == nullptr || engine::song::Track::isTrack (*changed) || changed->hasType (Takes::takesType.toString().toStdString()))
                    triggerAsyncUpdate();
                break;

            case Kind::move:
                triggerAsyncUpdate();
                break;

            case Kind::set:
            case Kind::remove:
                if (engine::song::Track::isTrack (*changed))
                {
                    if (op.name == EditViewState::hiddenProperty.toString().toStdString())
                        triggerAsyncUpdate();
                    else if (op.name == "colour")
                        repaint();
                }
                break;
        }
    }

private:
    void songReset() override       { triggerAsyncUpdate(); }

public:
    /** For tests: each row's track and the clips its lane shows, by id. */
    std::vector<std::pair<uint64_t, std::vector<uint64_t>>> getShownRows() const
    {
        std::vector<std::pair<uint64_t, std::vector<uint64_t>>> shown;

        for (auto& r : rows)
            shown.push_back ({ r.lane->getTrackId(), r.lane->getShownClips() });

        return shown;
    }

    TrackLane* getLane (uint64_t trackId) const
    {
        for (auto& r : rows)
            if (r.lane->getTrackId() == trackId)
                return r.lane.get();

        return nullptr;
    }
};

} // namespace elsewhere
