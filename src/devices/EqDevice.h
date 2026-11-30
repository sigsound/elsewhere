// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceBase.h"
#include "Dsp.h"
#include "../Presets.h"

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere EQ: 8-band parametric EQ with a high-pass, low shelf, four bells,
    high shelf and low-pass, a response graph and a spectrum analyzer.
*/
class EqDevice : public ElsewhereDevice
{
public:
    static constexpr const char* xmlTypeName = "elsewhereEQ";
    static constexpr int numBands = 8;

    struct BandInfo { const char* name; Biquad::Type type; float freq; float q; bool on; };
    static const BandInfo& bandInfo (int i)
    {
        static const BandInfo info[numBands] = {
            { "Low Cut",    Biquad::Type::highPass,  30.0f,    0.71f, false },
            { "Low",        Biquad::Type::lowShelf,  80.0f,    0.71f, true  },
            { "Low Mid",    Biquad::Type::bell,      200.0f,   0.8f,  true  },
            { "Mid",        Biquad::Type::bell,      600.0f,   0.8f,  true  },
            { "Upper Mid",  Biquad::Type::bell,      2000.0f,  0.8f,  true  },
            { "Presence",   Biquad::Type::bell,      5000.0f,  0.8f,  true  },
            { "High",       Biquad::Type::highShelf, 10000.0f, 0.71f, true  },
            { "High Cut",   Biquad::Type::lowPass,   18000.0f, 0.71f, false },
        };
        return info[i];
    }

    struct Band { Param on, freq, gain, q, slope; };

    EqDevice (te::PluginCreationInfo info) : ElsewhereDevice (info)
    {
        for (int i = 0; i < numBands; ++i)
        {
            auto& b = bandInfo (i);
            auto id = "b" + juce::String (i + 1);
            auto nm = juce::String (b.name) + " ";
            bands[(size_t) i].on   = addParameter (id + "on", nm + "On", b.on ? 1.0f : 0.0f, stepped (0, 1), onOffText);
            bands[(size_t) i].freq = addParameter (id + "freq", nm + "Frequency", b.freq, freqRange (20.0f, 20000.0f), hzText);

            if (isFilter (i))
                bands[(size_t) i].slope = addParameter (id + "slope", nm + "Slope", 1.0f, stepped (0, 2),
                                                        [] (float v) { return juce::String (12 << juce::roundToInt (v)) + " dB/oct"; });
            else
                bands[(size_t) i].gain = addParameter (id + "gain", nm + "Gain", 0.0f, { -24.0f, 24.0f }, dbText);

            bands[(size_t) i].q = addParameter (id + "q", nm + "Q", b.q, skewed (0.1f, 18.0f, 1.0f),
                                                [] (float v) { return juce::String (v, 2); });
        }

        outputGain = addParameter ("output", "Output", 0.0f, { -24.0f, 24.0f }, dbText);
        spectrumMode = juce::jlimit (0, 2, (int) state.getProperty (spectrumID, (int) Spectrum::post));
    }

    //==============================================================================
    /** What the analyzer behind the graph shows: the sound coming in, going out, or nothing. */
    enum class Spectrum { off, pre, post };
    static inline const juce::Identifier spectrumID { "spectrum" }, presetNameID { "presetName" };

    Spectrum getSpectrum() const            { return (Spectrum) spectrumMode.load(); }

    void setSpectrum (Spectrum m)
    {
        spectrumMode = (int) m;
        state.setProperty (spectrumID, (int) m, nullptr);
    }

    /** The preset last loaded, as "Drums \xc2\xb7 Kick \xc2\xb7 Punch" (empty for none). */
    juce::String getPresetName() const      { return state.getProperty (presetNameID).toString(); }

    //==============================================================================
    /** A factory preset: a category (an instrument family), a name, and the bands it uses. Bands
        it doesn't mention are switched off. */
    struct BandSetting { int band; float freq, gain, q; int slope; };

    struct Preset
    {
        juce::String category, name;
        std::vector<BandSetting> bands;
        juce::String getFullName() const    { return category + juce::String::fromUTF8 (" \xc2\xb7 ") + name; }
    };

    static const std::vector<Preset>& getFactoryPresets();

    /** Sets every band (and the output, to 0 dB) from a preset, as one undoable step. */
    void loadPreset (const Preset& p)
    {
        edit.getUndoManager().beginNewTransaction ("Load " + p.name);

        auto set = [] (Param& prm, float v)
        {
            auto& ap = prm.param();
            ap.parameterChangeGestureBegin();
            ap.setParameter (v, juce::sendNotification);
            ap.parameterChangeGestureEnd();
        };

        for (int b = 0; b < numBands; ++b)
        {
            auto& band = bands[(size_t) b];
            auto& info = bandInfo (b);
            const BandSetting* bs = nullptr;

            for (auto& x : p.bands)
                if (x.band == b)
                    bs = &x;

            set (band.on, bs != nullptr ? 1.0f : 0.0f);
            set (band.freq, bs != nullptr ? bs->freq : info.freq);
            set (band.q, bs != nullptr && bs->q > 0.0f ? bs->q : info.q);

            if (isFilter (b))
                set (band.slope, bs != nullptr ? (float) bs->slope : 1.0f);
            else
                set (band.gain, bs != nullptr ? bs->gain : 0.0f);
        }

        set (outputGain, 0.0f);
        state.setProperty (presetNameID, p.getFullName(), nullptr);
    }

    /** Every band back to where a new EQ starts: nothing changed. */
    void loadFlat()
    {
        Preset flat { "", "Flat", {} };

        for (int b = 1; b < numBands - 1; ++b)
            flat.bands.push_back ({ b, bandInfo (b).freq, 0.0f, bandInfo (b).q, 0 });

        loadPreset (flat);
        state.removeProperty (presetNameID, nullptr);
    }

    /** True when no band changes the sound (every band off, or on at 0 dB, and no cut). */
    bool isFlat() const
    {
        if (std::abs (outputGain.get()) > 0.05f)
            return false;

        for (int b = 0; b < numBands; ++b)
            if (bands[(size_t) b].on.get() > 0.5f && (isFilter (b) || std::abs (bands[(size_t) b].gain.get()) > 0.05f))
                return false;

        return true;
    }

    static bool isFilter (int band)     { return band == 0 || band == numBands - 1; }

    juce::String getName() const override              { return "Elsewhere EQ"; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return "Elsewhere EQ"; }
    int getDeviceViewWidth() const override            { return 820; }
    std::unique_ptr<juce::Component> createDeviceView() override;
    std::unique_ptr<juce::Component> createWindowView() override;
    juce::Point<int> getWindowViewSize() const override    { return { 1120, 720 }; }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        // (The engine can do this while audio is still running through the device)
        const juce::SpinLock::ScopedLockType dspGuard (dspLock);
        rate = info.sampleRate;
        for (auto& stages : filters) for (auto& f : stages) f.reset();
        cachedHash = 0;
    }

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        const juce::SpinLock::ScopedTryLockType dspGuard (dspLock);

        if (! dspGuard.isLocked())
            return;     // being set up again for a new rate or buffer size

        if (fc.destBuffer == nullptr)
            return;

        juce::ScopedNoDenormals noDenormals;
        updateCoefficientsIfNeeded();

        auto& buf = *fc.destBuffer;
        const int numCh = juce::jmin (2, buf.getNumChannels());

        if (spectrumMode.load() == (int) Spectrum::pre)
            feedAnalyzer (buf, fc.bufferStartSample, fc.bufferNumSamples, numCh);
        const float out = juce::Decibels::decibelsToGain (outputGain.get());

        for (int ch = 0; ch < numCh; ++ch)
        {
            auto* d = buf.getWritePointer (ch, fc.bufferStartSample);

            for (int i = 0; i < fc.bufferNumSamples; ++i)
            {
                float x = d[i];

                for (int b = 0; b < numBands; ++b)
                    if (activeStages[(size_t) b] > 0)
                        for (int s = 0; s < activeStages[(size_t) b]; ++s)
                            x = filters[(size_t) b][(size_t) s].process (x, ch);

                d[i] = x * out;
            }
        }

        if (spectrumMode.load() == (int) Spectrum::post)
            feedAnalyzer (buf, fc.bufferStartSample, fc.bufferNumSamples, numCh);
    }

    /** Response of one band at a frequency (UI thread), e.g. to shade the selected band. */
    double getBandResponseDb (int b, double freq) const
    {
        if (bands[(size_t) b].on.get() < 0.5f)
            return 0.0;

        Biquad f;
        configure (f, b, getRate());
        return f.magnitudeDb (freq, getRate()) * stagesFor (b);
    }

    /** Takes a mono sum of the block for the analyzer. */
    void feedAnalyzer (const juce::AudioBuffer<float>& buf, int start, int numSamples, int numCh)
    {
        if (analyzerFifo.getFreeSpace() >= numSamples)
        {
            int s1, n1, s2, n2;
            analyzerFifo.prepareToWrite (numSamples, s1, n1, s2, n2);
            auto copy = [&] (int dest, int src, int n)
            {
                for (int i = 0; i < n; ++i)
                {
                    float v = 0.0f;
                    for (int ch = 0; ch < numCh; ++ch)
                        v += buf.getSample (ch, start + src + i);
                    analyzerData[(size_t) (dest + i)] = v / (float) juce::jmax (1, numCh);
                }
            };
            copy (s1, 0, n1);
            if (n2 > 0) copy (s2, n1, n2);
            analyzerFifo.finishedWrite (n1 + n2);
        }
    }

    /** Response of the whole EQ at a frequency (UI thread, from the current parameter values). */
    double getResponseDb (double freq) const
    {
        double total = outputGain.get();
        auto sr = rate > 0 ? rate : 48000.0;

        for (int b = 0; b < numBands; ++b)
        {
            if (bands[(size_t) b].on.get() < 0.5f)
                continue;

            Biquad f;
            configure (f, b, sr);
            total += f.magnitudeDb (freq, sr) * stagesFor (b);
        }

        return total;
    }

    /** Takes analyzer samples (UI thread). */
    int readAnalyzer (float* dest, int max)
    {
        int s1, n1, s2, n2;
        analyzerFifo.prepareToRead (juce::jmin (max, analyzerFifo.getNumReady()), s1, n1, s2, n2);
        std::copy (analyzerData.begin() + s1, analyzerData.begin() + s1 + n1, dest);
        if (n2 > 0) std::copy (analyzerData.begin() + s2, analyzerData.begin() + s2 + n2, dest + n1);
        analyzerFifo.finishedRead (n1 + n2);
        return n1 + n2;
    }

    double getRate() const  { return rate > 0 ? rate : 48000.0; }

    std::array<Band, numBands> bands;
    Param outputGain;

private:
    double rate = 0;
    std::atomic<int> spectrumMode { (int) Spectrum::post };
    std::array<std::array<Biquad, 4>, numBands> filters;
    std::array<int, numBands> activeStages {};
    size_t cachedHash = 0;

    juce::AbstractFifo analyzerFifo { 16384 };
    std::array<float, 16384> analyzerData {};

    int stagesFor (int b) const
    {
        if (! isFilter (b))
            return 1;

        return 1 << juce::jlimit (0, 2, juce::roundToInt (bands[(size_t) b].slope.get()));   // 12/24/48 dB/oct
    }

    void configure (Biquad& f, int b, double sr) const
    {
        auto& band = bands[(size_t) b];
        auto gain = isFilter (b) ? 0.0 : (double) band.gain.get();
        f.set (bandInfo (b).type, band.freq.get(), band.q.get(), gain, sr);
    }

    void updateCoefficientsIfNeeded()
    {
        // Only recompute when something changed (cheap hash of the band values)
        size_t h = std::hash<double>{} (rate);
        for (int b = 0; b < numBands; ++b)
        {
            auto& band = bands[(size_t) b];
            for (float v : { band.on.get(), band.freq.get(), band.q.get(),
                             isFilter (b) ? band.slope.get() : band.gain.get() })
                h = h * 31 + std::hash<float>{} (v);
        }

        if (h == cachedHash)
            return;

        cachedHash = h;

        for (int b = 0; b < numBands; ++b)
        {
            auto on = bands[(size_t) b].on.get() > 0.5f;
            auto stages = on ? stagesFor (b) : 0;

            if (stages > activeStages[(size_t) b])
                for (int s = activeStages[(size_t) b]; s < stages; ++s)
                    filters[(size_t) b][(size_t) s].reset();

            for (int s = 0; s < stages; ++s)
            {
                // Butterworth-ish cascade: keep the band's Q on each stage for a sharper knee
                auto z1 = filters[(size_t) b][(size_t) s].z1, z2 = filters[(size_t) b][(size_t) s].z2;
                configure (filters[(size_t) b][(size_t) s], b, getRate());
                std::copy (z1, z1 + 2, filters[(size_t) b][(size_t) s].z1);
                std::copy (z2, z2 + 2, filters[(size_t) b][(size_t) s].z2);
            }

            activeStages[(size_t) b] = stages;
        }
    }
};

//==============================================================================
/** Which band is chosen in an EQ's views: the graph, the band buttons and the window's columns
    all show it, and any of them can change it. */
struct EqSelection : public juce::ChangeBroadcaster
{
    int band = -1;

    void select (int b)
    {
        if (b == band)
            return;

        band = b;
        sendChangeMessage();
    }
};

namespace EqLook
{
    /** A band's shape as a small line drawing: a cut, a shelf or a bell. */
    inline void drawGlyph (juce::Graphics& g, juce::Rectangle<float> r, Biquad::Type type, juce::Colour c)
    {
        const float l = r.getX(), t = r.getY(), w = r.getWidth(), h = r.getHeight(), b = r.getBottom(), m = r.getCentreY() - h * 0.2f;
        juce::Path p;

        switch (type)
        {
            case Biquad::Type::highPass:  p.startNewSubPath (l, b); p.cubicTo (l + w * 0.3f, b, l + w * 0.35f, m, l + w * 0.6f, m); p.lineTo (l + w, m); break;
            case Biquad::Type::lowPass:   p.startNewSubPath (l, m); p.lineTo (l + w * 0.4f, m); p.cubicTo (l + w * 0.65f, m, l + w * 0.7f, b, l + w, b); break;
            case Biquad::Type::lowShelf:  p.startNewSubPath (l, t); p.lineTo (l + w * 0.3f, t); p.cubicTo (l + w * 0.5f, t, l + w * 0.5f, b, l + w * 0.7f, b); p.lineTo (l + w, b); break;
            case Biquad::Type::highShelf: p.startNewSubPath (l, b); p.lineTo (l + w * 0.3f, b); p.cubicTo (l + w * 0.5f, b, l + w * 0.5f, t, l + w * 0.7f, t); p.lineTo (l + w, t); break;
            case Biquad::Type::bell:      p.startNewSubPath (l, b); p.cubicTo (l + w * 0.35f, b, l + w * 0.35f, t, l + w * 0.5f, t); p.cubicTo (l + w * 0.65f, t, l + w * 0.65f, b, l + w, b); break;
        }

        g.setColour (c);
        g.strokePath (p, juce::PathStrokeType (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    inline juce::String bandValues (EqDevice& eq, int b)
    {
        auto& band = eq.bands[(size_t) b];
        juce::String s = band.freq.param().getCurrentValueAsString();

        if (EqDevice::isFilter (b))
            s << "   " << band.slope.param().getCurrentValueAsString();
        else
            s << "   " << band.gain.param().getCurrentValueAsString() << "   Q " << juce::String (band.q.get(), 2);

        return s;
    }
}

//==============================================================================
/**
    The EQ's graph, on an LED screen: the response curve, a numbered ring for each band (drag
    it to move the band, double-click it to switch the band off or on, scroll over it for Q),
    the chosen band's own shape shaded under the curve, and a spectrum of the sound behind.
*/
class EqGraph : public juce::Component, private juce::Timer, private juce::ChangeListener
{
public:
    EqGraph (EqDevice& d, EqSelection& s) : eq (d), selection (s)
    {
        selection.addChangeListener (this);
        startTimerHz (30);
        setTitle ("EQ graph");
    }

    ~EqGraph() override     { selection.removeChangeListener (this); }

    /** Bigger rings and type, for when the graph has a window to itself. */
    void setLarge (bool shouldBeLarge)      { large = shouldBeLarge; repaint(); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Led::screen());
        g.fillRoundedRectangle (r, large ? 10.0f : 8.0f);

        const auto plot = plotArea();
        const float labelSize = large ? 9.5f : 8.5f;
        g.setFont (juce::FontOptions (labelSize));

        for (double f : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
        {
            auto x = freqToX (f);
            g.setColour (Led::grid());
            g.fillRect (juce::Rectangle<float> (0.75f, plot.getHeight()).withPosition (x, plot.getY()));
            g.setColour (Led::dim());
            g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f),
                        juce::Rectangle<float> (40.0f, 12.0f).withCentre ({ x, plot.getBottom() + 9.0f }).toNearestInt(), juce::Justification::centred);
        }

        for (int db = -18; db <= 18; db += 6)
        {
            auto y = dbToY ((float) db);
            g.setColour (db == 0 ? Led::ink().withAlpha (0.2f) : Led::grid());
            g.fillRect (juce::Rectangle<float> (plot.getWidth(), db == 0 ? 1.0f : 0.75f).withPosition (plot.getX(), y));
            if (! large && db % 12 != 0)
                continue;   // short graph: fewer numbers

            g.setColour (Led::dim());
            g.drawText (db > 0 ? "+" + juce::String (db) : juce::String (db),
                        juce::Rectangle<float> (24.0f, 12.0f).withPosition (plot.getRight() + 5.0f, y - 6.0f).toNearestInt(), juce::Justification::centredLeft);
        }

        g.saveState();
        g.reduceClipRegion (plot.expanded (0.0f, 2.0f).toNearestInt());

        // What's playing (into or out of the EQ), behind everything
        if (eq.getSpectrum() != EqDevice::Spectrum::off && spectrum.size() > 1)
        {
            juce::Path p;
            p.startNewSubPath (plot.getX(), plot.getBottom());
            for (size_t i = 0; i < spectrum.size(); ++i)
                p.lineTo (plot.getX() + (float) i * plot.getWidth() / (float) (spectrum.size() - 1),
                          juce::jmap (spectrum[i], -90.0f, 0.0f, plot.getBottom(), plot.getY() + plot.getHeight() * 0.1f));
            p.lineTo (plot.getRight(), plot.getBottom());
            p.closeSubPath();
            g.setColour (Led::ink().withAlpha (0.09f));
            g.fillPath (p);
            g.setColour (Led::ink().withAlpha (0.28f));
            g.strokePath (p, juce::PathStrokeType (0.75f));
        }

        // The chosen band's own shape
        const int sel = selection.band;

        if (sel >= 0 && eq.bands[(size_t) sel].on.get() > 0.5f)
        {
            juce::Path area;
            area.startNewSubPath (plot.getX(), dbToY (0.0f));
            for (float x = plot.getX(); x <= plot.getRight(); x += 2.0f)
                area.lineTo (x, dbToY ((float) eq.getBandResponseDb (sel, xToFreq (x))));
            area.lineTo (plot.getRight(), dbToY (0.0f));
            area.closeSubPath();
            g.setColour (Led::ink().withAlpha (0.16f));
            g.fillPath (area);
        }

        juce::Path curve;
        for (float x = plot.getX(); x <= plot.getRight(); x += 2.0f)
        {
            auto y = dbToY ((float) eq.getResponseDb (xToFreq (x)));
            if (x == plot.getX()) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
        }

        g.setColour (Led::ink());
        g.strokePath (curve, juce::PathStrokeType (large ? 2.25f : 1.75f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.restoreState();

        // The bands' rings: hollow when on, faint when off, filled when chosen
        const float d = handleSize();

        for (int b = 0; b < EqDevice::numBands; ++b)
        {
            auto pos = handlePos (b);
            const bool on = eq.bands[(size_t) b].on.get() > 0.5f, chosen = b == sel;
            auto ring = juce::Rectangle<float> (d, d).withCentre (pos);

            if (chosen)
            {
                g.setColour (Led::ink().withAlpha (0.35f));
                g.drawEllipse (ring.expanded (4.0f), 1.0f);
            }
            else if (b == hovered || b == dragging)
            {
                g.setColour (Led::ink().withAlpha (0.6f));
                g.drawEllipse (ring.expanded (2.5f), 1.0f);
            }

            g.setColour (chosen ? Led::ink() : Led::screen());
            g.fillEllipse (ring);
            g.setColour (Led::ink().withAlpha (on || chosen ? 1.0f : 0.35f));
            g.drawEllipse (ring.reduced (0.6f), 1.25f);
            g.setColour (chosen ? Led::screen() : Led::ink().withAlpha (on ? 1.0f : 0.4f));
            g.setFont (juce::FontOptions (d * 0.58f, juce::Font::bold));
            g.drawText (juce::String (b + 1), ring.toNearestInt(), juce::Justification::centred);
        }

        // The band under the pointer (or the chosen one): its name and values, in the screen's own type
        const int shown = hovered >= 0 ? hovered : sel;

        if (shown >= 0)
        {
            auto line = r.reduced (large ? 16.0f : 10.0f, 0.0f).withHeight (large ? 30.0f : 22.0f);
            auto name = juce::String (shown + 1) + "  " + juce::String (EqDevice::bandInfo (shown).name).toUpperCase();
            g.setColour (Led::dim());
            g.setFont (juce::FontOptions (large ? 10.0f : 9.0f, juce::Font::bold).withKerningFactor (0.1f));
            g.drawText (name, line, juce::Justification::centredLeft);
            const auto w = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), name) + (large ? 18.0f : 12.0f);
            g.setColour (Led::ink());
            g.setFont (juce::FontOptions (large ? 12.0f : 10.5f));
            g.drawText (EqLook::bandValues (eq, shown), line.withTrimmedLeft (w), juce::Justification::centredLeft);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        auto h = findHandle (e.position);
        if (h != hovered) { hovered = h; repaint(); }
    }

    void mouseExit (const juce::MouseEvent&) override      { hovered = -1; repaint(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragging = findHandle (e.position);

        if (dragging < 0)
            return;

        selection.select (dragging);
        auto& band = eq.bands[(size_t) dragging];
        band.freq.param().parameterChangeGestureBegin();
        if (! EqDevice::isFilter (dragging)) band.gain.param().parameterChangeGestureBegin();

        // Dragging a band that's off turns it on
        if (band.on.get() < 0.5f)
            band.on.param().setParameter (1.0f, juce::sendNotification);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging < 0)
            return;

        auto& band = eq.bands[(size_t) dragging];
        band.freq.param().setParameter ((float) juce::jlimit (20.0, 20000.0, xToFreq (e.position.x)), juce::sendNotification);

        if (! EqDevice::isFilter (dragging))
            band.gain.param().setParameter (juce::jlimit (-24.0f, 24.0f, yToDb (e.position.y)), juce::sendNotification);

        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragging >= 0)
        {
            auto& band = eq.bands[(size_t) dragging];
            band.freq.param().parameterChangeGestureEnd();
            if (! EqDevice::isFilter (dragging)) band.gain.param().parameterChangeGestureEnd();
        }

        dragging = -1;
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        auto h = findHandle (e.position);
        if (h < 0) return;
        auto& on = eq.bands[(size_t) h].on.param();
        on.setParameter (on.getCurrentValue() > 0.5f ? 0.0f : 1.0f, juce::sendNotification);
        repaint();
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        auto h = hovered >= 0 ? hovered : findHandle (e.position);
        if (h < 0) return;
        auto& q = eq.bands[(size_t) h].q.param();
        q.setParameter (juce::jlimit (0.1f, 18.0f, q.getCurrentValue() * std::pow (1.25f, w.deltaY * 4.0f)), juce::sendNotification);
        repaint();
    }

private:
    EqDevice& eq;
    EqSelection& selection;
    bool large = false;
    int dragging = -1, hovered = -1;
    std::vector<float> spectrum;
    juce::dsp::FFT fft { 12 };
    std::vector<float> ring = std::vector<float> (4096, 0.0f), fftData = std::vector<float> (8192, 0.0f);
    int ringPos = 0;

    /** The window shows ±24 dB; the shorter graph in the chain ±18, so its curves still read. */
    float maxDb() const             { return large ? 24.0f : 18.0f; }
    float minDb() const             { return -maxDb(); }

    float handleSize() const        { return large ? 18.0f : 14.0f; }

    juce::Rectangle<float> plotArea() const
    {
        const float k = large ? 1.3f : 1.0f;
        return getLocalBounds().toFloat().withTrimmedLeft (10.0f * k).withTrimmedRight (30.0f * k)
                                         .withTrimmedTop (24.0f * k).withTrimmedBottom (18.0f * k);
    }

    float freqToX (double f) const  { auto p = plotArea(); return p.getX() + (float) (std::log (f / 20.0) / std::log (1000.0)) * p.getWidth(); }
    double xToFreq (float x) const  { auto p = plotArea(); return 20.0 * std::pow (1000.0, (double) (x - p.getX()) / juce::jmax (1.0f, p.getWidth())); }
    float dbToY (float db) const    { auto p = plotArea(); return juce::jmap (db, maxDb(), minDb(), p.getY(), p.getBottom()); }
    float yToDb (float y) const     { auto p = plotArea(); return juce::jmap (y, p.getY(), p.getBottom(), maxDb(), minDb()); }

    juce::Point<float> handlePos (int b) const
    {
        auto& band = eq.bands[(size_t) b];
        auto y = EqDevice::isFilter (b) ? dbToY (0.0f) : dbToY (band.gain.get());
        return { freqToX (band.freq.get()), y };
    }

    int findHandle (juce::Point<float> p) const
    {
        for (int b = EqDevice::numBands; --b >= 0;)
            if (handlePos (b).getDistanceFrom (p) < handleSize() * 0.5f + 3.0f)
                return b;

        return -1;
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { repaint(); }

    void timerCallback() override
    {
        // Pull new audio for the analyzer and compute a smoothed, log-spaced spectrum
        float incoming[4096];
        auto n = eq.readAnalyzer (incoming, 4096);

        for (int i = 0; i < n; ++i)
        {
            ring[(size_t) ringPos] = incoming[i];
            ringPos = (ringPos + 1) % (int) ring.size();
        }

        const auto plot = plotArea();
        const auto points = juce::jmax (2, (int) plot.getWidth() / 3);

        if (spectrum.size() != (size_t) points)
            spectrum.assign ((size_t) points, -120.0f);

        if (n > 0)
        {
            std::fill (fftData.begin(), fftData.end(), 0.0f);

            for (size_t i = 0; i < ring.size(); ++i)
            {
                auto w = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) ring.size());
                fftData[i] = ring[(size_t) ((ringPos + (int) i) % (int) ring.size())] * w;
            }

            fft.performFrequencyOnlyForwardTransform (fftData.data());

            for (int i = 0; i < points; ++i)
            {
                auto f = xToFreq (plot.getX() + (float) i * plot.getWidth() / (float) (points - 1));
                auto bin = juce::jlimit (1, 2047, (int) std::round (f / eq.getRate() * 4096.0));
                auto db = juce::Decibels::gainToDecibels (fftData[(size_t) bin] / 1024.0f, -120.0f);
                spectrum[(size_t) i] = juce::jmax (db, spectrum[(size_t) i] - 2.0f);
            }
        }
        else
        {
            for (auto& s : spectrum) s = juce::jmax (-120.0f, s - 2.0f);
        }

        repaint();
    }
};

//==============================================================================
/** A band's button: its shape and number. Hollow when the band is off, filled with ink when
    it's the chosen band. Click to choose a band; click the chosen band to switch it off or on. */
class EqBandButton : public juce::Component, public juce::SettableTooltipClient, private juce::ChangeListener, private juce::Timer
{
public:
    EqBandButton (EqDevice& d, EqSelection& s, int b) : eq (d), selection (s), band (b)
    {
        selection.addChangeListener (this);
        startTimerHz (10);
        setTitle (juce::String (band + 1) + " " + EqDevice::bandInfo (band).name);
        setTooltip (juce::String (EqDevice::bandInfo (band).name) + ". Click to choose it, click again to switch it off or on");
        setWantsKeyboardFocus (true);
    }

    ~EqBandButton() override    { selection.removeChangeListener (this); }

    void paint (juce::Graphics& g) override
    {
        const bool on = isOn(), chosen = selection.band == band;
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float corner = r.getHeight() * 0.5f;

        g.setColour (chosen ? Colours::text : on ? Colours::panelLight : Colours::panelDark);
        g.fillRoundedRectangle (r, corner);

        if (! on && ! chosen)
        {
            g.setColour (Colours::panelLight);
            g.drawRoundedRectangle (r.reduced (0.5f), corner - 0.5f, 1.0f);
        }

        const auto ink = chosen ? Colours::textInverse : on ? Colours::text : Colours::textDim;
        const auto mid = r.getCentre();
        EqLook::drawGlyph (g, juce::Rectangle<float> (14.0f, 8.0f).withCentre ({ mid.x - 9.0f, mid.y }), EqDevice::bandInfo (band).type, ink);
        g.setColour (ink);
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText (juce::String (band + 1), juce::Rectangle<float> (16.0f, r.getHeight()).withPosition (mid.x + 3.0f, r.getY()).toNearestInt(),
                    juce::Justification::centredLeft);
    }

    void mouseDown (const juce::MouseEvent&) override       { click(); }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k.isKeyCode (juce::KeyPress::returnKey) || k.isKeyCode (juce::KeyPress::spaceKey))
        {
            click();
            return true;
        }

        return false;
    }

    /** Choose this band (turning it on), or switch it off or on if it's already the chosen one. */
    void click()
    {
        if (selection.band != band)
        {
            selection.select (band);

            if (! isOn())
                setOn (true);
        }
        else
        {
            setOn (! isOn());
        }

        repaint();
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::toggleButton,
            juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this] { setOn (! isOn()); repaint(); }));
    }

private:
    EqDevice& eq;
    EqSelection& selection;
    int band;
    bool lastOn = false;

    bool isOn() const   { return eq.bands[(size_t) band].on.get() > 0.5f; }

    void setOn (bool on)
    {
        auto& p = eq.bands[(size_t) band].on.param();
        p.parameterChangeGestureBegin();
        p.setParameter (on ? 1.0f : 0.0f, juce::sendNotification);
        p.parameterChangeGestureEnd();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { repaint(); }
    void timerCallback() override       { if (isOn() != lastOn) { lastOn = isOn(); repaint(); } }
};

//==============================================================================
/** Pre / post / off: what the spectrum behind the graph shows. */
class EqSpectrumSwitch : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit EqSpectrumSwitch (EqDevice& d) : eq (d)
    {
        setTitle ("Spectrum");
        setTooltip ("Spectrum: the sound coming into the EQ (pre), going out of it (post), or none");
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::panelLight);
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
        const auto w = (r.getWidth() - 4.0f) / 3.0f;
        const int current = (int) eq.getSpectrum();

        for (int i = 0; i < 3; ++i)
        {
            const int mode = order[i];
            auto cell = juce::Rectangle<float> (r.getX() + 2.0f + w * (float) i, r.getY() + 2.0f, w, r.getHeight() - 4.0f);

            if (mode == current)
            {
                g.setColour (Colours::text);
                g.fillRoundedRectangle (cell, cell.getHeight() * 0.5f);
            }

            g.setColour (mode == current ? Colours::textInverse : Colours::textDim);
            g.setFont (juce::FontOptions (10.5f));
            g.drawText (names[i], cell.toNearestInt(), juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int i = juce::jlimit (0, 2, e.x * 3 / juce::jmax (1, getWidth()));
        eq.setSpectrum ((EqDevice::Spectrum) order[i]);
        repaint();
    }

private:
    EqDevice& eq;
    static constexpr int order[3] { (int) EqDevice::Spectrum::pre, (int) EqDevice::Spectrum::post, (int) EqDevice::Spectrum::off };
    inline static const char* names[3] { "pre", "post", "off" };
};

//==============================================================================
/** The preset in use, as a capsule that opens the presets menu (factory presets by instrument,
    then your own), with arrows to step through the factory presets. */
class EqPresetBar : public juce::Component, private juce::ValueTree::Listener
{
public:
    explicit EqPresetBar (EqDevice& d) : eq (d)
    {
        pill.setTooltip ("Presets");
        pill.onClick = [this] { showMenu(); };
        addAndMakeVisible (pill);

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

        eq.state.addListener (this);
        update();
    }

    ~EqPresetBar() override     { eq.state.removeListener (this); }

    void resized() override
    {
        auto r = getLocalBounds();
        next.setBounds (r.removeFromRight (r.getHeight()));
        r.removeFromRight (4);
        previous.setBounds (r.removeFromRight (r.getHeight()));
        r.removeFromRight (8);
        pill.setBounds (r);
    }

private:
    struct Pill : public juce::Button
    {
        Pill() : juce::Button ("Presets") {}

        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (Theme::lift (Colours::panelLight, down ? 0.15f : over ? 0.07f : 0.0f));
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (getButtonText() == "Presets" ? Colours::textDim : Colours::text);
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

    EqDevice& eq;
    Pill pill;
    juce::TextButton previous { juce::String::fromUTF8 ("\xe2\x80\xb9") }, next { juce::String::fromUTF8 ("\xe2\x80\xba") };

    void update()
    {
        auto name = eq.getPresetName();
        pill.setButtonText (name.isNotEmpty() ? name : juce::String ("Presets"));
        pill.getProperties().set ("fullText", name);
        repaint();
    }

    void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id) override
    {
        if (v == eq.state && id == EqDevice::presetNameID)
            update();
    }

    int currentIndex() const
    {
        auto& all = EqDevice::getFactoryPresets();
        auto name = eq.getPresetName();

        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].getFullName() == name)
                return (int) i;

        return -1;
    }

    void step (int delta)
    {
        auto& all = EqDevice::getFactoryPresets();
        const int n = (int) all.size(), i = currentIndex();
        const int to = i < 0 ? (delta > 0 ? 0 : n - 1) : (i + delta + n) % n;
        eq.loadPreset (all[(size_t) to]);
    }

    void showMenu()
    {
        juce::PopupMenu m;
        auto& all = EqDevice::getFactoryPresets();
        const auto current = eq.getPresetName();
        juce::StringArray categories;

        for (auto& p : all)
            categories.addIfNotAlreadyThere (p.category);

        for (auto& c : categories)
        {
            // Within a family, presets for the same part (Kick, Snare ...) sit under its name
            juce::PopupMenu sub;
            juce::String lastPart;
            const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");

            for (size_t i = 0; i < all.size(); ++i)
            {
                auto& p = all[i];

                if (p.category != c)
                    continue;

                auto part = p.name.upToFirstOccurrenceOf (dot, false, false);
                auto label = p.name.contains (dot) ? p.name.fromFirstOccurrenceOf (dot, false, false) : p.name;

                if (p.name.contains (dot) && part != lastPart)
                {
                    sub.addSectionHeader (part);
                    lastPart = part;
                }

                sub.addItem (label, true, p.getFullName() == current, [this, i] { eq.loadPreset (EqDevice::getFactoryPresets()[i]); });
            }

            m.addSubMenu (c, sub, true, nullptr, current.startsWith (c + dot));
        }

        juce::PopupMenu mine;
        for (auto f : Library::getPresets (eq))
            mine.addItem (f.getFileNameWithoutExtension(), [this, f]
            {
                Library::loadPreset (eq, f);
                eq.state.setProperty (EqDevice::presetNameID, f.getFileNameWithoutExtension(), nullptr);
            });

        m.addSeparator();

        if (mine.getNumItems() > 0)
            m.addSubMenu ("Your Presets", mine);

        m.addItem ("Save as Preset...", [this] { savePreset(); });
        m.addItem ("Flat", [this] { eq.loadFlat(); });
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&pill));
    }

    void savePreset()
    {
        te::Plugin::Ptr p = &eq;
        auto* aw = Theme::newAlertWindow ("Save Preset", "Name this EQ preset:");
        Theme::addTextField (*aw, "name", eq.getPresetName().isNotEmpty() ? eq.getPresetName() : juce::String ("My EQ"));
        aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([p, aw] (int r)
        {
            auto name = aw->getTextEditorContents ("name").trim();

            if (r == 1 && name.isNotEmpty() && Library::savePreset (*p, name))
                p->state.setProperty (EqDevice::presetNameID, name, nullptr);
        }), true);
    }
};

//==============================================================================
/** The EQ in a device chain: presets across the top, the graph, the band buttons, and the
    output and spectrum switch at the side. */
class EqView : public juce::Component
{
public:
    EqView (EqDevice& d) : presets (d), graph (d, selection), output (d.outputGain.param(), "Output", Colours::text), spectrum (d)
    {
        addAndMakeVisible (presets);
        addAndMakeVisible (graph);
        addAndMakeVisible (output);
        addAndMakeVisible (spectrum);

        for (int b = 0; b < EqDevice::numBands; ++b)
            addAndMakeVisible (buttons.add (new EqBandButton (d, selection, b)));
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.5f));
        g.drawText ("Spectrum", spectrumLabel, juce::Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto side = r.removeFromRight (96);
        r.removeFromRight (10);

        auto sw = side.removeFromBottom (24);
        spectrum.setBounds (sw.withSizeKeepingCentre (juce::jmin (sw.getWidth(), 96), sw.getHeight()));
        spectrumLabel = side.removeFromBottom (18);
        side.removeFromBottom (6);
        output.setBounds (side.withSizeKeepingCentre (side.getWidth(), juce::jmin (side.getHeight(), 96)));

        presets.setBounds (r.removeFromTop (26).withWidth (juce::jmin (r.getWidth(), 340)));
        r.removeFromTop (8);

        auto row = r.removeFromBottom (24);
        r.removeFromBottom (8);
        graph.setBounds (r);

        const float w = (float) (row.getWidth() + 4) / (float) EqDevice::numBands;
        for (int i = 0; i < buttons.size(); ++i)
            buttons[i]->setBounds (juce::Rectangle<float> ((float) row.getX() + w * (float) i, (float) row.getY(), w - 4.0f, (float) row.getHeight()).toNearestInt());
    }

private:
    EqSelection selection;
    EqPresetBar presets;
    EqGraph graph;
    DeviceUI::Knob output;
    EqSpectrumSwitch spectrum;
    juce::OwnedArray<EqBandButton> buttons;
    juce::Rectangle<int> spectrumLabel;
};

//==============================================================================
/** The EQ in its own window: presets and the spectrum switch across the top, the graph, and
    under it a column of controls for every band, so a band can be set by number as well as by
    dragging its ring. The chosen band's column is raised. */
class EqWindowView : public juce::Component, private juce::ChangeListener
{
public:
    EqWindowView (EqDevice& d) : presets (d), graph (d, selection), output (d.outputGain.param(), "Output", Colours::text), spectrum (d)
    {
        graph.setLarge (true);
        addAndMakeVisible (presets);
        addAndMakeVisible (graph);
        addAndMakeVisible (output);
        addAndMakeVisible (spectrum);
        selection.addChangeListener (this);

        for (int b = 0; b < EqDevice::numBands; ++b)
        {
            auto& band = d.bands[(size_t) b];
            auto* s = strips.add (new Strip());

            s->button = std::make_unique<EqBandButton> (d, selection, b);
            s->freq = std::make_unique<DeviceUI::Knob> (band.freq.param(), "Frequency", Colours::text);
            s->q = std::make_unique<DeviceUI::Knob> (band.q.param(), "Q", Colours::text);

            if (EqDevice::isFilter (b))
                s->slope = std::make_unique<DeviceUI::Choice> (band.slope.param(), juce::StringArray { "12", "24", "48" }, Colours::text);
            else
                s->gain = std::make_unique<DeviceUI::Knob> (band.gain.param(), "Gain", Colours::text);

            for (juce::Component* c : { (juce::Component*) s->button.get(), (juce::Component*) s->freq.get(), (juce::Component*) s->q.get(),
                                        (juce::Component*) s->slope.get(), (juce::Component*) s->gain.get() })
                if (c != nullptr)
                    addAndMakeVisible (c);
        }
    }

    ~EqWindowView() override    { selection.removeChangeListener (this); }

    void paint (juce::Graphics& g) override
    {
        for (int i = 0; i < strips.size(); ++i)
        {
            if (i == selection.band)
            {
                g.setColour (Theme::raisedSurface());
                g.fillRoundedRectangle (strips[i]->area.toFloat(), 12.0f);
            }

            if (strips[i]->slope != nullptr)
            {
                g.setColour (Colours::textDim);
                g.setFont (juce::FontOptions (11.0f));
                g.drawText ("dB / octave", strips[i]->slopeLabel, juce::Justification::centred);
            }
        }

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.5f));
        g.drawText ("Spectrum", spectrumLabel, juce::Justification::centredRight);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        for (int i = 0; i < strips.size(); ++i)
            if (strips[i]->area.contains (e.getPosition()))
                selection.select (i);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (28);
        presets.setBounds (top.removeFromLeft (juce::jmin (top.getWidth() / 2, 380)));
        spectrum.setBounds (top.removeFromRight (108).withSizeKeepingCentre (108, 24));
        top.removeFromRight (8);
        spectrumLabel = top.removeFromRight (70);
        r.removeFromTop (10);

        auto lower = r.removeFromBottom (juce::jmin (290, r.getHeight() / 2));
        r.removeFromBottom (10);
        graph.setBounds (r);

        auto outputArea = lower.removeFromRight (96);
        output.setBounds (outputArea.withSizeKeepingCentre (outputArea.getWidth(), juce::jmin (110, outputArea.getHeight())));

        const int w = lower.getWidth() / EqDevice::numBands;
        for (auto* s : strips)
        {
            s->area = lower.removeFromLeft (w).withTrimmedRight (4);
            auto c = s->area.reduced (8);
            s->button->setBounds (c.removeFromTop (24));
            c.removeFromTop (6);

            auto third = c.getHeight() / 3;
            s->freq->setBounds (c.removeFromTop (third + 10));

            auto middle = c.removeFromTop (third);
            if (s->gain != nullptr)
            {
                s->gain->setBounds (middle);
            }
            else
            {
                auto block = middle.withSizeKeepingCentre (middle.getWidth(), 24 + 4 + 14);
                s->slope->setBounds (block.removeFromTop (24).reduced (4, 0));
                block.removeFromTop (4);
                s->slopeLabel = block;
            }

            s->q->setBounds (c);
        }
    }

private:
    struct Strip
    {
        std::unique_ptr<EqBandButton> button;
        std::unique_ptr<DeviceUI::Knob> freq, gain, q;
        std::unique_ptr<DeviceUI::Choice> slope;
        juce::Rectangle<int> area, slopeLabel;
    };

    EqSelection selection;
    EqPresetBar presets;
    EqGraph graph;
    DeviceUI::Knob output;
    EqSpectrumSwitch spectrum;
    juce::OwnedArray<Strip> strips;
    juce::Rectangle<int> spectrumLabel;

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { repaint(); }
};

inline std::unique_ptr<juce::Component> EqDevice::createDeviceView()    { return std::make_unique<EqView> (*this); }
inline std::unique_ptr<juce::Component> EqDevice::createWindowView()    { return std::make_unique<EqWindowView> (*this); }

//==============================================================================
/** The factory presets, by instrument family. Starting points: each one is a few moves, not a
    finished sound. Bands: 0 low cut, 1 low shelf, 2 to 5 bells, 6 high shelf, 7 high cut
    (slopes 0, 1, 2 are 12, 24 and 48 dB/oct). */
inline const std::vector<EqDevice::Preset>& EqDevice::getFactoryPresets()
{
    using B = BandSetting;
    auto hp   = [] (float f, int slope = 1)                     { return B { 0, f, 0.0f, 0.71f, slope }; };
    auto ls   = [] (float f, float g)                           { return B { 1, f, g, 0.71f, 0 }; };
    auto bell = [] (int band, float f, float g, float q)        { return B { band, f, g, q, 0 }; };
    auto hs   = [] (float f, float g)                           { return B { 6, f, g, 0.71f, 0 }; };
    auto lp   = [] (float f, int slope = 1)                     { return B { 7, f, 0.0f, 0.71f, slope }; };
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    auto n = [&] (const char* part, const char* name)           { return juce::String (part) + dot + name; };

    static const std::vector<Preset> presets {
        { "Drums", n ("Kick", "Punch"),          { hp (30), bell (2, 60, 4.5f, 1.1f), bell (3, 380, -6, 1.6f), bell (5, 4200, 4, 1.3f) } },
        { "Drums", n ("Kick", "Low end"),        { hp (25), ls (55, 4), bell (3, 400, -4, 1.2f), hs (8000, -3) } },
        { "Drums", n ("Kick", "Click"),          { hp (30), bell (3, 300, -4, 1.4f), bell (4, 2500, 3, 1.2f), bell (5, 5000, 5, 1.5f) } },
        { "Drums", n ("Kick", "Tight"),          { hp (40, 2), bell (2, 90, 2, 1.0f), bell (3, 250, -5, 1.8f), lp (12000) } },
        { "Drums", n ("Snare", "Body"),          { hp (80), bell (2, 200, 3.5f, 1.2f), bell (4, 900, -2, 1.6f), hs (8000, 1.5f) } },
        { "Drums", n ("Snare", "Crack"),         { hp (100), bell (3, 450, -3, 1.4f), bell (4, 2000, 3, 1.2f), bell (5, 5000, 4, 1.0f) } },
        { "Drums", n ("Snare", "Ring control"),  { hp (80), bell (3, 750, -6, 6.0f), bell (4, 1600, -3, 5.0f) } },
        { "Drums", n ("Hats", "Air"),            { hp (300, 2), bell (4, 3000, -2, 1.2f), hs (10000, 3.5f) } },
        { "Drums", n ("Hats", "Tame"),           { hp (250, 2), bell (5, 6000, -4, 1.0f), hs (12000, -2) } },
        { "Drums", n ("Toms", "Clear"),          { hp (60), bell (2, 110, 3, 1.0f), bell (3, 500, -5, 1.4f), bell (5, 4500, 3, 1.2f) } },
        { "Drums", n ("Overheads", "Wide"),      { hp (120), bell (3, 400, -2.5f, 1.0f), hs (9000, 3) } },
        { "Drums", n ("Room mics", "Dark"),      { hp (60), bell (4, 3000, -3, 0.8f), lp (8000) } },

        { "Keyboards", n ("Piano", "Bright"),            { hp (40), bell (3, 300, -2, 1.0f), bell (5, 4000, 2.5f, 0.9f), hs (10000, 2) } },
        { "Keyboards", n ("Piano", "Warm"),              { hp (35), ls (150, 1.5f), bell (5, 3500, -2, 1.0f), lp (14000) } },
        { "Keyboards", n ("Electric piano", "Bark"),     { hp (60), bell (3, 400, -2, 1.2f), bell (4, 1500, 4, 1.0f) } },
        { "Keyboards", n ("Organ", "Body"),              { hp (50), bell (2, 200, 2, 0.9f), bell (5, 3000, -2.5f, 1.0f) } },
        { "Keyboards", n ("Synth pad", "Clear"),         { hp (120), bell (3, 350, -3, 1.0f), hs (8000, 2) } },
        { "Keyboards", n ("Synth bass", "Tight"),        { hp (30, 2), bell (2, 80, 2, 1.0f), bell (3, 250, -3, 1.4f), lp (9000) } },
        { "Keyboards", n ("Synth lead", "Cut through"),  { hp (150), bell (3, 400, -2, 1.2f), bell (4, 1800, 3, 1.0f) } },

        { "Guitar and bass", n ("Acoustic", "Strummed"),     { hp (90), bell (3, 250, -3, 1.2f), bell (5, 5000, 2, 0.9f), hs (11000, 2) } },
        { "Guitar and bass", n ("Acoustic", "Fingerpicked"), { hp (70), bell (3, 220, -2, 1.0f), bell (4, 2500, 2, 1.0f) } },
        { "Guitar and bass", n ("Electric", "Clean"),        { hp (100), bell (3, 400, -3, 1.4f), bell (4, 2500, 2, 1.2f), lp (13000) } },
        { "Guitar and bass", n ("Electric", "Crunch"),       { hp (90), bell (3, 300, -2, 1.0f), bell (4, 1800, 2.5f, 1.0f), lp (10000) } },
        { "Guitar and bass", n ("Electric", "Lead"),         { hp (110), bell (4, 1400, 3, 0.9f), bell (5, 4000, -2, 2.0f) } },
        { "Guitar and bass", n ("Bass", "Round"),            { hp (35), ls (90, 2.5f), bell (3, 700, -2.5f, 1.0f), lp (8000) } },
        { "Guitar and bass", n ("Bass", "Growl"),            { hp (35), bell (3, 800, 3, 1.2f), bell (4, 1600, 2.5f, 1.0f) } },

        { "Horns", n ("Trumpet", "Soften"),   { hp (150), bell (5, 3500, -3.5f, 1.0f), hs (9000, -2) } },
        { "Horns", n ("Sax", "Warm"),         { hp (90), bell (2, 250, 2, 1.0f), bell (5, 3000, -2, 1.2f) } },
        { "Horns", n ("Trombone", "Body"),    { hp (60), bell (2, 180, 2.5f, 1.0f), bell (4, 1200, 1.5f, 1.0f) } },
        { "Horns", n ("Section", "Blend"),    { hp (120), bell (3, 500, -2, 0.8f), hs (8000, 1.5f) } },

        { "Voice", n ("Lead", "Presence"),    { hp (90), ls (120, -1.5f), bell (2, 280, -3.5f, 1.2f), bell (4, 2600, 2.5f, 1.0f), bell (5, 5000, 3, 0.9f), hs (11000, 2) } },
        { "Voice", n ("Lead", "Air"),         { hp (80), hs (12000, 4) } },
        { "Voice", n ("Lead", "Warm"),        { hp (70), bell (2, 200, 2, 0.9f), bell (5, 6000, -2, 1.5f) } },
        { "Voice", n ("Backing", "Tuck in"),  { hp (150), bell (4, 2500, -2.5f, 0.8f), hs (10000, -1.5f) } },
        { "Voice", n ("Spoken", "Clear"),     { hp (90), bell (2, 250, -3, 1.2f), bell (4, 3000, 2, 1.0f) } },
        { "Voice", n ("Spoken", "Less boom"), { hp (100, 2), ls (180, -3) } },

        { "Mastering", "Gentle lift",     { ls (80, 1), hs (12000, 1.5f) } },
        { "Mastering", "Tidy lows",       { hp (25, 2), bell (2, 250, -1, 0.7f) } },
        { "Mastering", "Air shelf",       { hs (14000, 2.5f) } },
        { "Mastering", "Mid scoop",       { bell (3, 600, -1.5f, 0.6f) } },
        { "Mastering", "Warm and round",  { ls (100, 1.5f), hs (10000, -1) } },

        { "EQ tools", "Low cut 40 Hz",    { hp (40) } },
        { "EQ tools", "Low cut 80 Hz",    { hp (80) } },
        { "EQ tools", "Hum notch 50 Hz",  { bell (2, 50, -24, 18), bell (3, 100, -18, 18) } },
        { "EQ tools", "Hum notch 60 Hz",  { bell (2, 60, -24, 18), bell (3, 120, -18, 18) } },
        { "EQ tools", "Telephone",        { hp (400, 2), bell (4, 1500, 4, 0.9f), lp (3400, 2) } },
        { "EQ tools", "Radio",            { hp (250), bell (4, 1800, 3, 1.0f), lp (5000) } },
        { "EQ tools", "Mud cut",          { bell (3, 300, -4, 1.0f) } },
        { "EQ tools", "Harsh cut",        { bell (5, 3500, -4, 1.5f) } },
    };

    return presets;
}

} // namespace elsewhere
