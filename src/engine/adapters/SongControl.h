// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AutomationWriting.h"
#include "EditSongWriter.h"
#include "LivePlayback.h"
#include "SongDevices.h"
#include "VolumeAndPanPlugin.h"
#include "../ControlDescriptions.h"
#include "../Processor.h"
#include "../Values.h"

namespace elsewhere
{
/**
    One of a device's controls as the views work it: known by its device's id and its own id
    (as the song keeps its value), read from the song, and changed on the song, a gesture (a
    drag, a click) at a time, each one step to undo.

    Two are the same control when they're the same device's in the same song with the same
    id. For a device the engine keeps (one of Elsewhere's, a hosted plug-in, a track's or the
    song's fader), what it is (its name, units, range, default, how its value reads) and where
    it is as it plays are the engine's control's. A modulator's, a send's and a folder's
    fader's say what they are from the engine's descriptions (engine/ControlDescriptions.h).
    To set it (through gestures Tracktion still records) it finds Tracktion's parameter for
    it; what's still Tracktion's gets that from tracktion().
*/
class SongControl
{
public:
    SongControl() = default;

    /** The control `id` of the device (or modulator) `device` in the edit; empty if there's none. */
    SongControl (te::Edit& edit, uint64_t device, const std::string& id)
    {
        for (auto* p : edit.getAllAutomatableParams (true))
            if (ownerOf (*p) == device && p->paramID.toStdString() == id)
                param = p;

        findOwn();
    }

    /** The control Tracktion's parameter is for (for the mixer's, until 15f-9c-5b-4). */
    explicit SongControl (te::AutomatableParameter& p) : param (&p)  { findOwn(); }

    bool exists() const noexcept                    { return param != nullptr; }

    /** Whether it's still in the song as found: its device not taken out (and put back by an
        undo, as another) since. */
    bool isCurrent() const
    {
        auto* plugin = param != nullptr ? param->getPlugin() : nullptr;
        return plugin != nullptr && te::findPluginForID (plugin->edit, plugin->itemID).get() == plugin;
    }
    explicit operator bool() const noexcept         { return exists(); }

    bool operator== (const SongControl& o) const
    {
        if (param == nullptr || o.param == nullptr)
            return param == o.param;

        return &param->getEdit() == &o.param->getEdit() && device() == o.device() && id() == o.id();
    }

    /** Its device's (or modulator's) id and its own. */
    uint64_t device() const                         { return ownerOf (*param); }
    std::string id() const                          { return param->paramID.toStdString(); }

    /** Whether it's a hosted plug-in's (whose name is cut short where it's shown short). */
    bool isHosted() const noexcept                  { return own.hosted; }

    /** The engine's control, for a device the engine keeps; null for one it doesn't. */
    engine::Parameter* engineControl() const noexcept   { return own.control; }

    juce::String name() const                       { auto* a = about(); return a != nullptr ? str (a->getName()) : param->getParameterName(); }
    juce::String label() const                      { auto* a = about(); return a != nullptr ? str (a->getLabel()) : param->getLabel(); }

    juce::NormalisableRange<float> range() const
    {
        auto* a = about();

        if (a == nullptr)
            return param->valueRange;

        const auto& r = a->getRange();
        return { r.start, r.end, r.interval, r.skew, r.symmetricSkew };
    }

    std::optional<float> defaultValue() const       { auto* a = about(); return a != nullptr ? std::optional<float> (a->getDefault()) : param->getDefaultValue(); }
    juce::String text (float v) const               { auto* a = about(); return a != nullptr ? str (a->toText (v)) : param->valueToString (v); }

    /** How it reads where it is now. (A hosted plug-in's, as the plug-in has it, in full.) */
    juce::String currentText() const
    {
        if (own.control != nullptr && ! own.hosted)
            return str (own.control->toText (current()));

        if (described != nullptr)
            return str (described->toText (current()));

        return param->getCurrentValueAsString();
    }

    /** Where it's set, as the song keeps it (automation included, modulation not): one the
        song can keep but has no value for is at its default (whatever Tracktion's parameter
        last had: after an undo takes away automation and a move together, it keeps the move);
        a control the song doesn't keep a value for (a hosted plug-in's) as its device has it. */
    float value() const
    {
        if (auto* node = owner())
            if (const auto property = keptIn (*node))
            {
                if (node->has (*property))
                    return (float) engine::Values::getDouble (*node, *property, param->getCurrentBaseValue());

                if (const auto d = defaultValue())
                    return *d;
            }

        return param->getCurrentBaseValue();
    }

    /** Where it is as it plays now: automation and modulation included. */
    float current() const                           { return own.control != nullptr ? own.control->get() : param->getCurrentValue(); }

    /** Where a view shows it now: the engine's control, for a device the engine keeps; for the
        rest, where the engine plays it when it moves it, else where it is. */
    float shownValue() const
    {
        if (own.control != nullptr)
            return own.control->get();

        return engine::LivePlayback::shownValue (*param).value_or (current());
    }

    /** Whether a modulator moves it, as the song has it: its device (or modulator) keeps an
        assignment for it. */
    bool isModulated() const
    {
        auto* node = param != nullptr ? owner() : nullptr;

        if (node == nullptr)
            return false;

        if (auto* list = node->firstChild ("MODIFIERASSIGNMENTS"))
            for (size_t i = 0; i < list->numChildren(); ++i)
                if (list->child (i).get ("paramID") == id())
                    return true;

        return false;
    }

    /** A gesture (a drag, a click) starts, on its own step to undo, named for the control
        unless it's given a name; it ends with end(). */
    void beginStep (const juce::String& undoName = {}) const
    {
        param->getEdit().getUndoManager().beginNewTransaction (undoName.isNotEmpty() ? undoName : "Change " + name());
        begin();
    }

    /** A gesture starts as part of whatever step is under way (a preset loading, say). */
    void begin() const
    {
        param->parameterChangeGestureBegin();
        engine::AutomationWriting::touched (param->getEdit(), device(), id());
    }

    void end() const
    {
        param->parameterChangeGestureEnd();
        engine::AutomationWriting::letGo (param->getEdit(), device(), id());
    }

    /** Sets it: within its range and steps, kept on the song, and the device playing told. */
    void set (float v) const
    {
        auto& p = *param;
        const auto r = p.getValueRange();
        auto kept = p.snapToState (r.clipValue (v));

        // (what Tracktion's parameter keeps, when something modulates it)
        if (const auto modifier = p.getCurrentModifierValue(); modifier != 0.0f)
            kept = p.snapToState (r.clipValue (kept + modifier));

        if (kept != p.getCurrentValue())
            if (auto* node = owner())
                if (const auto property = keptIn (*node))
                {
                    engine::EditSongWriter w (p.getEdit());
                    engine::song::setProperty (w, *node, *property, engine::toText (juce::var (kept)));
                }

        const auto before = p.getCurrentValue();
        p.setParameter (v, juce::sendNotification);

        // (automation being written hears it)
        engine::AutomationWriting::moved (p.getEdit(), device(), id(), before, p.getCurrentValue());
    }

    /** One change, a gesture of its own, as part of whatever step is under way. */
    void change (float v) const
    {
        begin();
        set (v);
        end();
    }

    /** One change, on its own step to undo (a click on a button). */
    void changeAsStep (float v, const juce::String& undoName = {}) const
    {
        beginStep (undoName);
        set (v);
        end();
    }

    void setNormalised (float n) const              { set (param->valueRange.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, n))); }

    /** The span its automation's drawn over, and a value kept to it (on a step, for a control
        that has them). */
    juce::Range<float> valueRange() const           { return param->getValueRange(); }
    float snap (float v) const                      { return param->getValueRange().clipValue (param->snapToState (v)); }

    /** Its automation: a point added (the first starting its curve) and one taken out (the
        last taking the curve with it), each joining the step being made. The added point's
        index. */
    int addPoint (double seconds, float v, float curve = 0.0f) const
    {
        return engine::edits::addPoint (param->getCurve(), te::TimePosition::fromSeconds (seconds), v, curve);
    }

    void removePoint (int index) const              { engine::edits::removePoint (param->getCurve(), index); }

    /** Tracktion's parameter, for what's still Tracktion's (see above). */
    /** As the phone's remote shows it: its name as the running device gives it, its value as
        a proportion of its travel (0 to 1) and as text with its unit, and the steps it moves
        in, named (none for a control that glides): a discrete control's states, or a whole
        number's 2 to 32 values. */
    juce::String tracktionName() const              { return param->getParameterName(); }
    float normalisedValue() const                   { return param->getCurrentNormalisedValue(); }
    juce::String currentTextWithLabel() const       { return param->getCurrentValueAsStringWithLabel(); }

    juce::StringArray steps() const
    {
        // Elsewhere's own devices step their choices by 1 rather than calling themselves discrete
        int states = param->isDiscrete() ? param->getNumberOfStates() : 0;
        const auto& r = param->valueRange;

        if (states == 0 && r.interval >= 1.0f)
            if (auto n = juce::roundToInt ((r.end - r.start) / r.interval) + 1; n >= 2 && n <= 32)
                states = n;

        juce::StringArray names;

        if (states < 2)
            return names;

        if (states > 32)
        {
            for (int i = 0; i < states; ++i)
                names.add ({});

            return names;
        }

        names = param->getAllLabels();

        if (names.size() != states)
        {
            names.clear();
            for (int i = 0; i < states; ++i)
                names.add (param->valueToString (r.convertFrom0to1 ((float) i / (float) (states - 1))));
        }

        return names;
    }

    te::AutomatableParameter& tracktion() const     { return *param; }

private:
    te::AutomatableParameter::Ptr param;
    SongDevices::FoundControl own;      // the engine's, for a device it keeps
    const engine::Parameter* described = nullptr;   // what it is, for a modulator's, a send's or a folder's fader (engine/ControlDescriptions.h)

    /** Where it was last found in the song, to find it again quickly (a view asks for its
        value as it paints). */
    mutable std::vector<size_t> lastPath;

    /** Its device's (or modulator's) node in the song, found by id, or null. Good until the
        song next changes. */
    const engine::Node* owner() const
    {
        const auto& root = engine::EditSongWriter (param->getEdit()).root();
        const auto deviceId = std::to_string (device());

        if (! lastPath.empty())
            if (auto* n = root.at (lastPath); n != nullptr && n->get ("id") == deviceId)
                return n;

        auto* n = engine::song::deviceOrModulatorWithId (root, device());
        lastPath = n != nullptr ? n->path() : std::vector<size_t>();
        return n;
    }

    /** The property its node keeps its value in, by the engine's rule; none for a control the
        song doesn't keep (a hosted plug-in's). */
    std::optional<std::string> keptIn (const engine::Node& node) const
    {
        return engine::song::keptValueOf (node, id(), own.control != nullptr && ! own.hosted);
    }

    /** What says what it is: the engine's control, or the engine's description of it. */
    const engine::Parameter* about() const noexcept     { return own.control != nullptr ? own.control : described; }

    static juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }

    void findOwn()
    {
        if (param == nullptr)
            return;

        // A modulator's: described by its kind
        if (param->getPlugin() == nullptr)
        {
            for (auto m : te::getAllModifiers (param->getEdit()))
                if (m->itemID.getRawID() == device())
                    described = engine::ControlDescriptions::find (m->state.getType().toString().toStdString(), id());

            return;
        }

        // A track's or the song's fader: the engine's volume and pan, kept while it plays
        if (auto* fader = dynamic_cast<VolumeAndPanPlugin*> (param->getPlugin()))
        {
            auto& faderProcessor = fader->getProcessor();
            const std::shared_ptr<engine::Processor> kept (&faderProcessor, [keep = te::Plugin::Ptr (fader)] (engine::Processor*) {});

            for (auto* control : { &faderProcessor.volume, &faderProcessor.pan })
                if (control->getId() == id())
                    own = { kept, control, false };

            return;
        }

        // A send, or a folder's fader (Tracktion's still): described by its kind
        if (dynamic_cast<te::AuxSendPlugin*> (param->getPlugin()) != nullptr)
        {
            described = engine::ControlDescriptions::find ("auxsend", id());
            return;
        }

        if (dynamic_cast<te::VolumeAndPanPlugin*> (param->getPlugin()) != nullptr)
        {
            described = engine::ControlDescriptions::find ("volume", id());
            return;
        }

        own = SongDevices::of (param->getEdit()).controlOf (device(), id());
    }

    static uint64_t ownerOf (const te::AutomatableParameter& p)
    {
        if (auto* d = p.getPlugin())
            return d->itemID.getRawID();

        return p.getOwnerID().getRawID();
    }
};

} // namespace elsewhere
