// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "engine/adapters/SongModulator.h"
#include "Common.h"
#include "Widgets.h"
#include "devices/DeviceBase.h"

namespace elsewhere
{
//==============================================================================
/**
    Modulators: an LFO that moves any knob on its track (Elsewhere devices, mixer controls,
    VST3/AU plug-in parameters). Built on the engine's modifiers, so modulation runs in
    the audio engine, is sample-accurate enough for filter sweeps, saves with the project
    and syncs to collaborators like everything else.
*/
namespace Modulators
{
    /** Elsewhere's wave choices, as indices into te::LFOModifier::Wave. */
    inline const std::vector<std::pair<juce::String, int>>& waves()
    {
        static const std::vector<std::pair<juce::String, int>> w = {
            { "Sine", te::LFOModifier::waveSine }, { "Triangle", te::LFOModifier::waveTriangle },
            { "Saw Up", te::LFOModifier::waveSawUp }, { "Saw Down", te::LFOModifier::waveSawDown },
            { "Square", te::LFOModifier::waveSquare }, { "Random", te::LFOModifier::random },
            { "Smooth", te::LFOModifier::noise } };
        return w;
    }

    /** Keeps a bipolar LFO centred on the knob whatever the depth (the engine's LFO adds
        its offset before converting to bipolar). */
    inline void centre (te::LFOModifier& lfo)
    {
        // (as part of whatever step changed the depth, and only if it moves)
        const SongControl depth (*lfo.depthParam), bipolar (*lfo.bipolarParam), offset (*lfo.offsetParam);
        const auto want = bipolar.value() > 0.5f ? (1.0f - depth.value()) * 0.5f : 0.0f;

        if (std::abs (offset.value() - want) > 1.0e-6f)
            offset.change (want);
    }

    inline te::LFOModifier::Ptr addLFO (te::Track& track)
    {
        if (track.getModifierList() == nullptr)
            return {};

        auto m = engine::edits::insertModulator (track, juce::ValueTree (te::IDs::LFO), -1, nullptr);
        te::LFOModifier::Ptr lfo (dynamic_cast<te::LFOModifier*> (m.get()));

        if (lfo != nullptr)
        {
            // Sensible start: a 1-bar sine synced to the song, swinging both ways around the knob
            engine::edits::setParameter (*lfo->rateTypeParam, (float) te::ModifierCommon::bar);
            engine::edits::setParameter (*lfo->rateParam, 1.0f);
            engine::edits::setParameter (*lfo->syncTypeParam, (float) te::ModifierCommon::transport);
            engine::edits::setParameter (*lfo->depthParam, 1.0f);
            engine::edits::setParameter (*lfo->bipolarParam, 1.0f);
            engine::edits::setParameter (*lfo->phaseParam, 0.0f);
            centre (*lfo);
        }

        return lfo;
    }

    struct Target
    {
        te::AutomatableParameter::Ptr param;
        te::AutomatableParameter::ModifierAssignment::Ptr assignment;
    };

    /** Everything on the track this LFO is moving. */
    inline std::vector<Target> getTargets (te::Track& track, te::Modifier& mod)
    {
        std::vector<Target> result;

        for (auto p : track.pluginList)
            for (auto param : p->getAutomatableParameters())
                for (auto a : param->getAssignments())
                    if (a->isForModifierSource (mod))
                        result.push_back ({ param, a });

        return result;
    }

    inline juce::String describe (te::AutomatableParameter& p)
    {
        auto plugin = p.getPlugin();
        return (plugin != nullptr ? plugin->getName().replace ("Elsewhere ", "") + ": " : juce::String()) + p.getParameterName();
    }

    /** True if the modifier is allowed to drive this parameter (same track, not itself). */
    inline bool canTarget (te::Track& track, te::Modifier& mod, te::AutomatableParameter& p)
    {
        auto plugin = p.getPlugin();
        if (plugin == nullptr || plugin->getOwnerTrack() != &track)
            return false;

        for (auto own : mod.getAutomatableParameters())
            if (own == &p)
                return false;

        return true;
    }
}

//==============================================================================
/** Wave display with the LFO's current position. */
class LfoDisplay : public juce::Component, private juce::Timer
{
public:
    LfoDisplay (te::LFOModifier& l) : lfo (&l)  { startTimerHz (30); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::display);
        g.fillRoundedRectangle (r, 3.0f);
        r.reduce (4, 6);

        const auto colour = Colours::modulation;
        const int wave = juce::roundToInt (lfo->waveParam->getCurrentValue());
        const bool bipolar = lfo->bipolarParam->getCurrentValue() > 0.5f;
        const float depth = lfo->depthParam->getCurrentValue();

        auto shape = [&] (float ph) -> float
        {
            switch (wave)
            {
                case te::LFOModifier::waveSine:     return 0.5f + 0.5f * std::sin (ph * juce::MathConstants<float>::twoPi);
                case te::LFOModifier::waveTriangle: return 1.0f - std::abs (2.0f * ph - 1.0f);
                case te::LFOModifier::waveSawUp:    return ph;
                case te::LFOModifier::waveSawDown:  return 1.0f - ph;
                case te::LFOModifier::waveSquare:   return ph < 0.5f ? 1.0f : 0.0f;
                default:                            return 0.5f + 0.4f * std::sin (ph * 13.0f) * std::cos (ph * 7.0f);
            }
        };

        auto toY = [&] (float v)   // v: LFO output in its own units (-1..1 or 0..1)
        {
            auto norm = bipolar ? (v + 1.0f) * 0.5f : v;
            return r.getBottom() - r.getHeight() * juce::jlimit (0.0f, 1.0f, norm);
        };
        auto out = [&] (float s) { return bipolar ? depth * (2.0f * s - 1.0f) : depth * s; };

        g.setColour (Colours::gridBar);
        g.drawHorizontalLine ((int) toY (0.0f), r.getX(), r.getRight());

        juce::Path p;
        for (int i = 0; i <= 100; ++i)
        {
            auto ph = (float) i / 100.0f;
            auto pt = juce::Point<float> (r.getX() + r.getWidth() * ph, toY (out (shape (ph))));
            if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
        }
        g.setColour (colour.withAlpha (0.8f));
        g.strokePath (p, juce::PathStrokeType (1.5f));

        // Live position
        // As the engine plays it, when it does
        const auto shown = engine::LivePlayback::shownModulator (*lfo);
        auto phase = shown ? shown->first : lfo->getCurrentPhase();
        auto pos = juce::Point<float> (r.getX() + r.getWidth() * phase, toY (shown ? shown->second : lfo->getCurrentValue()));
        g.setColour (Colours::text);
        g.fillEllipse (juce::Rectangle<float> (7, 7).withCentre (pos));
    }

private:
    te::LFOModifier::Ptr lfo;
    void timerCallback() override   { repaint(); }
};

//==============================================================================
/** The LFO in the device chain. */
class LfoPanel : public juce::Component,
                 private engine::OpenSong::Listener,
                 private juce::AsyncUpdater,
                 private juce::Timer
{
public:
    /** The panel for one of the song's LFOs, by its id. */
    LfoPanel (engine::OpenSong& s, uint64_t id)
        : modulator (s, id), lfo (dynamic_cast<te::LFOModifier*> (modulator.tracktion())), display (*lfo),
          rate (modulator.control ("rate"), "Hz", colour()), depth (modulator.control ("depth"), "Depth", colour()),
          phase (modulator.control ("phase"), "Phase", colour()), bipolar (modulator.control ("biopolar"), "Bipolar", colour())
    {
        jassert (lfo != nullptr);

        for (auto& [name, w] : Modulators::waves())
        {
            auto* b = waveButtons.add (new juce::TextButton (name));
            b->setClickingTogglesState (false);
            b->setColour (juce::TextButton::buttonOnColourId, colour().withAlpha (0.5f));
            b->onClick = [this, value = w] { chooseWave ((int) value); };
            addAndMakeVisible (b);
        }

        rateType.addItemList (te::ModifierCommon::getRateTypeChoices(), 1);
        rateType.changeItemText (1, "Hz (free)");
        rateType.onChange = [this] { chooseRateType (rateType.getSelectedId() - 1); };
        addAndMakeVisible (rateType);

        syncType.addItem ("Free running", 1);
        syncType.addItem ("Locked to song", 2);
        syncType.addItem ("Restart on note", 3);
        syncType.onChange = [this] { chooseSync (syncType.getSelectedId() - 1); };
        syncType.setTooltip ("Free: runs continuously. Locked to song: always in the same place at the same bar. "
                             "Restart on note: starts from the beginning with each MIDI note on this track.");
        addAndMakeVisible (syncType);

        for (juce::Component* c : { (juce::Component*) &display, (juce::Component*) &rate, (juce::Component*) &depth,
                                    (juce::Component*) &phase, (juce::Component*) &bipolar })
            addAndMakeVisible (c);

        mapButton.setClickingTogglesState (false);
        mapButton.setTooltip ("Click Map, then click any knob on this track to have the LFO move it");
        mapButton.onClick = [this] { toggleMapping(); };
        addAndMakeVisible (mapButton);

        power.setClickingTogglesState (true);
        power.setColour (juce::TextButton::buttonOnColourId, colour());
        power.onClick = [this] { setOn (power.getToggleState()); };
        power.setTitle ("Modulator On");
        addAndMakeVisible (power);

        menuButton.onClick = [this]
        {
            juce::PopupMenu m;
            m.addItem ("Delete LFO", [this]
            {
                ModulationMap::cancel();
                juce::MessageManager::callAsync ([m = modulator] { m.remove(); });
            });
            m.showMenuAsync ({});
        };
        menuButton.setTitle ("Modulator Menu");
        addAndMakeVisible (menuButton);

        modulator.getSong().addListener (this);
        rebuildTargets();
        refresh();
        startTimerHz (4);
    }

    ~LfoPanel() override
    {
        modulator.getSong().removeListener (this);

        if (mapping)
            ModulationMap::cancel();
    }

    uint64_t getModulatorId() const noexcept    { return modulator.getId(); }

    // What the panel's buttons and menus do, each a step to undo (public for tests)
    void chooseWave (int wave)                  { modulator.control ("wave").changeAsStep ((float) wave, "Change LFO Wave"); refresh(); }
    void chooseSync (int sync)                  { modulator.control ("syncType").changeAsStep ((float) sync, "Change LFO Sync"); refresh(); }
    void setOn (bool on)                        { modulator.control ("enabled").changeAsStep (on ? 1.0f : 0.0f, on ? "Turn LFO On" : "Turn LFO Off"); refresh(); }

    void chooseRateType (int type)
    {
        // (a rate in bars or beats starts at one of them)
        auto c = modulator.control ("rateType");
        c.beginStep ("Change LFO Rate");
        c.set ((float) type);
        c.end();

        if (type > 0)
            modulator.control ("rate").change (1.0f);

        refresh();
    }

    /** Has it move a control: what a mapping does with the knob clicked. */
    void mapTo (uint64_t device, const std::string& control)
    {
        if (modulator.canMove (device) && modulator.targets().size() < 16)
            modulator.move (device, control);

        rebuildTargets();
        refresh();
    }

    /** What it moves, as its rows show it ("Filter: Cutoff 50 %"). */
    juce::StringArray describeTargets() const
    {
        juce::StringArray out;

        for (auto* r : rows)
            out.add (r->name.getText() + " " + juce::String (juce::roundToInt (r->amount.getValue())) + " %");

        return out;
    }

    /** A row's amount dragged to `percent`, or its remove button clicked (for tests). */
    void dragAmount (int row, double percent)
    {
        if (auto* r = rows[row])
        {
            r->amount.startedDragging();
            r->amount.setValue (percent, juce::sendNotificationSync);
            r->amount.stoppedDragging();
        }
    }

    void clickRemove (int row)                  { if (auto* r = rows[row]) r->remove.onClick(); }

    static juce::Colour colour()    { return Colours::modulation; }
    static constexpr int idealWidth = 620;

    std::function<void()> onChanged;

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::panel);
        g.fillRoundedRectangle (r, 3.0f);

        auto title = r.removeFromTop (22.0f);
        g.setColour (Colours::panelLight);
        g.fillRoundedRectangle (title, 3.0f);
        g.setColour (colour());
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText ("LFO", title.toNearestInt().withTrimmedLeft (26), juce::Justification::centredLeft);

        // Targets section
        DeviceUI::paintSection (g, targetsArea, "Moves");

        if (rows.isEmpty())
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (11.0f));
            g.drawFittedText (mapping ? "Now click a knob on this track..." : "Click Map, then click a knob to modulate it.",
                              targetsArea.reduced (8).withTrimmedTop (22), juce::Justification::centred, 3);
        }

        g.setColour (Colours::outline);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 3.0f, 1.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto title = r.removeFromTop (22).reduced (3);
        power.setBounds (title.removeFromLeft (16));
        menuButton.setBounds (title.removeFromRight (20));
        r.reduce (6, 4);

        targetsArea = r.removeFromRight (220);
        auto t = targetsArea.reduced (6, 2);
        mapButton.setBounds (t.getRight() - 56, t.getY(), 56, 16);
        t.removeFromTop (20);
        for (auto* row : rows)
            row->setBounds (t.removeFromTop (24));
        r.removeFromRight (8);

        auto left = r.removeFromLeft (180);
        auto waveRow = left.removeFromBottom (44);
        auto bw = waveRow.getWidth() / 4;
        for (int i = 0; i < waveButtons.size(); ++i)
            waveButtons[i]->setBounds (waveRow.getX() + (i % 4) * bw, waveRow.getY() + (i / 4) * 22, bw - 1, 21);
        left.removeFromBottom (4);
        display.setBounds (left);
        r.removeFromLeft (8);

        rateType.setBounds (r.removeFromTop (22));
        r.removeFromTop (3);
        syncType.setBounds (r.removeFromTop (22));
        r.removeFromTop (4);
        auto knobs = r;
        auto kw = knobs.getWidth() / 4;
        rate.setBounds (knobs.removeFromLeft (kw));
        depth.setBounds (knobs.removeFromLeft (kw));
        phase.setBounds (knobs.removeFromLeft (kw));
        bipolar.setBounds (knobs.withSizeKeepingCentre (kw - 4, 22));
    }

private:
    SongModulator modulator;
    te::LFOModifier::Ptr lfo;     // the LFO running, for its display (Tracktion's until 15h)
    LfoDisplay display;
    DeviceUI::Knob rate, depth, phase;
    DeviceUI::Toggle bipolar;
    juce::OwnedArray<juce::TextButton> waveButtons;
    juce::ComboBox rateType, syncType;
    juce::TextButton mapButton { "Map" }, power, menuButton { juce::String::fromUTF8 ("\xe2\x8b\xaf") };
    juce::Rectangle<int> targetsArea;
    bool mapping = false;
    bool recentre = false;

    //==============================================================================
    struct AmountSlider : public juce::Slider
    {
        using juce::Slider::startedDragging, juce::Slider::stoppedDragging;
        std::function<void()> onStart, onStop;
        bool dragging = false;

        void startedDragging() override     { dragging = true; if (onStart) onStart(); }
        void stoppedDragging() override     { dragging = false; if (onStop) onStop(); }
    };

    struct TargetRow : public juce::Component
    {
        TargetRow (const SongModulator& m, SongModulator::Target t) : modulator (m), target (std::move (t))
        {
            name.setText (modulator.describe (target.device, target.control), juce::dontSendNotification);
            name.setFont (juce::FontOptions (11.0f));
            name.setColour (juce::Label::textColourId, Colours::text);
            name.setMinimumHorizontalScale (0.7f);
            addAndMakeVisible (name);

            amount.setSliderStyle (juce::Slider::LinearBar);
            amount.setRange (-100.0, 100.0, 1.0);
            amount.setValue (target.amount * 100.0, juce::dontSendNotification);
            amount.setTextValueSuffix (" %");
            amount.setDoubleClickReturnValue (true, 50.0);
            amount.setColour (juce::Slider::trackColourId, LfoPanel::colour().withAlpha (0.5f));
            // A drag is one step to undo; a typed or double-clicked amount is one of its own
            amount.onStart = [this] { modulator.beginAmount(); };
            amount.onValueChange = [this]
            {
                if (! amount.dragging)
                    modulator.beginAmount();

                modulator.setAmount (target.device, target.control, (float) amount.getValue() / 100.0f);
            };
            amount.setTooltip ("How far the LFO moves this knob (negative = opposite direction)");
            addAndMakeVisible (amount);

            remove.onClick = [this] { modulator.stopMoving (target.device, target.control); };
            remove.setTooltip ("Stop modulating this");
            addAndMakeVisible (remove);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (0, 2);
            remove.setBounds (r.removeFromRight (18));
            r.removeFromRight (3);
            amount.setBounds (r.removeFromRight (70));
            r.removeFromRight (4);
            name.setBounds (r);
        }

        SongModulator modulator;
        SongModulator::Target target;
        juce::Label name;
        AmountSlider amount;
        juce::TextButton remove { "x" };
    };

    juce::OwnedArray<TargetRow> rows;

    void rebuildTargets()
    {
        rows.clear();
        for (auto& t : modulator.targets())
            addAndMakeVisible (rows.add (new TargetRow (modulator, t)));

        resized();
        repaint();
    }

    void toggleMapping()
    {
        if (mapping)
        {
            ModulationMap::cancel();
            mapping = false;
            refresh();
            return;
        }

        mapping = true;
        ModulationMap::begin ("LFO", [sp = SafePointer<LfoPanel> (this)] (te::AutomatableParameter& p)
        {
            if (sp == nullptr) return;
            sp->mapping = false;

            // (the knob clicked is Tracktion's parameter, until 15h)
            const auto* device = p.getPlugin();

            if (device != nullptr && sp->modulator.canMove (device->itemID.getRawID()))
                sp->mapTo (device->itemID.getRawID(), p.paramID.toStdString());
            else
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "LFO",
                    "An LFO can move knobs on its own track. Add an LFO to that track to modulate it.");
                sp->rebuildTargets();
                sp->refresh();
            }
        });

        refresh();
    }

    void refresh()
    {
        const int w = juce::roundToInt (modulator.control ("wave").value());
        const auto& ws = Modulators::waves();
        for (int i = 0; i < waveButtons.size(); ++i)
            waveButtons[i]->setToggleState (ws[(size_t) i].second == w, juce::dontSendNotification);

        rateType.setSelectedId (juce::roundToInt (modulator.control ("rateType").value()) + 1, juce::dontSendNotification);
        syncType.setSelectedId (juce::roundToInt (modulator.control ("syncType").value()) + 1, juce::dontSendNotification);
        rate.setEnabled (rateType.getSelectedId() == 1);
        rate.setAlpha (rate.isEnabled() ? 1.0f : 0.35f);
        power.setToggleState (modulator.control ("enabled").value() > 0.5f, juce::dontSendNotification);

        mapButton.setButtonText (mapping ? "Cancel" : "Map");
        mapButton.setColour (juce::TextButton::buttonColourId, mapping ? colour().withAlpha (0.6f) : Colours::panelLight);
        repaint();
    }

    void timerCallback() override
    {
        if (mapping != ModulationMap::isActive())
        {
            mapping = ModulationMap::isActive() && mapping;
            refresh();
        }
    }

    // What it moves, or its settings, changed from anywhere (an undo, a collaborator, a device going)
    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;

        // Kept centred as its depth or polarity changes, in the same step (and not again once
        // it's centred, so an undo puts back just what was there)
        if ((op.kind == Kind::set || op.kind == Kind::remove) && (op.name == "depth" || op.name == "biopolar"))
            if (auto* n = modulator.node(); n != nullptr && op.path == n->path())
                recentre = true;

        if (op.kind == Kind::insert || op.kind == Kind::erase || op.kind == Kind::move || op.name == "value"
             || op.name == "wave" || op.name == "rateType" || op.name == "syncType" || op.name == "enabled" || recentre)
            triggerAsyncUpdate();
    }

    void songReset() override                   { triggerAsyncUpdate(); }

    void handleAsyncUpdate() override
    {
        if (! modulator.exists())
            return;

        if (std::exchange (recentre, false))
            Modulators::centre (*lfo);

        // (a row being dragged keeps its slider)
        for (auto* r : rows)
            if (r->amount.dragging)
                return;

        rebuildTargets();
        refresh();
    }
};

} // namespace elsewhere
