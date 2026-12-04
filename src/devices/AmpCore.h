// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AmpCapture.h"
#include "AmpCircuits.h"
#include "Downsampler.h"
#include "SynthCore.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

namespace elsewhere
{
//==============================================================================
/**
    The sound of Elsewhere Amp, on its own: plain C++ with nothing of JUCE or Tracktion, so it
    builds anywhere and moves with the engine. The Amp device plays through it.

    Each amp model is its circuit, stage by stage (see AmpCircuits.h): the valve stages, the tone
    stack and volume controls with their real component values, the reverb tank, the tremolo that
    swings the output valves' bias, the push-pull power stage with its feedback and sagging supply,
    and a cabinet with a mic in front of it. Everything that distorts runs at four times the sample
    rate. The five models from the first Amp (Clean to Bass) are kept exactly as they were, so
    projects made with them sound the same.

    Call prepare() first (it allocates), then set `params` and call process() for each block; it
    neither allocates nor locks. Cabinet impulse responses are built with makeCabIr() (or read from
    a file by the owner) on another thread and handed over with setCabIr().
*/
class AmpCore
{
public:
    enum Model
    {
        clean, crunch, lead, heavy, bass,                                       // the first Amp's models
        reverb4x10, tweed4x10, tweed1x12, classA2x12, plexi4x12, highGain4x12, tube8x10,
        reverb2x12, chorus2x12, flipTop1x15, british4x12,
        capture,                                                                // a .nam capture, played by NAM
        numModels
    };

    enum Cab
    {
        cabOff, cab1x12, cab2x12, cab4x12, cabBass, cabCustom,                  // the first Amp's cabinets
        cab4x10Open, cab2x12Bright, cab4x12Warm, cab1x12Small, cab4x12Tight, cab8x10,
        cab2x12Open, cab2x12Clean, cab1x15Closed, cab4x12Firm,
        numCabs
    };

    static constexpr Model firstNewModel = reverb4x10;
    static constexpr Model defaultModel = reverb4x10;

    //==============================================================================
    /** Every control, by the ID the device saves it under. Knobs run 0 to 10 whatever their faces say. */
    struct Params
    {
        float model = crunch, gain = 5, bass = 5, mid = 5, treble = 5, presence = 5, master = 5;
        float cab = cab2x12, mic = 30, room = 15, gate = -80, output = 0;
        float bright = 0, channel = 1, volume2 = 0, reverb = 3, speed = 5, intensity = 0;
        float cut = 3, tone = 6, resonance = 5, midfreq = 2, deep = 0, edge = 0;
        float distortion = 0, effect = 0, depth = 5;

        float* find (const char* id) noexcept
        {
            for (auto& [name, value] : table())
                if (std::strcmp (name, id) == 0)
                    return &(this->*value);
            return nullptr;
        }

        static const std::vector<std::pair<const char*, float Params::*>>& table()
        {
            static const std::vector<std::pair<const char*, float Params::*>> all = {
                { "model", &Params::model }, { "gain", &Params::gain }, { "bass", &Params::bass }, { "mid", &Params::mid },
                { "treble", &Params::treble }, { "presence", &Params::presence }, { "master", &Params::master },
                { "cab", &Params::cab }, { "mic", &Params::mic }, { "room", &Params::room }, { "gate", &Params::gate },
                { "output", &Params::output }, { "bright", &Params::bright }, { "channel", &Params::channel },
                { "volume2", &Params::volume2 }, { "reverb", &Params::reverb }, { "speed", &Params::speed },
                { "intensity", &Params::intensity }, { "cut", &Params::cut }, { "tone", &Params::tone },
                { "resonance", &Params::resonance }, { "midfreq", &Params::midfreq }, { "deep", &Params::deep },
                { "edge", &Params::edge }, { "distortion", &Params::distortion }, { "effect", &Params::effect },
                { "depth", &Params::depth },
            };
            return all;
        }
    };

    Params params;

    //==============================================================================
    /** How a model's knobs are numbered on its face. */
    enum class Scale { zeroToTen, oneToTen, oneToTwelve };

    struct Control
    {
        enum Kind { knob, toggle, choice };
        const char* id;
        const char* label;
        Kind kind = knob;
        std::vector<const char*> choices {};     // toggles: { off, on }; choices: each position
    };

    struct ModelInfo
    {
        const char* name;           // what it is: the era or kind of amp and its speakers
        const char* tagline;        // a few words on how it sounds, for the model menu
        const char* character;      // a sentence or two on how it sounds
        Scale scale;
        Cab cab;                    // the cabinet it comes with
        std::vector<Control> controls;
        bool earlier = false;       // one of the first Amp's models
    };

    static const std::vector<ModelInfo>& models();

    /** The models in the order the model menu lists them: the new ones by kind, then the first Amp's. */
    static const std::vector<Model>& menuOrder()
    {
        static const std::vector<Model> order { reverb4x10, reverb2x12, tweed4x10, tweed1x12, classA2x12, chorus2x12,
                                                plexi4x12, british4x12, highGain4x12, tube8x10, flipTop1x15, capture, clean, crunch, lead, heavy, bass };
        return order;
    }
    static const ModelInfo& info (int m)    { return models()[(size_t) dspmath::jlimit (0, (int) numModels - 1, m)]; }

    /** A knob's number as its model's face shows it (0..10 inside). */
    static std::string knobText (int model, float v)
    {
        const auto s = info (model).scale;
        const float shown = s == Scale::oneToTen ? 1.0f + v * 0.9f : s == Scale::oneToTwelve ? 1.0f + v * 1.1f : v;
        char buf[16];
        std::snprintf (buf, sizeof (buf), "%.1f", (double) shown);
        return buf;
    }

    static const char* cabName (int c)
    {
        static const char* names[] = { "No Cab", "1x12 Open", "2x12", "4x12", "Bass 1x15", "Custom IR",
                                       "4x10 Open", "2x12 Bright", "4x12 Warm", "1x12 Small", "4x12 Tight", "8x10 Bass",
                                       "2x12 Open", "2x12 Clean", "1x15 Closed", "4x12 Firm" };
        return names[dspmath::jlimit (0, (int) numCabs - 1, c)];
    }

    static const char* midFreqName (int i)
    {
        static const char* names[] = { "220 Hz", "450 Hz", "800 Hz", "1.6 kHz", "3 kHz" };
        return names[dspmath::jlimit (0, 4, i)];
    }

    //==============================================================================
    /** A factory preset: a model and where its controls sit (anything not named keeps the model's home setting). */
    struct Preset
    {
        Model model;
        const char* name;
        std::vector<std::pair<const char*, float>> values;
    };

    static const std::vector<Preset>& presets();

    /** The first preset of a model: how it's set when you choose it. */
    static const Preset& homePreset (Model m)
    {
        for (auto& p : presets())
            if (p.model == m)
                return p;
        static const Preset none { clean, "", {} };
        return none;
    }

    //==============================================================================
    static constexpr float inputVolts = 2.0f;       // full scale in = 2 V at the input jack (a hot pickup peaks near 1 V)

    AmpCore() = default;
    ~AmpCore()
    {
        delete pendingCapture.exchange (nullptr);
        delete trashCapture.exchange (nullptr);
    }

    void prepare (double sampleRate, int maxBlockSize)
    {
        sr = sampleRate;
        osRate = sr * osFactor;
        blockMax = std::max (64, maxBlockSize);

        for (auto& u : up1) u.prepare (osStages, blockMax);
        for (auto& u : up2) u.prepare (osStages, blockMax);
        for (auto& d : down1) d.prepare (osStages);
        for (auto& d : down2) d.prepare (osStages);
        for (auto& b : os) b.assign ((size_t) blockMax * osFactor, 0.0f);
        for (auto& b : base) b.assign ((size_t) blockMax, 0.0f);

        prepareModels();
        legacyPrepare();

        roomLine.setSize ((int) (0.08 * sr) + 8);
        for (auto& d : chorusLines) d.setSize ((int) (0.012 * sr) + 8);
        lastModel = -1;
        circuitLatency = measureLatency();
        latency = circuitLatency + Convolver::partition;
        captureDelay.setSize ((int) circuitLatency + 8);
        captureKnobs = { -1.0f, -1.0f, -1.0f };
        reset();
    }

    //==============================================================================
    /** Hands over a capture to play when the model is `capture` (from any thread but the audio
        thread). It must have been loaded for this sample rate and block size. Null removes it. */
    void setCapture (std::unique_ptr<amp::Capture> c)
    {
        delete pendingCapture.exchange (new CaptureSwap { std::move (c) });
        tidyCapture();
    }

    /** Frees a capture the audio thread has finished with (call now and then, off the audio thread). */
    void tidyCapture()      { delete trashCapture.exchange (nullptr); }

    /** Sets the capture before audio runs (prepare, tests). */
    void setCaptureNow (std::unique_ptr<amp::Capture> c)
    {
        delete pendingCapture.exchange (nullptr);
        captureNow = std::move (c);
        if (captureNow != nullptr) captureNow->reset();
    }

    bool hasCapture() const noexcept    { return captureNow != nullptr; }
    int blockSize() const noexcept      { return blockMax; }

    void reset()
    {
        for (auto& u : up1) u.reset();
        for (auto& u : up2) u.reset();
        for (auto& d : down1) d.reset();
        for (auto& d : down2) d.reset();
        for (auto& c : convolvers) c.reset();
        roomLine.clear();
        captureDelay.clear();
        for (auto& b : captureEq) b.reset();
        if (captureNow != nullptr) captureNow->reset();
        for (auto& d : chorusLines) d.clear();
        chorusPhase = 0.0;
        gateEnv = { 0.0f, 0.0f }; gateGain = { 1.0f, 1.0f };
        resetModel();
        legacyReset();
    }

    /** Delay through the amp, in samples: the same for every model and cabinet. */
    double latencySamples() const noexcept   { return latency; }

    /** Hands over a cabinet impulse response (from any thread). immediate: before audio runs.
        noCab: the cabinet is switched off (the output isn't then trimmed to match a cab's level). */
    void setCabIr (const std::vector<float>& left, const std::vector<float>& right, bool immediate, bool noCab)
    {
        auto l = Convolver::makeIr (left.data(), (int) left.size());
        auto r = Convolver::makeIr (right.data(), (int) right.size());
        if (immediate) { convolvers[0].setIrNow (std::move (l)); convolvers[1].setIrNow (std::move (r)); }
        else           { convolvers[0].setIr (std::move (l));    convolvers[1].setIr (std::move (r)); }
        cabIsOff.store (noCab);
    }

    /** Builds one of the built-in cabinets with the mic at micPos (0 centre of the cone, 1 its edge). */
    static std::vector<float> makeCabIr (int cab, float micPos, double sampleRate);

    /** Processes in place. right may be null (mono). */
    void process (float* left, float* right, int numSamples) noexcept
    {
        for (int done = 0; done < numSamples;)
        {
            const int n = std::min (blockMax, numSamples - done);
            processChunk (left + done, right != nullptr ? right + done : nullptr, n);
            done += n;
        }
    }

    float takeOutputPeak() noexcept     { return outPeak.exchange (0.0f); }
    float takeInputPeak() noexcept      { return inPeak.exchange (0.0f); }

    int currentModel() const noexcept   { return dspmath::jlimit (0, (int) numModels - 1, (int) std::lround (params.model)); }

private:
    static constexpr int osStages = 2, osFactor = 4;
    static constexpr float cabLevel = 0.5f;
    static constexpr float captureLevel = 0.5f;     // a capture at the trainer's loudness, to sit with the other models

    double sr = 48000.0, osRate = 192000.0, latency = 0.0, circuitLatency = 0.0;

    // The capture model's player, handed over like the cabinet's IR
    struct CaptureSwap { std::unique_ptr<amp::Capture> capture; };
    std::unique_ptr<amp::Capture> captureNow;
    std::atomic<CaptureSwap*> pendingCapture { nullptr }, trashCapture { nullptr };
    DelayLine captureDelay;                 // lines the capture up with the circuit models' delay
    std::array<Biquad, 3> captureEq;
    std::array<float, 3> captureKnobs { -1.0f, -1.0f, -1.0f };      // where the tone controls were last worked out
    int blockMax = 512, lastModel = -1;
    std::array<Upsampler, 2> up1, up2;
    std::array<Downsampler, 2> down1, down2;
    std::array<std::vector<float>, 2> os, base;
    std::array<Convolver, 2> convolvers;
    std::atomic<bool> cabIsOff { false };
    DelayLine roomLine;
    std::array<float, 2> gateEnv {}, gateGain { 1.0f, 1.0f };
    std::atomic<float> outPeak { 0.0f }, inPeak { 0.0f };

    //==============================================================================
    // The new models: one set of parts, wired per model
    struct Circuit
    {
        amp::GainStage s1, s1b, s2, s3, s4, mixer;
        amp::ToneStack stack;
        amp::FirstOrder vol1, vol2, tone, cut, emphasis, masterVol;
        std::array<Biquad, 5> eq;                       // the bass amp's active tone controls
        amp::PowerStage power;
        amp::SpringTank tank;
        amp::TremoloOscillator lfo;
        Biquad speakerLow, speakerHigh;                 // the speaker's pull on a loosely held output
        Biquad brightShelf;                             // the solid state combo's bright switch
        amp::FirstOrder dcBlock;                        // the output transformer passes no DC
        float trimOut = 1.0f;           // the mixing network into the phase inverter
        float level = 1.0f;             // evens out how loud the models are
    };

    std::array<Circuit, numModels - firstNewModel> circuits;
    Circuit* cur = &circuits[0];
    static constexpr int numParams = 27;
    float knobs[numParams] {};    // last settings the filters were worked out for
    float tremDepth = 0.0f;

    // The solid state combo's chorus: the dry sound on one speaker, a moving copy on the other
    std::array<DelayLine, 1> chorusLines;
    double chorusPhase = 0.0;

    static bool isReverbCombo (int m) noexcept      { return m == reverb4x10 || m == reverb2x12; }

    struct Smooth { float v = -1.0f; float step (float target) { v = v < 0.0f ? target : v + 0.25f * (target - v); return v; } };
    Smooth sGain, sVol2, sMaster;

    static double k01 (float knob) noexcept     { return dspmath::jlimit (0.0, 1.0, (double) knob / 10.0); }

    static amp::PowerCircuit powerFor (int m)
    {
        using amp::tubes::highMu; using amp::tubes::mediumMu;
        amp::PowerCircuit p;
        switch (m)
        {
            case reverb4x10:   p.cutoffVolts = 65; p.biasVolts = -50; p.feedbackDb = 11; p.sag = 0.09; p.sagReleaseMs = 110;
                               p.inverter = { mediumMu, 330, 100e3, 2.2e3, false, 100e3, 60 }; break;
            case tweed4x10:      p.cutoffVolts = 62; p.biasVolts = -46; p.feedbackDb = 8; p.sag = 0.10; p.sagReleaseMs = 120;
                               p.inverter = { highMu, 330, 82e3, 1.5e3, false, 100e3, 60 }; p.presenceHz = 2000; break;
            case tweed1x12:        p.cutoffVolts = 38; p.biasVolts = -17; p.cathodeBiased = true; p.feedbackDb = 0; p.sag = 0.22;
                               p.sagReleaseMs = 160; p.inverter = { highMu, 300, 56e3, 56e3, false, 100e3, 60 }; break;
            case classA2x12:      p.cutoffVolts = 22; p.biasVolts = -10; p.cathodeBiased = true; p.feedbackDb = 0; p.sag = 0.12;
                               p.sagReleaseMs = 100; p.inverter = { highMu, 300, 82e3, 1.5e3, false, 100e3, 60 }; break;
            case plexi4x12:    p.cutoffVolts = 48; p.biasVolts = -37; p.feedbackDb = 9; p.sag = 0.03; p.sagReleaseMs = 60;
                               p.inverter = { highMu, 330, 82e3, 1.5e3, false, 100e3, 60 }; p.presenceHz = 1800; break;
            case highGain4x12:      p.cutoffVolts = 62; p.biasVolts = -48; p.feedbackDb = 14; p.sag = 0.04; p.sagReleaseMs = 60;
                               p.inverter = { highMu, 330, 82e3, 1.5e3, false, 100e3, 60 }; p.presenceHz = 2200; p.resonanceHz = 100; break;
            case reverb2x12:   p.cutoffVolts = 82; p.biasVolts = -52; p.feedbackDb = 12; p.sag = 0.05; p.sagReleaseMs = 90;
                               p.inverter = { mediumMu, 330, 100e3, 2.2e3, false, 100e3, 60 }; break;
            case flipTop1x15:  p.cutoffVolts = 50; p.biasVolts = -38; p.feedbackDb = 9; p.sag = 0.09; p.sagReleaseMs = 130;
                               p.inverter = { highMu, 300, 100e3, 1.5e3, false, 100e3, 60 }; p.transformerHz = 9000; break;
            case chorus2x12:   p.feedbackDb = 40; break;
            case british4x12:  p.cutoffVolts = 58; p.biasVolts = -42; p.feedbackDb = 10; p.sag = 0.025; p.sagReleaseMs = 50;
                               p.inverter = { highMu, 360, 82e3, 1.5e3, false, 100e3, 60 }; p.presenceHz = 2400;
                               p.transformerHz = 17000; p.mismatch = 0.02; break;       // transistors: no valves, the speaker held tight
            case tube8x10:      p.cutoffVolts = 70; p.biasVolts = -55; p.feedbackDb = 10; p.sag = 0.03; p.sagReleaseMs = 60;
                               p.inverter = { highMu, 330, 82e3, 1.5e3, false, 100e3, 60 }; p.transformerHz = 11000; break;
            default: break;
        }
        return p;
    }

    /** Sets up every model's circuit (so changing model never allocates). */
    void prepareModels()
    {
        for (int m = firstNewModel; m < numModels; ++m)
            prepareModel (m, circuits[(size_t) (m - firstNewModel)]);

        cur = &circuits[(size_t) (std::max ((int) firstNewModel, currentModel()) - firstNewModel)];
        std::fill (std::begin (knobs), std::end (knobs), -1.0f);
        sGain = {}; sVol2 = {}; sMaster = {};
    }

    void prepareModel (int m, Circuit& c)
    {
        using namespace amp;
        using amp::tubes::highMu; using amp::tubes::lowNoise; using amp::tubes::lowMu; using amp::tubes::mediumMu;
        const double f = osRate;
        c = Circuit();

        // Each model's circuit: the stages from input to phase inverter, with their parts' values
        switch (m)
        {
            case reverb4x10:
            case reverb2x12:
                c.s1.prepare ({ highMu, 250, 100e3, 1.5e3, true, 34e3, 8 }, 15.0, f);           // input: 25 uF bypassed
                c.s2.prepare ({ highMu, 250, 100e3, 1.5e3, true, 200e3, 60 }, 7.0, f);          // after the volume
                c.mixer.prepare ({ highMu, 250, 100e3, 1.5e3, false, 300e3, 60 }, 7.0, f);      // reverb mixer (vibrato channel)
                c.trimOut = 0.5f;
                break;
            case tweed4x10:
                c.s1.prepare ({ lowNoise, 180, 100e3, 820, true, 34e3, 8 }, 8.0, f);            // bright input
                c.s1b.prepare ({ lowNoise, 180, 100e3, 820, true, 34e3, 8 }, 8.0, f);           // normal input
                c.s2.prepare ({ highMu, 300, 100e3, 820, false, 270e3, 60 }, 7.0, f);
                c.trimOut = 0.55f;
                break;
            case tweed1x12:
                c.s1.prepare ({ lowNoise, 200, 100e3, 1.5e3, true, 34e3, 8 }, 8.0, f);
                c.s2.prepare ({ highMu, 250, 100e3, 1.5e3, true, 250e3, 60 }, 7.0, f);
                c.trimOut = 0.055f;     // into the split-load inverter, which gives back about one
                break;
            case classA2x12:
                c.s1.prepare ({ highMu, 250, 220e3, 1.5e3, true, 34e3, 8 }, 9.0, f);
                c.s2.prepare ({ highMu, 270, 220e3, 1.5e3, true, 250e3, 60 }, 9.0, f);
                c.trimOut = 0.03f;
                break;
            case plexi4x12:
                c.s1.prepare ({ highMu, 260, 100e3, 820, true, 34e3, 8 }, 9.0, f);             // high treble input
                c.s1b.prepare ({ highMu, 260, 100e3, 820, true, 34e3, 8 }, 9.0, f);            // normal input
                c.s2.prepare ({ highMu, 280, 100e3, 820, true, 230e3, 60 }, 50.0, f, 285.0, 0.45); // partly bypassed cathode
                c.trimOut = 0.15f;
                break;
            case highGain4x12:
                c.s1.prepare ({ highMu, 300, 220e3, 1.8e3, true, 34e3, 8 }, 40.0, f, 90.0, 0.5);
                c.s2.prepare ({ highMu, 300, 220e3, 39e3, false, 470e3, 60 }, 130.0, f);         // the cold clipper
                c.s3.prepare ({ highMu, 300, 220e3, 1.5e3, true, 220e3, 60 }, 300.0, f, 350.0, 0.4);
                c.s4.prepare ({ highMu, 300, 100e3, 1.5e3, true, 220e3, 60 }, 60.0, f);
                c.trimOut = 0.35f;
                break;
            case tube8x10:
                c.s1.prepare ({ highMu, 250, 100e3, 1.5e3, true, 34e3, 8 }, 6.0, f);
                c.s2.prepare ({ lowMu, 300, 47e3, 1.0e3, true, 250e3, 60 }, 6.0, f);
                c.trimOut = 0.6f;
                break;
            case chorus2x12:
                c.trimOut = 1.0f;       // no valves: the transistor stages are worked out in preamp()
                break;
            case british4x12:
                // Unbypassed cathodes all through: less gain, more headroom
                c.s1.prepare ({ highMu, 270, 100e3, 1.5e3, false, 34e3, 8 }, 7.0, f);           // brilliant input
                c.s1b.prepare ({ highMu, 270, 100e3, 1.5e3, false, 34e3, 8 }, 7.0, f);          // normal input
                c.s2.prepare ({ highMu, 300, 100e3, 1.5e3, false, 250e3, 60 }, 9.0, f);
                c.s3.prepare ({ highMu, 300, 100e3, 1.5e3, false, 150e3, 60 }, 12.0, f);        // the stage after the tone controls
                c.trimOut = 0.32f;
                break;
            case flipTop1x15:
                c.s1.prepare ({ mediumMu, 250, 100e3, 1.5e3, true, 34e3, 8 }, 8.0, f);         // two medium-mu stages
                c.s2.prepare ({ mediumMu, 280, 100e3, 1.5e3, true, 250e3, 60 }, 8.0, f);
                c.trimOut = 0.09f;
                break;
            default: break;
        }

        auto pc = powerFor (m);
        pc.speakerHz = speakerResonance (info (m).cab);
        c.power.prepare (pc, osRate);
        c.dcBlock.highPass (6.0, sr);
        c.tank.prepare (sr);

        // Each model's home setting comes out at about the same level
        static constexpr float levelsDb[] = { 1.7f, -4.2f, 15.8f, -13.7f, -13.5f, -9.4f, -7.9f, -1.9f, 3.0f, -12.8f, -4.4f, 0.0f };
        static_assert (std::size (levelsDb) == numModels - firstNewModel);
        c.level = std::pow (10.0f, levelsDb[m - firstNewModel] / 20.0f);
    }

    void resetModel()
    {
        auto& c = *cur;
        for (auto* s : { &c.s1, &c.s1b, &c.s2, &c.s3, &c.s4, &c.mixer }) s->reset();
        c.stack.reset();
        for (auto* f : { &c.vol1, &c.vol2, &c.tone, &c.cut, &c.emphasis, &c.masterVol }) f->reset();
        for (auto& b : c.eq) b.reset();
        c.speakerLow.reset(); c.speakerHigh.reset(); c.brightShelf.reset(); c.dcBlock.reset();
        c.power.reset(); c.tank.reset();
    }

    /** Works out the filters from the controls (when they've moved). */
    void updateControls (int m)
    {
        float now[numParams];
        int k = 0;
        for (auto& [name, value] : Params::table())
            if (k < numParams) now[k++] = params.*value;
        if (std::equal (std::begin (now), std::end (now), std::begin (knobs)))
            return;
        std::copy (std::begin (now), std::end (now), std::begin (knobs));

        using namespace amp;
        auto& c = *cur;
        const auto& p = params;
        const double f = osRate;
        const bool bright = p.bright > 0.5f;
        const double t = k01 (p.treble), md = k01 (p.mid), b = k01 (p.bass);

        switch (m)
        {
            case reverb4x10:
            case reverb2x12:
                c.stack.set ({ 250e3, 250e3, 10e3, 100e3, 250e-12, 100e-9, 47e-9 }, t, md, b, f);
                break;
            case chorus2x12:
            {
                // Active tone controls around fixed turnovers, and a bright switch that lifts the top
                using T = Biquad::Type;
                c.eq[0].set (T::lowShelf, 120, 0.7, (b - 0.5) * 30.0, f);
                c.eq[1].set (T::bell, 900, 0.7, (md - 0.5) * 24.0, f);
                c.eq[2].set (T::highShelf, 3500, 0.7, (t - 0.5) * 30.0, f);
                c.brightShelf.set (T::highShelf, 5000, 0.7, bright ? 6.0 : 0.0, sr);
                break;
            }
            case british4x12:
            {
                // Bass and treble that cut and boost around their own turnovers, with a middle that
                // fills in or scoops; flat-ish at noon, which is where its clean, firm sound comes from
                using T = Biquad::Type;
                c.eq[0].set (T::lowShelf, 110, 0.7, (b - 0.5) * 26.0, f);
                c.eq[1].set (T::bell, 650, 0.6, (md - 0.5) * 18.0, f);
                c.eq[2].set (T::highShelf, 2800, 0.7, (t - 0.5) * 26.0, f);
                break;
            }
            case flipTop1x15:
            {
                // Bass and treble that cut and boost around fixed points
                using T = Biquad::Type;
                c.eq[0].set (T::lowShelf, 90, 0.7, (b - 0.5) * 24.0, f);
                c.eq[1].set (T::highShelf, 2500, 0.7, (t - 0.5) * 24.0, f);
                break;
            }
            case tweed4x10:
                c.stack.set ({ 250e3, 1e6, 25e3, 56e3, 250e-12, 20e-9, 20e-9 }, t, md, b, f);
                break;
            case tweed1x12:
            {
                // Tone: a 1 M pot and a 500 pF cap bleeding treble to ground, open at the top
                const double tone = k01 (p.tone);
                const double tauP = 1.0 / (2.0 * 3.141592653589793 * 1100.0);
                c.tone.setAnalog (1.0, tauP * (0.06 + 1.3 * tone * tone), 1.0, tauP, f);
                break;
            }
            case classA2x12:
            {
                // Treble and bass with the middle leg fixed, then Cut: R and C across the inverter's plates
                c.stack.set ({ 1e6, 1e6, 10e3, 100e3, 50e-12, 22e-9, 22e-9 }, t, 0.5, b, f);
                const double rc = (1.0 - k01 (p.cut)) * 220e3, ro = 35e3, cc = 4.7e-9;
                c.cut.setAnalog (1.0, rc * cc, 1.0, (rc + ro) * cc, f);
                break;
            }
            case plexi4x12:
                c.stack.set ({ 220e3, 1e6, 25e3, 33e3, 470e-12, 22e-9, 22e-9 }, t, md, b, f);
                break;
            case highGain4x12:
                c.stack.set ({ 250e3, 1e6, 25e3, 47e3, 470e-12, 22e-9, 22e-9 }, t, md, b, f);
                break;
            case tube8x10:
            {
                using T = Biquad::Type;
                static constexpr double mids[] = { 220, 450, 800, 1600, 3000 };
                const int mf = dspmath::jlimit (0, 4, (int) std::lround (p.midfreq));
                c.eq[0].set (T::lowShelf, 70, 0.7, (b - 0.5) * 30.0, f);
                c.eq[1].set (T::bell, mids[mf], 0.9, (md - 0.5) * 24.0, f);
                c.eq[2].set (T::highShelf, 4500, 0.7, (t - 0.5) * 30.0, f);
                c.eq[3].set (T::bell, 500, 0.6, p.deep > 0.5f ? -10.0 : 0.0, f);
                c.eq[4].set (T::highShelf, 7500, 0.7, p.edge > 0.5f ? 9.0 : 0.0, f);
                break;
            }
            default: break;
        }

        (void) bright;
        const auto pc = powerFor (m);
        // The valve amps have the speaker inside their power stage; the transistor amp holds it so
        // tightly that what's left of it is a small lift, done here
        const double damping = m == chorus2x12 ? std::pow (10.0, -pc.feedbackDb / 20.0) : 0.0;
        const double res = speakerResonance (info (m).cab);
        c.speakerLow.set (Biquad::Type::bell, res, 1.6, 9.0 * damping, sr);
        c.speakerHigh.set (Biquad::Type::highShelf, 3500, 0.6, 5.0 * damping, sr);
        tremDepth = isReverbCombo (m) && p.channel > 0.5f ? 25.0f * (float) std::pow (k01 (p.intensity), 0.6) : 0.0f;
    }

    static double speakerResonance (Cab cab)
    {
        switch (cab)
        {
            case cab4x10Open:   return 100;
            case cab2x12Bright: return 110;
            case cab4x12Warm:   return 95;
            case cab1x12Small:  return 120;
            case cab4x12Tight:  return 90;
            case cab8x10:       return 65;
            case cab2x12Open:   return 85;
            case cab2x12Clean:  return 95;
            case cab1x15Closed: return 60;
            case cab4x12Firm:   return 80;
            case cabOff: case cab1x12: case cab2x12: case cab4x12: case cabBass: case cabCustom: case numCabs:
                break;
        }
        return 100;
    }

    /** Stages up to where the reverb taps off, at 4x: input volts in, volts out. */
    float preamp (int m, float x, float gainPos, float vol2Pos) noexcept
    {
        auto& c = *cur;
        switch (m)
        {
            case reverb4x10:
            case reverb2x12:
            {
                const float v = c.stack.process (c.s1.process (x));
                return c.s2.process (c.vol1.process (v));
            }
            case tweed4x10:
            {
                const float mix = 0.5f * (c.vol1.process (c.s1.process (x)) + c.vol2.process (c.s1b.process (x)));
                const float v = amp::cathodeFollower (c.s2.process (mix), 32.0f);
                return c.stack.process (v);
            }
            case tweed1x12:
            {
                const float v = c.s2.process (c.vol1.process (c.s1.process (x)));
                return c.tone.process (v);
            }
            case classA2x12:
            {
                const float v = amp::cathodeFollower (c.s2.process (c.vol1.process (c.s1.process (x))), 40.0f);
                return c.stack.process (v);
            }
            case plexi4x12:
            {
                const float mix = 0.5f * (c.vol1.process (c.s1.process (x)) + c.vol2.process (c.s1b.process (x)));
                const float v = amp::cathodeFollower (c.s2.process (mix), 26.0f);
                return c.stack.process (v);
            }
            case highGain4x12:
            {
                float v = c.vol1.process (c.s1.process (x));
                v = c.s4.process (c.s3.process (c.s2.process (v)));
                return c.stack.process (v);
            }
            case tube8x10:
            {
                float v = c.vol1.process (c.s1.process (x));
                for (auto& e : c.eq) v = e.process (v, 0);
                return c.s2.process (v);
            }
            case chorus2x12:
            {
                // Transistor preamp: clean gain up to its rails, then the distortion circuit
                // (diodes clipping hard after a lot of gain), the tone controls and the volume
                float v = amp::solidStateRails (x * 8.0f, 11.0f);
                const float d = (float) k01 (params.distortion);
                if (d > 0.0f)
                {
                    const float g = 1.0f + 300.0f * d * d;
                    v = amp::diodePair (v * g * 0.05f) * 6.0f;
                }
                for (int i = 0; i < 3; ++i) v = c.eq[(size_t) i].process (v, 0);
                return c.vol1.process (v);
            }
            case british4x12:
            {
                // Two inputs with their own volumes, a gain stage, the tone controls (which lose most
                // of the signal), then a stage to make some of that back
                const float mix = 0.5f * (c.vol1.process (c.s1.process (x)) + c.vol2.process (c.s1b.process (x)));
                float v = c.s2.process (mix);
                for (int i = 0; i < 3; ++i) v = c.eq[(size_t) i].process (v, 0);
                return c.s3.process (v * 0.03f);
            }
            case flipTop1x15:
            {
                float v = c.s2.process (c.vol1.process (c.s1.process (x)));
                return c.eq[1].process (c.eq[0].process (v, 0), 0);
            }
            default: break;
        }
        (void) gainPos; (void) vol2Pos;
        return x;
    }

    /** From the reverb's mix to the phase inverter, at 4x. */
    float beforeInverter (int m, float x) noexcept
    {
        auto& c = *cur;
        switch (m)
        {
            case reverb4x10:
            case reverb2x12:    return params.channel > 0.5f ? c.mixer.process (x * (1.0f / 24.0f)) * c.trimOut : x * c.trimOut;
            case classA2x12:       return c.cut.process (x * c.trimOut);
            case highGain4x12:
            case tube8x10:       return c.vol2.process (x) * c.trimOut;      // the master volume
            case british4x12:   return c.masterVol.process (x) * c.trimOut;
            default:            return x * c.trimOut;
        }
    }

    void processNew (int m, float* left, float* right, int n) noexcept
    {
        updateControls (m);
        auto& c = *cur;

        // Volume pots move smoothly (once a chunk), with their bright caps where the model has one
        const double gPos = sGain.step ((float) k01 (params.gain));
        const double v2Pos = sVol2.step ((float) k01 (params.volume2));
        const double mPos = sMaster.step ((float) k01 (params.master));
        const bool bright = params.bright > 0.5f;
        switch (m)
        {
            case reverb4x10:
            case reverb2x12:  amp::setVolumePot (c.vol1, gPos, bright ? 120e-12 : 0.0, osRate); break;
            case chorus2x12:  amp::setVolumePot (c.vol1, gPos, 0.0, osRate, 50e3); break;
            case flipTop1x15: amp::setVolumePot (c.vol1, gPos, 0.0, osRate); break;
            case british4x12: amp::setVolumePot (c.vol1, gPos, 100e-12, osRate, 500e3); amp::setVolumePot (c.vol2, v2Pos, 0.0, osRate, 500e3);
                              amp::setVolumePot (c.masterVol, mPos, 0.0, osRate); break;
            case tweed4x10:     amp::setVolumePot (c.vol1, gPos, 100e-12, osRate); amp::setVolumePot (c.vol2, v2Pos, 0.0, osRate); break;
            case tweed1x12:       amp::setVolumePot (c.vol1, gPos, 0.0, osRate); break;
            case classA2x12:     amp::setVolumePot (c.vol1, gPos, 0.0, osRate, 500e3); break;
            case plexi4x12:   amp::setVolumePot (c.vol1, gPos, 470e-12, osRate); amp::setVolumePot (c.vol2, v2Pos, 0.0, osRate); break;
            case highGain4x12:     amp::setVolumePot (c.vol1, gPos, 470e-12, osRate); amp::setVolumePot (c.vol2, mPos, 0.0, osRate); break;
            case tube8x10:     amp::setVolumePot (c.vol1, gPos, 0.0, osRate); amp::setVolumePot (c.vol2, mPos, 0.0, osRate); break;
            default: break;
        }

        const float presence = (float) k01 (params.presence), resonance = (float) k01 (params.resonance);
        const bool hasPresence = m == tweed4x10 || m == plexi4x12 || m == highGain4x12 || m == british4x12;

        // 1. In, through the gate, to volts
        auto* mono = base[0].data();
        float inP = 0.0f;
        gate (left, right, mono, n, inP, true);
        for (int i = 0; i < n; ++i) mono[i] *= inputVolts;

        // 2. The preamp at 4x
        auto* o = os[0].data();
        up1[0].process (mono, o, n);
        for (int i = 0; i < n * osFactor; ++i)
            o[i] = preamp (m, o[i], (float) gPos, (float) v2Pos);
        down1[0].process (o, n);
        std::copy (o, o + n, mono);

        // 3. Reverb (the vibrato channel of the reverb combos, and the solid state combo's)
        if (m == chorus2x12)
        {
            const float wet = (float) amp::audioTaper (k01 (params.reverb)) * 1.2f;
            for (int i = 0; i < n; ++i)
                mono[i] += c.tank.process (mono[i] * (1.0f / 24.0f)) * 24.0f * wet;
        }
        else if (isReverbCombo (m) && params.channel > 0.5f)
        {
            const float wet = (float) amp::audioTaper (k01 (params.reverb)) * 1.6f;
            for (int i = 0; i < n; ++i)
            {
                const float send = mono[i] * (1.0f / 24.0f);
                const float back = c.tank.process (send);
                mono[i] += back * 24.0f * wet;
            }
        }

        // 4. Phase inverter and power stage at 4x, with the tremolo swinging the bias
        up2[0].process (mono, o, n);
        const double hz = 2.3 * std::pow (9.5 / 2.3, k01 (params.speed));
        for (int i = 0; i < n * osFactor; ++i)
        {
            const float lfo = tremDepth > 0.0f ? c.lfo.next (hz, osRate) : 0.0f;
            c.power.set (hasPresence ? presence : 0.0f, m == highGain4x12 ? resonance : 0.0f, tremDepth * (0.5f * lfo - 0.5f));
            o[i] = m == chorus2x12 ? amp::solidStateRails (o[i] * 4.0f, 1.0f) * 0.3f
                                   : c.power.process (beforeInverter (m, o[i]));
        }
        down2[0].process (o, n);
        std::copy (o, o + n, mono);

        // 5. The speaker's pull on the output, then the cabinet
        for (int i = 0; i < n; ++i)
            mono[i] = c.dcBlock.process (c.speakerHigh.process (c.speakerLow.process (mono[i], 0), 0)) * c.level;

        auto* l = base[0].data();
        auto* r = base[1].data();
        if (m == chorus2x12)
            chorus (l, r, n);
        else
            std::copy (mono, mono + n, r);
        convolvers[0].process (l, n);
        convolvers[1].process (r, n);

        finish (left, right, l, r, n, inP, true);
    }

    /** A capture: the gate, the input level it was captured at, the capture itself (at its own
        rate), simple tone controls, then the cabinet, mic and room as for any model. */
    void processCapture (float* left, float* right, int n) noexcept
    {
        auto* mono = base[0].data();
        float inP = 0.0f;
        gate (left, right, mono, n, inP, true);

        if (captureNow == nullptr)
        {
            std::fill (mono, mono + n, 0.0f);
        }
        else
        {
            // Our full scale is 2 V peak at the jack (+5.2 dBu for a sine); a calibrated capture says
            // what its full scale was, so the same playing hits it as hard as it hit the real amp
            constexpr double ourFullScaleDbu = 5.23;
            const double calibrate = captureNow->calibrated ? (ourFullScaleDbu - captureNow->inputDbu) : 0.0;
            const float in = (float) std::pow (10.0, (calibrate + (params.gain - 5.0f) * 2.4f) / 20.0);
            for (int i = 0; i < n; ++i) mono[i] *= in;

            captureNow->process (mono, mono, n);

            // Tone, then the delay that lines it up with the other models
            using T = Biquad::Type;
            if (captureKnobs[0] != params.bass || captureKnobs[1] != params.mid || captureKnobs[2] != params.treble)
            {
                captureEq[0].set (T::lowShelf, 110, 0.7, (params.bass - 5.0f) * 2.4f, sr);
                captureEq[1].set (T::bell, 700, 0.6, (params.mid - 5.0f) * 2.0f, sr);
                captureEq[2].set (T::highShelf, 3000, 0.7, (params.treble - 5.0f) * 2.4f, sr);
                captureKnobs = { params.bass, params.mid, params.treble };
            }
            const float trim = captureNow->outputTrim * captureLevel;
            const float pad = (float) std::max (1.0, circuitLatency - captureNow->latencySamples());
            for (int i = 0; i < n; ++i)
            {
                float x = mono[i] * trim;
                for (auto& b : captureEq) x = b.process (x, 0);
                captureDelay.push (x);
                mono[i] = captureDelay.read (pad);
            }
        }

        auto* r = base[1].data();
        std::copy (mono, mono + n, r);
        convolvers[0].process (mono, n);
        convolvers[1].process (r, n);
        finish (left, right, mono, r, n, inP, true);
    }

    /** The solid state combo's chorus and vibrato, from base[0] (mono) to base[0] and [1]. */
    void chorus (float* l, float* r, int n) noexcept
    {
        auto& c = *cur;
        const int mode = dspmath::jlimit (0, 2, (int) std::lround (params.effect));
        // Chorus runs at its own fixed rate and depth; Speed and Depth set the vibrato
        const double hz = mode == 1 ? 0.55 : 0.2 * std::pow (40.0, k01 (params.speed));
        const double depthMs = mode == 1 ? 2.2 : 0.15 + 3.2 * k01 (params.depth);
        const double centreMs = 6.0;
        const double inc = hz / sr;

        for (int i = 0; i < n; ++i)
        {
            const float x = c.brightShelf.process (l[i], 0);
            chorusLines[0].push (x);
            const double s = std::sin (6.283185307179586 * chorusPhase);
            chorusPhase += inc;
            if (chorusPhase >= 1.0) chorusPhase -= 1.0;
            const float moved = chorusLines[0].read ((float) ((centreMs + depthMs * s) * 0.001 * sr));

            if (mode == 0)      { l[i] = x;     r[i] = x; }
            else if (mode == 1) { l[i] = x;     r[i] = moved; }        // dry on one speaker, the moving copy on the other
            else                { l[i] = moved; r[i] = moved; }        // vibrato: only the moving copy
        }
    }

    //==============================================================================
    // Shared ends: the gate at the input, and the room and output level after the cabinet

    /** Gates the input into `dest` (mono when monoSum, else channel by channel into base[0] and [1]). */
    void gate (const float* left, const float* right, float* dest, int n, float& inP, bool monoSum) noexcept
    {
        const float thresh = params.gate <= -79.9f ? 0.0f : std::pow (10.0f, params.gate / 20.0f);
        const float atk = std::exp (-1.0f / (0.001f * (float) sr)), rel = std::exp (-1.0f / (0.08f * (float) sr));

        for (int ch = 0; ch < (monoSum ? 1 : 2); ++ch)
        {
            const float* src = ch == 0 ? left : (right != nullptr ? right : left);
            float* dst = monoSum ? dest : base[(size_t) ch].data();
            auto& env = gateEnv[(size_t) ch];
            auto& g = gateGain[(size_t) ch];

            for (int i = 0; i < n; ++i)
            {
                float x = monoSum && right != nullptr ? 0.5f * (src[i] + right[i]) : src[i];
                inP = std::max (inP, std::abs (src[i]));
                if (right != nullptr) inP = std::max (inP, std::abs (right[i]));

                if (thresh > 0.0f)
                {
                    const float a = std::abs (x);
                    env = a > env ? a : rel * env + (1.0f - rel) * a;
                    const float target = env > thresh ? 1.0f : 0.0f;
                    g = target > g ? atk * g + (1.0f - atk) * target : rel * g + (1.0f - rel) * target;
                    x *= g;
                }
                dst[i] = x;
            }
        }
    }

    /** A speaker driven to its limit gives less and less back: a soft ceiling just under full scale.
        Nothing changes below about -4 dBFS. */
    static float speakerCeiling (float x) noexcept
    {
        constexpr float knee = 0.6f, top = 0.97f;
        const float a = std::abs (x);
        if (a <= knee)
            return x;
        const float y = knee + (top - knee) * std::tanh ((a - knee) / (top - knee));
        return x < 0.0f ? -y : y;
    }

    void finish (float* left, float* right, const float* wl, const float* wr, int n, float inP, bool ceiling = false) noexcept
    {
        const float roomMix = params.room / 100.0f * 0.35f;
        const float out = std::pow (10.0f, params.output / 20.0f) * (cabIsOff.load() ? 1.0f : cabLevel) * 0.9f;
        const float rate = (float) sr;
        float outP = 0.0f;

        for (int i = 0; i < n; ++i)
        {
            float l = wl[i], r = wr[i];
            roomLine.push ((l + r) * 0.5f);

            if (roomMix > 0.001f)
            {
                // A few short reflections, different on each side
                float rl = roomLine.read (0.0071f * rate) * 0.5f + roomLine.read (0.0173f * rate) * 0.35f
                         + roomLine.read (0.0290f * rate) * 0.22f + roomLine.read (0.0470f * rate) * 0.12f;
                float rr = roomLine.read (0.0093f * rate) * 0.5f + roomLine.read (0.0151f * rate) * 0.35f
                         + roomLine.read (0.0335f * rate) * 0.22f + roomLine.read (0.0520f * rate) * 0.12f;
                l = l * (1.0f - roomMix * 0.5f) + rl * roomMix;
                r = r * (1.0f - roomMix * 0.5f) + rr * roomMix;
            }

            l *= out; r *= out;
            if (ceiling) { l = speakerCeiling (l); r = speakerCeiling (r); }
            outP = std::max (outP, std::max (std::abs (l), std::abs (r)));
            if (right != nullptr) { left[i] = l; right[i] = r; }
            else                  { left[i] = (l + r) * 0.5f; }
        }

        inPeak.store (std::max (inPeak.load(), inP));
        outPeak.store (std::max (outPeak.load(), outP));
    }

    void processChunk (float* left, float* right, int n) noexcept
    {
        const int m = currentModel();

        // A new capture, if one's waiting (once the last one swapped out has been freed)
        if (trashCapture.load() == nullptr)
            if (auto* swap = pendingCapture.exchange (nullptr))
            {
                std::swap (captureNow, swap->capture);
                if (captureNow != nullptr) captureNow->reset();
                captureDelay.clear();
                trashCapture.store (swap);
            }

        if (m == capture)
        {
            lastModel = m;
            processCapture (left, right, n);
            return;
        }

        if (m != lastModel)
        {
            if (m >= firstNewModel)
            {
                cur = &circuits[(size_t) (m - firstNewModel)];
                std::fill (std::begin (knobs), std::end (knobs), -1.0f);
                sGain = {}; sVol2 = {}; sMaster = {};
                resetModel();
            }
            lastModel = m;
        }

        if (m >= firstNewModel)
            processNew (m, left, right, n);
        else
            processLegacy (m, left, right, n);
    }

    /** The delay at low frequencies through one trip up to 4x and back, twice. */
    double measureLatency()
    {
        Upsampler u; Downsampler d;
        u.prepare (osStages, 4096);
        d.prepare (osStages);
        std::vector<float> x (4096, 0.0f), y ((size_t) 4096 * osFactor);
        x[0] = 1.0f;
        u.process (x.data(), y.data(), 4096);
        d.process (y.data(), 4096);
        double sum = 0.0, weighted = 0.0;
        for (int i = 0; i < 4096; ++i) { sum += y[(size_t) i]; weighted += i * (double) y[(size_t) i]; }
        return sum != 0.0 ? 2.0 * weighted / sum : 0.0;
    }

    //==============================================================================
    // The first Amp's five models, exactly as they were (stereo, channel by channel)

    struct LegacySpec
    {
        float minGainDb, maxGainDb;     // preamp gain range across the knob
        int stages;                     // preamp clipping stages
        float bias;                     // asymmetry (even harmonics)
        float tightHz;                  // low cut before the gain stages
        float midHz;                    // tone stack mid frequency
        float toneRange;                // dB range of the tone knobs
        float powerDrive;               // how hard the power amp is hit at master 10
    };

    static LegacySpec legacySpec (int m)
    {
        switch (m)
        {
            case clean:  return { -6.0f, 20.0f, 1, 0.05f, 60.0f,  500.0f, 12.0f, 2.0f };
            case crunch: return { 6.0f,  34.0f, 2, 0.25f, 120.0f, 650.0f, 12.0f, 3.0f };
            case lead:   return { 14.0f, 46.0f, 2, 0.15f, 180.0f, 750.0f, 12.0f, 3.5f };
            case heavy:  return { 20.0f, 54.0f, 3, 0.10f, 250.0f, 800.0f, 15.0f, 4.0f };
            case bass:   return { -3.0f, 30.0f, 1, 0.20f, 30.0f,  450.0f, 15.0f, 2.5f };
            default: break;
        }
        return {};
    }

    struct LegacyChannel
    {
        float sag = 0.0f;
        Biquad inHp, tight, interStage, interLp, bassF, midF, trebleF, presenceF;
        float dcX = 0.0f, dcY = 0.0f;
    };

    std::array<LegacyChannel, 2> legacy;
    float legacyKnobs[6] {};

    void legacyPrepare()    { std::fill (std::begin (legacyKnobs), std::end (legacyKnobs), -1.0f); }
    void legacyReset()      { for (auto& ch : legacy) ch = {}; legacyPrepare(); }

    void legacyFilters (int m)
    {
        const float now[6] = { params.model, params.bass, params.mid, params.treble, params.presence, 0.0f };
        if (std::equal (std::begin (now), std::end (now), std::begin (legacyKnobs)))
            return;
        std::copy (std::begin (now), std::end (now), std::begin (legacyKnobs));

        const auto s = legacySpec (m);
        auto knobDb = [&] (float k) { return (k - 5.0f) / 5.0f * s.toneRange; };
        using T = Biquad::Type;

        for (auto& ch : legacy)
        {
            // These run at the oversampled rate (inside the distortion)
            ch.inHp.set (T::highPass, 60.0, 0.7, 0, osRate);
            ch.tight.set (T::highPass, s.tightHz, 0.7, 0, osRate);
            ch.interStage.set (T::highPass, 180.0, 0.6, 0, osRate);
            ch.interLp.set (T::lowPass, m == heavy ? 6500.0 : 8000.0, 0.7, 0, osRate);

            // Tone stack etc. at the normal rate
            ch.bassF.set (T::lowShelf, 110.0, 0.7, knobDb (params.bass), sr);
            ch.midF.set (T::bell, s.midHz, 0.8, knobDb (params.mid), sr);
            ch.trebleF.set (T::highShelf, 2800.0, 0.7, knobDb (params.treble), sr);
            ch.presenceF.set (T::highShelf, 4500.0, 0.7, (params.presence - 5.0f) * 1.6f, sr);
        }
    }

    static float clipStage (float x, float bias) noexcept
    {
        // Asymmetric soft clip (like a biased triode): tanh around an offset, DC removed
        return std::tanh (x + bias) - std::tanh (bias);
    }

    void processLegacy (int m, float* left, float* right, int n) noexcept
    {
        legacyFilters (m);
        const auto s = legacySpec (m);
        const float preGain = std::pow (10.0f, (s.minGainDb + params.gain / 10.0f * (s.maxGainDb - s.minGainDb)) / 20.0f);

        // 1. Gate, channel by channel
        float inP = 0.0f;
        gate (left, right, nullptr, n, inP, false);

        // 2. Preamp, oversampled
        for (size_t ch = 0; ch < 2; ++ch)
        {
            auto& c = legacy[ch];
            auto* d = os[ch].data();
            up1[ch].process (base[ch].data(), d, n);

            for (int i = 0; i < n * osFactor; ++i)
            {
                float x = c.inHp.process (d[i], 0);
                x = c.tight.process (x, 0) * preGain;
                x = clipStage (x, s.bias);

                for (int st = 1; st < s.stages; ++st)
                {
                    x = c.interLp.process (c.interStage.process (x, st == 1 ? 0 : 1), st == 1 ? 0 : 1);
                    x = clipStage (x * (st == 1 ? 6.0f : 4.0f), s.bias * 0.5f);
                }

                d[i] = x;
            }

            down1[ch].process (d, n);
            std::copy (d, d + n, base[ch].data());
        }

        // 3. Tone stack and power amp
        const float powerDrive = 0.5f + params.master / 10.0f * s.powerDrive;
        const float sagCoeff = std::exp (-1.0f / (0.05f * (float) sr));
        const float dcR = 1.0f - 200.0f / (float) sr;

        for (size_t ch = 0; ch < 2; ++ch)
        {
            auto& c = legacy[ch];
            auto* d = base[ch].data();

            for (int i = 0; i < n; ++i)
            {
                float x = c.trebleF.process (c.midF.process (c.bassF.process (d[i], 0), 0), 0);
                x = c.presenceF.process (x, 0);

                // Power amp: soft clip whose headroom drops briefly under heavy load (sag)
                const float drive = powerDrive * (1.0f - 0.3f * c.sag);
                const float y = std::tanh (x * drive) * 0.5f;
                c.sag = sagCoeff * c.sag + (1.0f - sagCoeff) * std::min (1.0f, std::abs (y));

                // DC blocker
                const float dc = y - c.dcX + dcR * c.dcY;
                c.dcX = y; c.dcY = dc;
                d[i] = dc;
            }

            // (Up and down once more, so every model has the same delay)
            up2[ch].process (d, os[ch].data(), n);
            down2[ch].process (os[ch].data(), n);
            std::copy (os[ch].data(), os[ch].data() + n, d);
        }

        // 4. Cabinet, room and output
        convolvers[0].process (base[0].data(), n);
        convolvers[1].process (base[1].data(), n);
        finish (left, right, base[0].data(), base[1].data(), n, inP);
    }
};

//==============================================================================
inline const std::vector<AmpCore::ModelInfo>& AmpCore::models()
{
    using C = Control;
    auto knob = [] (const char* id, const char* label) { return C { id, label, C::knob, {} }; };
    auto toggle = [] (const char* id, const char* label, const char* off, const char* on) { return C { id, label, C::toggle, { off, on } }; };
    const std::vector<C> reverbCombo { toggle ("channel", "Channel", "Normal", "Vibrato"), toggle ("bright", "Bright", "Off", "On"),
                                       knob ("gain", "Volume"), knob ("treble", "Treble"), knob ("mid", "Middle"), knob ("bass", "Bass"),
                                       knob ("reverb", "Reverb"), knob ("speed", "Speed"), knob ("intensity", "Intensity") };
    const std::vector<C> earlier { knob ("gain", "Gain"), knob ("bass", "Bass"), knob ("mid", "Mid"), knob ("treble", "Treble"),
                                   knob ("presence", "Presence"), knob ("master", "Master") };

    static const std::vector<ModelInfo> all {
        { "Clean",  "The first Amp's clean model",  "The first Amp's clean model.",  Scale::zeroToTen, cab2x12, earlier, true },
        { "Crunch", "The first Amp's crunch model", "The first Amp's crunch model.", Scale::zeroToTen, cab2x12, earlier, true },
        { "Lead",   "The first Amp's lead model",   "The first Amp's lead model.",   Scale::zeroToTen, cab2x12, earlier, true },
        { "Heavy",  "The first Amp's heavy model",  "The first Amp's heavy model.",  Scale::zeroToTen, cab4x12, earlier, true },
        { "Bass",   "The first Amp's bass model",   "The first Amp's bass model.",   Scale::zeroToTen, cabBass, earlier, true },

        { "Silverface 4x10 combo", "Glassy clean, dripping reverb, throbbing tremolo",
          "Glassy, deep clean with a spring reverb that drips and a tremolo that throbs. Breaks up late and sweetly.",
          Scale::oneToTen, cab4x10Open, reverbCombo },

        { "Tweed 4x10 combo", "Loose, warm growl that breaks up early",
          "Loose, warm growl that breaks up early and gets fat and hairy. Two inputs to blend.",
          Scale::oneToTwelve, cab4x10Open,
          { knob ("gain", "Bright"), knob ("volume2", "Normal"), knob ("treble", "Treble"), knob ("bass", "Bass"),
            knob ("mid", "Middle"), knob ("presence", "Presence") } },

        { "Tweed 1x12 combo", "Small combo that sags into a gritty roar",
          "A small combo with one tone knob. Sweet when low; turned up it sags and squashes into a thick, gritty roar.",
          Scale::oneToTwelve, cab1x12Small,
          { knob ("gain", "Volume"), knob ("tone", "Tone") } },

        { "Class A 2x12 combo", "Chiming top, soft compressed breakup",
          "Chiming class A: a jangly, glassy top and a soft, compressed breakup. Cut tames the highs.",
          Scale::zeroToTen, cab2x12Bright,
          { knob ("gain", "Volume"), knob ("treble", "Treble"), knob ("bass", "Bass"), knob ("cut", "Cut") } },

        { "Plexi 4x12 stack", "Big, open crunch when it's loud",
          "Big, bright crunch from a head with no master volume: chords stay open, leads sing when it's loud.",
          Scale::zeroToTen, cab4x12Warm,
          { knob ("presence", "Presence"), knob ("bass", "Bass"), knob ("mid", "Middle"), knob ("treble", "Treble"),
            knob ("gain", "Loud"), knob ("volume2", "Normal") } },

        { "High gain 4x12 stack", "Tight, saturated rhythm and long leads",
          "Tight, saturated high gain for heavy rhythm and long-sustaining leads.",
          Scale::zeroToTen, cab4x12Tight,
          { knob ("gain", "Gain"), knob ("bass", "Low"), knob ("mid", "Mid"), knob ("treble", "High"),
            knob ("master", "Master"), knob ("resonance", "Resonance"), knob ("presence", "Presence") } },

        { "Tube 8x10 bass stack", "Deep, round lows and a growl when pushed",
          "A big valve bass amp: deep, round lows and a growl when pushed, with a five-way mid selector.",
          Scale::zeroToTen, cab8x10,
          { knob ("gain", "Gain"), knob ("bass", "Bass"), knob ("mid", "Mid"),
            C { "midfreq", "Frequency", C::choice, { "220", "450", "800", "1.6k", "3k" } },
            knob ("treble", "Treble"), knob ("master", "Master"),
            toggle ("deep", "Deep", "Off", "On"), toggle ("edge", "Edge", "Off", "On") } },

        { "Silverface 2x12 combo", "Loud, sparkling clean with headroom to spare",
          "The same circuit as the 4x10 with four output valves and two twelves: loud, sparkling and clean almost all the way up, "
          "with the spring reverb and tremolo.",
          Scale::oneToTen, cab2x12Open, reverbCombo },

        { "Solid state 2x12 chorus", "Crystal clean, with a wide stereo chorus",
          "Transistors instead of valves: crystal clean at any volume, with a chorus that puts the dry sound on one speaker "
          "and a moving copy on the other. Distortion is a hard, buzzy clip.",
          Scale::zeroToTen, cab2x12Clean,
          { toggle ("bright", "Bright", "Off", "On"), C { "effect", "Effect", C::choice, { "Off", "Chorus", "Vibrato" } },
            knob ("gain", "Volume"), knob ("treble", "Treble"), knob ("mid", "Middle"), knob ("bass", "Bass"),
            knob ("distortion", "Distortion"), knob ("reverb", "Reverb"), knob ("speed", "Speed"), knob ("depth", "Depth") } },

        { "Flip-top 1x15 bass", "Round, warm, thumpy bass",
          "A small valve bass combo with one fifteen in a closed box: round, warm and thumpy, the low end of countless records. "
          "Pushed, it softens into a gentle growl.",
          Scale::zeroToTen, cab1x15Closed,
          { knob ("gain", "Volume"), knob ("bass", "Bass"), knob ("treble", "Treble") } },

        { "British 100 W 4x12 stack", "Huge, firm clean and a thick, articulate drive",
          "A hundred-watt head with a stiff power supply and a firm 4x12: loud, solid cleans with a lot of headroom, and a "
          "thick, articulate drive when it's turned up, every note of a chord still clear.",
          Scale::zeroToTen, cab4x12Firm,
          { knob ("volume2", "Normal"), knob ("gain", "Brilliant"), knob ("bass", "Bass"), knob ("treble", "Treble"),
            knob ("mid", "Middle"), knob ("presence", "Presence"), knob ("master", "Master") } },

        { "Your capture", "A real amp, captured and played by Neural Amp Modeler",
          "A capture of a real amp (a .nam file), played by Neural Amp Modeler. It's the amp at the settings it was captured "
          "at: Input sets how hard you hit it, and the tone controls shape what comes out.",
          Scale::zeroToTen, cab4x12Warm,
          { knob ("gain", "Input"), knob ("bass", "Bass"), knob ("mid", "Middle"), knob ("treble", "Treble") } },
    };
    return all;
}

//==============================================================================
/** Starting points for each model; knob values are 0 to 10 inside (see knobText for the faces). */
inline const std::vector<AmpCore::Preset>& AmpCore::presets()
{
    // Faces read 1 to 10 or 1 to 12 on some models: these turn a face number into the 0 to 10 inside
    auto ten = [] (float face) { return (face - 1.0f) / 0.9f; };
    auto twelve = [] (float face) { return (face - 1.0f) / 1.1f; };

    static const std::vector<Preset> all {
        { reverb4x10, "Home",           { { "channel", 1 }, { "bright", 0 }, { "gain", ten (4) }, { "treble", ten (6.5f) }, { "mid", ten (4) },
                                          { "bass", ten (3.5f) }, { "reverb", ten (3) }, { "speed", ten (5) }, { "intensity", 0 } } },
        { reverb4x10, "Sparkle",        { { "channel", 1 }, { "bright", 1 }, { "gain", ten (3.5f) }, { "treble", ten (7) }, { "mid", ten (3) },
                                          { "bass", ten (3) }, { "reverb", ten (3.5f) }, { "intensity", 0 } } },
        { reverb4x10, "Drip",           { { "channel", 1 }, { "bright", 0 }, { "gain", ten (5) }, { "treble", ten (6.5f) }, { "mid", ten (5) },
                                          { "bass", ten (3) }, { "reverb", ten (7.5f) }, { "intensity", 0 } } },
        { reverb4x10, "Throb",          { { "channel", 1 }, { "bright", 0 }, { "gain", ten (4) }, { "treble", ten (6) }, { "mid", ten (4) },
                                          { "bass", ten (4) }, { "reverb", ten (3) }, { "speed", ten (5.5f) }, { "intensity", ten (7) } } },
        { reverb4x10, "Slow pulse",     { { "channel", 1 }, { "gain", ten (3.5f) }, { "treble", ten (5) }, { "mid", ten (5) },
                                          { "bass", ten (4) }, { "reverb", ten (4) }, { "speed", ten (2) }, { "intensity", ten (8) } } },
        { reverb4x10, "Turned up",      { { "channel", 1 }, { "bright", 0 }, { "gain", ten (8) }, { "treble", ten (5) }, { "mid", ten (6) },
                                          { "bass", ten (3) }, { "reverb", ten (2) }, { "intensity", 0 } } },
        { reverb4x10, "Normal channel", { { "channel", 0 }, { "bright", 0 }, { "gain", ten (4.5f) }, { "treble", ten (6) }, { "mid", ten (5) },
                                          { "bass", ten (4) } } },

        { tweed4x10, "Home",              { { "gain", twelve (5) }, { "volume2", twelve (2) }, { "treble", twelve (7) }, { "bass", twelve (5) },
                                          { "mid", twelve (7) }, { "presence", twelve (6) } } },
        { tweed4x10, "Both up",           { { "gain", twelve (9) }, { "volume2", twelve (7) }, { "treble", twelve (6) }, { "bass", twelve (4) },
                                          { "mid", twelve (8) }, { "presence", twelve (6) } } },
        { tweed4x10, "Edge",              { { "gain", twelve (3.5f) }, { "volume2", twelve (1) }, { "treble", twelve (8) }, { "bass", twelve (4) },
                                          { "mid", twelve (6) }, { "presence", twelve (7) } } },
        { tweed4x10, "Harmonica",         { { "gain", twelve (1) }, { "volume2", twelve (8) }, { "treble", twelve (5) }, { "bass", twelve (6) },
                                          { "mid", twelve (9) }, { "presence", twelve (4) } } },
        { tweed4x10, "Bass player",       { { "gain", twelve (1) }, { "volume2", twelve (5) }, { "treble", twelve (4) }, { "bass", twelve (7) },
                                          { "mid", twelve (6) }, { "presence", twelve (3) } } },

        { tweed1x12, "Home",                { { "gain", twelve (5) }, { "tone", twelve (7) } } },
        { tweed1x12, "Quiet room",          { { "gain", twelve (2.5f) }, { "tone", twelve (6) } } },
        { tweed1x12, "Dirty",               { { "gain", twelve (8) }, { "tone", twelve (8) } } },
        { tweed1x12, "All the way",         { { "gain", twelve (12) }, { "tone", twelve (9) } } },
        { tweed1x12, "Dark",                { { "gain", twelve (4) }, { "tone", twelve (2.5f) } } },

        { classA2x12, "Home",              { { "gain", 4.0f }, { "treble", 6.0f }, { "bass", 5.0f }, { "cut", 3.0f } } },
        { classA2x12, "Jangle",            { { "gain", 3.0f }, { "treble", 8.0f }, { "bass", 4.0f }, { "cut", 2.0f } } },
        { classA2x12, "Pushed",            { { "gain", 7.5f }, { "treble", 6.0f }, { "bass", 5.0f }, { "cut", 5.0f } } },
        { classA2x12, "Wide open",         { { "gain", 10.0f }, { "treble", 5.0f }, { "bass", 6.0f }, { "cut", 6.5f } } },
        { classA2x12, "Soft",              { { "gain", 3.5f }, { "treble", 3.5f }, { "bass", 6.0f }, { "cut", 7.0f } } },

        { plexi4x12, "Home",            { { "presence", 5.0f }, { "bass", 4.0f }, { "mid", 7.0f }, { "treble", 6.0f }, { "gain", 6.5f }, { "volume2", 3.0f } } },
        { plexi4x12, "Everything on ten", { { "presence", 6.0f }, { "bass", 5.0f }, { "mid", 8.0f }, { "treble", 6.0f }, { "gain", 10.0f }, { "volume2", 8.0f } } },
        { plexi4x12, "Edge of breakup", { { "presence", 5.0f }, { "bass", 4.0f }, { "mid", 6.0f }, { "treble", 6.5f }, { "gain", 4.0f }, { "volume2", 2.0f } } },
        { plexi4x12, "Rhythm",          { { "presence", 4.0f }, { "bass", 5.0f }, { "mid", 7.0f }, { "treble", 5.0f }, { "gain", 7.5f }, { "volume2", 5.0f } } },
        { plexi4x12, "Dark and loud",   { { "presence", 2.0f }, { "bass", 6.0f }, { "mid", 6.0f }, { "treble", 3.5f }, { "gain", 3.0f }, { "volume2", 9.0f } } },

        { highGain4x12, "Home",              { { "gain", 6.0f }, { "bass", 6.0f }, { "mid", 4.5f }, { "treble", 6.0f }, { "master", 7.0f }, { "resonance", 6.0f }, { "presence", 5.0f } } },
        { highGain4x12, "Chug",              { { "gain", 8.0f }, { "bass", 7.0f }, { "mid", 3.0f }, { "treble", 6.5f }, { "master", 7.5f }, { "resonance", 7.5f }, { "presence", 6.0f } } },
        { highGain4x12, "Lead",              { { "gain", 7.5f }, { "bass", 5.0f }, { "mid", 6.5f }, { "treble", 5.5f }, { "master", 7.0f }, { "resonance", 4.0f }, { "presence", 4.5f } } },
        { highGain4x12, "Crunch",            { { "gain", 3.0f }, { "bass", 5.0f }, { "mid", 6.0f }, { "treble", 6.0f }, { "master", 8.0f }, { "resonance", 5.0f }, { "presence", 5.0f } } },
        { highGain4x12, "Wall",              { { "gain", 10.0f }, { "bass", 6.5f }, { "mid", 2.0f }, { "treble", 7.0f }, { "master", 8.0f }, { "resonance", 8.0f }, { "presence", 7.0f } } },

        { tube8x10, "Home",              { { "gain", 4.0f }, { "bass", 6.0f }, { "mid", 5.0f }, { "midfreq", 2 }, { "treble", 5.0f }, { "master", 8.0f }, { "deep", 0 }, { "edge", 0 } } },
        { tube8x10, "Growl",             { { "gain", 7.5f }, { "bass", 5.5f }, { "mid", 7.0f }, { "midfreq", 2 }, { "treble", 5.5f }, { "master", 9.0f }, { "deep", 0 }, { "edge", 0 } } },
        { tube8x10, "Deep",              { { "gain", 3.5f }, { "bass", 6.5f }, { "mid", 4.0f }, { "midfreq", 1 }, { "treble", 3.5f }, { "master", 8.0f }, { "deep", 1 }, { "edge", 0 } } },
        { tube8x10, "Pick attack",       { { "gain", 4.5f }, { "bass", 5.0f }, { "mid", 6.0f }, { "midfreq", 3 }, { "treble", 6.0f }, { "master", 8.0f }, { "deep", 0 }, { "edge", 1 } } },
        { tube8x10, "Scooped",           { { "gain", 5.0f }, { "bass", 7.0f }, { "mid", 2.5f }, { "midfreq", 1 }, { "treble", 6.5f }, { "master", 8.0f }, { "deep", 1 }, { "edge", 1 } } },

        { reverb2x12, "Home",           { { "channel", 1 }, { "bright", 1 }, { "gain", ten (4) }, { "treble", ten (6) }, { "mid", ten (4.5f) },
                                          { "bass", ten (3.5f) }, { "reverb", ten (3) }, { "speed", ten (5) }, { "intensity", 0 } } },
        { reverb2x12, "Surf",           { { "channel", 1 }, { "bright", 1 }, { "gain", ten (5) }, { "treble", ten (7.5f) }, { "mid", ten (5) },
                                          { "bass", ten (3) }, { "reverb", ten (8.5f) }, { "intensity", 0 } } },
        { reverb2x12, "Pedal platform", { { "channel", 0 }, { "bright", 0 }, { "gain", ten (3.5f) }, { "treble", ten (5.5f) }, { "mid", ten (5) },
                                          { "bass", ten (4) } } },
        { reverb2x12, "Shimmer",        { { "channel", 1 }, { "bright", 1 }, { "gain", ten (3) }, { "treble", ten (6.5f) }, { "mid", ten (3) },
                                          { "bass", ten (3.5f) }, { "reverb", ten (4) }, { "speed", ten (6.5f) }, { "intensity", ten (4) } } },
        { reverb2x12, "Turned up",      { { "channel", 1 }, { "bright", 0 }, { "gain", ten (9) }, { "treble", ten (5) }, { "mid", ten (6) },
                                          { "bass", ten (3) }, { "reverb", ten (2) }, { "intensity", 0 } } },

        { chorus2x12, "Home",           { { "bright", 1 }, { "effect", 1 }, { "gain", 4.0f }, { "treble", 6.0f }, { "mid", 5.0f }, { "bass", 5.0f },
                                          { "distortion", 0 }, { "reverb", 2.5f }, { "speed", 3.0f }, { "depth", 4.0f } } },
        { chorus2x12, "Dry and clean",  { { "bright", 0 }, { "effect", 0 }, { "gain", 4.0f }, { "treble", 5.5f }, { "mid", 5.0f }, { "bass", 5.0f },
                                          { "distortion", 0 }, { "reverb", 0 } } },
        { chorus2x12, "Vibrato",        { { "bright", 1 }, { "effect", 2 }, { "gain", 4.0f }, { "treble", 6.0f }, { "mid", 5.0f }, { "bass", 5.0f },
                                          { "distortion", 0 }, { "reverb", 2.0f }, { "speed", 5.5f }, { "depth", 3.5f } } },
        { chorus2x12, "Wash",           { { "bright", 1 }, { "effect", 1 }, { "gain", 3.5f }, { "treble", 6.5f }, { "mid", 4.0f }, { "bass", 4.5f },
                                          { "distortion", 0 }, { "reverb", 6.0f } } },
        { chorus2x12, "Buzz",           { { "bright", 0 }, { "effect", 0 }, { "gain", 4.0f }, { "treble", 5.0f }, { "mid", 6.0f }, { "bass", 5.0f },
                                          { "distortion", 6.0f }, { "reverb", 1.5f } } },

        { flipTop1x15, "Home",          { { "gain", 4.0f }, { "bass", 6.0f }, { "treble", 4.5f } } },
        { flipTop1x15, "Thump",         { { "gain", 3.5f }, { "bass", 7.5f }, { "treble", 2.5f } } },
        { flipTop1x15, "Fingers",       { { "gain", 5.0f }, { "bass", 6.0f }, { "treble", 5.5f } } },
        { flipTop1x15, "Pushed",        { { "gain", 8.5f }, { "bass", 5.5f }, { "treble", 5.0f } } },

        { british4x12, "Home",          { { "volume2", 5.0f }, { "gain", 3.0f }, { "bass", 5.0f }, { "treble", 5.5f }, { "mid", 6.0f }, { "presence", 4.5f }, { "master", 8.0f } } },
        { british4x12, "Big clean",     { { "volume2", 3.0f }, { "gain", 2.0f }, { "bass", 5.5f }, { "treble", 6.0f }, { "mid", 5.0f }, { "presence", 4.0f }, { "master", 7.5f } } },
        { british4x12, "Cranked",       { { "volume2", 7.0f }, { "gain", 8.0f }, { "bass", 5.0f }, { "treble", 5.5f }, { "mid", 7.0f }, { "presence", 5.0f }, { "master", 10.0f } } },
        { british4x12, "Power chords",  { { "volume2", 8.5f }, { "gain", 5.0f }, { "bass", 6.0f }, { "treble", 5.0f }, { "mid", 6.5f }, { "presence", 4.0f }, { "master", 9.0f } } },
        { british4x12, "Lead",          { { "volume2", 6.0f }, { "gain", 10.0f }, { "bass", 4.5f }, { "treble", 5.0f }, { "mid", 8.0f }, { "presence", 5.5f }, { "master", 9.0f } } },

        { capture, "Home",              { { "gain", 5.0f }, { "bass", 5.0f }, { "mid", 5.0f }, { "treble", 5.0f } } },
        { capture, "Darker",            { { "gain", 5.0f }, { "bass", 5.5f }, { "mid", 5.0f }, { "treble", 3.5f } } },
    };
    return all;
}

//==============================================================================
/**
    Built-in cabinet impulse responses, generated rather than recorded.

    Each cabinet is described by the things that give real speaker cabinets their sound:
    the low-end roll-off and box/speaker resonance, the upper-mid presence peak, the
    steep top-end roll-off, and the cone "breakup" - a cluster of narrow peaks and dips
    between ~1.5 and 8 kHz that plain EQ curves don't have. Moving the mic from the
    centre of the cone to its edge darkens it and changes the breakup pattern. An
    open-back cab also gets the reflection of the sound from its open back.

    That magnitude response is turned into a minimum-phase impulse response, which is how a
    close-miked speaker behaves (energy arrives immediately, no pre-ringing).
*/
inline std::vector<float> AmpCore::makeCabIr (int cabIndex, float micPos, double sampleRate)
{
    using T = Biquad::Type;
    struct F { T type; float hz, q, db; };
    const float lpScale = 1.3f - 0.65f * micPos;       // centre is brighter
    const float presDb = 3.0f - 6.0f * micPos;
    std::vector<F> shape;
    int seed = 0;
    float breakupDb = 5.0f;
    bool openBack = false;

    switch ((Cab) cabIndex)
    {
        // The first Amp's cabinets, unchanged
        case cab1x12: seed = 11; openBack = true;
                      shape = { { T::highPass, 85, 0.8f, 0 }, { T::bell, 120, 1.4f, 4 }, { T::bell, 2200, 1.3f, 3 + presDb },
                                { T::lowPass, 5600 * lpScale, 0.7f, 0 }, { T::lowPass, 6800 * lpScale, 0.6f, 0 } }; break;
        case cab2x12: seed = 23;
                      shape = { { T::highPass, 75, 0.8f, 0 }, { T::bell, 110, 1.5f, 5 }, { T::bell, 1900, 1.2f, 2.5f + presDb },
                                { T::lowPass, 5200 * lpScale, 0.7f, 0 }, { T::lowPass, 5800 * lpScale, 0.6f, 0 } }; break;
        case cab4x12: seed = 37; breakupDb = 6.0f;
                      shape = { { T::highPass, 72, 0.9f, 0 }, { T::bell, 100, 1.6f, 6 }, { T::bell, 400, 1.0f, -2.5f },
                                { T::bell, 2600, 1.6f, 4 + presDb }, { T::lowPass, 4800 * lpScale, 0.75f, 0 }, { T::lowPass, 5200 * lpScale, 0.6f, 0 } }; break;
        case cabBass: seed = 53; breakupDb = 4.0f;
                      shape = { { T::highPass, 38, 0.8f, 0 }, { T::bell, 75, 1.2f, 4 }, { T::bell, 800, 0.9f, -3 },
                                { T::bell, 2000, 1.4f, presDb }, { T::lowPass, 3600 * lpScale, 0.7f, 0 }, { T::lowPass, 4300 * lpScale, 0.6f, 0 } }; break;

        // Four tens in an open back: tight lows, a bright, airy top
        case cab4x10Open: seed = 61; openBack = true;
                      shape = { { T::highPass, 72, 0.75f, 0 }, { T::bell, 105, 1.3f, 3 }, { T::bell, 600, 0.9f, -1.5f },
                                { T::bell, 2600, 1.2f, 4 + presDb }, { T::lowPass, 6000 * lpScale, 0.7f, 0 }, { T::lowPass, 7200 * lpScale, 0.6f, 0 } }; break;
        // Two twelves, open back, bright alnico speakers: a chiming peak high up
        case cab2x12Bright: seed = 71; openBack = true; breakupDb = 6.0f;
                      shape = { { T::highPass, 80, 0.75f, 0 }, { T::bell, 120, 1.3f, 3 }, { T::bell, 1000, 1.0f, -1.5f },
                                { T::bell, 3400, 1.4f, 5 + presDb }, { T::lowPass, 6500 * lpScale, 0.7f, 0 }, { T::lowPass, 7600 * lpScale, 0.6f, 0 } }; break;
        // Four twelves, closed back, low-power speakers: warm, thick mids, early top roll-off
        case cab4x12Warm: seed = 83;
                      shape = { { T::highPass, 70, 0.9f, 0 }, { T::bell, 105, 1.5f, 5 }, { T::bell, 400, 1.0f, -1.5f },
                                { T::bell, 1800, 1.2f, 3.5f + presDb }, { T::bell, 3000, 1.6f, 2 }, { T::lowPass, 4600 * lpScale, 0.75f, 0 },
                                { T::lowPass, 5400 * lpScale, 0.6f, 0 } }; break;
        // One twelve in a small open-back box: boxy, honky, little low end
        case cab1x12Small: seed = 97; openBack = true;
                      shape = { { T::highPass, 95, 0.7f, 0 }, { T::bell, 140, 1.3f, 2.5f }, { T::bell, 1200, 0.8f, 1.5f },
                                { T::bell, 2600, 1.5f, 3 + presDb }, { T::lowPass, 5000 * lpScale, 0.7f, 0 }, { T::lowPass, 6000 * lpScale, 0.6f, 0 } }; break;
        // Four twelves, closed back, modern speakers: tight thump, scooped lower mids, an aggressive upper peak
        case cab4x12Tight: seed = 101; breakupDb = 6.5f;
                      shape = { { T::highPass, 75, 1.0f, 0 }, { T::bell, 95, 1.6f, 6 }, { T::bell, 700, 1.0f, -3 },
                                { T::bell, 2400, 1.6f, 4 + presDb }, { T::bell, 4600, 2.5f, 3 }, { T::lowPass, 5600 * lpScale, 0.75f, 0 },
                                { T::lowPass, 6200 * lpScale, 0.6f, 0 } }; break;
        // Eight tens, closed: deep and even, a soft top
        case cab8x10: seed = 113; breakupDb = 4.0f;
                      shape = { { T::highPass, 40, 0.9f, 0 }, { T::bell, 70, 1.3f, 5 }, { T::bell, 600, 0.9f, -2 },
                                { T::bell, 2200, 1.3f, 2 + presDb }, { T::lowPass, 3800 * lpScale, 0.7f, 0 }, { T::lowPass, 4500 * lpScale, 0.6f, 0 } }; break;

        // Two twelves, open back, heavy ceramic speakers: big, tight lows, a scooped middle, a clear top
        case cab2x12Open: seed = 127; openBack = true;
                      shape = { { T::highPass, 70, 0.8f, 0 }, { T::bell, 90, 1.3f, 4 }, { T::bell, 500, 0.8f, -2.5f },
                                { T::bell, 2800, 1.3f, 3.5f + presDb }, { T::lowPass, 6400 * lpScale, 0.7f, 0 }, { T::lowPass, 7400 * lpScale, 0.6f, 0 } }; break;
        // Two twelves, open back, made for clean sounds: flat, wide and smooth on top
        case cab2x12Clean: seed = 131; openBack = true; breakupDb = 3.5f;
                      shape = { { T::highPass, 75, 0.75f, 0 }, { T::bell, 100, 1.3f, 2.5f }, { T::bell, 2400, 1.0f, 2 + presDb },
                                { T::lowPass, 7000 * lpScale, 0.7f, 0 }, { T::lowPass, 8200 * lpScale, 0.6f, 0 } }; break;
        // Four twelves, closed back, heavy, stiff speakers: firm lows, even mids, a clear, extended top
        case cab4x12Firm: seed = 157; breakupDb = 4.5f;
                      shape = { { T::highPass, 68, 1.0f, 0 }, { T::bell, 85, 1.5f, 5 }, { T::bell, 450, 1.0f, -1.5f },
                                { T::bell, 2300, 1.3f, 3 + presDb }, { T::lowPass, 6200 * lpScale, 0.75f, 0 }, { T::lowPass, 7000 * lpScale, 0.6f, 0 } }; break;
        // One fifteen in a closed box: a round low thump, little above 3 kHz
        case cab1x15Closed: seed = 149; breakupDb = 3.5f;
                      shape = { { T::highPass, 45, 0.9f, 0 }, { T::bell, 70, 1.2f, 5 }, { T::bell, 700, 0.9f, -1.5f },
                                { T::bell, 1600, 1.4f, 1.5f + presDb }, { T::lowPass, 2800 * lpScale, 0.7f, 0 }, { T::lowPass, 3400 * lpScale, 0.6f, 0 } }; break;

        case cabOff: case cabCustom: case numCabs:
            return { 1.0f };
    }

    // Cone breakup: narrow resonances whose pattern depends on the cab and (partly) the mic spot
    SynthCore::Random rng (seed);
    SynthCore::Random micRng (seed * 7 + (int) std::lround (micPos * 4.0f));
    for (int i = 0; i < 9; ++i)
    {
        const float f = 1400.0f * std::pow (6.5f, rng.nextFloat());
        const float q = 3.0f + rng.nextFloat() * 6.0f;
        float g = (rng.nextFloat() * 2.0f - 1.0f) * breakupDb;
        g = g * (1.0f - micPos * 0.4f) + (micRng.nextFloat() * 2.0f - 1.0f) * breakupDb * 0.4f * micPos;
        shape.push_back ({ T::bell, f, q, g });
    }

    std::vector<Biquad> filters (shape.size());
    for (size_t i = 0; i < shape.size(); ++i)
        filters[i].set (shape[i].type, shape[i].hz, shape[i].q, shape[i].db, sampleRate);

    int order = 13;
    while ((1 << order) < (int) (sampleRate * 0.17) && order < 16) ++order;     // ~8192 bins at 48 kHz
    const int n = 1 << order;
    std::vector<float> mag ((size_t) n / 2 + 1);

    for (int k = 0; k <= n / 2; ++k)
    {
        const double f = std::max (1.0, k * sampleRate / n);
        double db = 0.0;
        for (auto& flt : filters)
            db += flt.magnitudeDb (std::min (f, sampleRate * 0.499), sampleRate);
        mag[(size_t) k] = (float) std::pow (10.0, dspmath::jlimit (-120.0, 40.0, db) / 20.0);
    }

    const int length = (int) std::lround (sampleRate * 0.045);     // 45 ms
    auto ir = minimumPhaseIr (mag, order, length);

    // Open back: the sound from the back of the cone reflects off the wall behind the cab
    if (openBack)
    {
        const int d = (int) std::lround (sampleRate * 0.0018);
        auto dry = ir;
        float lp = 0.0f;
        const float a = std::exp (-dspmath::MathConstants<float>::twoPi * 2500.0f / (float) sampleRate);
        for (int i = d; i < length; ++i)
        {
            lp = a * lp + (1.0f - a) * dry[(size_t) (i - d)];
            ir[(size_t) i] -= 0.35f * lp;
        }
    }

    normaliseIr (ir, sampleRate);
    return ir;
}

} // namespace elsewhere
