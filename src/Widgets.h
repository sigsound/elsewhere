// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Theme.h"
#include "Accessibility.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/LivePlayback.h"
#include "engine/adapters/Meters.h"
#include "engine/adapters/MidiLearn.h"
#include "engine/adapters/SongControl.h"
#include "engine/VolumeAndPan.h"

namespace elsewhere
{
//==============================================================================
/** Peak meter showing a track's level meter device (the engine's meter for it). */
class LevelMeter : public juce::Component, private juce::Timer
{
public:
    /** The meter of a level meter device, by its song and id. */
    LevelMeter (te::Edit& edit, uint64_t levelMeterDevice, bool vertical = true) : tap (edit, levelMeterDevice), isVertical (vertical)
    {
        startTimerHz (30);
        setInterceptsMouseClicks (false, false);
    }

    LevelMeter (te::Plugin& levelMeterDevice, bool vertical = true) : tap (levelMeterDevice), isVertical (vertical)
    {
        startTimerHz (30);
        setInterceptsMouseClicks (false, false);
    }

    // Screen readers skip meters: a value that changes 30 times a second can't be read out
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return createIgnoredAccessibilityHandler (*this);
    }

    void paint (juce::Graphics& g) override
    {
        // Orbit: a thin capsule per channel, grey while it's fine, ink when it's loud, red when it clips
        auto r = getLocalBounds().toFloat();

        const int numCh = 2;
        const float gap = 1.0f;

        for (int ch = 0; ch < numCh; ++ch)
        {
            auto n = (float) numCh, c = (float) ch;
            auto chR = isVertical ? r.withWidth ((r.getWidth() - gap) / n).withX (r.getX() + c * (r.getWidth() + gap) / n)
                                  : r.withHeight ((r.getHeight() - gap) / n).withY (r.getY() + c * (r.getHeight() + gap) / n);

            const auto round = juce::jmin (chR.getWidth(), chR.getHeight()) * 0.5f;
            g.setColour (Colours::panelLight);
            g.fillRoundedRectangle (chR, round);

            auto level = dbToProportion (levels[ch]);
            auto fill = isVertical ? chR.withTop (chR.getBottom() - chR.getHeight() * level)
                                   : chR.withWidth (chR.getWidth() * level);

            auto colour = levels[ch] > -0.5f ? Colours::meterRed
                        : levels[ch] > -9.0f ? Colours::meterYellow
                                             : Colours::meterGreen;
            g.setColour (Theme::indicator (colour));
            g.fillRoundedRectangle (fill, round);

            // Peak hold line
            auto peak = dbToProportion (peaks[ch]);
            g.setColour (Colours::text.withAlpha (0.7f));

            if (isVertical)
                g.fillRect (chR.withHeight (1.0f).withY (chR.getBottom() - chR.getHeight() * peak));
            else
                g.fillRect (chR.withWidth (1.0f).withX (chR.getX() + chR.getWidth() * peak));
        }
    }

private:
    engine::Meters::Tap tap;
    bool isVertical;
    float levels[2] { -100.0f, -100.0f }, peaks[2] { -100.0f, -100.0f };
    int peakHoldFrames[2] {};

    static float dbToProportion (float db)
    {
        // -60 dB .. +6 dB, with a slightly curved scale so the useful range is bigger
        auto p = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f);
        return std::pow (p, 1.6f);
    }

    void timerCallback() override
    {
        bool changed = false;

        for (int ch = 0; ch < 2; ++ch)
        {
            auto newLevel = tap.takeLevel (ch);
            // Smooth decay
            auto decayed = levels[ch] - 1.5f;
            auto l = juce::jmax (newLevel, decayed);

            if (l > peaks[ch]) { peaks[ch] = l; peakHoldFrames[ch] = 45; }
            else if (--peakHoldFrames[ch] <= 0) peaks[ch] = juce::jmax (-100.0f, peaks[ch] - 1.0f);

            if (std::abs (l - levels[ch]) > 0.05f)
                changed = true;

            levels[ch] = l;
        }

        if (changed)
            repaint();
    }
};

//==============================================================================
/** Small toggle button for track activators (M / S / ● ). The title is what screen readers
    say ("Mute"); the on/off state is read out with it. */
class SmallToggle : public juce::TextButton
{
public:
    SmallToggle (const juce::String& text, juce::Colour on, const juce::String& accessibleTitle = {}) : juce::TextButton (text)
    {
        setClickingTogglesState (false);
        setToggleable (true);
        setTitle (accessibleTitle);
        setColour (juce::TextButton::buttonOnColourId, on);
        setColour (juce::TextButton::buttonColourId, Colours::panelLight);
        setColour (juce::TextButton::textColourOnId, Colours::textInverse);
        setColour (juce::TextButton::textColourOffId, Colours::textDim);
    }
};

//==============================================================================
/**
    A text field that opens in place, over the thing being changed (a level, a knob, a track's
    name), instead of in a window of its own. Return or clicking away keeps what was typed;
    Escape puts it back. It removes itself when it's done.
*/
class InlineField : public juce::TextEditor
{
public:
    /** Opens a field on host, over area (in host's coordinates). round: a capsule rather than a
        rounded rectangle, e.g. over a knob. */
    static InlineField* show (juce::Component& host, juce::Rectangle<int> area, const juce::String& text,
                              std::function<void (const juce::String&)> commit, bool round = false,
                              juce::Justification justification = juce::Justification::centred, float fontSize = 12.0f)
    {
        auto* f = new InlineField (std::move (commit));
        f->setJustification (justification);
        f->setFont (juce::FontOptions (fontSize));
        f->setIndents (round ? 4 : 6, juce::jmax (0, (area.getHeight() - juce::roundToInt (fontSize * 1.25f)) / 2));
        f->setColour (juce::TextEditor::backgroundColourId, Theme::field());
        f->setColour (juce::TextEditor::outlineColourId, Colours::text);
        f->setColour (juce::TextEditor::focusedOutlineColourId, Colours::text);
        f->getProperties().set ("round", round);
        host.addAndMakeVisible (f);
        f->setBounds (area);
        f->setText (text, false);
        f->selectAll();
        f->grabKeyboardFocus();
        return f;
    }

private:
    explicit InlineField (std::function<void (const juce::String&)> c) : commit (std::move (c))
    {
        setMultiLine (false);
        setReturnKeyStartsNewLine (false);
        setSelectAllWhenFocused (true);
        setPopupMenuEnabled (false);
        setTitle ("Value");
        onReturnKey = [this] { finish (true); };
        onEscapeKey = [this] { finish (false); };
        onFocusLost = [this] { finish (true); };
    }

    std::function<void (const juce::String&)> commit;
    bool done = false;

    void finish (bool keep)
    {
        if (done)
            return;

        done = true;
        auto f = std::move (commit);
        auto text = getText();
        setVisible (false);

        if (keep && f)
            f (text);

        juce::MessageManager::callAsync ([sp = SafePointer<InlineField> (this)] { delete sp.getComponent(); });
    }
};

//==============================================================================
/**
    Hover text for the whole app. As well as a control's own tooltip, any text cut short with
    "..." (a button's or a label's) shows in full when you hover it. Components that paint their
    own text can do the same by setting a "fullText" property while the pointer is over it.
*/
class Tooltips : public juce::TooltipWindow
{
public:
    using juce::TooltipWindow::TooltipWindow;

    juce::String getTipFor (juce::Component& c) override
    {
        auto tip = juce::TooltipWindow::getTipFor (c);
        juce::String full;

        if (auto* lf = dynamic_cast<ElsewhereLookAndFeel*> (&c.getLookAndFeel()))
        {
            if (auto* b = dynamic_cast<juce::TextButton*> (&c); b != nullptr && lf->isTextCut (*b))
                full = b->getButtonText();
            else if (auto* l = dynamic_cast<juce::Label*> (&c); l != nullptr && lf->isTextCut (*l))
                full = l->getText();
        }

        if (full.isEmpty())
            full = c.getProperties()["fullText"].toString();

        if (full.isEmpty() || tip.contains (full))
            return tip;

        return tip.isEmpty() ? full : full + "\n" + tip;
    }
};

//==============================================================================
/** The marks beside a mixer fader, and whether faders catch on them as they're dragged (View >
    Faders Catch on Marks, saved with the app's settings). */
namespace FaderScale
{
    /** The numbered marks, in dB. A fader dragged near one stops on it. */
    inline constexpr float marks[] { 6.0f, 3.0f, 0.0f, -3.0f, -6.0f, -10.0f, -15.0f, -20.0f, -30.0f, -40.0f, -60.0f };

    /** Short marks between them: single dB down to -10, then a few more. */
    inline constexpr float minorMarks[] { 5.0f, 4.0f, 2.0f, 1.0f, -1.0f, -2.0f, -4.0f, -5.0f, -7.0f, -8.0f, -9.0f, -12.5f, -25.0f, -35.0f, -50.0f };

    inline bool& snap()     { static bool on = true; return on; }

    /** The mark a level sits on, if it's on one. */
    inline std::optional<float> markAt (float db)
    {
        for (auto m : marks)
            if (std::abs (m - db) < 0.05f)
                return m;

        return {};
    }
}

//==============================================================================
/** "Map" mode for modulators: while active, clicking a knob picks it (a SongControl) as a target. */
namespace ModulationMap
{
    struct State
    {
        std::function<void (const SongControl&)> onPick;
        juce::String sourceName;
    };

    inline State& get()                 { static State s; return s; }
    inline bool isActive()              { return get().onPick != nullptr; }
    inline void begin (const juce::String& source, std::function<void (const SongControl&)> f)
    {
        get().sourceName = source;
        get().onPick = std::move (f);
    }
    inline void cancel()                { get().onPick = nullptr; }

    /** The control clicked, known by its device's id and its own. */
    inline void pick (const SongControl& c)
    {
        auto f = std::move (get().onPick);
        get().onPick = nullptr;
        if (f) f (c);
    }
}

/** A slider for one of a device's controls (SongControl), e.g. a track's volume or pan: it
    shows where the song has it, and each drag, click or typed value is one step to undo. */
class ParameterSlider : public juce::Slider, private juce::Timer
{
public:
    ParameterSlider (SongControl c, SliderStyle style) : control (std::move (c))
    {
        setSliderStyle (style);
        setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        // Keep the control's skew (e.g. logarithmic-feeling frequency knobs)
        const auto vr = control.range();
        setNormalisableRange ({ (double) vr.start, (double) vr.end, (double) vr.interval,
                                (double) vr.skew, vr.symmetricSkew });

        // Option-click (Alt-click) puts it back to its default; a double-click types a value
        if (auto def = control.defaultValue())
            setDoubleClickReturnValue (true, *def, juce::ModifierKeys::altModifier);

        setValue (control.value(), juce::dontSendNotification);
        setPopupDisplayEnabled (true, true, nullptr);
        startTimerHz (20);   // MIDI-map / modulation-map highlighting, modulation display

        // Changing a value takes a drag (or the keyboard). The wheel passes through to whatever
        // scrolls underneath, so moving around a project never nudges a fader or knob.
        setScrollWheelEnabled (false);

        // Reachable with Tab and adjustable with the arrow keys, but a click doesn't take the
        // keyboard away from the shortcuts
        setTitle (control.name());
        setWantsKeyboardFocus (true);
        setMouseClickGrabsKeyboardFocus (false);
    }

    /** For a control Tracktion's parameter is for (the mixer's, until 15f-9c-5b-4). */
    ParameterSlider (te::AutomatableParameter& p, SliderStyle style) : ParameterSlider (SongControl (p), style) {}

    const SongControl& getControl() const noexcept  { return control; }

    /** Shows the value the song has (after an undo, a collaborator's change, automation
        playing): its timer does, as long as it isn't being dragged. Modulation is drawn on top. */
    void refresh()
    {
        if (const auto v = control.value(); ! juce::approximatelyEqual ((double) v, getValue()))
            setValue (v, juce::dontSendNotification);
    }

    bool isPan() const      { return control.id() == "pan" || control.id() == "master pan"; }
    bool isVolume() const   { return control.id() == "volume" || control.id() == "master volume"; }

    /** Pan as "L 30", "C" or "R 30". */
    static juce::String panText (double v)
    {
        const auto n = juce::roundToInt (std::abs (v) * 100.0);
        return n == 0 ? juce::String ("C") : (v < 0.0 ? "L " : "R ") + juce::String (n);
    }

    juce::String getTextFromValue (double v) override
    {
        if (isPan())
            return panText (v);

        if (isVolume())
        {
            const auto db = engine::Fader::decibelsFromPosition ((float) v);
            return db <= -96.0f ? juce::String::fromUTF8 ("-\xe2\x88\x9e dB") : juce::String (db, 1) + " dB";
        }

        auto s = control.text ((float) v);
        auto label = control.label();
        return label.isEmpty() || s.endsWithIgnoreCase (label) ? s : s + " " + label;
    }

    /** Typed text as a value: "-6" or "-6 dB" for a level ("-inf" for silence), "L 30", "R 30" or
        "C" for pan, "1.2k" or "1200" for a frequency, otherwise the number. Nothing if it isn't one. */
    std::optional<double> valueFromTyped (const juce::String& raw) const
    {
        auto t = raw.trim().toLowerCase().replace (juce::String::fromUTF8 ("\xe2\x88\x92"), "-");   // (a typed minus sign)

        if (t.isEmpty())
            return {};

        if (isVolume())
        {
            if (t.contains ("inf"))
                return 0.0;
            if (! t.containsAnyOf ("0123456789"))
                return {};
            return (double) engine::Fader::positionFromDecibels (juce::jlimit (-96.0f, 6.0f, t.getFloatValue()));
        }

        if (isPan())
        {
            if (t == "c" || t.startsWith ("cent"))
                return 0.0;

            const bool left = t.startsWithChar ('l'), right = t.startsWithChar ('r');
            auto n = t.trimCharactersAtStart ("lr ").getDoubleValue();

            if (! t.containsAnyOf ("0123456789"))
                return {};

            if (left || right || std::abs (n) > 1.0)
                n /= 100.0;

            return juce::jlimit (-1.0, 1.0, left ? -std::abs (n) : right ? std::abs (n) : n);
        }

        if (! t.containsAnyOf ("0123456789"))
            return {};

        auto n = t.getDoubleValue();

        if (t.containsChar ('k'))
            n *= 1000.0;

        return juce::jlimit (getMinimum(), getMaximum(), n);
    }

    /** The text a typed field starts with: the value as it reads, without the unit where the
        unit is plain dB. */
    juce::String typingText() const
    {
        auto s = const_cast<ParameterSlider*> (this)->getTextFromValue (getValue());
        return s.endsWith (" dB") ? s.dropLastCharacters (3) : s;
    }

    /** Double-clicking types a value. A host that shows the value elsewhere (the mixer's level
        under its fader) can open the field there instead. */
    std::function<void()> onTypeRequest;

    void beginTyping()
    {
        if (onTypeRequest)
            return onTypeRequest();

        auto* host = getParentComponent();

        if (host == nullptr)
            return;

        juce::Rectangle<int> area;

        if (isRotary())
        {
            const auto size = juce::jmin (getWidth(), getHeight());
            area = juce::Rectangle<int> (juce::jmax (44, size), 20).withCentre (getBounds().getCentre());
        }
        else
        {
            area = juce::Rectangle<int> (juce::jlimit (44, 72, getWidth()), 20).withCentre (getBounds().getCentre());
        }

        InlineField::show (*host, area, typingText(), [sp = SafePointer<ParameterSlider> (this)] (const juce::String& s)
        {
            if (sp != nullptr)
                sp->setFromTyped (s);
        }, isRotary(), juce::Justification::centred, 11.0f);
    }

    void setFromTyped (const juce::String& s)
    {
        if (auto v = valueFromTyped (s))
        {
            ScopedDragNotification gesture (*this);
            setValue (*v, juce::sendNotificationSync);
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (ModulationMap::isActive() || e.mods.isPopupMenu() || ! isEnabled()
             || (getEdit() != nullptr && engine::midiLearn::isActive (getEdit()->engine)))
            return;

        beginTyping();
    }

    /** A big knob shows its value inside while it's turned, so it needs no bubble beside it. */
    void resized() override
    {
        juce::Slider::resized();

        if (isRotary() && juce::jmin (getWidth(), getHeight()) >= 34)
            setPopupDisplayEnabled (false, false, nullptr);
    }

    te::Edit* getEdit() const
    {
        if (auto p = control.tracktion().getPlugin())
            return &p->edit;

        return nullptr;
    }

    // (MIDI mapping and modulation are Tracktion's until 15f-9c-5b-3 and 15g)
    bool isMidiMapped() const
    {
        if (auto e = getEdit())
            return engine::midiLearn::isMapped (control);

        return false;
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        auto learning = getEdit() != nullptr && engine::midiLearn::isActive (getEdit()->engine);

        if (learning)
        {
            g.setColour (Colours::solo.withAlpha (0.25f));
            g.fillRect (getLocalBounds());
        }

        if (ModulationMap::isActive())
        {
            g.setColour (Colours::modulation.withAlpha (isMouseOver() ? 0.45f : 0.2f));
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 4.0f);
        }

        // Modulated: show where a modulator is moving it right now
        if (control.isModulated() && isRotary())
        {
            auto rp = getRotaryParameters();
            auto bounds = getLocalBounds().toFloat().reduced (3.0f);
            auto radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) / 2.0f;
            auto centre = bounds.getCentre();
            auto angle = [&] (double v) { return rp.startAngleRadians + (float) valueToProportionOfLength (v) * (rp.endAngleRadians - rp.startAngleRadians); };
            auto a0 = angle (control.value()), a1 = angle (shownValue());
            auto r = radius + 1.5f;

            juce::Path arc;
            arc.addCentredArc (centre.x, centre.y, r, r, 0.0f, juce::jmin (a0, a1), juce::jmax (a0, a1), true);
            g.setColour (Colours::modulation);
            g.strokePath (arc, juce::PathStrokeType (1.5f));
            g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ centre.x + r * std::sin (a1), centre.y - r * std::cos (a1) }));
        }

        if (isMidiMapped())
        {
            g.setColour (Colours::solo);
            g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withPosition ((float) getWidth() - 5.0f, 0.0f));
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (auto ed = getEdit(); ed != nullptr && engine::midiLearn::isActive (ed->engine))
            return;

        juce::Slider::mouseDrag (e);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        // Modulator "Map" mode: this knob becomes the target
        if (ModulationMap::isActive() && ! e.mods.isPopupMenu())
        {
            ModulationMap::pick (control);
            repaint();
            return;
        }

        // In MIDI Map mode a click picks this control as the target, without changing it
        if (auto ed = getEdit(); ed != nullptr && engine::midiLearn::isActive (ed->engine) && ! e.mods.isPopupMenu())
        {
            engine::midiLearn::pick (control);
            return;
        }

        if (e.mods.isPopupMenu() && isMidiMapped())
        {
            juce::PopupMenu m;
            m.addItem ("Remove MIDI Mapping", [sp = SafePointer<ParameterSlider> (this)]
            {
                if (sp != nullptr)
                    if (sp->getEdit() != nullptr)
                    {
                        engine::midiLearn::removeMapping (sp->control);
                        sp->repaint();
                    }
            });
            m.showMenuAsync ({});
            return;
        }

        juce::Slider::mouseDown (e);
    }

    /** Arrow keys move it by 1% of its travel (Shift: 0.1%), so knobs with a skewed range (e.g.
        frequency) step as evenly as they turn, and stepped ones always move to the next step. */
    bool keyPressed (const juce::KeyPress& k) override
    {
        const auto mods = k.getModifiers();

        if (mods.isCommandDown() || mods.isAltDown() || mods.isCtrlDown())
            return false;

        const int dir = (k.isKeyCode (juce::KeyPress::upKey) || k.isKeyCode (juce::KeyPress::rightKey)) ? 1
                      : (k.isKeyCode (juce::KeyPress::downKey) || k.isKeyCode (juce::KeyPress::leftKey)) ? -1 : 0;

        if (dir == 0)
            return false;

        nudge (dir, mods.isShiftDown());
        return true;
    }

    /** Moves the value one step along the knob's travel, as the arrow keys and screen readers do. */
    void nudge (int direction, bool fine = false)
    {
        const auto before = getValue();
        const auto start = valueToProportionOfLength (before);
        const auto step = fine ? 0.001 : 0.01;

        for (int i = 1; i <= 1000; ++i)
        {
            const auto p = juce::jlimit (0.0, 1.0, start + direction * step * i);
            const auto v = getNormalisableRange().snapToLegalValue (proportionOfLengthToValue (p));

            if (! juce::approximatelyEqual (v, before))
            {
                ScopedDragNotification gesture (*this);
                setValue (v, juce::sendNotificationSync);
                return;
            }

            if (p <= 0.0 || p >= 1.0)
                return;
        }
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<AccessibilityHandler> (*this);
    }

    void valueChanged() override                          { control.set ((float) getValue()); }
    void startedDragging() override                       { control.beginStep(); }
    void stoppedDragging() override                       { control.end(); }

private:
    SongControl control;

    /** Screen readers see the value along the knob's travel (0 to 1) and hear the parameter's own
        text ("-6.0 dB", "1.2 kHz"). Their increment and decrement step as the arrow keys do. */
    struct AccessibilityHandler : public juce::AccessibilityHandler
    {
        explicit AccessibilityHandler (ParameterSlider& s)
            : juce::AccessibilityHandler (s, juce::AccessibilityRole::slider, {},
                                          Interfaces { std::unique_ptr<juce::AccessibilityValueInterface> (new Value (s)) }),
              slider (s) {}

        juce::String getHelp() const override     { return slider.getTooltip(); }

        struct Value : public juce::AccessibilityValueInterface
        {
            explicit Value (ParameterSlider& s) : slider (s) {}

            bool isReadOnly() const override                { return ! slider.isEnabled(); }
            double getCurrentValue() const override         { return slider.valueToProportionOfLength (slider.getValue()); }
            juce::String getCurrentValueAsString() const override  { return slider.getTextFromValue (slider.getValue()); }
            AccessibleValueRange getRange() const override  { return { { 0.0, 1.0 }, 0.01 }; }

            void setValue (double proportion) override
            {
                const auto delta = proportion - getCurrentValue();

                // An increment or decrement (one step either way): step as the arrow keys do
                if (std::abs (std::abs (delta) - 0.01) < 1.0e-6)
                    return slider.nudge (delta > 0.0 ? 1 : -1);

                ScopedDragNotification gesture (slider);
                slider.setValue (slider.proportionOfLengthToValue (juce::jlimit (0.0, 1.0, proportion)), juce::sendNotificationSync);
            }

            void setValueAsString (const juce::String& text) override
            {
                ScopedDragNotification gesture (slider);
                slider.setValue (slider.getValueFromText (text), juce::sendNotificationSync);
            }

            ParameterSlider& slider;
        };

        ParameterSlider& slider;
    };

    bool lastLearnState = false, lastMapped = false, lastModMapping = false, lastModulated = false;
    float lastShownValue = 0.0f;

    void timerCallback() override
    {
        auto learning = getEdit() != nullptr && engine::midiLearn::isActive (getEdit()->engine);
        auto mapped = isMidiMapped();
        auto modMapping = ModulationMap::isActive();
        auto modulated = control.isModulated();

        if (! isMouseButtonDown())
            refresh();

        if (learning != lastLearnState || mapped != lastMapped || modMapping != lastModMapping || modulated != lastModulated)
        {
            lastLearnState = learning;
            lastMapped = mapped;
            lastModMapping = modMapping;
            lastModulated = modulated;
            repaint();
        }
        else if (modulated && std::abs (shownValue() - lastShownValue) > 1.0e-6f)
        {
            lastShownValue = shownValue();
            repaint();
        }
    }

    /** Where it is now: as the engine plays it, when the engine moves it. */
    float shownValue() const
    {
        return control.shownValue();
    }
};

//==============================================================================
/** Draggable numeric field, as used for the tempo. */
class DragNumberBox : public juce::Label
{
public:
    DragNumberBox (double minV, double maxV, int decimals) : minValue (minV), maxValue (maxV), numDecimals (decimals)
    {
        setEditable (false, true, false);
        setJustificationType (juce::Justification::centred);
        setColour (juce::Label::backgroundColourId, Colours::panelDark);
        setColour (juce::Label::outlineColourId, Colours::outline);
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        onTextChange = [this] { setValue (getText().getDoubleValue(), true); };
        setMouseClickGrabsKeyboardFocus (false);
    }

    /** What screen readers call it, e.g. "Tempo", and the unit they read after the value ("BPM"). */
    juce::String accessibleName, unit;

    /** Up and Down change it by one (Shift: by a hundredth); Return types a value. */
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k.getModifiers().isCommandDown() || k.getModifiers().isAltDown())
            return false;

        const double step = k.getModifiers().isShiftDown() ? std::pow (10.0, -numDecimals) : 1.0;

        if (k.isKeyCode (juce::KeyPress::upKey))    { setValue (value + step, true); announceValue(); return true; }
        if (k.isKeyCode (juce::KeyPress::downKey))  { setValue (value - step, true); announceValue(); return true; }
        if (k.isKeyCode (juce::KeyPress::returnKey)) { showEditor(); return true; }

        return juce::Label::keyPressed (k);
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        struct Handler : public juce::AccessibilityHandler
        {
            explicit Handler (DragNumberBox& b)
                : juce::AccessibilityHandler (b, juce::AccessibilityRole::slider,
                                              juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [&b] { b.showEditor(); }),
                                              Interfaces { std::unique_ptr<juce::AccessibilityValueInterface> (new Value (b)) }),
                  box (b) {}

            juce::String getTitle() const override    { return box.accessibleName; }
            juce::String getHelp() const override     { return box.getTooltip(); }

            juce::AccessibleState getCurrentState() const override
            {
                return box.isBeingEdited() ? juce::AccessibleState() : juce::AccessibilityHandler::getCurrentState();
            }

            struct Value : public juce::AccessibilityValueInterface
            {
                explicit Value (DragNumberBox& b) : box (b) {}
                bool isReadOnly() const override                { return false; }
                double getCurrentValue() const override         { return box.value; }
                void setValue (double v) override               { box.setValue (v, true); }
                AccessibleValueRange getRange() const override  { return { { box.minValue, box.maxValue }, 1.0 }; }
                juce::String getCurrentValueAsString() const override   { return (juce::String (box.value, box.numDecimals) + " " + box.unit).trim(); }
                void setValueAsString (const juce::String& t) override  { setValue (t.getDoubleValue()); }
                DragNumberBox& box;
            };

            DragNumberBox& box;
        };

        return std::make_unique<Handler> (*this);
    }

    std::function<void (double)> onValueChange;

    void setValue (double v, bool notify)
    {
        value = juce::jlimit (minValue, maxValue, v);
        setText (juce::String (value, numDecimals), juce::dontSendNotification);

        if (notify && onValueChange)
            onValueChange (value);
    }

    double getValue() const { return value; }

    void mouseDown (const juce::MouseEvent& e) override    { dragStartValue = value; juce::Label::mouseDown (e); }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        auto sensitivity = e.mods.isShiftDown() ? 0.01 : (numDecimals > 0 ? 0.25 : 0.1);
        setValue (std::round ((dragStartValue - e.getDistanceFromDragStartY() * sensitivity) * std::pow (10.0, numDecimals))
                    / std::pow (10.0, numDecimals), true);
    }

private:
    double minValue, maxValue, value = 0.0, dragStartValue = 0.0;
    int numDecimals;

    void announceValue()
    {
        if (auto* h = getAccessibilityHandler())
            h->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    }
};

} // namespace elsewhere
