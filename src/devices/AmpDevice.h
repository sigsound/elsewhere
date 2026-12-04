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
    static inline const juce::Identifier customIrProp { "cabIr" }, presetNameID { "presetName" }, captureProp { "capture" };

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
    int getDeviceViewWidth() const override            { return 900; }
    std::unique_ptr<juce::Component> createDeviceView() override;
    std::unique_ptr<juce::Component> createWindowView() override;
    juce::Point<int> getWindowViewSize() const override    { return { 980, 600 }; }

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

    //==============================================================================
    /** Plays a .nam capture (copied into the project): switches to the capture model, and to no
        cabinet if the capture has its own (or to a cabinet if it doesn't), as one undoable step. */
    void loadCapture (const juce::File& file)
    {
        auto f = importFileHook ? importFileHook (file) : file;
        juce::String path = f.getFullPathName();

        if (auto editFile = edit.editFileRetriever ? edit.editFileRetriever() : juce::File(); editFile != juce::File())
            if (f.isAChildOf (editFile.getParentDirectory()))
                path = f.getRelativePathFrom (editFile.getParentDirectory());

        auto& um = edit.getUndoManager();
        um.beginNewTransaction ("Load capture");
        if (currentModel() != AmpCore::capture)
            applySettings (AmpCore::homePreset (AmpCore::capture), &um);
        state.setProperty (captureProp, path, &um);
        state.removeProperty (presetNameID, nullptr);
        rebuildCaptureIfNeeded (false);

        const bool hasCab = captureIncludesCab.load();
        if (hasCab && currentCab() != cabOff)
            setValue (cab, (float) cabOff);
        else if (! hasCab && currentCab() == cabOff)
            setValue (cab, (float) AmpCore::info (AmpCore::capture).cab);
    }

    /** The capture's name (from the file, or the file's name), empty with none. */
    juce::String getCaptureName() const
    {
        const juce::ScopedLock sl (captureLock);
        return captureName;
    }

    /** Why the capture couldn't be played (missing, or not a capture), empty when it's fine. */
    juce::String getCaptureProblem() const
    {
        const juce::ScopedLock sl (captureLock);
        return captureProblem;
    }

    /** The current cabinet IR (left channel), for display and tests. */
    std::vector<float> getCurrentIr() const
    {
        const juce::ScopedLock sl (irLock);
        return currentIrL;
    }

    /** Builds one of the built-in cabinet impulse responses. */
    static std::vector<float> makeCabIr (Cab c, float micPos, double sr)     { return AmpCore::makeCabIr (c, micPos, sr); }

    bool playsOnEngine() const override                     { return false; }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        // (The engine can do this while audio is still running through the device)
        const juce::SpinLock::ScopedLockType dspGuard (dspLock);
        rate = info.sampleRate;
        pushParams();
        core.prepare (rate, juce::jmax (64, info.blockSizeSamples));
        rebuildIrIfNeeded (true);
        rebuildCaptureIfNeeded (true);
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

    void timerCallback() override
    {
        rebuildIrIfNeeded (false);
        rebuildCaptureIfNeeded (false);
        core.tidyCapture();
    }

    // The capture: loaded here (off the audio thread) whenever its file, the rate or the block size changes
    struct CaptureKey
    {
        juce::String file;
        int rateHz = 0, block = 0;
        bool operator== (const CaptureKey& o) const     { return file == o.file && rateHz == o.rateHz && block == o.block; }
    };
    CaptureKey builtCapture;
    juce::CriticalSection captureLock;
    juce::String captureName, captureProblem;
    std::atomic<bool> captureIncludesCab { false };

    void rebuildCaptureIfNeeded (bool immediate)
    {
        CaptureKey key { state.getProperty (captureProp).toString(), juce::roundToInt (rate), core.blockSize() };
        if (key == builtCapture && ! immediate)
            return;
        builtCapture = key;

        std::unique_ptr<amp::Capture> loaded;
        juce::String name, problem;
        if (key.file.isNotEmpty())
        {
            auto file = edit.filePathResolver ? edit.filePathResolver (key.file) : juce::File (key.file);
            if (! file.existsAsFile())
            {
                name = file.getFileNameWithoutExtension();
                problem = "missing";
            }
            else
            {
                std::string error;
                loaded = amp::Capture::load (file.getFullPathName().toStdString(), rate, core.blockSize(), error);
                if (loaded != nullptr)
                {
                    name = juce::String::fromUTF8 (loaded->name.c_str());
                    captureIncludesCab = loaded->includesCabinet();
                }
                else
                {
                    name = file.getFileNameWithoutExtension();
                    problem = "can't be played";
                    DBG (error);
                }
            }
        }

        {
            const juce::ScopedLock sl (captureLock);
            captureName = name;
            captureProblem = problem;
        }

        if (immediate) core.setCaptureNow (std::move (loaded));
        else           core.setCapture (std::move (loaded));
    }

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
/** The pieces of the Amp's panel: the same vocabulary as the mixer and EQ (one ink for knobs and
    switches, an LED screen for what the amp is doing). */
namespace AmpUI
{
    /** A capsule button with a chevron that opens a menu (model, preset, cabinet). */
    struct Pill : public juce::Button
    {
        explicit Pill (const juce::String& name) : juce::Button (name) {}
        bool placeholder = false;

        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (Theme::lift (Colours::panelLight, down ? 0.15f : over ? 0.07f : 0.0f));
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (placeholder ? Colours::textDim : Colours::text);
            g.setFont (juce::FontOptions (12.0f));
            g.drawText (getButtonText(), r.reduced (r.getHeight() * 0.5f, 0.0f).withTrimmedRight (14.0f).toNearestInt(),
                        juce::Justification::centredLeft, true);

            const float cx = r.getRight() - r.getHeight() * 0.6f, cy = r.getCentreY();
            juce::Path p;
            p.startNewSubPath (cx - 3.5f, cy - 1.75f);
            p.lineTo (cx, cy + 1.75f);
            p.lineTo (cx + 3.5f, cy - 1.75f);
            g.setColour (Colours::textDim);
            g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    };

    /** An on/off switch as a capsule that fills with ink when it's on (Bright, Deep, Edge). */
    class Toggle : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        Toggle (te::AutomatableParameter& p, const juce::String& text) : param (&p), label (text)
        {
            setTitle (text);
            setRepaintsOnMouseActivity (true);
            timer.startTimerHz (10);
        }

        void paint (juce::Graphics& g) override
        {
            const bool on = param->getCurrentValue() > 0.5f;
            auto r = getLocalBounds().toFloat();
            g.setColour (on ? Colours::text : Theme::lift (Colours::panelLight, isMouseOver() ? 0.07f : 0.0f));
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (on ? Colours::textInverse : Colours::text);
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (label, r.toNearestInt(), juce::Justification::centred);
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            param->parameterChangeGestureBegin();
            param->setParameter (param->getCurrentValue() > 0.5f ? 0.0f : 1.0f, juce::sendNotification);
            param->parameterChangeGestureEnd();
            repaint();
        }

    private:
        te::AutomatableParameter::Ptr param;
        juce::String label;
        bool last = false;
        te::LambdaTimer timer { [this] { bool v = param->getCurrentValue() > 0.5f; if (v != last) { last = v; repaint(); } } };
    };

    /** One of a few positions (Normal / Vibrato, the mid frequency, the chorus), as a segmented switch. */
    class Segment : public juce::Component
    {
    public:
        Segment (te::AutomatableParameter& p, juce::StringArray options) : param (&p), names (std::move (options))
        {
            setTitle (p.getParameterName());
            timer.startTimerHz (10);
        }

        int idealWidth (int cell) const     { return names.size() * cell + 4; }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (Colours::panelLight);
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            const auto w = (r.getWidth() - 4.0f) / (float) names.size();
            const int current = juce::roundToInt (param->getCurrentValue());

            for (int i = 0; i < names.size(); ++i)
            {
                auto cell = juce::Rectangle<float> (r.getX() + 2.0f + w * (float) i, r.getY() + 2.0f, w, r.getHeight() - 4.0f);
                if (i == current)
                {
                    g.setColour (Colours::text);
                    g.fillRoundedRectangle (cell, cell.getHeight() * 0.5f);
                }
                g.setColour (i == current ? Colours::textInverse : Colours::textDim);
                g.setFont (juce::FontOptions (10.5f));
                g.drawText (names[i], cell.toNearestInt(), juce::Justification::centred);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            const int i = juce::jlimit (0, names.size() - 1, (e.x - 2) * names.size() / juce::jmax (1, getWidth() - 4));
            param->parameterChangeGestureBegin();
            param->setParameter ((float) i, juce::sendNotification);
            param->parameterChangeGestureEnd();
            repaint();
        }

    private:
        te::AutomatableParameter::Ptr param;
        juce::StringArray names;
        int last = -1;
        te::LambdaTimer timer { [this] { auto v = juce::roundToInt (param->getCurrentValue()); if (v != last) { last = v; repaint(); } } };
    };

    /** A small knob with its name and value beside it (the cabinet row in the device chain). */
    class SmallKnob : public juce::Component
    {
    public:
        SmallKnob (te::AutomatableParameter& p, const juce::String& text) : slider (p, juce::Slider::RotaryHorizontalVerticalDrag), param (&p), label (text)
        {
            slider.setColour (juce::Slider::rotarySliderFillColourId, Colours::text);
            slider.setPopupDisplayEnabled (false, false, nullptr);
            slider.onValueChange = [this] { repaint(); };
            addAndMakeVisible (slider);
            timer.startTimerHz (10);
        }

        void resized() override     { slider.setBounds (getLocalBounds().removeFromLeft (getHeight())); }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().withTrimmedLeft (getHeight() + 6);
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (10.5f));
            g.drawText (label, r.removeFromTop (getHeight() / 2), juce::Justification::bottomLeft);
            g.setColour (Colours::text);
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (param->getCurrentValueAsString(), r, juce::Justification::topLeft);
        }

    private:
        ParameterSlider slider;
        te::AutomatableParameter::Ptr param;
        juce::String label, last;
        te::LambdaTimer timer { [this] { auto v = param->getCurrentValueAsString(); if (v != last) { last = v; repaint(); } } };
    };

    /** A model in the model menu: its name, and a few words on how it sounds. */
    class ModelItem : public juce::PopupMenu::CustomComponent
    {
    public:
        ModelItem (int m, bool current) : model (m), isCurrent (current) {}

        void getIdealSize (int& w, int& h) override     { w = 300; h = 40; }

        void paint (juce::Graphics& g) override
        {
            const bool hi = isItemHighlighted();
            auto r = getLocalBounds().reduced (4, 1);
            if (hi)
            {
                g.setColour (findColour (juce::PopupMenu::highlightedBackgroundColourId));
                g.fillRoundedRectangle (r.toFloat(), 8.0f);
            }

            auto text = r.reduced (12, 4);
            const auto& info = AmpCore::info (model);
            const auto ink = hi ? findColour (juce::PopupMenu::highlightedTextColourId) : Colours::text;

            if (isCurrent)
            {
                g.setColour (ink);
                g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ (float) text.getX() + 2.5f, (float) text.getY() + 8.0f }));
            }

            text.removeFromLeft (14);
            g.setColour (ink);
            g.setFont (juce::FontOptions (12.5f));
            g.drawText (info.name, text.removeFromTop (16), juce::Justification::centredLeft, true);
            g.setColour (ink.withAlpha (0.65f));
            g.setFont (juce::FontOptions (10.5f));
            g.drawText (info.tagline, text, juce::Justification::centredLeft, true);
        }

    private:
        int model;
        bool isCurrent;
    };

    inline juce::String shortPresetName (const juce::String& full)
    {
        const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
        return full.contains (dot) ? full.fromLastOccurrenceOf (dot, false, false) : full;
    }
}

//==============================================================================
/**
    The Amp's LED screen: the model and a few words on how it sounds (a knob being turned takes
    over with its name and value), the speaker with the mic in front of it (drag the mic between
    the centre of the cone and its edge), and the levels in and out, with the gate's threshold
    marked on the way in. Drop an impulse response file on it to use your own cabinet.
*/
class AmpScreen : public juce::Component, public juce::SettableTooltipClient
{
public:
    AmpScreen (AmpDevice& d, bool isLarge) : amp (d), large (isLarge)
    {
        setTitle ("Amp screen");
        setTooltip ("Drag the mic across the speaker. Drop an impulse response file here to use your own cabinet, "
                    "or a .nam capture to play it.");
    }

    void setLevels (float inDb, float outDb)    { in = inDb; out = outDb; repaint (meterArea.toNearestInt().expanded (2)); }
    void setReadout (const juce::String& s)     { if (s != readout) { readout = s; repaint(); } }
    void setDragOver (bool b)                   { if (b != dragOver) { dragOver = b; repaint(); } }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Led::screen());
        g.fillRoundedRectangle (r, 8.0f);
        if (dragOver)
        {
            g.setColour (Led::ink().withAlpha (0.6f));
            g.drawRoundedRectangle (r.reduced (1.0f), 8.0f, 1.5f);
        }

        const auto m = amp.currentModel();
        const auto& info = AmpCore::info (m);
        auto inner = r.reduced (large ? 16.0f : 12.0f, large ? 14.0f : 10.0f);

        // Levels along the bottom (of the text column, in the window)
        auto text = large ? inner.removeFromLeft (inner.getWidth() * 0.46f) : inner;
        meterArea = text.removeFromBottom (24.0f);
        paintMeters (g, meterArea);
        text.removeFromBottom (6.0f);

        if (large)
        {
            g.setColour (Led::ink());
            g.setFont (juce::FontOptions (22.0f));
            g.drawText (readout.isNotEmpty() ? readout : juce::String (info.name), text.removeFromTop (30.0f).toNearestInt(), juce::Justification::centredLeft, true);
            text.removeFromTop (6.0f);
            g.setColour (Led::ink().withAlpha (0.7f));
            g.setFont (juce::FontOptions (11.5f));
            if (m == AmpCore::capture)
                paintCaptureLines (g, text, 13.0f);
            else
                g.drawFittedText (info.character, text.removeFromTop (64.0f).toNearestInt(), juce::Justification::topLeft, 4, 1.0f);
            speakerArea = inner;
        }
        else
        {
            g.setColour (Led::ink().withAlpha (0.55f));
            g.setFont (juce::FontOptions (8.5f, juce::Font::bold).withKerningFactor (0.1f));
            g.drawText (juce::String (info.name).toUpperCase(), text.removeFromTop (12.0f).toNearestInt(), juce::Justification::centredLeft, true);
            text.removeFromTop (4.0f);

            if (readout.isNotEmpty())
            {
                g.setColour (Led::ink());
                g.setFont (juce::FontOptions (12.0f));
                g.drawText (readout, text.removeFromTop (16.0f).toNearestInt(), juce::Justification::centredLeft, true);
            }
            else
            {
                g.setColour (Led::ink().withAlpha (0.7f));
                g.setFont (juce::FontOptions (9.5f));
                const float lines = text.getHeight() > 150.0f ? 4.0f : text.getHeight() > 95.0f ? 3.0f : 2.0f;
                if (m == AmpCore::capture)
                    paintCaptureLines (g, text, 11.0f);
                else
                    g.drawFittedText (info.character, text.removeFromTop (lines * 13.0f).toNearestInt(), juce::Justification::topLeft, (int) lines, 1.0f);
            }

            text.removeFromTop (4.0f);
            speakerArea = text;
        }

        paintSpeaker (g);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! micHit (e.position))
            return;
        dragging = true;
        amp.mic.param().parameterChangeGestureBegin();
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragging || radius <= 0.0f)
            return;
        const float v = juce::jlimit (0.0f, 1.0f, std::abs (e.position.x - centre.x) / (radius * 0.88f));
        amp.mic.param().setParameter (v * 100.0f, juce::sendNotification);
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragging)
            amp.mic.param().parameterChangeGestureEnd();
        dragging = false;
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (micHit (e.position) ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    }

private:
    AmpDevice& amp;
    const bool large;
    float in = -100.0f, out = -100.0f;
    juce::String readout;
    bool dragOver = false, dragging = false;
    juce::Rectangle<float> meterArea, speakerArea;
    juce::Point<float> centre;
    float radius = 0.0f;

    /** The capture model's text: which capture (or how to get one), and the credit to the library that plays it. */
    void paintCaptureLines (juce::Graphics& g, juce::Rectangle<float>& text, float lineHeight)
    {
        auto name = amp.getCaptureName();
        auto problem = amp.getCaptureProblem();
        const auto first = name.isEmpty() ? juce::String ("Drop a .nam capture here, or choose one from the model menu")
                                          : name + (problem.isNotEmpty() ? " (" + problem + ")" : juce::String());
        g.setColour (Led::ink().withAlpha (0.85f));
        g.drawFittedText (first, text.removeFromTop (lineHeight * 2.0f).toNearestInt(), juce::Justification::topLeft, 2, 1.0f);
        text.removeFromTop (2.0f);
        g.setColour (Led::ink().withAlpha (0.55f));
        g.setFont (juce::FontOptions (lineHeight * 0.78f, juce::Font::bold).withKerningFactor (0.08f));
        g.drawText ("PLAYED BY NEURAL AMP MODELER", text.removeFromTop (lineHeight).toNearestInt(), juce::Justification::centredLeft, true);
    }

    bool hasSpeaker() const
    {
        const auto c = amp.currentCab();
        return c != AmpDevice::cabOff && c != AmpDevice::cabCustom;
    }

    bool micHit (juce::Point<float> p) const
    {
        return hasSpeaker() && radius > 0.0f && p.getDistanceFrom (centre) < radius + 6.0f;
    }

    juce::String cabText() const
    {
        const auto c = amp.currentCab();
        if (c == AmpDevice::cabOff) return "No cabinet";
        if (c == AmpDevice::cabCustom)
        {
            auto name = amp.getCustomIrName();
            return name.isEmpty() ? juce::String ("Drop an impulse response here") : name + (amp.isCustomIrMissing() ? " (missing)" : "");
        }
        return AmpCore::cabName (c);
    }

    void paintSpeaker (juce::Graphics& g)
    {
        auto area = speakerArea;
        auto caption = area.removeFromBottom (large ? 18.0f : 0.0f);
        radius = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f - 2.0f;
        radius = juce::jmin (radius, large ? 86.0f : 46.0f);
        centre = area.getCentre();

        if (large)
        {
            g.setColour (Led::ink().withAlpha (0.42f));
            g.setFont (juce::FontOptions (8.5f, juce::Font::bold).withKerningFactor (0.1f));
            auto text = cabText().toUpperCase();
            if (hasSpeaker()) text << juce::String::fromUTF8 ("  \xc2\xb7  MIC ") << juce::roundToInt (amp.mic.get()) << " %";
            g.drawText (text, caption.toNearestInt(), juce::Justification::centred, true);
        }

        if (radius < 8.0f)
            return;

        if (! hasSpeaker())
        {
            // No speaker to put a mic in front of: a dashed outline, and what's there instead
            juce::Path ring;
            ring.addEllipse (juce::Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (centre));
            juce::Path dashed;
            const float dashes[] = { 3.0f, 4.0f };
            juce::PathStrokeType (1.0f).createDashedStroke (dashed, ring, dashes, 2);
            g.setColour (Led::ink().withAlpha (0.3f));
            g.fillPath (dashed);
            if (! large)
            {
                g.setColour (Led::ink().withAlpha (0.55f));
                g.setFont (juce::FontOptions (9.5f));
                g.drawFittedText (cabText(), juce::Rectangle<float> (radius * 1.7f, radius).withCentre (centre).toNearestInt(), juce::Justification::centred, 2);
            }
            return;
        }

        auto ring = [this] (float k) { return juce::Rectangle<float> (radius * 2.0f * k, radius * 2.0f * k).withCentre (centre); };
        g.setColour (Led::ink().withAlpha (0.42f));
        g.drawEllipse (ring (1.0f), 1.0f);
        g.setColour (Led::ink().withAlpha (0.2f));
        g.drawEllipse (ring (0.88f), 0.75f);
        g.setColour (Led::ink().withAlpha (0.04f));
        g.fillEllipse (ring (0.66f));
        g.setColour (Led::ink().withAlpha (0.2f));
        g.drawEllipse (ring (0.66f), 0.75f);
        g.setColour (Led::ink().withAlpha (0.12f));
        g.fillEllipse (ring (0.28f));
        g.setColour (Led::ink().withAlpha (0.42f));
        g.drawEllipse (ring (0.28f), 0.75f);

        const juce::Point<float> mic { centre.x + radius * 0.88f * amp.mic.get() / 100.0f, centre.y };
        g.setColour (Led::ink().withAlpha (0.35f));
        g.drawEllipse (juce::Rectangle<float> (16.0f, 16.0f).withCentre (mic), 1.0f);
        g.setColour (Led::ink());
        g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre (mic));
    }

    void paintMeters (juce::Graphics& g, juce::Rectangle<float> area)
    {
        auto toX = [] (float db, juce::Rectangle<float> bar) { return bar.getX() + bar.getWidth() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); };
        const float gateDb = amp.gate.get();

        for (int i = 0; i < 2; ++i)
        {
            auto row = area.removeFromTop (12.0f);
            g.setColour (Led::ink().withAlpha (0.42f));
            g.setFont (juce::FontOptions (7.5f, juce::Font::bold).withKerningFactor (0.08f));
            g.drawText (i == 0 ? "IN" : "OUT", row.removeFromLeft (28.0f).toNearestInt(), juce::Justification::centredLeft);
            auto bar = row.withSizeKeepingCentre (row.getWidth(), 3.0f);
            g.setColour (Led::faint());
            g.fillRoundedRectangle (bar, 1.5f);
            g.setColour (Led::ink().withAlpha (0.85f));
            g.fillRoundedRectangle (bar.withRight (toX (i == 0 ? in : out, bar)), 1.5f);

            if (i == 0 && gateDb > -79.9f)
            {
                g.setColour (Led::ink().withAlpha (0.6f));
                g.fillRect (juce::Rectangle<float> (1.0f, 9.0f).withCentre ({ toX (gateDb, bar), bar.getCentreY() }));
            }
        }
    }
};

//==============================================================================
/**
    The Amp, in the device chain and in its own window: the model and its presets across the
    top, the LED screen, the model's own front panel (its switches above its knobs, named and
    numbered as on the amp), then the cabinet with its mic, the room and the gate, and the output.
*/
class AmpView : public juce::Component,
                public juce::FileDragAndDropTarget,
                public juce::DragAndDropTarget,
                private juce::Timer
{
public:
    /** `inWindow`: the roomier layout for the device's own window. */
    AmpView (AmpDevice& d, bool inWindow = false)
        : amp (d), large (inWindow), screen (d, inWindow), output (d.output.param(), "Output", Colours::text)
    {
        modelPill.setTooltip ("Amp model");
        modelPill.onClick = [this] { showModelMenu(); };
        presetPill.setTooltip ("Presets");
        presetPill.onClick = [this] { showPresetMenu(); };
        cabPill.setTooltip ("Cabinet");
        cabPill.onClick = [this] { showCabMenu(); };

        for (auto* b : { &previous, &next })
        {
            b->setColour (juce::TextButton::buttonColourId, Colours::panelLight);
            b->setColour (juce::TextButton::textColourOffId, Colours::textDim);
            addAndMakeVisible (b);
        }
        previous.setTooltip ("Previous preset");
        next.setTooltip ("Next preset");
        previous.onClick = [this] { step (-1); };
        next.onClick = [this] { step (1); };

        for (auto* c : std::initializer_list<juce::Component*> { &modelPill, &presetPill, &cabPill, &screen, &output })
            addAndMakeVisible (c);

        if (large)
        {
            for (auto& [p, label] : { std::pair { &d.mic, "Mic" }, std::pair { &d.room, "Room" }, std::pair { &d.gate, "Gate" } })
                addAndMakeVisible (cabKnobs.add (new DeviceUI::Knob (p->param(), label, Colours::text)));
        }
        else
        {
            for (auto& [p, label] : { std::pair { &d.mic, "Mic" }, std::pair { &d.room, "Room" }, std::pair { &d.gate, "Gate" } })
                addAndMakeVisible (smallKnobs.add (new AmpUI::SmallKnob (p->param(), label)));
        }

        rebuildControls();
        updateText();
        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (large ? 11.0f : 10.5f));
        for (auto& [area, text] : captions)
            g.drawText (text, area, juce::Justification::centredLeft);

        g.setColour (Theme::lift (Colours::panelLight, 0.0f));
        if (! sectionLine.isEmpty()) g.fillRect (sectionLine);
        if (! divider.isEmpty()) g.fillRect (divider);
    }

    void resized() override
    {
        captions.clear();
        sectionLine = divider = {};
        if (large) layoutWindow(); else layoutChain();
    }

    // Impulse response files dragged from the Finder
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        return files.size() == 1 && juce::File (files[0]).hasFileExtension ("wav;aif;aiff;flac;nam");
    }
    void fileDragEnter (const juce::StringArray&, int, int) override    { screen.setDragOver (true); }
    void fileDragExit (const juce::StringArray&) override               { screen.setDragOver (false); }
    void filesDropped (const juce::StringArray& files, int, int) override
    {
        screen.setDragOver (false);
        load (juce::File (files[0]));
    }

    // ... and from Elsewhere's browser
    bool isInterestedInDragSource (const SourceDetails& d) override     { return fileFrom (d).existsAsFile(); }
    void itemDragEnter (const SourceDetails&) override                  { screen.setDragOver (true); }
    void itemDragExit (const SourceDetails&) override                   { screen.setDragOver (false); }
    void itemDropped (const SourceDetails& d) override
    {
        screen.setDragOver (false);
        load (fileFrom (d));
    }

    /** A capture plays as the capture model; anything else is a cabinet impulse response. */
    void load (const juce::File& f)
    {
        if (f.hasFileExtension ("nam")) amp.loadCapture (f);
        else                            amp.loadCustomIr (f);
    }

private:
    struct Watched { te::AutomatableParameter* param; juce::String label; juce::String last; };

    AmpDevice& amp;
    const bool large;
    AmpUI::Pill modelPill { "Model" }, presetPill { "Presets" }, cabPill { "Cabinet" };
    juce::TextButton previous { juce::String::fromUTF8 ("\xe2\x80\xb9") }, next { juce::String::fromUTF8 ("\xe2\x80\xba") };
    AmpScreen screen;
    DeviceUI::Knob output;
    juce::OwnedArray<DeviceUI::Knob> knobs, cabKnobs;
    juce::OwnedArray<AmpUI::SmallKnob> smallKnobs;
    juce::OwnedArray<juce::Component> switches;
    juce::StringArray switchCaptions;
    std::vector<int> switchWidths;
    int gapBefore = -1;             // the knob a section starts at (the reverb and tremolo, the effects)
    std::vector<std::pair<juce::Rectangle<int>, juce::String>> captions;
    juce::Rectangle<int> sectionLine, divider;
    std::vector<Watched> watched;
    juce::String readout;
    double readoutUntil = 0.0;
    int builtModel = -1;
    std::unique_ptr<juce::FileChooser> chooser;
    float inDb = -100.0f, outDb = -100.0f;

    static juce::File fileFrom (const SourceDetails& d)
    {
        juce::File f;
        if (auto ft = dynamic_cast<juce::FileTreeComponent*> (d.sourceComponent.get()))
            f = ft->getSelectedFile();
        return f.hasFileExtension ("wav;aif;aiff;flac;nam") ? f : juce::File();
    }

    /** The current model's front panel: its switches, then its knobs, as the model names them. */
    void rebuildControls()
    {
        builtModel = amp.currentModel();
        knobs.clear();
        switches.clear();
        switchCaptions.clear();
        switchWidths.clear();
        gapBefore = -1;
        watched.clear();

        for (auto& c : AmpCore::info (builtModel).controls)
        {
            auto* p = amp.findParam (c.id);
            if (p == nullptr)
                continue;

            auto& ap = p->param();
            watched.push_back ({ &ap, c.label, ap.getCurrentValueAsString() });

            if (c.kind == AmpCore::Control::knob)
            {
                const auto id = juce::String (c.id);
                if (gapBefore < 0 && knobs.size() > 0 && (id == "reverb" || id == "distortion"))
                    gapBefore = knobs.size();
                addAndMakeVisible (knobs.add (new DeviceUI::Knob (ap, c.label, Colours::text)));
            }
            else
            {
                juce::StringArray names;
                for (auto* n : c.choices) names.add (n);

                // A switch with a name of its own on (Bright, Deep) is a capsule; one choosing between
                // positions (Normal / Vibrato, the mid frequency) is a segmented switch with its name beside it
                const bool onOff = c.kind == AmpCore::Control::toggle && names[0] == "Off";
                if (onOff)
                {
                    auto* t = new AmpUI::Toggle (ap, c.label);
                    switches.add (t);
                    switchCaptions.add ({});
                    switchWidths.push_back (large ? 72 : 64);
                    addAndMakeVisible (t);
                }
                else
                {
                    auto* s = new AmpUI::Segment (ap, names);
                    switches.add (s);
                    switchCaptions.add (c.label);
                    int cell = 0;
                    for (auto& n : names) cell = juce::jmax (cell, n.length() * 7 + 18);
                    switchWidths.push_back (s->idealWidth (juce::jmax (large ? 44 : 38, cell)));
                    addAndMakeVisible (s);
                }
            }
        }

        for (auto& [p, label] : { std::pair { &amp.cab, "Cabinet" }, std::pair { &amp.mic, "Mic" }, std::pair { &amp.room, "Room" },
                                  std::pair { &amp.gate, "Gate" }, std::pair { &amp.output, "Output" } })
            watched.push_back ({ &p->param(), label, p->param().getCurrentValueAsString() });

        resized();
        repaint();
    }

    void updateText()
    {
        modelPill.setButtonText (AmpCore::info (amp.currentModel()).name);

        auto preset = AmpUI::shortPresetName (amp.getPresetName());
        presetPill.placeholder = preset.isEmpty();
        presetPill.setButtonText (preset.isNotEmpty() ? preset : juce::String ("Presets"));

        const auto c = amp.currentCab();
        auto cabText = c == AmpDevice::cabOff ? juce::String ("No cabinet")
                     : c == AmpDevice::cabCustom ? (amp.getCustomIrName().isNotEmpty() ? amp.getCustomIrName() : juce::String ("Your impulse response"))
                     : juce::String (AmpCore::cabName (c));
        cabPill.setButtonText (cabText);
        repaint();
    }

    void layoutSwitches (juce::Rectangle<int> row)
    {
        for (int i = 0; i < switches.size(); ++i)
        {
            if (switchCaptions[i].isNotEmpty())
            {
                const int cw = juce::roundToInt (juce::GlyphArrangement::getStringWidth (juce::FontOptions (large ? 11.0f : 10.5f), switchCaptions[i])) + 8;
                captions.push_back ({ row.removeFromLeft (cw), switchCaptions[i] });
            }
            switches[i]->setBounds (row.removeFromLeft (switchWidths[(size_t) i]));
            row.removeFromLeft (large ? 14 : 10);
        }
    }

    void layoutKnobs (juce::Rectangle<int> row, int maxWidth)
    {
        const int n = knobs.size();
        if (n == 0)
            return;

        const int gap = gapBefore > 0 ? (large ? 24 : 16) : 0;
        const int w = juce::jmin (maxWidth, (row.getWidth() - gap) / n);
        auto x = row.getX() + (row.getWidth() - gap - w * n) / 2;

        for (int i = 0; i < n; ++i)
        {
            if (i == gapBefore)
            {
                sectionLine = { x + gap / 2, row.getY() + row.getHeight() / 5, 1, row.getHeight() * 3 / 5 };
                x += gap;
            }
            knobs[i]->setBounds (x, row.getY(), w, row.getHeight());
            x += w;
        }
    }

    void layoutTop (juce::Rectangle<int> top, int modelWidth, int presetWidth)
    {
        modelPill.setBounds (top.removeFromLeft (modelWidth));
        top.removeFromLeft (8);
        auto bar = top.removeFromLeft (presetWidth + 2 * top.getHeight() + 12);
        next.setBounds (bar.removeFromRight (bar.getHeight()));
        bar.removeFromRight (4);
        previous.setBounds (bar.removeFromRight (bar.getHeight()));
        bar.removeFromRight (8);
        presetPill.setBounds (bar);
    }

    /** In the device chain: the screen at the left, the output at the right, the rest between. */
    void layoutChain()
    {
        auto r = getLocalBounds();
        screen.setBounds (r.removeFromLeft (220));
        r.removeFromLeft (14);
        auto side = r.removeFromRight (84);
        r.removeFromRight (8);
        output.setBounds (side.withSizeKeepingCentre (side.getWidth(), juce::jmin (side.getHeight(), 96)));

        layoutTop (r.removeFromTop (26), juce::jmin (210, r.getWidth() / 2 - 40), juce::jmin (150, r.getWidth() / 3));
        r.removeFromTop (8);

        auto bottom = r.removeFromBottom (30);
        r.removeFromBottom (8);
        cabPill.setBounds (bottom.removeFromLeft (150).withSizeKeepingCentre (150, 26));
        bottom.removeFromLeft (20);
        for (auto* k : smallKnobs)
            k->setBounds (bottom.removeFromLeft (juce::jmin (104, bottom.getWidth() / 3)));

        if (! switches.isEmpty())
        {
            layoutSwitches (r.removeFromTop (24));
            r.removeFromTop (6);
        }
        layoutKnobs (r, 80);
    }

    /** In its own window: the screen across the top, the front panel, then the cabinet row. */
    void layoutWindow()
    {
        auto r = getLocalBounds();
        layoutTop (r.removeFromTop (28), 250, 190);
        r.removeFromTop (12);
        screen.setBounds (r.removeFromTop (juce::jlimit (150, 240, r.getHeight() * 2 / 5)));
        r.removeFromTop (16);

        auto bottom = r.removeFromBottom (96);
        divider = r.removeFromBottom (14).withHeight (1).translated (0, 6);
        auto cabArea = bottom.removeFromLeft (200).reduced (0, 8);
        captions.push_back ({ cabArea.removeFromTop (18), "Cabinet" });
        cabPill.setBounds (cabArea.removeFromTop (30).withWidth (190));
        bottom.removeFromLeft (24);
        for (auto* k : cabKnobs)
            k->setBounds (bottom.removeFromLeft (92).withSizeKeepingCentre (92, juce::jmin (bottom.getHeight(), 84)));

        if (! switches.isEmpty())
        {
            layoutSwitches (r.removeFromTop (28).withTrimmedLeft (8));
            r.removeFromTop (8);
        }
        r = r.withSizeKeepingCentre (r.getWidth(), juce::jmin (r.getHeight(), 116));
        auto side = r.removeFromRight (120);
        output.setBounds (side);
        layoutKnobs (r, 104);
    }

    //==============================================================================
    void showModelMenu()
    {
        juce::PopupMenu m;
        const int current = amp.currentModel();
        bool earlierHeader = false;

        for (auto model : AmpCore::menuOrder())
        {
            if (AmpCore::info (model).earlier)
            {
                if (! earlierHeader) { m.addSeparator(); m.addSectionHeader ("Earlier models"); earlierHeader = true; }
                m.addItem (AmpCore::info (model).name, true, model == current, [this, model] { amp.selectModel (model); });
                continue;
            }

            juce::PopupMenu::Item item;
            item.itemID = 1000 + (int) model;
            item.customComponent = new AmpUI::ModelItem (model, model == current);
            if (model == AmpCore::capture)
                item.action = [this] { if (amp.getCaptureName().isEmpty()) chooseCapture(); else amp.selectModel (AmpCore::capture); };
            else
                item.action = [this, model] { amp.selectModel (model); };
            m.addItem (std::move (item));

            if (model == AmpCore::capture)
                m.addItem (amp.getCaptureName().isEmpty() ? "Choose a capture..." : "Another capture...", [this] { chooseCapture(); });
        }

        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&modelPill));
    }

    std::vector<const AmpCore::Preset*> presetsOf (int model) const
    {
        std::vector<const AmpCore::Preset*> list;
        for (auto& p : AmpCore::presets())
            if (p.model == model) list.push_back (&p);
        return list;
    }

    void showPresetMenu()
    {
        juce::PopupMenu m;
        const int current = amp.currentModel();
        const auto name = amp.getPresetName();

        auto addPresets = [&] (juce::PopupMenu& menu, int model)
        {
            for (auto* p : presetsOf (model))
                menu.addItem (p->name, true, AmpDevice::getPresetFullName (*p) == name, [this, p] { amp.loadPreset (*p); });
        };

        if (! presetsOf (current).empty())
        {
            m.addSectionHeader (AmpCore::info (current).name);
            addPresets (m, current);
            m.addSeparator();
        }

        juce::PopupMenu others;
        for (auto model : AmpCore::menuOrder())
            if (model != current && ! presetsOf (model).empty())
            {
                juce::PopupMenu sub;
                addPresets (sub, model);
                others.addSubMenu (AmpCore::info (model).name, sub);
            }
        m.addSubMenu ("Other models", others);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetPill));
    }

    /** Steps through the model's presets (all of them, on a model with none of its own). */
    void step (int delta)
    {
        auto list = presetsOf (amp.currentModel());
        if (list.empty())
            for (auto& p : AmpCore::presets()) list.push_back (&p);

        const auto name = amp.getPresetName();
        const int n = (int) list.size();
        int at = -1;
        for (int i = 0; i < n; ++i)
            if (AmpDevice::getPresetFullName (*list[(size_t) i]) == name) at = i;

        const int to = at < 0 ? (delta > 0 ? 0 : n - 1) : (at + delta + n) % n;
        amp.loadPreset (*list[(size_t) to]);
    }

    void showCabMenu()
    {
        juce::PopupMenu m;
        const int current = amp.currentCab();
        const int own = AmpCore::info (amp.currentModel()).cab;

        auto setCab = [this] (int c)
        {
            auto& p = amp.cab.param();
            p.parameterChangeGestureBegin();
            p.setParameter ((float) c, juce::sendNotification);
            p.parameterChangeGestureEnd();
        };

        // The model's own cabinet first, then the others
        m.addItem (juce::String (AmpCore::cabName (own)), true, current == own, [setCab, own] { setCab (own); });
        m.addSeparator();
        for (int c = 0; c < AmpDevice::numCabs; ++c)
            if (c != own && c != AmpDevice::cabOff && c != AmpDevice::cabCustom)
                m.addItem (AmpCore::cabName (c), true, current == c, [setCab, c] { setCab (c); });

        m.addSeparator();
        m.addItem ("No cabinet", true, current == AmpDevice::cabOff, [setCab] { setCab (AmpDevice::cabOff); });
        if (amp.getCustomIrName().isNotEmpty())
            m.addItem (amp.getCustomIrName(), true, current == AmpDevice::cabCustom, [setCab] { setCab (AmpDevice::cabCustom); });
        m.addItem ("Your impulse response...", [this] { chooseIr(); });
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&cabPill));
    }

    void chooseCapture()
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a capture", juce::File(), "*.nam");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [sp = SafePointer<AmpView> (this)] (const juce::FileChooser& fc)
                              {
                                  if (sp != nullptr && fc.getResult().existsAsFile())
                                      sp->amp.loadCapture (fc.getResult());
                              });
    }

    void chooseIr()
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a cabinet impulse response", juce::File(), "*.wav;*.aif;*.aiff;*.flac");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [sp = SafePointer<AmpView> (this)] (const juce::FileChooser& fc)
                              {
                                  if (sp != nullptr && fc.getResult().existsAsFile())
                                      sp->amp.loadCustomIr (fc.getResult());
                              });
    }

    void timerCallback() override
    {
        inDb = juce::jmax (juce::Decibels::gainToDecibels (amp.takeInputPeak(), -100.0f), inDb - 1.5f);
        outDb = juce::jmax (juce::Decibels::gainToDecibels (amp.takeOutputPeak(), -100.0f), outDb - 1.5f);
        screen.setLevels (inDb, outDb);

        if (amp.currentModel() != builtModel)
        {
            rebuildControls();
            readout.clear();
            screen.setReadout ({});
        }

        // A control that moves takes over the screen's top line for a moment
        const auto now = juce::Time::getMillisecondCounterHiRes();
        for (auto& w : watched)
        {
            auto v = w.param->getCurrentValueAsString();
            if (v != w.last)
            {
                w.last = v;
                readout = w.label + "  " + v;
                readoutUntil = now + 1500.0;
                updateText();
            }
        }

        if (readout.isNotEmpty() && now > readoutUntil)
            readout.clear();
        screen.setReadout (readout);

        auto text = AmpCore::info (amp.currentModel()).name + amp.getPresetName() + amp.getCustomIrName()
                  + amp.getCaptureName() + amp.getCaptureProblem();
        if (text != lastText)
        {
            lastText = text;
            updateText();
            screen.repaint();
        }
    }

    juce::String lastText;
};

inline std::unique_ptr<juce::Component> AmpDevice::createDeviceView()    { return std::make_unique<AmpView> (*this); }
inline std::unique_ptr<juce::Component> AmpDevice::createWindowView()    { return std::make_unique<AmpView> (*this, true); }

} // namespace elsewhere
