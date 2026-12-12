// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DrumTrack.h"
#include "../Theme.h"
#include "../engine/adapters/OpenSong.h"
#include "../engine/adapters/ValueTreeMirror.h"

namespace elsewhere
{
//==============================================================================
/** Simple <-> Complex (x) and Soft <-> Loud (y) for a drum section. */
class DrumXYPad : public juce::Component
{
public:
    std::function<void()> onGestureStart;
    std::function<void (double complexity, double loudness)> onChange;
    double x = 0.4, y = 0.6;

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::display);
        g.fillRoundedRectangle (r, 5.0f);

        g.setColour (Colours::gridLine);
        for (int i = 1; i < 4; ++i)
        {
            g.drawVerticalLine (juce::roundToInt (r.getWidth() * (float) i / 4.0f), r.getY(), r.getBottom());
            g.drawHorizontalLine (juce::roundToInt (r.getHeight() * (float) i / 4.0f), r.getX(), r.getRight());
        }

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.0f));
        auto t = getLocalBounds().reduced (6, 4);
        g.drawText ("Loud", t, juce::Justification::centredTop);
        g.drawText ("Soft", t, juce::Justification::centredBottom);
        g.drawText ("Simple", t, juce::Justification::centredLeft);
        g.drawText ("Complex", t, juce::Justification::centredRight);

        auto pos = juce::Point<float> ((float) (x * r.getWidth()), (float) ((1.0 - y) * r.getHeight()));
        g.setColour (Colours::accent.withAlpha (0.25f));
        g.fillEllipse (juce::Rectangle<float> (30, 30).withCentre (pos));
        g.setColour (Colours::accent);
        g.fillEllipse (juce::Rectangle<float> (14, 14).withCentre (pos));
    }

    void mouseDown (const juce::MouseEvent& e) override   { if (onGestureStart) onGestureStart(); set (e.position); }
    void mouseDrag (const juce::MouseEvent& e) override   { set (e.position); }

private:
    void set (juce::Point<float> p)
    {
        x = juce::jlimit (0.0, 1.0, (double) p.x / juce::jmax (1, getWidth()));
        y = juce::jlimit (0.0, 1.0, 1.0 - (double) p.y / juce::jmax (1, getHeight()));
        repaint();
        if (onChange) onChange (x, y);
    }
};

//==============================================================================
/** The section's pattern, one row per drum piece, like a drum machine grid. */
class DrumPatternPreview : public juce::Component
{
public:
    /** Shows a section of the song, by id. */
    void setClip (engine::OpenSong* s, uint64_t c)     { song = s; clipId = c; repaint(); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::display);
        g.fillRoundedRectangle (r, 4.0f);

        auto* node = song != nullptr ? song->clip (clipId) : nullptr;
        auto* trackNode = node != nullptr ? engine::OpenSong::trackOf (*node) : nullptr;
        auto* track = trackNode != nullptr ? song->tracktionTrack (engine::OpenSong::idOf (*trackNode)) : nullptr;

        if (node == nullptr || track == nullptr)
            return;

        // (which note each drum is depends on the instrument Tracktion plays, until 15h)
        const auto map = DrumTrack::noteMapFor (*track);
        const auto beats = engine::song::beatsOf (*node, *song->tempo());
        const double length = beats.end - beats.start;
        const int beatsPerBar = juce::jmax (1, song->tracktionEdit().tempoSequence.getTimeSig (0)->numerator.get());

        std::vector<engine::song::Note> notes;
        if (auto* seq = engine::song::MidiClip { *node }.sequence())
            for (size_t i = 0; i < seq->numChildren(); ++i)
                if (seq->child (i).hasType ("NOTE"))
                    notes.push_back ({ seq->child (i) });

        // Which pieces appear, in kit order
        std::vector<drums::Piece> rows;
        std::array<bool, (size_t) drums::Piece::count> used {};
        for (auto& n : notes)
            if (auto p = DrumTrack::pieceForNote (map, n.pitch()))
                used[(size_t) *p] = true;
        for (int i = (int) drums::Piece::count; --i >= 0;)
            if (used[(size_t) i]) rows.push_back ((drums::Piece) i);

        if (rows.empty() || length <= 0.0)
            return;

        // Short panel: group into the three parts instead of one row per drum
        const bool grouped = (r.getHeight() - 8.0f) / (float) rows.size() < 10.0f;
        auto rowOf = [&] (drums::Piece p) -> int
        {
            if (grouped) return 2 - (int) drums::partOf (p);
            auto it = std::find (rows.begin(), rows.end(), p);
            return it == rows.end() ? -1 : (int) (it - rows.begin());
        };
        const int numRows = grouped ? 3 : (int) rows.size();

        const float labelW = grouped ? 100.0f : 70.0f;
        auto grid = r.reduced (4.0f).withTrimmedLeft (labelW);
        const float rowH = grid.getHeight() / (float) numRows;
        auto xFor = [&] (double beat) { return grid.getX() + (float) (beat / length) * grid.getWidth(); };

        // Bars and beats
        for (double b = 0; b < length; b += 1.0)
        {
            const bool bar = std::fmod (b, beatsPerBar) < 1.0e-6;
            g.setColour (bar ? Colours::gridBar : Colours::gridLine.withAlpha (0.6f));
            g.drawVerticalLine (juce::roundToInt (xFor (b)), grid.getY(), grid.getBottom());
        }

        g.setFont (juce::FontOptions (9.5f));
        static const char* partNames[] = { "Toms & Perc", "Hats & Cymbals", "Kick & Snare" };
        for (int i = 0; i < numRows; ++i)
        {
            auto row = juce::Rectangle<float> (r.getX() + 4.0f, grid.getY() + rowH * (float) i, labelW - 6.0f, rowH);
            g.setColour (Colours::textDim);
            g.drawText (grouped ? juce::String (partNames[i]) : juce::String (drums::pieceName (rows[(size_t) i])), row.toNearestInt(), juce::Justification::centredLeft);
        }

        const float dot = juce::jlimit (3.0f, 8.0f, rowH * 0.7f);
        for (auto& n : notes)
        {
            auto p = DrumTrack::pieceForNote (map, n.pitch());
            if (! p) continue;
            const int row = rowOf (*p);
            if (row < 0) continue;

            const float y = grid.getY() + rowH * ((float) row + 0.5f);
            const float v = (float) n.velocity() / 127.0f;
            g.setColour (Colours::accent.withAlpha (0.25f + 0.75f * v));
            g.fillEllipse (juce::Rectangle<float> (dot, dot).withCentre ({ xFor (n.startBeat()), y }));
        }
    }

private:
    engine::OpenSong* song = nullptr;
    uint64_t clipId = 0;
};

//==============================================================================
/** Settings for one drum section of the song, by id (shown in the Clip panel when a section
    is selected): each change a step to undo, a drag one step; it follows the song (an undo, a
    collaborator). Its notes are written again from its settings by DrumTrack's watcher. */
class DrumSectionEditor : public juce::Component,
                          private engine::OpenSong::Listener
{
public:
    DrumSectionEditor (engine::OpenSong& s, uint64_t clip) : song (s), clipId (clip)
    {
        label.setJustification (juce::Justification::centredLeft);
        label.onReturnKey = label.onFocusLost = [this] { setProp (DrumTrack::Props::label, label.getText().trim(), "Rename section"); };
        addAndMakeVisible (label);

        for (auto name : { "Intro", "Verse", "Chorus", "Bridge", "Outro", "Break" })
        {
            auto* b = labelButtons.add (new juce::TextButton (name));
            b->onClick = [this, name] { setProp (DrumTrack::Props::label, juce::String (name), "Rename section"); };
            addAndMakeVisible (b);
        }

        for (int i = 0; i < (int) drums::Style::count; ++i)
        {
            auto* b = styleButtons.add (new juce::TextButton (drums::styleName ((drums::Style) i)));
            b->setClickingTogglesState (false);
            b->setColour (juce::TextButton::buttonOnColourId, Colours::accent.withAlpha (0.55f));
            b->onClick = [this, i] { setProp (DrumTrack::Props::style, i, "Drum style"); };
            addAndMakeVisible (b);
        }

        xy.onGestureStart = [this] { song.newStep ("Drum feel"); };
        xy.onChange = [this] (double cx, double ly) { setFeel (cx, ly); };
        addAndMakeVisible (xy);

        const juce::Identifier partProps[] = { DrumTrack::Props::part0, DrumTrack::Props::part1, DrumTrack::Props::part2 };
        const juce::Identifier varProps[]  = { DrumTrack::Props::var0, DrumTrack::Props::var1, DrumTrack::Props::var2 };
        const char* partNames[] = { "Kick & Snare", "Hats & Cymbals", "Toms & Percussion" };

        for (int i = 0; i < 3; ++i)
        {
            auto* t = partToggles.add (new juce::ToggleButton (partNames[i]));
            t->onClick = [this, t, prop = partProps[i]] { setProp (prop, t->getToggleState(), "Drum parts"); };
            addAndMakeVisible (t);

            auto* s = variationSliders.add (makeSlider ("Variation"));
            s->onDragStart = [this] { song.newStep ("Drum variation"); };
            s->onValueChange = [this, s, prop = varProps[i]] { setProp (prop, s->getValue() / 100.0, {}); };
            addAndMakeVisible (s);
        }

        fills.reset (makeSlider ("Fills"));
        fills->onDragStart = [this] { song.newStep ("Drum fills"); };
        fills->onValueChange = [this] { setProp (DrumTrack::Props::fills, fills->getValue() / 100.0, {}); };
        addAndMakeVisible (*fills);

        swing.reset (makeSlider ("Swing"));
        swing->setTooltip ("Double-click for the style's own feel");
        swing->setDoubleClickReturnValue (true, -1.0);
        swing->setRange (-1.0, 100.0, 1.0);
        swing->textFromValueFunction = [] (double v) { return v < 0.0 ? juce::String ("Swing: style") : "Swing: " + juce::String (juce::roundToInt (v)) + " %"; };
        swing->onDragStart = [this] { song.newStep ("Drum swing"); };
        swing->onValueChange = [this] { setProp (DrumTrack::Props::swing, swing->getValue() < 0.0 ? -1.0 : swing->getValue() / 100.0, {}); };
        addAndMakeVisible (*swing);

        fillAtEnd.setButtonText ("Fill at the end");
        fillAtEnd.onClick = [this] { setProp (DrumTrack::Props::fillAtEnd, fillAtEnd.getToggleState(), "Drum fill"); };
        addAndMakeVisible (fillAtEnd);

        crash.setButtonText ("Crash at the start");
        crash.onClick = [this] { setProp (DrumTrack::Props::crash, crash.getToggleState(), "Drum crash"); };
        addAndMakeVisible (crash);

        newVariation.setTooltip ("Same settings, a new take on the pattern");
        newVariation.onClick = [this] { setProp (DrumTrack::Props::seed, juce::Random::getSystemRandom().nextInt (1000000) + 1, "New variation"); };
        addAndMakeVisible (newVariation);

        kitNotes.setTooltip ("Which notes the drums are played on: depends on the drum instrument");
        kitNotes.onClick = [this] { showKitNotesMenu(); };
        addAndMakeVisible (kitNotes);

        convert.setTooltip ("Turn this section into an ordinary MIDI clip to edit the notes by hand");
        convert.onClick = [this] { convertToMidi(); };
        addAndMakeVisible (convert);

        preview.setClip (&song, clipId);
        addAndMakeVisible (preview);

        song.addListener (this);
        refresh();
    }

    ~DrumSectionEditor() override   { song.removeListener (this); }

    /** Called after Convert to MIDI (the Clip panel switches to the piano roll). */
    std::function<void()> onConverted;

    uint64_t getClipId() const      { return clipId; }

    //==============================================================================
    /** What its controls do, for tests as for the controls: a setting changed as a step of
        its own (or, with no name, as part of the step under way, as a drag is). */
    void setProp (const juce::Identifier& id, const juce::var& value, const juce::String& undoName)
    {
        if (auto* node = song.clip (clipId))
            song.change (undoName, [&] (engine::song::Writer& w)
            {
                engine::song::setProperty (w, *node, id.toString().toStdString(), engine::toText (value));
            });
    }

    /** The feel pad moved, as part of the step its gesture began. */
    void setFeel (double complexity, double loudness)
    {
        setProp (DrumTrack::Props::complexity, complexity, {});
        setProp (DrumTrack::Props::loudness, loudness, {});
    }

    /** Which notes the drums are played on ("" automatic, "gm", "c1" or a note for each). */
    void setKitNotes (const juce::String& map)
    {
        if (auto* node = song.clip (clipId))
            if (auto* track = engine::OpenSong::trackOf (*node))
                song.change ("Kit notes", [&] (engine::song::Writer& w)
                {
                    engine::song::setProperty (w, *track, DrumTrack::noteMapProp.toString().toStdString(), map.toStdString());
                });
    }

    /** Makes it an ordinary MIDI clip (the notes it has, its settings gone), one step. */
    void convertToMidi()
    {
        // (through Tracktion's clip, found by id, until 15h)
        if (auto* c = dynamic_cast<te::MidiClip*> (song.tracktionClip (clipId)))
        {
            song.newStep ("Convert to MIDI");
            DrumTrack::convertToMidi (*c);
            if (onConverted) onConverted();
        }
    }

    /** For tests: what its controls show. */
    juce::String describe() const
    {
        juce::String d = label.getText() + "; style " + juce::String (styleIndex()) + "; feel " + juce::String (xy.x, 3) + "," + juce::String (xy.y, 3);
        for (int i = 0; i < 3; ++i)
            d << "; part " << i << (partToggles[i]->getToggleState() ? " on " : " off ") << variationSliders[i]->getValue();
        d << "; fills " << fills->getValue() << "; swing " << swing->getValue()
          << (fillAtEnd.getToggleState() ? "; fill at end" : "") << (crash.getToggleState() ? "; crash" : "");
        return d;
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panelDark);
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
        g.drawText ("SECTION", sectionTitle, juce::Justification::centredLeft);
        g.drawText ("STYLE", styleTitle, juce::Justification::centredLeft);
        g.drawText ("FEEL", feelTitle, juce::Justification::centredLeft);
        g.drawText ("PARTS", partsTitle, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        auto top = r.removeFromTop (juce::jmax (150, r.getHeight() - 70));
        r.removeFromTop (6);
        preview.setBounds (r);

        // Section name
        auto col = top.removeFromLeft (170);
        sectionTitle = col.removeFromTop (14);
        label.setBounds (col.removeFromTop (24));
        col.removeFromTop (4);
        auto lb = col.removeFromTop (46);
        for (int i = 0; i < labelButtons.size(); ++i)
            labelButtons[i]->setBounds (lb.getX() + (i % 3) * (lb.getWidth() / 3), lb.getY() + (i / 3) * 23, lb.getWidth() / 3 - 2, 21);
        col.removeFromTop (6);
        auto buttons = col.removeFromTop (24);
        newVariation.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2 - 2));
        buttons.removeFromLeft (4);
        kitNotes.setBounds (buttons);
        col.removeFromTop (4);
        convert.setBounds (col.removeFromTop (24));

        top.removeFromLeft (12);
        col = top.removeFromLeft (200);
        styleTitle = col.removeFromTop (14);
        auto rowH = juce::jmin (26, col.getHeight() / 4);
        for (int i = 0; i < styleButtons.size(); ++i)
            styleButtons[i]->setBounds (col.getX() + (i % 2) * (col.getWidth() / 2), col.getY() + (i / 2) * rowH, col.getWidth() / 2 - 2, rowH - 2);

        top.removeFromLeft (12);
        col = top.removeFromLeft (juce::jmin (top.getHeight(), 170));
        feelTitle = col.removeFromTop (14);
        xy.setBounds (col.withHeight (juce::jmin (col.getHeight(), col.getWidth())));

        top.removeFromLeft (12);
        col = top.removeFromLeft (juce::jmin (330, top.getWidth()));
        partsTitle = col.removeFromTop (14);
        for (int i = 0; i < 3; ++i)
        {
            auto row = col.removeFromTop (24);
            partToggles[i]->setBounds (row.removeFromLeft (150));
            variationSliders[i]->setBounds (row.reduced (0, 2));
        }
        col.removeFromTop (6);
        auto row = col.removeFromTop (24);
        fills->setBounds (row.removeFromLeft (row.getWidth() / 2).reduced (0, 2));
        row.removeFromLeft (6);
        swing->setBounds (row.reduced (0, 2));
        row = col.removeFromTop (24);
        fillAtEnd.setBounds (row.removeFromLeft (row.getWidth() / 2));
        crash.setBounds (row);
    }

private:
    engine::OpenSong& song;
    const uint64_t clipId;
    juce::TextEditor label;
    juce::OwnedArray<juce::TextButton> labelButtons, styleButtons;
    DrumXYPad xy;
    juce::OwnedArray<juce::ToggleButton> partToggles;
    juce::OwnedArray<juce::Slider> variationSliders;
    std::unique_ptr<juce::Slider> fills, swing;
    juce::ToggleButton fillAtEnd, crash;
    juce::TextButton newVariation { "New Variation" }, convert { "Convert to MIDI" }, kitNotes { "Kit Notes..." };
    DrumPatternPreview preview;
    juce::Rectangle<int> sectionTitle, styleTitle, feelTitle, partsTitle;

    int styleIndex() const
    {
        for (int i = 0; i < styleButtons.size(); ++i)
            if (styleButtons[i]->getToggleState())
                return i;
        return -1;
    }

    void showKitNotesMenu()
    {
        auto* node = song.clip (clipId);
        auto* trackNode = node != nullptr ? engine::OpenSong::trackOf (*node) : nullptr;

        if (trackNode == nullptr)
            return;

        const auto current = juce::String::fromUTF8 (trackNode->get ("tdNoteMap").data(), (int) trackNode->get ("tdNoteMap").size());
        juce::Component::SafePointer<DrumSectionEditor> sp (this);
        auto set = [sp] (const juce::String& v) { if (sp != nullptr) sp->setKitNotes (v); };

        juce::PopupMenu m;
        m.addItem ("Automatic (from the instrument)", true, current.isEmpty(), [set] { set ({}); });
        m.addItem ("General MIDI (MT Power Drum Kit, most drum plug-ins)", true, current == "gm", [set] { set ("gm"); });
        m.addItem ("Pads from C1 (Sitala, MPC-style samplers)", true, current == "c1", [set] { set ("c1"); });
        m.addSeparator();
        m.addItem ("Custom...", true, current.containsChar (','), [sp]
        {
            if (sp == nullptr)
                return;

            if (auto* track = sp->trackOfClip())
            {
                auto* editor = new KitNotesEditor (DrumTrack::noteMapFor (*track), [sp] (const juce::String& v) { if (sp != nullptr) sp->setKitNotes (v); });
                juce::CallOutBox::launchAsynchronously (std::unique_ptr<juce::Component> (editor), sp->kitNotes.getScreenBounds(), nullptr);
            }
        });
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&kitNotes));
    }

    /** The section's track as Tracktion plays it, for the notes its instrument takes (15h). */
    te::Track* trackOfClip() const
    {
        auto* node = song.clip (clipId);
        auto* trackNode = node != nullptr ? engine::OpenSong::trackOf (*node) : nullptr;
        return trackNode != nullptr ? song.tracktionTrack (engine::OpenSong::idOf (*trackNode)) : nullptr;
    }

    /** Type in the note each drum plays on. */
    struct KitNotesEditor : public juce::Component
    {
        KitNotesEditor (std::function<int (drums::Piece)> map, std::function<void (const juce::String&)> applyMap)
            : onApply (std::move (applyMap))
        {
            for (int i = 0; i < (int) drums::Piece::count; ++i)
            {
                auto* l = labels.add (new juce::Label ({}, drums::pieceName ((drums::Piece) i)));
                l->setFont (juce::FontOptions (11.0f));
                addAndMakeVisible (l);

                auto* e = editors.add (new juce::TextEditor());
                e->setInputRestrictions (3, "0123456789");
                e->setText (juce::String (map ((drums::Piece) i)), false);
                e->onReturnKey = e->onFocusLost = [this] { apply(); };
                addAndMakeVisible (e);
            }
            setSize (2 * 170, ((int) drums::Piece::count + 1) / 2 * 24 + 8);
        }

        void resized() override
        {
            for (int i = 0; i < labels.size(); ++i)
            {
                auto cell = juce::Rectangle<int> ((i % 2) * 170 + 4, 4 + (i / 2) * 24, 166, 22);
                labels[i]->setBounds (cell.removeFromLeft (100));
                editors[i]->setBounds (cell.reduced (2, 1));
            }
        }

        void apply()
        {
            juce::StringArray notes;
            for (auto* e : editors) notes.add (juce::String (juce::jlimit (0, 127, e->getText().getIntValue())));
            onApply (notes.joinIntoString (","));
        }

        std::function<void (const juce::String&)> onApply;
        juce::OwnedArray<juce::Label> labels;
        juce::OwnedArray<juce::TextEditor> editors;
    };

    juce::Slider* makeSlider (const juce::String& name)
    {
        auto* s = new juce::Slider (juce::Slider::LinearBar, juce::Slider::TextBoxLeft);
        s->setRange (0.0, 100.0, 1.0);
        s->textFromValueFunction = [name] (double v) { return name + ": " + juce::String (juce::roundToInt (v)) + " %"; };
        s->setColour (juce::Slider::trackColourId, Colours::accent.withAlpha (0.45f));
        return s;
    }

    void refresh()
    {
        auto* node = song.clip (clipId);

        if (node == nullptr)
            return;

        const auto s = DrumTrack::readSettings (*node);
        if (! label.hasKeyboardFocus (true))
            label.setText (DrumTrack::getLabel (*node), juce::dontSendNotification);

        for (int i = 0; i < styleButtons.size(); ++i)
            styleButtons[i]->setToggleState (i == (int) s.style, juce::dontSendNotification);

        xy.x = s.complexity;
        xy.y = s.loudness;
        xy.repaint();

        for (int i = 0; i < 3; ++i)
        {
            partToggles[i]->setToggleState (s.partOn[(size_t) i], juce::dontSendNotification);
            variationSliders[i]->setValue (s.variation[(size_t) i] * 100.0, juce::dontSendNotification);
            variationSliders[i]->setEnabled (s.partOn[(size_t) i]);
        }

        fills->setValue (s.fills * 100.0, juce::dontSendNotification);
        swing->setValue (s.swing < 0.0 ? -1.0 : s.swing * 100.0, juce::dontSendNotification);
        fillAtEnd.setToggleState (s.fillAtEnd, juce::dontSendNotification);
        crash.setToggleState (s.crashAtStart, juce::dontSendNotification);
        preview.repaint();
    }

    /** Something in its section changed (or its track's kit notes): shows it. */
    void songChanged (const engine::Op& op) override
    {
        auto* node = song.clip (clipId);

        if (node == nullptr)
            return;

        const auto path = node->path();
        auto* track = engine::OpenSong::trackOf (*node);
        const bool inClip = op.path.size() >= path.size() && std::equal (path.begin(), path.end(), op.path.begin());
        const bool onTrack = track != nullptr && op.path == track->path();

        if (inClip && op.path == path)
            refresh();
        else if (inClip || onTrack)
            preview.repaint();
    }

    void songReset() override       { refresh(); }
};

} // namespace elsewhere
