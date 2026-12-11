// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Theme.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/SongTempo.h"
#include "engine/Song.h"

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
    inline uint64_t add (te::Edit& edit, te::TimePosition at, const juce::String& name = {})
    {
        edit.getUndoManager().beginNewTransaction ("Add marker");
        engine::EditSongWriter w (edit);
        const auto& song = w.root();
        const auto number = engine::song::nextMarkerNumber (song);
        const auto bar = engine::song::barFrom (*engine::tempoOf (edit), at.inSeconds());

        // A new marker keeps to bars and beats, or stays put in time, as the app's set
        const int mode = edit.engine.getPropertyStorage().getProperty (te::SettingID::newMarker);
        const bool followsBars = mode == 0 || (mode == 2 && edit.getTimecodeFormat().isBarsBeats());

        auto* m = engine::song::addMarker (w, song, at.inSeconds(), bar, (name.isNotEmpty() ? name : "Marker " + juce::String (number)).toStdString(),
                                           number, followsBars);
        return m != nullptr ? idOf (*m) : 0;
    }

    inline double startOf (const engine::Node& marker)      { return engine::song::placeOf (marker).start; }

    inline bool goTo (te::Edit& edit, int number)
    {
        engine::EditSongWriter w (edit);

        if (auto* m = engine::song::markerNumbered (w.root(), number))
        {
            Playback (edit).setPosition (te::TimePosition::fromSeconds (startOf (*m)));
            return true;
        }

        return false;
    }

    inline void goToNext (te::Edit& edit, bool forwards)
    {
        Playback transport (edit);
        engine::EditSongWriter w (edit);
        const auto now = transport.getPosition().inSeconds();

        if (auto* m = forwards ? engine::song::markerAfter (w.root(), now) : engine::song::markerBefore (w.root(), now - 0.001))
            transport.setPosition (te::TimePosition::fromSeconds (startOf (*m)));
        else if (! forwards)
            transport.setPosition (te::TimePosition());
    }

    inline void remove (te::Edit& edit, uint64_t id)
    {
        engine::EditSongWriter w (edit);

        if (auto* m = find (w.root(), id))
        {
            edit.getUndoManager().beginNewTransaction ("Delete marker");
            engine::song::removeClip (w, *m);
        }
    }

    inline void setName (te::Edit& edit, uint64_t id, const juce::String& name)
    {
        engine::EditSongWriter w (edit);

        if (auto* m = find (w.root(), id))
        {
            edit.getUndoManager().beginNewTransaction ("Rename marker");
            engine::song::setProperty (w, *m, "name", name.toStdString());
        }
    }

    inline void rename (te::Edit& edit, uint64_t id)
    {
        engine::EditSongWriter w (edit);
        auto* m = find (w.root(), id);

        if (m == nullptr)
            return;

        auto* aw = Theme::newAlertWindow ("Rename Marker", {});
        Theme::addTextField (*aw, "name", juce::String::fromUTF8 (m->get ("name").data(), (int) m->get ("name").size()));
        aw->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([aw, id, ref = juce::WeakReference<te::Selectable> (&edit)] (int res)
        {
            if (res == 1 && ref != nullptr)
                setName (*static_cast<te::Edit*> (ref.get()), id, aw->getTextEditorContents ("name"));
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
                    private juce::ValueTree::Listener
{
public:
    static constexpr int height = 17;

    MarkerStrip (EditViewState& evs) : viewState (evs)
    {
        viewState.edit.state.addListener (this);
        viewState.addChangeListener (this);
    }

    ~MarkerStrip() override
    {
        viewState.edit.state.removeListener (this);
        viewState.removeChangeListener (this);
    }

    void paint (juce::Graphics& g) override
    {
        // Orbit: markers are quiet capsules (ink while you drag one); only tracks have colours
        g.fillAll (Colours::background);
        g.setFont (juce::FontOptions (10.0f));

        engine::EditSongWriter w (viewState.edit);
        auto markers = Markers::getSorted (w.root());

        for (size_t i = 0; i < markers.size(); ++i)
        {
            auto& m = markers[i];
            auto x = viewState.timeToX (te::TimePosition::fromSeconds (m.start));
            auto nextX = i + 1 < markers.size() ? viewState.timeToX (te::TimePosition::fromSeconds (markers[i + 1].start)) : (float) getWidth();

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

        if (dragging == 0)
            return;

        if (e.mods.isPopupMenu())
        {
            showMenu (dragging);
            dragging = 0;
            return;
        }

        dragStart = startOf (dragging);
        viewState.edit.getUndoManager().beginNewTransaction ("Move marker");
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging == 0 || e.mods.isPopupMenu() || std::abs (e.getDistanceFromDragStartX()) < 3)
            return;

        dragMoved = true;
        auto beat = viewState.snapBeat (viewState.timeToBeat (te::TimePosition::fromSeconds (dragStart)) + e.getDistanceFromDragStartX() / viewState.pixelsPerBeat,
                                        e.mods.isCommandDown());
        engine::EditSongWriter w (viewState.edit);

        if (auto* m = Markers::find (w.root(), dragging))
            engine::song::setClipStart (w, *m, viewState.beatToTime (beat).inSeconds(), false, true);

        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragging != 0 && ! dragMoved && ! e.mods.isPopupMenu() && e.getNumberOfClicks() == 1)
            Playback (viewState.edit).setPosition (te::TimePosition::fromSeconds (startOf (dragging)));

        dragging = 0;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (auto id = findMarkerAt ((float) e.x))
            return Markers::rename (viewState.edit, id);

        Markers::add (viewState.edit, viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) e.x))));
    }

private:
    EditViewState& viewState;
    uint64_t dragging = 0;      ///< the marker held, by its id
    double dragStart = 0.0;
    bool dragMoved = false;

    double startOf (uint64_t id)
    {
        engine::EditSongWriter w (viewState.edit);
        auto* m = Markers::find (w.root(), id);
        return m != nullptr ? Markers::startOf (*m) : 0.0;
    }

    /** The marker whose tag is under x: the last one starting at or before it, if its tag reaches. */
    uint64_t findMarkerAt (float x)
    {
        uint64_t found = 0;
        engine::EditSongWriter w (viewState.edit);

        for (auto& m : Markers::getSorted (w.root()))
        {
            auto mx = viewState.timeToX (te::TimePosition::fromSeconds (m.start));

            if (mx - 3.0f <= x && x < mx + 120.0f)
                found = Markers::idOf (*m.node);
        }

        return found;
    }

    void showMenu (uint64_t id)
    {
        auto& edit = viewState.edit;
        juce::PopupMenu menu;
        menu.addItem ("Go To", [this, id] { Playback (viewState.edit).setPosition (te::TimePosition::fromSeconds (startOf (id))); });
        menu.addItem ("Rename...", [&edit, id] { Markers::rename (edit, id); });

        menu.addSeparator();
        menu.addItem ("Delete", [&edit, id] { Markers::remove (edit, id); });
        menu.showMenuAsync ({});
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { repaint(); }

    // Anything changed on the marker track
    static bool aboutMarkers (const juce::ValueTree& v)
    {
        for (auto t = v; t.isValid(); t = t.getParent())
            if (t.hasType ("MARKERTRACK"))
                return true;

        return false;
    }

    void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier&) override  { if (aboutMarkers (v)) repaint(); }
    void valueTreeChildAdded (juce::ValueTree& p, juce::ValueTree&) override              { if (aboutMarkers (p)) repaint(); }
    void valueTreeChildRemoved (juce::ValueTree& p, juce::ValueTree&, int) override       { if (aboutMarkers (p)) repaint(); }
};

} // namespace elsewhere
