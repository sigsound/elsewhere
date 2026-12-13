// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Theme.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/SongTempo.h"
#include "engine/Song.h"
#include "engine/adapters/OpenSong.h"

namespace elsewhere
{
//==============================================================================
/** Markers (memory locations): numbered places in the song to jump back to. */
namespace Markers
{
    /** The song's markers, as the engine reads them, in time order. */
    inline std::vector<engine::song::Marker> getSorted (const engine::Node& edit)  { return engine::song::markersOf (edit); }

    /** A marker by its id, as the song is now, or nullptr. */
    inline const engine::Node* find (const engine::Node& edit, uint64_t id)
    {
        for (auto& m : engine::song::markersOf (edit))
            if (engine::song::Clip { *m.node }.id() == id)
                return m.node;

        return nullptr;
    }

    inline uint64_t idOf (const engine::Node& marker)       { return engine::song::Clip { marker }.id(); }

    /** Adds a marker, numbered with the lowest number free and named for it unless it's given
        a name, as long as a bar at its tempo; returns its id (0 if there's no marker track). */
    inline uint64_t add (engine::OpenSong& song, double at, const juce::String& name = {})
    {
        song.newStep ("Add marker");
        const auto number = engine::song::nextMarkerNumber (song.root());
        const auto bar = engine::song::barFrom (*song.tempo(), at);

        // A new marker keeps to bars and beats, or stays put in time, as the app's set
        auto& edit = song.tracktionEdit();
        const int mode = Settings::file().getIntValue ("newMarker", 0);
        const bool followsBars = mode == 0 || (mode == 2 && edit.getTimecodeFormat().isBarsBeats());

        uint64_t id = 0;
        song.change ({}, [&] (engine::song::Writer& w)
        {
            auto* m = engine::song::addMarker (w, song.root(), at, bar,
                                               (name.isNotEmpty() ? name : "Marker " + juce::String (number)).toStdString(), number, followsBars);
            id = m != nullptr ? idOf (*m) : 0;
        });
        return id;
    }

    inline double startOf (const engine::Node& marker)      { return engine::song::placeOf (marker).start; }

    inline bool goTo (engine::OpenSong& song, int number)
    {
        if (auto* m = engine::song::markerNumbered (song.root(), number))
        {
            Playback (song).setPosition (startOf (*m));
            return true;
        }

        return false;
    }

    inline void goToNext (engine::OpenSong& song, bool forwards)
    {
        Playback transport (song);
        const auto now = transport.getPosition();

        if (auto* m = forwards ? engine::song::markerAfter (song.root(), now) : engine::song::markerBefore (song.root(), now - 0.001))
            transport.setPosition (startOf (*m));
        else if (! forwards)
            transport.setPosition (0.0);
    }

    inline void remove (engine::OpenSong& song, uint64_t id)
    {
        if (auto* m = find (song.root(), id))
            song.change ("Delete marker", [&] (engine::song::Writer& w) { engine::song::removeClip (w, *m); });
    }

    inline void setName (engine::OpenSong& song, uint64_t id, const juce::String& name)
    {
        if (auto* m = find (song.root(), id))
            song.change ("Rename marker", [&] (engine::song::Writer& w) { engine::song::setProperty (w, *m, "name", name.toStdString()); });
    }

    inline void rename (engine::OpenSong& song, uint64_t id)
    {
        auto* m = find (song.root(), id);

        if (m == nullptr)
            return;

        auto* aw = Theme::newAlertWindow ("Rename Marker", {});
        Theme::addTextField (*aw, "name", juce::String::fromUTF8 (m->get ("name").data(), (int) m->get ("name").size()));
        aw->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([aw, id, &song, ref = juce::WeakReference<te::Selectable> (&song.tracktionEdit())] (int res)
        {
            if (res == 1 && ref != nullptr)     // (while the song's still open)
                setName (song, id, aw->getTextEditorContents ("name"));
        }), true);
    }

    /** Markers are ink: only tracks have colours (any colour saved on a marker is kept, not shown). */
    inline juce::Colour colour()     { return Colours::text; }
}

//==============================================================================
/**
    The markers along the top of the Arrangement. Click one to jump there, drag to move it,
    double-click to rename, right-click for more; double-click an empty spot to add one.
*/
class MarkerStrip : public juce::Component,
                    private juce::ChangeListener,
                    private engine::OpenSong::Listener
{
public:
    static constexpr int height = 17;

    MarkerStrip (EditViewState& evs) : viewState (evs), song (evs.song())
    {
        song.addListener (this);
        viewState.addChangeListener (this);
    }

    ~MarkerStrip() override
    {
        song.removeListener (this);
        viewState.removeChangeListener (this);
    }

    void paint (juce::Graphics& g) override
    {
        // Orbit: markers are quiet capsules (ink while you drag one); only tracks have colours
        g.fillAll (Colours::background);
        g.setFont (juce::FontOptions (10.0f));

        auto markers = Markers::getSorted (song.root());

        for (size_t i = 0; i < markers.size(); ++i)
        {
            auto& m = markers[i];
            auto x = viewState.timeToX (m.start);
            auto nextX = i + 1 < markers.size() ? viewState.timeToX (markers[i + 1].start) : (float) getWidth();

            if (nextX < 0.0f || x > (float) getWidth())
                continue;

            const bool held = Markers::idOf (*m.node) == dragging;
            auto name = juce::String::fromUTF8 (m.name.data(), (int) m.name.size());
            auto label = name.isNotEmpty() ? name.toLowerCase() : juce::String (m.number);
            auto w = juce::jmin (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), label) + 20.0f, juce::jmax (12.0f, nextX - x - 2.0f));
            auto tag = juce::Rectangle<float> (x, 1.5f, w, (float) getHeight() - 3.0f);

            g.setColour (held ? Colours::text : Colours::panelLight);
            g.fillRoundedRectangle (tag, tag.getHeight() * 0.5f);
            g.setColour (held ? Colours::textInverse : Colours::text);
            g.fillEllipse (juce::Rectangle<float> (4.0f, 4.0f).withCentre ({ tag.getX() + tag.getHeight() * 0.5f, tag.getCentreY() }));
            g.setColour (held ? Colours::textInverse : Colours::text);
            g.drawText (label, tag.withTrimmedLeft (tag.getHeight()).withTrimmedRight (4.0f).toNearestInt(), juce::Justification::centredLeft, true);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragging = findMarkerAt ((float) e.x);
        dragMoved = false;
        scrubbing = false;

        // Anywhere else, the playhead goes there (and follows a drag), as on the ruler
        if (dragging == 0)
        {
            if (! e.mods.isPopupMenu())
            {
                scrubbing = true;
                Playback (song).setPosition (viewState.beatToTime (juce::jmax (0.0, viewState.snapBeat (viewState.xToBeat ((float) e.x)))));
            }

            return;
        }

        if (e.mods.isPopupMenu())
        {
            showMenu (dragging);
            dragging = 0;
            return;
        }

        dragStart = startOf (dragging);
        song.newStep ("Move marker");
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (scrubbing)
            Playback (song).setPosition (viewState.beatToTime (juce::jmax (0.0, viewState.snapBeat (viewState.xToBeat ((float) e.x)))));

        if (dragging == 0 || e.mods.isPopupMenu() || std::abs (e.getDistanceFromDragStartX()) < 3)
            return;

        dragMoved = true;
        auto beat = viewState.snapBeat (viewState.timeToBeat (dragStart) + e.getDistanceFromDragStartX() / viewState.pixelsPerBeat,
                                        e.mods.isCommandDown());
        if (auto* m = Markers::find (song.root(), dragging))
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::setClipStart (w, *m, viewState.beatToTime (beat), false, true); });

        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragging != 0 && ! dragMoved && ! e.mods.isPopupMenu() && e.getNumberOfClicks() == 1)
            Playback (song).setPosition (startOf (dragging));

        dragging = 0;
        scrubbing = false;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (auto id = findMarkerAt ((float) e.x))
            return Markers::rename (song, id);

        Markers::add (song, viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) e.x))));
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    uint64_t dragging = 0;      ///< the marker held, by its id
    double dragStart = 0.0;
    bool dragMoved = false, scrubbing = false;

    double startOf (uint64_t id)
    {
        auto* m = Markers::find (song.root(), id);
        return m != nullptr ? Markers::startOf (*m) : 0.0;
    }

    /** The marker whose tag is under x: the last one starting at or before it, if its tag reaches. */
    uint64_t findMarkerAt (float x)
    {
        uint64_t found = 0;
        for (auto& m : Markers::getSorted (song.root()))
        {
            auto mx = viewState.timeToX (m.start);

            if (mx - 3.0f <= x && x < mx + 120.0f)
                found = Markers::idOf (*m.node);
        }

        return found;
    }

    void showMenu (uint64_t id)
    {
        auto& s = song;
        juce::PopupMenu menu;
        menu.addItem ("Go To", [this, id] { Playback (song).setPosition (startOf (id)); });
        menu.addItem ("Rename...", [&s, id] { Markers::rename (s, id); });

        menu.addSeparator();
        menu.addItem ("Delete", [&s, id] { Markers::remove (s, id); });
        menu.showMenuAsync ({});
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { repaint(); }

    // Anything changed on the marker track (or the tempo, which places markers that keep to bars)
    void songChanged (const engine::Op& op) override
    {
        for (auto* n = song.root().at (op.path); n != nullptr; n = n->parent())
            if (n->hasType ("MARKERTRACK") || n->hasType ("TEMPOSEQUENCE"))
                return repaint();
    }

    void songReset() override   { repaint(); }
};

} // namespace elsewhere
