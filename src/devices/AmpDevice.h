// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceBase.h"
#include "AmpCore.h"

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere Amp: guitar and bass amps, each modelled on its circuit, into a cabinet and a mic.

    The sound is AmpCore's (plain C++); this is its home in the engine: the parameters, the
    cabinet impulse responses (built here off the audio thread, or read from a file), presets,
    and the views. The first Amp's five models and cabinets keep their numbers, defaults and
    sound, so projects made with them open and play as before; a new Amp starts on the Silverface 4x10 combo.
*/
class AmpDevice : public ElsewhereDevice,
                  private juce::Timer
{
public:
    static constexpr const char* xmlTypeName = "elsewhereAmp";
    using Model = AmpCore::Model;
    using Cab = AmpCore::Cab;
    static constexpr int numModels = AmpCore::numModels, numCabs = AmpCore::numCabs;
    static constexpr Model clean = AmpCore::clean, crunch = AmpCore::crunch, lead = AmpCore::lead, heavy = AmpCore::heavy, bass = AmpCore::bass;
    static constexpr Cab cabOff = AmpCore::cabOff, cab1x12 = AmpCore::cab1x12, cab2x12 = AmpCore::cab2x12, cab4x12 = AmpCore::cab4x12,
                         cabBass = AmpCore::cabBass, cabCustom = AmpCore::cabCustom;

    static juce::StringArray modelNames()   { juce::StringArray a; for (auto& m : AmpCore::models()) a.add (m.name); return a; }
    static juce::StringArray cabNames()     { juce::StringArray a; for (int c = 0; c < numCabs; ++c) a.add (AmpCore::cabName (c)); return a; }
    static inline const juce::Identifier customIrProp { "cabIr" }, presetNameID { "presetName" };

    AmpDevice (te::PluginCreationInfo info) : ElsewhereDevice (info)
    {
        auto knobText = [this] (float v) { return juce::String (AmpCore::knobText (currentModel(), v)); };
        auto switchText = [] (const char* off, const char* on) { return [off, on] (float v) { return juce::String (v > 0.5f ? on : off); }; };
        const juce::NormalisableRange<float> knob { 0.0f, 10.0f };

        // The first Amp's parameters keep their IDs, ranges and defaults (old projects only store what was changed)
        model    = addParameter ("model", "Amp", (float) crunch, stepped (0, numModels - 1),
                                 [] (float v) { return juce::String (AmpCore::info (juce::roundToInt (v)).name); });
        gain     = addParameter ("gain", "Gain", 5.0f, knob, knobText);
        bassK    = addParameter ("bass", "Bass", 5.0f, knob, knobText);
        mid      = addParameter ("mid", "Mid", 5.0f, knob, knobText);
        treble   = addParameter ("treble", "Treble", 5.0f, knob, knobText);
        presence = addParameter ("presence", "Presence", 5.0f, knob, knobText);
        master   = addParameter ("master", "Master", 5.0f, knob, knobText);
        cab      = addParameter ("cab", "Cabinet", (float) cab2x12, stepped (0, numCabs - 1),
                                 [] (float v) { return juce::String (AmpCore::cabName (juce::roundToInt (v))); });
        mic      = addParameter ("mic", "Mic Position", 30.0f, { 0.0f, 100.0f },
                                 [] (float v) { return v < 20 ? juce::String ("Centre") : v > 80 ? juce::String ("Edge") : juce::String (juce::roundToInt (v)) + " %"; });
        room     = addParameter ("room", "Room", 15.0f, { 0.0f, 100.0f }, percentText);
        gate     = addParameter ("gate", "Gate", -80.0f, { -80.0f, -20.0f },
                                 [] (float v) { return v <= -79.9f ? juce::String ("Off") : juce::String (v, 0) + " dB"; });
        output   = addParameter ("output", "Output", 0.0f, { -24.0f, 12.0f }, dbText);

        // Controls the new models have
        bright    = addParameter ("bright", "Bright", 0.0f, stepped (0, 1), switchText ("Off", "On"));
        channel   = addParameter ("channel", "Channel", 1.0f, stepped (0, 1), switchText ("Normal", "Vibrato"));
        volume2   = addParameter ("volume2", "Second Volume", 0.0f, knob, knobText);
        reverb    = addParameter ("reverb", "Reverb", 3.0f, knob, knobText);
        speed     = addParameter ("speed", "Speed", 5.0f, knob, knobText);
        intensity = addParameter ("intensity", "Intensity", 0.0f, knob, knobText);
        cut       = addParameter ("cut", "Cut", 3.0f, knob, knobText);
        tone      = addParameter ("tone", "Tone", 6.0f, knob, knobText);
        resonance = addParameter ("resonance", "Resonance", 5.0f, knob, knobText);
        midFreq   = addParameter ("midfreq", "Mid Frequency", 2.0f, stepped (0, 4),
                                  [] (float v) { return juce::String (AmpCore::midFreqName (juce::roundToInt (v))); });
        deep      = addParameter ("deep", "Deep", 0.0f, stepped (0, 1), switchText ("Off", "On"));
        edge      = addParameter ("edge", "Edge", 0.0f, stepped (0, 1), switchText ("Off", "On"));
        distortion = addParameter ("distortion", "Distortion", 0.0f, knob, knobText);
        effect    = addParameter ("effect", "Effect", 0.0f, stepped (0, 2),
                                  [] (float v) { auto i = juce::roundToInt (v); return juce::String (i == 1 ? "Chorus" : i == 2 ? "Vibrato" : "Off"); });
        depth     = addParameter ("depth", "Depth", 5.0f, knob, knobText);

        // A new Amp (not one being loaded, pasted or undone back) starts on the first of the new models
        if (info.isNewPlugin && ! hasAnySettings())
            applySettings (AmpCore::homePreset (AmpCore::defaultModel), nullptr);

        startTimerHz (10);    // rebuilds the cabinet IR when the cab, mic or IR file changes
    }

    ~AmpDevice() override   { stopTimer(); }

    juce::String getName() const override              { return "Elsewhere Amp"; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return "Elsewhere Amp"; }
    int getDeviceViewWidth() const override            { return 670; }
    std::unique_ptr<juce::Component> createDeviceView() override;
    std::unique_ptr<juce::Component> createWindowView() override;
    juce::Point<int> getWindowViewSize() const override    { return { 920, 560 }; }

    double getLatencySeconds() override
    {
        // The same whatever the model or cab (with no cab the convolver passes the sound straight
        // through), so changing either never shifts the track's timing
        return core.latencySamples() / rate;
    }

    //==============================================================================
    Model currentModel() const  { return (Model) juce::jlimit (0, numModels - 1, juce::roundToInt (model.get())); }
    Cab currentCab() const      { return (Cab) juce::jlimit (0, numCabs - 1, juce::roundToInt (cab.get())); }

    /** Every parameter by its ID. */
    Param* findParam (const juce::String& id)
    {
        for (auto* p : { &model, &gain, &bassK, &mid, &treble, &presence, &master, &cab, &mic, &room, &gate, &output,
                         &bright, &channel, &volume2, &reverb, &speed, &intensity, &cut, &tone, &resonance, &midFreq, &deep, &edge, &distortion, &effect, &depth })
            if (p->param().paramID == id)
                return p;
        return nullptr;
    }

    /** Switches to a model, set the way it comes (its first preset and its own cabinet), as one undoable step. */
    void selectModel (Model m)
    {
        edit.getUndoManager().beginNewTransaction ("Choose " + juce::String (AmpCore::info (m).name));
        applySettings (AmpCore::homePreset (m), &edit.getUndoManager());
        if (m < AmpCore::firstNewModel)
            setValue (model, (float) m);
        state.removeProperty (presetNameID, nullptr);
    }

    /** Loads a factory preset, as one undoable step. */
    void loadPreset (const AmpCore::Preset& p)
    {
        edit.getUndoManager().beginNewTransaction ("Load " + juce::String (p.name));
        applySettings (p, &edit.getUndoManager());
        state.setProperty (presetNameID, getPresetFullName (p), nullptr);
    }

    static juce::String getPresetFullName (const AmpCore::Preset& p)
    {
        return juce::String (AmpCore::info (p.model).name) + juce::String::fromUTF8 (" \xc2\xb7 ") + p.name;
    }

    /** The preset last loaded (empty once the model is changed). */
    juce::String getPresetName() const      { return state.getProperty (presetNameID).toString(); }

    //==============================================================================
    /** Uses an impulse response file for the cabinet (copied into the project). */
    void loadCustomIr (const juce::File& file)
    {
        auto f = importFileHook ? importFileHook (file) : file;
        juce::String path = f.getFullPathName();

        if (auto editFile = edit.editFileRetriever ? edit.editFileRetriever() : juce::File(); editFile != juce::File())
            if (f.isAChildOf (editFile.getParentDirectory()))
                path = f.getRelativePathFrom (editFile.getParentDirectory());

        state.setProperty (customIrProp, path, getUndoManager());
        cab.param().setParameter ((float) cabCustom, juce::sendNotification);
        rebuildIrIfNeeded (false);
    }

    juce::String getCustomIrName() const
    {
        auto p = state.getProperty (customIrProp).toString();
        return p.isEmpty() ? juce::String() : juce::File::createFileWithoutCheckingPath (p).getFileNameWithoutExtension();
    }

    bool isCustomIrMissing() const      { return customIrMissing.load(); }

    /** The current cabinet IR (left channel), for display and tests. */
    std::vector<float> getCurrentIr() const
    {
        const juce::ScopedLock sl (irLock);
        return currentIrL;
    }

    /** Builds one of the built-in cabinet impulse responses. */
    static std::vector<float> makeCabIr (Cab c, float micPos, double sr)     { return AmpCore::makeCabIr (c, micPos, sr); }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        // (The engine can do this while audio is still running through the device)
        const juce::SpinLock::ScopedLockType dspGuard (dspLock);
        rate = info.sampleRate;
        pushParams();
        core.prepare (rate, juce::jmax (64, info.blockSizeSamples));
        rebuildIrIfNeeded (true);
    }

    void deinitialise() override    {}

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        const juce::SpinLock::ScopedTryLockType dspGuard (dspLock);

        if (! dspGuard.isLocked())
            return;     // being set up again for a new rate or buffer size

        if (fc.destBuffer == nullptr || fc.destBuffer->getNumChannels() == 0)
            return;

        juce::ScopedNoDenormals noDenormals;
        pushParams();
        auto& b = *fc.destBuffer;
        core.process (b.getWritePointer (0, fc.bufferStartSample),
                      b.getNumChannels() > 1 ? b.getWritePointer (1, fc.bufferStartSample) : nullptr,
                      fc.bufferNumSamples);
    }

    /** Output level for the UI meter. */
    float takeOutputPeak()      { return core.takeOutputPeak(); }
    float takeInputPeak()       { return core.takeInputPeak(); }

    Param model, gain, bassK, mid, treble, presence, master, cab, mic, room, gate, output;
    Param bright, channel, volume2, reverb, speed, intensity, cut, tone, resonance, midFreq, deep, edge, distortion, effect, depth;

private:
    AmpCore core;
    double rate = 44100.0;

    void pushParams() noexcept
    {
        auto& p = core.params;
        p.model = model; p.gain = gain; p.bass = bassK; p.mid = mid; p.treble = treble; p.presence = presence; p.master = master;
        p.cab = cab; p.mic = mic; p.room = room; p.gate = gate; p.output = output;
        p.bright = bright; p.channel = channel; p.volume2 = volume2; p.reverb = reverb; p.speed = speed; p.intensity = intensity;
        p.cut = cut; p.tone = tone; p.resonance = resonance; p.midfreq = midFreq; p.deep = deep; p.edge = edge;
        p.distortion = distortion; p.effect = effect; p.depth = depth;
    }

    bool hasAnySettings() const
    {
        for (auto& p : params)
            if (state.hasProperty (juce::Identifier (p->getParameter().paramID)))
                return true;
        return false;
    }

    void setValue (Param& prm, float v)
    {
        auto& ap = prm.param();
        ap.parameterChangeGestureBegin();
        ap.setParameter (v, juce::sendNotification);
        ap.parameterChangeGestureEnd();
    }

    /** A model's home settings, then the preset's own, and the model's cabinet. um null: straight into the state. */
    void applySettings (const AmpCore::Preset& preset, juce::UndoManager* um)
    {
        std::vector<std::pair<juce::String, float>> values { { "model", (float) preset.model }, { "cab", (float) AmpCore::info (preset.model).cab } };
        for (auto& [id, v] : AmpCore::homePreset (preset.model).values) values.push_back ({ id, v });
        for (auto& [id, v] : preset.values) values.push_back ({ id, v });

        for (auto& [id, v] : values)
            if (auto* p = findParam (id))
            {
                if (um == nullptr)
                {
                    state.setProperty (juce::Identifier (id), v, nullptr);
                    p->param().updateFromAttachedValue();     // (the parameter would otherwise only catch up later)
                }
                else
                {
                    setValue (*p, v);
                }
            }
    }

    // Cabinet impulse responses
    juce::CriticalSection irLock;
    std::vector<float> currentIrL;
    struct IrKey
    {
        int cab = -1, mic = -1, rateHz = 0;     // mic in whole percent
        juce::String file;
        bool operator== (const IrKey& o) const  { return cab == o.cab && mic == o.mic && rateHz == o.rateHz && file == o.file; }
    };
    IrKey builtKey;
    std::atomic<bool> customIrMissing { false };

    void timerCallback() override   { rebuildIrIfNeeded (false); }

    IrKey wantedKey() const
    {
        IrKey k;
        k.cab = (int) currentCab();
        k.mic = k.cab == cabCustom || k.cab == cabOff ? 0 : juce::roundToInt (mic.get());      // 1 % steps
        k.file = k.cab == cabCustom ? state.getProperty (customIrProp).toString() : juce::String();
        k.rateHz = juce::roundToInt (rate);
        return k;
    }

    /** Builds the IR for the current settings. immediate = before the audio thread runs. */
    void rebuildIrIfNeeded (bool immediate)
    {
        const juce::ScopedLock sl (irLock);
        auto key = wantedKey();

        if (key == builtKey && ! immediate)
            return;

        builtKey = key;
        std::vector<float> irL, irR;
        customIrMissing = false;

        if (key.cab == cabCustom)
        {
            if (! readIrFile (key.file, irL, irR))
            {
                customIrMissing = key.file.isNotEmpty();
                irL = { 1.0f };      // no file yet: pass straight through
            }
        }
        else if (key.cab == cabOff)
        {
            irL = { 1.0f };
        }
        else
        {
            irL = makeCabIr ((Cab) key.cab, (float) key.mic / 100.0f, rate);
        }

        if (irR.empty())
            irR = irL;

        currentIrL = irL;
        core.setCabIr (irL, irR, immediate, key.cab == cabOff);
    }

    /** Reads an IR file, resampled to our rate, trimmed to ~1 s and level-matched. */
    bool readIrFile (const juce::String& path, std::vector<float>& left, std::vector<float>& right) const
    {
        if (path.isEmpty())
            return false;

        auto file = edit.filePathResolver ? edit.filePathResolver (path) : juce::File (path);
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (file.existsAsFile() ? fm.createReaderFor (file) : nullptr);

        if (reader == nullptr || reader->lengthInSamples < 1)
            return false;

        const auto maxIn = (int) juce::jmin<juce::int64> (reader->lengthInSamples, (juce::int64) (reader->sampleRate * 1.0));
        juce::AudioBuffer<float> in ((int) juce::jmin (2u, reader->numChannels), maxIn);
        reader->read (&in, 0, maxIn, 0, true, in.getNumChannels() > 1);

        const double ratio = reader->sampleRate / rate;
        const int outLen = juce::jmin ((int) (Convolver::maxParts * Convolver::partition), juce::jmax (1, (int) std::ceil (maxIn / ratio)));

        auto resample = [&] (int ch)
        {
            std::vector<float> out ((size_t) outLen);
            if (std::abs (ratio - 1.0) < 1.0e-9)
            {
                for (int i = 0; i < outLen && i < maxIn; ++i) out[(size_t) i] = in.getSample (ch, i);
            }
            else
            {
                juce::LagrangeInterpolator interp;
                interp.process (ratio, in.getReadPointer (ch), out.data(), outLen, maxIn, 0);
            }
            return out;
        };

        left = resample (0);
        right = in.getNumChannels() > 1 ? resample (1) : std::vector<float>();

        // Level-match using the left channel, applying the same gain to both
        auto matched = left;
        normaliseIr (matched, rate);
        const float g = gainOf (left, matched);
        for (auto& v : left) v *= g;
        for (auto& v : right) v *= g;
        return true;
    }

    static float gainOf (const std::vector<float>& before, const std::vector<float>& after)
    {
        for (size_t i = 0; i < before.size(); ++i)
            if (std::abs (before[i]) > 1.0e-9f)
                return after[i] / before[i];
        return 1.0f;
    }
};

//==============================================================================
class AmpView : public juce::Component,
                public juce::FileDragAndDropTarget,
                public juce::DragAndDropTarget,
                private juce::Timer
{
public:
    /** `inWindow`: the roomier layout for the device's own window, the head standing on its cabinet. */
    AmpView (AmpDevice& d, bool inWindow = false)
        : amp (d), window (inWindow),
          modelChoice (d.model.param(), AmpDevice::modelNames(), Colours::deviceAmp),
          cabChoice (d.cab.param(), AmpDevice::cabNames(), Colours::deviceAmp)
    {
        auto gold = Colours::deviceAmp;
        for (auto* p : { &d.gain, &d.bassK, &d.mid, &d.treble, &d.presence, &d.master })
            addAndMakeVisible (ampKnobs.add (new DeviceUI::Knob (p->param(), {}, gold)));
        for (auto* p : { &d.mic, &d.room, &d.gate, &d.output })
            addAndMakeVisible (cabKnobs.add (new DeviceUI::Knob (p->param())));

        loadButton.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Choose a cabinet impulse response", juce::File(), "*.wav;*.aif;*.aiff;*.flac");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      if (fc.getResult().existsAsFile())
                                          amp.loadCustomIr (fc.getResult());
                                  });
        };
        loadButton.setTooltip ("Load a cabinet impulse response (.wav). You can also drop one on the cabinet.");
        addAndMakeVisible (loadButton);

        addAndMakeVisible (modelChoice);
        addAndMakeVisible (cabChoice);
        addAndMakeVisible (meter);
        meter.getDb = [this] { return outDb; };
        startTimerHz (30);
    }

    /** Dark tolex on the dark theme, "blonde" tolex (like a vintage amp) on the light one. */
    struct Skin { juce::Colour tolex, trim, grille, grilleLine; };

    static Skin skin()
    {
        if (Theme::isLight())
            return { juce::Colour (0xffe6d4b0), juce::Colour (0xffc2a978), juce::Colour (0xffd9c59f), juce::Colour (0xffcdb78d) };

        return { juce::Colour (0xff1b1a19), juce::Colour (0xff3a3326), juce::Colour (0xff2b2823), juce::Colour (0xff34302a) };
    }

    void paint (juce::Graphics& g) override
    {
        const auto sk = skin();

        // Amp head: tolex with a gold-trimmed control panel
        auto head = ampArea.toFloat();
        g.setColour (sk.tolex);
        g.fillRoundedRectangle (head, 6.0f);
        g.setColour (sk.trim);
        g.drawRoundedRectangle (head.reduced (1.5f), 6.0f, 2.0f);

        const auto gold = Theme::isLight() ? Colours::deviceAmp.darker (0.8f) : Colours::deviceAmp;
        g.setColour (gold);
        g.setFont (juce::FontOptions (window ? 17.0f : 13.0f, juce::Font::bold));
        g.drawText ("ELSEWHERE  " + AmpDevice::modelNames()[juce::roundToInt (amp.model.get())].toUpperCase(),
                    window ? ampArea.reduced (14, 10).removeFromTop (26) : ampArea.withHeight (20).translated (10, 4),
                    juce::Justification::centredLeft);

        if (window)
        {
            DeviceUI::paintSection (g, cabinetSection, "Cabinet");
            DeviceUI::paintSection (g, micSection, "Mic");
            DeviceUI::paintSection (g, levelSection, "Level");

            // (the meter at rest is the colour of the panel it sits on)
            g.setColour (Colours::textDim.withAlpha (0.3f));
            g.drawRoundedRectangle (meter.getBounds().toFloat().expanded (0.5f), 2.5f, 1.0f);
        }

        // Cabinet: grille with the cabinet's frequency response drawn on it
        auto cab = cabArea.toFloat();
        g.setColour (sk.tolex);
        g.fillRoundedRectangle (cab, 6.0f);
        if (dragOver)
        {
            g.setColour (gold);
            g.drawRoundedRectangle (cab.reduced (1.0f), 6.0f, 2.0f);
        }

        auto grille = responseArea.toFloat();
        g.setColour (sk.grille);
        g.fillRoundedRectangle (grille, 3.0f);
        g.setColour (sk.grilleLine);
        for (float x = grille.getX() + 2; x < grille.getRight(); x += 4.0f)
            g.drawVerticalLine ((int) x, grille.getY(), grille.getBottom());

        const int cabType = juce::roundToInt (amp.cab.get());

        if (window)
            paintSpeakers (g, grille, cabType, sk, gold);

        g.setFont (juce::FontOptions (window ? 11.0f : 10.0f));

        if (cabType == AmpDevice::cabOff)
        {
            g.setColour (Colours::textDim);
            g.drawText ("No cabinet (straight from the amp)", grille.toNearestInt(), juce::Justification::centred);
        }
        else if (cabType == AmpDevice::cabCustom && amp.getCustomIrName().isEmpty())
        {
            g.setColour (Colours::textDim);
            g.drawFittedText ("Load or drop a cabinet IR (.wav)", grille.toNearestInt().reduced (6), juce::Justification::centred, 2);
        }
        else if (! response.isEmpty())
        {
            g.setColour (gold.withAlpha (0.9f));
            g.strokePath (response, juce::PathStrokeType (1.5f));
            g.setColour (Colours::textDim);
            auto label = cabType == AmpDevice::cabCustom ? amp.getCustomIrName() + (amp.isCustomIrMissing() ? " (missing)" : "")
                                                         : AmpDevice::cabNames()[cabType] + juce::String::fromUTF8 (" \xc2\xb7 IR");
            g.drawText (label, grille.toNearestInt().reduced (5, 3), juce::Justification::topLeft);
        }
    }

    void resized() override
    {
        if (window)
        {
            layoutWindow();
            return;
        }

        auto r = getLocalBounds();
        cabArea = r.removeFromRight (260);
        r.removeFromRight (8);
        meter.setBounds (r.removeFromRight (10).withTrimmedTop (28).withTrimmedBottom (4));
        r.removeFromRight (6);
        ampArea = r;

        auto a = ampArea.reduced (8);
        a.removeFromTop (22);
        modelChoice.setBounds (a.removeFromTop (24));
        a.removeFromTop (8);
        auto kw = a.getWidth() / 6;
        auto kr = a.withHeight (juce::jmin (a.getHeight(), 90));
        for (auto* k : ampKnobs)
            k->setBounds (kr.removeFromLeft (kw));

        auto c = cabArea.reduced (8);
        cabChoice.setBounds (c.removeFromTop (22));
        c.removeFromTop (4);
        auto knobRow = c.removeFromBottom (66);
        auto w = knobRow.getWidth() / 4;
        for (auto* k : cabKnobs)
            k->setBounds (knobRow.removeFromLeft (w));
        c.removeFromBottom (4);

        const bool custom = juce::roundToInt (amp.cab.get()) == AmpDevice::cabCustom;
        loadButton.setVisible (custom);
        if (custom)
            loadButton.setBounds (c.removeFromBottom (20).removeFromRight (80));
        responseArea = c;
        updateResponse();
    }

    // Files dragged from Finder
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        return files.size() == 1 && juce::File (files[0]).hasFileExtension ("wav;aif;aiff;flac");
    }
    void fileDragEnter (const juce::StringArray&, int, int) override    { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override               { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragOver = false;
        amp.loadCustomIr (juce::File (files[0]));
    }

    // Files dragged from Elsewhere's browser
    bool isInterestedInDragSource (const SourceDetails& d) override     { return fileFrom (d).existsAsFile(); }
    void itemDragEnter (const SourceDetails&) override                  { dragOver = true; repaint(); }
    void itemDragExit (const SourceDetails&) override                   { dragOver = false; repaint(); }
    void itemDropped (const SourceDetails& d) override
    {
        dragOver = false;
        amp.loadCustomIr (fileFrom (d));
    }

private:
    AmpDevice& amp;
    const bool window;
    juce::Rectangle<int> cabinetSection, micSection, levelSection;
    DeviceUI::Choice modelChoice, cabChoice;
    juce::OwnedArray<DeviceUI::Knob> ampKnobs, cabKnobs;
    DeviceUI::Meter meter;
    juce::TextButton loadButton { "Load IR..." };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> ampArea, cabArea, responseArea;
    juce::Path response;
    float outDb = -100.0f;
    int lastModel = -1, lastCab = -1;
    juce::String lastKey;
    bool dragOver = false;

    static juce::File fileFrom (const SourceDetails& d)
    {
        juce::File f;
        if (auto ft = dynamic_cast<juce::FileTreeComponent*> (d.sourceComponent.get()))
            f = ft->getSelectedFile();
        return f.hasFileExtension ("wav;aif;aiff;flac") ? f : juce::File();
    }

    /** The head across the top; under it the cabinet, with what feeds and follows it alongside. */
    void layoutWindow()
    {
        auto r = getLocalBounds();
        ampArea = r.removeFromTop (juce::jlimit (150, 200, r.getHeight() / 3));
        r.removeFromTop (8);
        auto side = r.removeFromRight (juce::jlimit (250, 320, r.getWidth() * 3 / 10));
        r.removeFromRight (8);
        cabArea = r;
        responseArea = cabArea.reduced (14);

        auto a = ampArea.reduced (14, 10);
        auto top = a.removeFromTop (26);
        modelChoice.setBounds (top.removeFromRight (juce::jmin (440, top.getWidth() * 3 / 5)));
        a.removeFromTop (6);
        auto kr = a.withSizeKeepingCentre (juce::jmin (a.getWidth(), 6 * 140), juce::jmin (a.getHeight(), 112));
        const int kw = kr.getWidth() / 6;
        for (auto* k : ampKnobs)
            k->setBounds (kr.removeFromLeft (kw));

        const bool custom = juce::roundToInt (amp.cab.get()) == AmpDevice::cabCustom;
        cabinetSection = side.removeFromTop (custom ? 86 : 58);
        side.removeFromTop (8);
        micSection = side.removeFromTop ((side.getHeight() - 8) / 2);
        side.removeFromTop (8);
        levelSection = side;

        auto c = cabinetSection.reduced (8).withTrimmedTop (12);
        cabChoice.setBounds (c.removeFromTop (24));
        c.removeFromTop (6);
        loadButton.setVisible (custom);
        if (custom)
            loadButton.setBounds (c.removeFromTop (22).removeFromRight (100));

        auto pair = [] (juce::Rectangle<int> area, DeviceUI::Knob* first, DeviceUI::Knob* second)
        {
            area = area.reduced (8).withTrimmedTop (12);
            area = area.withSizeKeepingCentre (area.getWidth(), juce::jmin (100, area.getHeight()));
            first->setBounds (area.removeFromLeft (area.getWidth() / 2));
            second->setBounds (area);
        };

        pair (micSection, cabKnobs[0], cabKnobs[1]);
        auto level = levelSection;
        meter.setBounds (level.removeFromRight (30).reduced (8, 0).withTrimmedTop (22).withTrimmedBottom (10));
        pair (level, cabKnobs[2], cabKnobs[3]);
        updateResponse();
    }

    /** The cabinet's speakers behind the grille, and the mic where Mic Position has put it. */
    void paintSpeakers (juce::Graphics& g, juce::Rectangle<float> grille, int cabType, const Skin& sk, juce::Colour gold) const
    {
        const int cols = cabType == AmpDevice::cab2x12 || cabType == AmpDevice::cab4x12 ? 2 : 1;
        const int rows = cabType == AmpDevice::cab4x12 ? 2 : 1;
        if (cabType == AmpDevice::cabOff || cabType == AmpDevice::cabCustom)
            return;

        auto inner = grille.reduced (10.0f);
        const float cell = juce::jmin (inner.getWidth() / (float) cols, inner.getHeight() / (float) rows);
        const float radius = cell * (cabType == AmpDevice::cabBass ? 0.48f : 0.43f);
        auto block = juce::Rectangle<float> (cell * (float) cols, cell * (float) rows).withCentre (inner.getCentre());

        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < cols; ++x)
            {
                const juce::Point<float> c { block.getX() + cell * ((float) x + 0.5f), block.getY() + cell * ((float) y + 0.5f) };
                auto ring = [&] (float k) { return juce::Rectangle<float> (radius * 2.0f * k, radius * 2.0f * k).withCentre (c); };
                g.setColour (sk.tolex.withAlpha (0.45f));
                g.fillEllipse (ring (1.0f));
                g.setColour (sk.trim);
                g.drawEllipse (ring (1.0f), 1.5f);
                g.drawEllipse (ring (0.86f), 1.0f);
                g.setColour (sk.trim.withAlpha (0.6f));
                g.fillEllipse (ring (0.24f));

                if (x == 0 && y == 0)
                {
                    // Centre of the cone is bright, the edge is dark: the mic slides between them
                    const juce::Point<float> mic { c.x + radius * 0.84f * amp.mic.get() / 100.0f, c.y };
                    g.setColour (gold);
                    g.fillEllipse (juce::Rectangle<float> (10.0f, 10.0f).withCentre (mic));
                    g.setColour (sk.tolex);
                    g.drawEllipse (juce::Rectangle<float> (10.0f, 10.0f).withCentre (mic), 1.5f);
                }
            }
    }

    /** Frequency response of the current IR, 40 Hz - 16 kHz, drawn over the grille. */
    void updateResponse()
    {
        response.clear();
        auto ir = amp.getCurrentIr();
        if (ir.size() < 2 || responseArea.isEmpty())
            return;

        Fft fft (14);
        std::vector<std::complex<float>> x ((size_t) fft.size());
        for (size_t i = 0; i < ir.size() && i < x.size(); ++i) x[i] = ir[i];
        fft.forward (x.data());

        const double sr = 48000.0;     // display only: close enough whatever the device rate
        auto area = responseArea.toFloat().reduced (4, 14);
        for (int px = 0; px <= (int) area.getWidth(); px += 2)
        {
            const double f = 40.0 * std::pow (400.0, px / (double) area.getWidth());
            const double exact = f / sr * fft.size();
            const auto bin = juce::jlimit (1, fft.size() / 2 - 1, (int) std::round (exact));
            // Light smoothing over neighbouring bins
            auto around = [&] (int centre)
            {
                double sum = 0.0;
                for (int k = -2; k <= 2; ++k) sum += std::norm (x[(size_t) juce::jlimit (1, fft.size() / 2 - 1, centre + k)]);
                return sum;
            };
            double p = around (bin);

            // Drawn large, the bass end shows the steps from one bin to the next: go between them
            if (window)
            {
                const int below = (int) std::floor (exact);
                const double t = exact - below;
                p = around (below) * (1.0 - t) + around (below + 1) * t;
            }
            const float db = (float) (10.0 * std::log10 (p / 5.0 + 1.0e-12));
            const float y = juce::jmap (juce::jlimit (-36.0f, 12.0f, db), 12.0f, -36.0f, area.getY(), area.getBottom());
            if (px == 0) response.startNewSubPath (area.getX() + (float) px, y); else response.lineTo (area.getX() + (float) px, y);
        }
    }

    void timerCallback() override
    {
        outDb = juce::Decibels::gainToDecibels (amp.takeOutputPeak(), -100.0f);

        auto m = juce::roundToInt (amp.model.get()), c = juce::roundToInt (amp.cab.get());
        if (m != lastModel || c != lastCab)
        {
            const bool relayout = (c == AmpDevice::cabCustom) != (lastCab == AmpDevice::cabCustom);
            lastModel = m; lastCab = c;
            if (relayout) resized();
            repaint();
        }

        // Redraw the response when the IR changes (cab, mic, file)
        auto key = juce::String (c) + "/" + juce::String (juce::roundToInt (amp.mic.get())) + "/" + amp.getCustomIrName();
        if (key != lastKey)
        {
            lastKey = key;
            juce::Timer::callAfterDelay (150, [sp = SafePointer<AmpView> (this)] { if (sp != nullptr) { sp->updateResponse(); sp->repaint(); } });
        }
    }
};

inline std::unique_ptr<juce::Component> AmpDevice::createDeviceView()    { return std::make_unique<AmpView> (*this); }
inline std::unique_ptr<juce::Component> AmpDevice::createWindowView()    { return std::make_unique<AmpView> (*this, true); }

} // namespace elsewhere
