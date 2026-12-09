// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../Widgets.h"
#include "../engine/DeviceProcessor.h"
#include "../engine/adapters/ProcessorPlugin.h"
#include "../engine/adapters/EditSongWriter.h"
#include "../engine/adapters/EditDeviceHost.h"
#include "DeviceHost.h"

namespace elsewhere
{
//==============================================================================
/**
    Base class for Elsewhere's own devices (EQ, compressor, reverb, drums ...).

    A device is an engine::Processor: it makes its sound in prepare(), process(), reset() and
    allNotesOff(), with the engine's blocks, MIDI and parameters. While Tracktion plays the song
    it reaches Tracktion through ProcessorPlugin.

    Parameters are declared with addParameter(); each is a normal Tracktion automatable
    parameter backed by a property on the plugin's state, so automation, MIDI mapping,
    presets, undo and collaboration sync all work without any extra code. The sound reads the
    engine's side of it (Param::get()), which always has the same value.

    Each device also provides its own view for the device chain (and plugin window).
*/
class ElsewhereDevice : public ProcessorPlugin,
                        public engine::DeviceProcessor,
                        public engine::edits::StoredParameters
{
public:
    /** The setting each of the device's parameters keeps its value in. */
    juce::CachedValue<float>* storedValueOf (const te::AutomatableParameter& p) override
    {
        for (auto& param : params)
            if (param->parameter.get() == &p)
                return param->value.get();

        return nullptr;
    }

    ElsewhereDevice (te::PluginCreationInfo info) : ProcessorPlugin (info, *this) {}

    ~ElsewhereDevice() override
    {
        notifyListenersOfDeletion();

        for (auto& p : engineParams)
            p->follow (nullptr);

        for (auto& p : params)
            p->reset();
    }

    /** Its controls, each as Tracktion's parameter and the engine's, in the same order. */
    size_t getNumControls() const noexcept                              { return params.size(); }
    te::AutomatableParameter& getTracktionControl (size_t i) const      { return params[i]->getParameter(); }
    engine::Parameter& getEngineControl (size_t i) const                { return *engineParams[i]; }

    //==============================================================================
    /** The device's panel, shown in the device chain and in its window. */
    virtual std::unique_ptr<juce::Component> createDeviceView() = 0;

    /** Width the panel would like in the device chain. */
    virtual int getDeviceViewWidth() const          { return 360; }

    /** A roomier panel for the device's own window, which has the space the chain doesn't.
        Devices without one show the chain's panel there too. */
    virtual std::unique_ptr<juce::Component> createWindowView()     { return {}; }

    /** The size the window panel would like to open at. */
    virtual juce::Point<int> getWindowViewSize() const              { return {}; }

    //==============================================================================
    // For a phone remote (SomewhereLink.h), which redraws the device on its own screen

    /** The patch or kit as the device's own display shows it ("H004 LATE BROADCAST"); empty if it has none. */
    virtual juce::String getPatchName() const                       { return {}; }

    /** Loads the next (1) or previous (-1) patch or kit, wrapping round; false if the device has none. */
    virtual bool stepPatch (int /*delta*/)                          { return false; }

    /** Pad names, in note order, for a device played from pads; empty otherwise. */
    virtual juce::StringArray getPadNames() const                   { return {}; }

    //==============================================================================
    // What it is, as Tracktion asks, from its kind() and how it's set (engine/DeviceProcessor.h)
    juce::String getName() const override                   { return str (kind().name); }
    juce::String getPluginType() override                   { return str (kind().type); }
    juce::String getSelectableDescription() override        { return str (kind().describedAs()); }
    bool isSynth() override                                 { return kind().isInstrument(); }
    bool takesMidiInput() override                          { return kind().takesNotes(); }
    bool producesAudioWhenNoAudioInput() override
    {
        // A MIDI effect never; otherwise as Tracktion has it (while it's automated) if not always
        return ! kind().isMidiEffect() && (kind().soundsWithoutInput || isAutomationNeeded());
    }
    bool noTail() override                                  { return ! kind().rings; }
    double getTailLength() const override                   { return tailSeconds(); }
    double getLatencySeconds() override                     { return latencySeconds(); }
    int getNumOutputChannelsGivenInputs (int n) override    { return outputChannels (n); }

    BusLayout getBusses() const override
    {
        if (! kind().keyed)
            return BusLayout::singleStereoInOut();

        BusLayout b;
        b.inputs.push_back (te::ChannelConfiguration::stereo());
        b.inputs.push_back (te::ChannelConfiguration::stereo());     // the key
        b.outputs.push_back (te::ChannelConfiguration::stereo());
        return b;
    }

    void getChannelNames (juce::StringArray* ins, juce::StringArray* outs) override
    {
        if (! kind().keyed)
        {
            te::Plugin::getChannelNames (ins, outs);
            return;
        }

        if (ins != nullptr)  *ins = { "Left", "Right", "Key Left", "Key Right" };
        if (outs != nullptr) *outs = { "Left", "Right" };
    }

    bool hasNameForMidiNoteNumber (int note, int, juce::String& name) override
    {
        auto n = noteName (note);

        if (n.empty())
            return false;

        name = str (n);
        return true;
    }

    void deinitialise() override                            {}

    /** A device's audio as a juce::AudioBuffer, for the block it's given (sample 0 is the block's
        first). It refers to the block's own memory. */
    static juce::AudioBuffer<float> bufferOf (const engine::ProcessContext& c)
    {
        return { c.audio.channels, c.audio.numChannels, c.numSamples };
    }

    /** A message from the engine's MIDI as a juce::MidiMessage, with its time. */
    static juce::MidiMessage messageOf (const engine::MidiBuffer::Message& m)
    {
        return { m.data, (int) m.size, m.time };
    }

    void restorePluginStateFromValueTree (const juce::ValueTree& v) override
    {
        for (auto& p : params)
            p->setFromValueTree (v);
    }

    std::unique_ptr<EditorComponent> createEditor() override;

    //==============================================================================
    /** Where the device is: its settings changed and undone through it, the files it uses
        found, and its place (DeviceHost.h). */
    DeviceHost& host() noexcept                     { return deviceHost; }
    const DeviceHost& host() const noexcept         { return deviceHost; }

    /** For a change that can be undone. */
    static constexpr Undo undo() noexcept           { return Undo::yes(); }

    /** A device's own settings (a kit, a patch, a step row, a module), changed through its host:
        on the device's state or a tree inside it, with Undo::yes for a change that can be undone
        (undo()), or none for one that can't. A device putting its own new state in order as it's
        made (its defaults, an older project's settings brought up to date, a row or module built
        before it's added) writes it directly. */
    void setSetting (const juce::ValueTree& tree, const juce::Identifier& id, const juce::var& v, Undo u)    { host().setSetting (tree, id, v, u); }
    void setSetting (const juce::Identifier& id, const juce::var& v, Undo u)                                { setSetting (state, id, v, u); }
    void removeSetting (const juce::ValueTree& tree, const juce::Identifier& id, Undo u)                    { host().removeSetting (tree, id, u); }
    void removeSetting (const juce::Identifier& id, Undo u)                                                 { removeSetting (state, id, u); }

    /** Puts a part (the very tree) into the device's state, as child `index` of `parent` (or
        on the end), or takes one out, or all of a parent's (last first). */
    void addPart (const juce::ValueTree& parent, const juce::ValueTree& child, int index, Undo u)  { host().addPart (parent, child, index, u); }
    void removePart (const juce::ValueTree& child, Undo u)                                          { host().removePart (child, u); }

    void removeAllParts (const juce::ValueTree& parent, Undo u)
    {
        for (int i = parent.getNumChildren(); --i >= 0;)
            removePart (parent.getChild (i), u);
    }

    /** The part of a type inside a parent, made (on the end) if there isn't one, as
        juce::ValueTree::getOrCreateChildWithName makes it. */
    juce::ValueTree partNamed (const juce::ValueTree& parent, const juce::Identifier& type, Undo um)
    {
        if (auto existing = parent.getChildWithName (type); existing.isValid())
            return existing;

        juce::ValueTree made (type);
        addPart (parent, made, -1, um);
        return made;
    }

    /** A part made the same as another, as juce::ValueTree::copyPropertiesAndChildrenFrom makes
        it with an UndoManager: settings the other hasn't taken away (last first), each of its
        set, everything in the part taken out and copies of the other's put in. */
    void copyPart (const juce::ValueTree& target, const juce::ValueTree& source, Undo um)
    {
        for (int i = target.getNumProperties(); --i >= 0;)
            if (auto name = target.getPropertyName (i); ! source.hasProperty (name))
                removeSetting (target, name, um);

        for (int i = 0; i < source.getNumProperties(); ++i)
            setSetting (target, source.getPropertyName (i), source.getProperty (source.getPropertyName (i)), um);

        removeAllParts (target, um);

        for (const auto& child : source)
            addPart (target, child.createCopy(), -1, um);
    }

    /** A setting as a juce::Value (for a control bound to it): read from the tree, written
        through setSetting. */
    juce::Value settingAsValue (const juce::ValueTree& tree, const juce::Identifier& id, Undo um)
    {
        struct Source final : juce::Value::ValueSource, private juce::ValueTree::Listener
        {
            Source (ElsewhereDevice& d, juce::ValueTree t, juce::Identifier i, Undo u)
                : device (d), tree (std::move (t)), id (i), undo (u)    { tree.addListener (this); }
            ~Source() override                                          { tree.removeListener (this); }

            juce::var getValue() const override                         { return tree[id]; }
            void setValue (const juce::var& v) override                 { device.setSetting (tree, id, v, undo); }

            void valueTreePropertyChanged (juce::ValueTree& t, const juce::Identifier& p) override
            {
                if (t == tree && p == id)
                    sendChangeMessage (false);
            }

            ElsewhereDevice& device;
            juce::ValueTree tree;
            juce::Identifier id;
            Undo undo;
        };

        return juce::Value (new Source (*this, tree, id, um));
    }

    /** Set by the app: copies a file a device uses (e.g. a drum sample) into the project and returns the copy. */
    static inline std::function<juce::File (const juce::File&)> importFileHook;

    //==============================================================================
    /** A parameter: the engine's side for the sound (get(), safe on the audio thread), and
        Tracktion's for automation and the views (param()). */
    struct Param
    {
        te::ParameterWithStateValue* p = nullptr;
        engine::Parameter* e = nullptr;
        float get() const                           { return e->get(); }
        te::AutomatableParameter& param() const     { return p->getParameter(); }
        operator float() const                      { return get(); }
    };

protected:
    static juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }

    Param addParameter (const juce::String& id, const juce::String& name, float defaultValue,
                        juce::NormalisableRange<float> range,
                        std::function<juce::String (float)> toText = {})
    {
        if (! toText)
            toText = [] (float v) { return juce::String (v, 2); };

        auto p = std::make_unique<te::ParameterWithStateValue> (*this, id, juce::Identifier (id), name, defaultValue, range,
                                                                toText, [] (const juce::String& s) { return s.getFloatValue(); });

        auto e = std::make_unique<engine::Parameter> (id.toStdString(), name.toStdString(), defaultValue,
                                                      engine::Parameter::Range { range.start, range.end, range.interval, range.skew, range.symmetricSkew },
                                                      [toText] (float v) { return toText (v).toStdString(); });
        e->follow (&currentValueOf (p->getParameter()));
        listParameter (*e);

        params.push_back (std::move (p));
        engineParams.push_back (std::move (e));
        return { params.back().get(), engineParams.back().get() };
    }

    // Common value formats
    static juce::String dbText (float v)        { return v <= -59.9f ? juce::String ("-inf dB") : juce::String (v, 1) + " dB"; }
    static juce::String hzText (float v)        { return v >= 1000.0f ? juce::String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; }
    static juce::String msText (float v)        { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " s" : juce::String (v, v < 10.0f ? 1 : 0) + " ms"; }
    static juce::String percentText (float v)   { return juce::String (juce::roundToInt (v)) + " %"; }
    static juce::String onOffText (float v)     { return v > 0.5f ? "On" : "Off"; }

    /** Frequency range with a logarithmic feel. */
    static juce::NormalisableRange<float> freqRange (float lo, float hi)
    {
        juce::NormalisableRange<float> r (lo, hi);
        r.setSkewForCentre (std::sqrt (lo * hi));
        return r;
    }

    static juce::NormalisableRange<float> skewed (float lo, float hi, float centre)
    {
        juce::NormalisableRange<float> r (lo, hi);
        r.setSkewForCentre (centre);
        return r;
    }

    static juce::NormalisableRange<float> stepped (float lo, float hi)   { return { lo, hi, 1.0f }; }

    EditDeviceHost deviceHost { *this };
    std::vector<std::unique_ptr<te::ParameterWithStateValue>> params;
    std::vector<std::unique_ptr<engine::Parameter>> engineParams;   // the same, in the same order
};

//==============================================================================
/** Registry of Elsewhere devices, for the "Add Device" menu and the engine's plugin factory. */
namespace DeviceRegistry
{
    struct Entry
    {
        juce::String type, name, description;
        bool isInstrument = false;
        std::function<te::Plugin::Ptr (te::PluginCreationInfo)> create;
        bool isMidiEffect = false;
        bool hidden = false;    // still loads in old projects, but not offered in the menu
    };

    const std::vector<Entry>& getAll();

    inline bool isMidiEffect (const juce::String& type)
    {
        for (auto& e : getAll())
            if (e.type == type)
                return e.isMidiEffect;
        return false;
    }

    /** Creates a device by type (via a state tree, which is how the engine creates custom plugins). */
    inline te::Plugin::Ptr create (te::Edit& edit, const juce::String& type)
    {
        juce::ValueTree v (te::IDs::PLUGIN);
        v.setProperty (te::IDs::type, type, nullptr);
        return edit.getPluginCache().createNewPlugin (v);
    }
}

//==============================================================================
namespace DeviceUI
{
    /** Knob with its name above and value below, bound to a parameter. */
    class Knob : public juce::Component
    {
    public:
        Knob (te::AutomatableParameter& p, const juce::String& labelText = {}, juce::Colour colour = Colours::accent)
            : slider (p, juce::Slider::RotaryHorizontalVerticalDrag), param (&p)
        {
            slider.setColour (juce::Slider::rotarySliderFillColourId, colour);
            slider.setPopupDisplayEnabled (false, false, nullptr);
            slider.onValueChange = [this] { updateValue(); };
            addAndMakeVisible (slider);

            name.setText (labelText.isNotEmpty() ? labelText : p.getParameterName(), juce::dontSendNotification);
            name.setJustificationType (juce::Justification::centred);
            name.setFont (juce::FontOptions (11.0f));
            name.setColour (juce::Label::textColourId, Colours::textDim);
            name.setMinimumHorizontalScale (0.6f);
            addAndMakeVisible (name);

            value.setJustificationType (juce::Justification::centred);
            value.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            value.setColour (juce::Label::textColourId, valueColour (colour));
            addAndMakeVisible (value);

            updateValue();
            timer.startTimerHz (10);
        }

        void lookAndFeelChanged() override
        {
            value.setColour (juce::Label::textColourId, valueColour (slider.findColour (juce::Slider::rotarySliderFillColourId)));
        }

        static juce::Colour valueColour (juce::Colour knobColour)
        {
            return Theme::readable (Theme::isLight() ? knobColour.darker (0.35f) : knobColour.brighter (0.3f));
        }

        void resized() override
        {
            auto r = getLocalBounds();
            name.setBounds (r.removeFromTop (14));
            value.setBounds (r.removeFromBottom (14));
            slider.setBounds (r.reduced (2));
        }

    private:
        ParameterSlider slider;
        te::AutomatableParameter::Ptr param;
        juce::Label name, value;
        te::LambdaTimer timer { [this] { updateValue(); } };

        void updateValue()  { value.setText (param->valueToString (param->getCurrentBaseValue()), juce::dontSendNotification); }
    };

    /** Row of buttons choosing one value of a stepped parameter (e.g. compressor model). */
    class Choice : public juce::Component
    {
    public:
        Choice (te::AutomatableParameter& p, juce::StringArray options, juce::Colour colour = Colours::accent)
            : param (&p), names (std::move (options)), accent (colour)
        {
            timer.startTimerHz (10);
        }

        /** The parameter's value for the first button (for a choice that doesn't start at 0). */
        int firstValue = 0;

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            auto w = r.getWidth() / (float) names.size();
            auto current = juce::roundToInt (param->getCurrentValue()) - firstValue;

            for (int i = 0; i < names.size(); ++i)
            {
                auto cell = juce::Rectangle<float> (r.getX() + w * (float) i, r.getY(), w, r.getHeight()).reduced (1.0f);
                bool on = i == current;
                g.setColour (on ? accent : Colours::panelDark);
                g.fillRoundedRectangle (cell, 3.0f);
                g.setColour (on ? Colours::textInverse : Colours::textDim);
                g.setFont (juce::FontOptions (11.0f, on ? juce::Font::bold : juce::Font::plain));
                g.drawFittedText (names[i], cell.toNearestInt().reduced (2), juce::Justification::centred, 2);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            auto i = juce::jlimit (0, names.size() - 1, e.x * names.size() / juce::jmax (1, getWidth()));
            param->parameterChangeGestureBegin();
            engine::edits::setParameter (*param, (float) (i + firstValue));
            param->parameterChangeGestureEnd();
            repaint();
        }

    private:
        te::AutomatableParameter::Ptr param;
        juce::StringArray names;
        juce::Colour accent;
        int last = -1;
        te::LambdaTimer timer { [this] { auto v = juce::roundToInt (param->getCurrentValue()); if (v != last) { last = v; repaint(); } } };
    };

    /** On/off toggle bound to a 0/1 parameter. */
    class Toggle : public juce::Component
    {
    public:
        Toggle (te::AutomatableParameter& p, const juce::String& text, juce::Colour colour = Colours::accent)
            : param (&p), label (text), accent (colour)
        {
            timer.startTimerHz (10);
        }

        void paint (juce::Graphics& g) override
        {
            bool on = param->getCurrentValue() > 0.5f;
            auto r = getLocalBounds().toFloat().reduced (1.0f);
            g.setColour (on ? accent : Colours::panelDark);
            g.fillRoundedRectangle (r, 3.0f);
            g.setColour (on ? Colours::textInverse : Colours::textDim);
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText (label, r.toNearestInt(), juce::Justification::centred);
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            param->parameterChangeGestureBegin();
            engine::edits::setParameter (*param, param->getCurrentValue() > 0.5f ? 0.0f : 1.0f);
            param->parameterChangeGestureEnd();
            repaint();
        }

    private:
        te::AutomatableParameter::Ptr param;
        juce::String label;
        juce::Colour accent;
        bool last = false;
        te::LambdaTimer timer { [this] { bool v = param->getCurrentValue() > 0.5f; if (v != last) { last = v; repaint(); } } };
    };

    /** Simple vertical meter fed with a level in dB. */
    class Meter : public juce::Component
    {
    public:
        std::function<float()> getDb;
        bool invert = false;       // gain-reduction style: fills from the top
        juce::Colour colour = Colours::meterGreen;

        Meter() { timer.startTimerHz (30); }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (Colours::panelDark);
            g.fillRoundedRectangle (r, 2.0f);
            auto prop = juce::jlimit (0.0f, 1.0f, invert ? shown / 24.0f : (shown + 60.0f) / 66.0f);
            auto fill = invert ? r.withHeight (r.getHeight() * prop) : r.withTop (r.getBottom() - r.getHeight() * prop);
            g.setColour (invert ? Colours::accent : (shown > -0.5f ? Colours::meterRed : shown > -9.0f ? Colours::meterYellow : colour));
            g.fillRoundedRectangle (fill, 2.0f);
        }

    private:
        float shown = -100.0f;
        te::LambdaTimer timer { [this]
        {
            if (! getDb) return;
            auto v = getDb();
            shown = invert ? juce::jmax (v, shown * 0.85f) : juce::jmax (v, shown - 1.5f);
            repaint();
        } };
    };

    /** Panel background with a section title. */
    inline void paintSection (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& title)
    {
        g.setColour (Colours::panelDark.withAlpha (0.6f));
        g.fillRoundedRectangle (r.toFloat(), 4.0f);

        if (title.isNotEmpty())
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
            g.drawText (title.toUpperCase(), r.removeFromTop (16).reduced (6, 0), juce::Justification::centredLeft);
        }
    }
}

//==============================================================================
/**
    Responsive device windows. A long device (the synths) wraps into rows when its window is
    narrower than it is, like a web page: views say where their sections are, so rows are only
    ever cut between sections, and every row is a live copy of the view showing its part.
*/
namespace Reflow
{
    struct Sections
    {
        virtual ~Sections() = default;
        /** The sections, in this component's coordinates. */
        virtual std::vector<juce::Rectangle<int>> getLayoutSections() const = 0;
        /** The width the view wants to be laid out at (when it isn't the device's usual width). */
        virtual int getNaturalWidth() const     { return -1; }
    };

    /** Horizontal spans nothing may be cut through: sections, and any other component. */
    inline void collectBlocks (juce::Component& c, juce::Component& root, std::vector<juce::Range<int>>& blocks)
    {
        std::vector<juce::Rectangle<int>> secs;
        if (auto* s = dynamic_cast<Sections*> (&c))
            secs = s->getLayoutSections();
        for (auto& r : secs)
            blocks.push_back (root.getLocalArea (&c, r).getHorizontalRange());

        for (auto* ch : c.getChildren())
        {
            if (! ch->isVisible()) continue;
            const auto b = ch->getBounds();
            if (std::any_of (secs.begin(), secs.end(), [&] (const juce::Rectangle<int>& r) { return r.contains (b); }))
                continue;
            if (auto* vp = dynamic_cast<juce::Viewport*> (ch); vp != nullptr && vp->getViewedComponent() != nullptr)
                collectBlocks (*vp->getViewedComponent(), root, blocks);
            else if (dynamic_cast<Sections*> (ch) != nullptr)
                collectBlocks (*ch, root, blocks);
            else
                blocks.push_back (root.getLocalArea (&c, b).getHorizontalRange());
        }
    }

    /** Splits a view of width `total` into rows no wider than `maxWidth` (where it can). */
    inline std::vector<juce::Range<int>> rows (juce::Component& view, int total, int maxWidth)
    {
        std::vector<juce::Range<int>> blocks;
        collectBlocks (view, view, blocks);
        std::vector<int> cuts;
        for (auto& b : blocks)
        {
            const int x = b.getStart();
            if (x <= 0 || x >= total) continue;
            if (std::none_of (blocks.begin(), blocks.end(), [x] (const juce::Range<int>& o) { return o.getStart() < x && o.getEnd() > x; }))
                cuts.push_back (x);
        }
        std::sort (cuts.begin(), cuts.end());
        cuts.erase (std::unique (cuts.begin(), cuts.end()), cuts.end());

        std::vector<juce::Range<int>> out;
        int start = 0;
        while (start < total)
        {
            int end = total;
            if (start + maxWidth < total)
            {
                int best = -1;
                for (int c : cuts) if (c > start && c <= start + maxWidth) best = c;
                if (best < 0) for (int c : cuts) if (c > start) { best = c; break; }
                end = best > 0 ? best : total;
            }
            out.push_back ({ start, end });
            start = end;
        }
        return out;
    }
}

//==============================================================================
/** Plugin window content for an Elsewhere device: its view, wrapped into rows when the window is narrow. */
struct ElsewhereDeviceEditor : public te::Plugin::EditorComponent
{
    ElsewhereDeviceEditor (ElsewhereDevice& d) : device (d)
    {
        if ((windowView = d.createWindowView()) != nullptr)
        {
            addAndMakeVisible (*windowView);
            const auto size = d.getWindowViewSize();
            setSize (size.x + 2 * pad, size.y + 2 * pad);
            return;
        }

        addRowView();
        setSize (juce::jmax (420, naturalWidth() + 2 * pad), 300);
    }

    bool allowWindowResizing() override                                 { return true; }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override    { return nullptr; }
    void paint (juce::Graphics& g) override                             { g.fillAll (Colours::panel); }

    void resized() override
    {
        if (windowView != nullptr)
        {
            windowView->setBounds (getLocalBounds().reduced (pad));
            return;
        }

        const int natural = naturalWidth();
        const int avail = getWidth() - 2 * pad;

        if (avail >= natural || natural <= 0)
        {
            // Room for it all: one view, as wide and tall as the window
            for (size_t i = 1; i < clips.size(); ++i) clips[i]->setVisible (false);
            clips[0]->setBounds (getLocalBounds().reduced (pad));
            views[0]->setBounds (clips[0]->getLocalBounds());
            if (wrapped) { wrapped = false; resizeHeight (rowH + 2 * pad); }
            return;
        }

        // Narrower than the device: rows, cut between sections
        views[0]->setBounds (0, 0, natural, rowH);
        const auto spans = Reflow::rows (*views[0], natural, avail);
        while (views.size() < spans.size()) addRowView();
        for (size_t i = 0; i < clips.size(); ++i)
        {
            const bool used = i < spans.size();
            clips[i]->setVisible (used);
            if (! used) continue;
            clips[i]->setBounds (pad, pad + (int) i * (rowH + gap), spans[i].getLength(), rowH);
            views[i]->setBounds (-spans[i].getStart(), 0, natural, rowH);
        }
        wrapped = true;
        resizeHeight (pad * 2 + (int) spans.size() * rowH + ((int) spans.size() - 1) * gap);
    }

private:
    static constexpr int pad = 8, gap = 8, rowH = 174;
    ElsewhereDevice& device;
    std::vector<std::unique_ptr<juce::Component>> views, clips;
    std::unique_ptr<juce::Component> windowView;    // the device's own window panel, when it has one
    bool wrapped = false;

    int naturalWidth() const
    {
        if (auto* s = dynamic_cast<Reflow::Sections*> (views[0].get()))
            if (s->getNaturalWidth() > 0) return s->getNaturalWidth();
        return device.getDeviceViewWidth();
    }

    void addRowView()
    {
        auto clip = std::make_unique<juce::Component>();
        auto view = device.createDeviceView();
        clip->addAndMakeVisible (*view);
        addAndMakeVisible (*clip);
        views.push_back (std::move (view));
        clips.push_back (std::move (clip));
    }

    /** The window follows its content: grow or shrink to fit the rows (after this layout pass). */
    void resizeHeight (int h)
    {
        if (getHeight() == h) return;
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ElsewhereDeviceEditor> (this), h]
        {
            if (safe != nullptr) safe->setSize (safe->getWidth(), h);
        });
    }
};

inline std::unique_ptr<te::Plugin::EditorComponent> ElsewhereDevice::createEditor()
{
    return std::make_unique<ElsewhereDeviceEditor> (*this);
}

} // namespace elsewhere
