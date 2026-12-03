// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The parts Elsewhere Amp builds its amplifiers from, as circuits rather than curves: valve gain
// stages solved from a valve model on their load lines, the passive tone stack worked out from its
// component values, volume controls with their bright capacitors, the push-pull power stage with its
// feedback loop and its power supply, and a two-spring reverb tank. Plain C++ (the standard library
// and DspMath.h only), so it moves with AmpCore to any framework.

#include "Dsp.h"

#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>
#include <vector>

namespace elsewhere::amp
{
//==============================================================================
/** A triode, by the constants of a widely used valve model (plate current from grid and plate volts). */
struct Triode
{
    double mu, ex, kg1, kp, kvb;

    /** Plate current in amps. */
    double plateCurrent (double vgk, double vpk) const noexcept
    {
        if (vpk <= 0.0)
            return 0.0;

        const double x = kp * (1.0 / mu + vgk / std::sqrt (kvb + vpk * vpk));
        const double softplus = x > 30.0 ? x : std::log1p (std::exp (x));
        const double e1 = vpk / kp * softplus;
        return e1 > 0.0 ? std::pow (e1, ex) / kg1 : 0.0;
    }

    /** Grid current once the grid goes above the cathode, in amps. */
    static double gridCurrent (double vgk) noexcept     { return vgk > 0.0 ? 2.0e-4 * vgk * std::sqrt (vgk) : 0.0; }
};

namespace tubes
{
    inline constexpr Triode highMu      { 100.0, 1.4,  1060.0, 600.0, 300.0 };   // the common high-gain preamp triode
    inline constexpr Triode mediumMu    { 60.0,  1.35, 460.0,  300.0, 300.0 };   // reverb drivers and phase inverters
    inline constexpr Triode lowNoise    { 44.0,  1.35, 1450.0, 400.0, 300.0 };   // the softer input triode of early combos
    inline constexpr Triode lowMu       { 21.5,  1.3,  1180.0, 84.0,  300.0 };   // bass-amp drivers
}

//==============================================================================
/**
    One triode gain stage: plate resistor to the supply, cathode resistor (bypassed by a capacitor
    or not), and the impedance driving its grid (which limits how far the grid can go positive).
    The stage's transfer curve is solved once, point by point, from the valve model on its load
    line, and played back from a table. Output is the AC plate voltage (inverted, like the real thing).
*/
struct StageCircuit
{
    Triode tube = tubes::highMu;
    double supply = 250.0, plateR = 100.0e3, cathodeR = 1.5e3;
    bool bypassed = true;
    double sourceR = 68.0e3;
    double inputRange = 8.0;     // the table covers +- this many volts at the grid

    auto key() const    { return std::make_tuple (tube.mu, tube.kg1, supply, plateR, cathodeR, bypassed, sourceR, inputRange); }
};

class StageTable
{
public:
    static constexpr int size = 4097;

    /** The table for a circuit, built on first use and shared by every amp after that. */
    static std::shared_ptr<const StageTable> get (const StageCircuit& c)
    {
        static std::mutex lock;
        static std::map<decltype (c.key()), std::shared_ptr<const StageTable>> cache;
        const std::lock_guard<std::mutex> sl (lock);
        auto& t = cache[c.key()];
        if (t == nullptr)
            t = std::make_shared<const StageTable> (c);
        return t;
    }

    explicit StageTable (const StageCircuit& c) : range ((float) c.inputRange)
    {
        // Operating point with no signal: the plate current that holds the cathode at Ik * Rk
        const double vk0 = solveCurrent (c, 0.0, -1.0) * c.cathodeR;
        cathodeVolts = (float) vk0;
        const double fixedK = c.bypassed ? vk0 : -1.0;
        const double vp0 = c.supply - solveCurrent (c, 0.0, fixedK) * c.plateR;
        const double step = 2.0 * c.inputRange / (size - 1);

        // Each point and its slope, both straight from the circuit, so the curve between points is
        // a smooth cubic: small signals see a smooth curve, not short straight lines with corners
        // between them (whose corners come out as a faint, gritty buzz that doesn't fade with level).
        // The straight-line gain at rest is kept apart and only what bends away from it is tabled,
        // so a quiet signal keeps its full precision.
        auto out = [&] (double vin) { return c.supply - solveCurrent (c, vin, fixedK) * c.plateR - vp0; };
        const double h = step * 0.05;
        const double g0 = (out (h) - out (-h)) / (2.0 * h);
        for (int i = 0; i < size; ++i)
        {
            const double vin = -c.inputRange + step * i;
            table[(size_t) i] = (float) (out (vin) - g0 * vin);
            slopes[(size_t) i] = (float) (((out (vin + h) - out (vin - h)) / (2.0 * h) - g0) * step);    // per table step
        }

        invStep = (float) (size - 1) / (2.0f * range);
        gainAtRest = (float) g0;
    }

    /** AC plate volts for AC grid-drive volts. */
    float operator() (float v) const noexcept
    {
        v = v < -range ? -range : (v > range ? range : v);     // past the table, the curve has gone flat
        int i; float t;
        locate (v, i, t);
        const float y0 = table[(size_t) i], y1 = table[(size_t) i + 1];
        const float m0 = slopes[(size_t) i], m1 = slopes[(size_t) i + 1];
        // Cubic Hermite between the two points
        const float d = y1 - y0;
        return gainAtRest * v + y0 + t * (m0 + t * ((3.0f * d - 2.0f * m0 - m1) + t * (m0 + m1 - 2.0f * d)));
    }

    /** The slope there (volts per volt). */
    float slope (float v) const noexcept
    {
        if (v <= -range || v >= range)
            return 0.0f;
        int i; float t;
        locate (v, i, t);
        const float y0 = table[(size_t) i], y1 = table[(size_t) i + 1];
        const float m0 = slopes[(size_t) i], m1 = slopes[(size_t) i + 1];
        const float d = y1 - y0;
        return gainAtRest + (m0 + t * (2.0f * (3.0f * d - 2.0f * m0 - m1) + 3.0f * t * (m0 + m1 - 2.0f * d))) * invStep;
    }

    float gainAtRest = -1.0f;       // small-signal gain (negative: the plate inverts)
    float cathodeVolts = 1.0f;      // where the grid starts to draw current

private:
    std::array<float, size> table {}, slopes {};
    float range, invStep = 1.0f;

    void locate (float v, int& i, float& t) const noexcept
    {
        float pos = (v + range) * invStep;
        pos = pos < 0.0f ? 0.0f : (pos > (float) (size - 1) - 0.001f ? (float) (size - 1) - 0.001f : pos);
        i = (int) pos;
        t = pos - (float) i;
    }

    /** Plate current for a grid drive. fixedCathode < 0: the cathode follows the current (unbypassed). */
    static double solveCurrent (const StageCircuit& c, double vin, double fixedCathode)
    {
        // f(ip) = ip - Ia(ip) rises with ip: below zero at no current, above at the most the resistors allow.
        // Regula falsi (Illinois) keeps the bracket and converges in a few steps.
        auto f = [&] (double ip)
        {
            const double vk = fixedCathode < 0.0 ? ip * c.cathodeR : fixedCathode;
            const double vgk = gridToCathode (vin - vk, c.sourceR);
            const double vpk = c.supply - ip * c.plateR - vk;
            return ip - c.tube.plateCurrent (vgk, vpk);
        };

        double lo = 0.0, hi = c.supply / (c.plateR + (fixedCathode < 0.0 ? c.cathodeR : 0.0));
        double flo = f (lo), fhi = f (hi);
        if (flo >= 0.0) return lo;
        int side = 0;

        for (int it = 0; it < 60; ++it)
        {
            const double ip = (lo * fhi - hi * flo) / (fhi - flo);
            const double fm = f (ip);
            if (std::abs (fm) < 1.0e-12 || hi - lo < 1.0e-13) return ip;
            if (fm > 0.0) { hi = ip; fhi = fm; if (side == 1) flo *= 0.5; side = 1; }
            else          { lo = ip; flo = fm; if (side == -1) fhi *= 0.5; side = -1; }
        }

        return 0.5 * (lo + hi);
    }

    /** With the grid driven through sourceR: once it conducts, the drop across sourceR holds it down. */
    static double gridToCathode (double open, double sourceR)
    {
        if (open <= 0.0)
            return open;

        double d = open;     // solve d + sourceR * Ig(d) = open (Newton from above: it falls straight to it)
        for (int i = 0; i < 40; ++i)
        {
            const double f = d + sourceR * Triode::gridCurrent (d) - open;
            const double df = 1.0 + sourceR * 3.0e-4 * std::sqrt (std::max (d, 1.0e-12));
            const double next = std::max (0.0, d - f / df);
            if (std::abs (next - d) < 1.0e-9) return next;
            d = next;
        }
        return d;
    }
};

//==============================================================================
/** First-order filter from an analog prototype (b0 + b1 s) / (a0 + a1 s), by the bilinear transform. */
struct FirstOrder
{
    float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f, z = 0.0f;

    void setAnalog (double nb0, double nb1, double na0, double na1, double sampleRate) noexcept
    {
        const double c = 2.0 * sampleRate;
        const double d = na0 + na1 * c;
        b0 = (float) ((nb0 + nb1 * c) / d);
        b1 = (float) ((nb0 - nb1 * c) / d);
        a1 = (float) ((na0 - na1 * c) / d);
    }

    void highPass (double hz, double sampleRate) noexcept  { setAnalog (0.0, 1.0, 2.0 * 3.141592653589793 * hz, 1.0, sampleRate); }
    void lowPass (double hz, double sampleRate) noexcept   { setAnalog (1.0, 0.0, 1.0, 1.0 / (2.0 * 3.141592653589793 * hz), sampleRate); }

    void reset() noexcept   { z = 0.0f; }

    float process (float x) noexcept
    {
        const float y = b0 * x + z;
        z = b1 * x - a1 * y;
        return y;
    }
};

/** A pot's position as a fraction of its resistance: "A" (audio) taper, 10 % at half way. */
inline double audioTaper (double p) noexcept
{
    p = dspmath::jlimit (0.0, 1.0, p);
    return (std::pow (10.0, 2.0 * p) - 1.0) / 99.0;
}

/** A volume pot (1 M unless told) with a bright capacitor across its upper part (0 for none). */
inline void setVolumePot (FirstOrder& f, double position, double brightFarads, double sampleRate, double potR = 1.0e6)
{
    const double lower = std::max (1.0, audioTaper (position) * potR);
    const double upper = std::max (1.0, potR - lower);
    // Vout/Vin = Rl (1 + s C Ru) / (Ru + Rl + s C Ru Rl)
    f.setAnalog (lower, lower * upper * brightFarads, upper + lower, brightFarads * upper * lower, sampleRate);
}

//==============================================================================
/**
    The passive treble, middle and bass tone stack, from its component values: treble pot R1 and
    capacitor C1, bass pot R2, middle pot R3, slope resistor R4, bass capacitor C2 and middle
    capacitor C3. The transfer function is the stack's exact third-order one, so the controls
    interact the way the real ones do (the middle scoop, the treble that also moves the bass).
*/
struct ToneStackValues
{
    double r1, r2, r3, r4, c1, c2, c3;
};

class ToneStack
{
public:
    /** treble, middle, bass: knob positions 0 to 1. */
    void set (const ToneStackValues& v, double treble, double middle, double bass, double sampleRate) noexcept
    {
        const double t = dspmath::jlimit (0.0, 1.0, treble);
        const double m = dspmath::jlimit (0.0, 1.0, middle);
        const double l = std::exp ((dspmath::jlimit (0.0, 1.0, bass) - 1.0) * 3.4);    // the bass pot's taper
        const double R1 = v.r1, R2 = v.r2, R3 = v.r3, R4 = v.r4, C1 = v.c1, C2 = v.c2, C3 = v.c3;

        const double b1 = t * C1 * R1 + m * C3 * R3 + l * (C1 * R2 + C2 * R2) + (C1 * R3 + C2 * R3);
        const double b2 = t * (C1 * C2 * R1 * R4 + C1 * C3 * R1 * R4) - m * m * (C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3)
                        + m * (C1 * C3 * R1 * R3 + C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3)
                        + l * (C1 * C2 * R1 * R2 + C1 * C2 * R2 * R4 + C1 * C3 * R2 * R4)
                        + l * m * (C1 * C3 * R2 * R3 + C2 * C3 * R2 * R3)
                        + (C1 * C2 * R1 * R3 + C1 * C2 * R3 * R4 + C1 * C3 * R3 * R4);
        const double b3 = l * m * (C1 * C2 * C3 * R1 * R2 * R3 + C1 * C2 * C3 * R2 * R3 * R4)
                        - m * m * (C1 * C2 * C3 * R1 * R3 * R3 + C1 * C2 * C3 * R3 * R3 * R4)
                        + m * (C1 * C2 * C3 * R1 * R3 * R3 + C1 * C2 * C3 * R3 * R3 * R4)
                        + t * C1 * C2 * C3 * R1 * R3 * R4 - t * m * C1 * C2 * C3 * R1 * R3 * R4
                        + t * l * C1 * C2 * C3 * R1 * R2 * R4;
        const double a0 = 1.0;
        const double a1 = (C1 * R1 + C1 * R3 + C2 * R3 + C2 * R4 + C3 * R4) + m * C3 * R3 + l * (C1 * R2 + C2 * R2);
        const double a2 = m * (C1 * C3 * R1 * R3 - C2 * C3 * R3 * R4 + C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3)
                        + l * m * (C1 * C3 * R2 * R3 + C2 * C3 * R2 * R3)
                        - m * m * (C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3)
                        + l * (C1 * C2 * R2 * R4 + C1 * C2 * R1 * R2 + C1 * C3 * R2 * R4 + C2 * C3 * R2 * R4)
                        + (C1 * C2 * R1 * R4 + C1 * C3 * R1 * R4 + C1 * C2 * R3 * R4 + C1 * C2 * R1 * R3 + C1 * C3 * R3 * R4 + C2 * C3 * R3 * R4);
        const double a3 = l * m * (C1 * C2 * C3 * R1 * R2 * R3 + C1 * C2 * C3 * R2 * R3 * R4)
                        - m * m * (C1 * C2 * C3 * R1 * R3 * R3 + C1 * C2 * C3 * R3 * R3 * R4)
                        + m * (C1 * C2 * C3 * R3 * R3 * R4 + C1 * C2 * C3 * R1 * R3 * R3 - C1 * C2 * C3 * R1 * R3 * R4)
                        + l * C1 * C2 * C3 * R1 * R2 * R4 + C1 * C2 * C3 * R1 * R3 * R4;

        // Bilinear transform, s = c (1 - 1/z) / (1 + 1/z)
        const double c = 2.0 * sampleRate, c2 = c * c, c3 = c2 * c;
        const double B0 = -b1 * c - b2 * c2 - b3 * c3, B1 = -b1 * c + b2 * c2 + 3 * b3 * c3;
        const double B2 = b1 * c + b2 * c2 - 3 * b3 * c3, B3 = b1 * c - b2 * c2 + b3 * c3;
        const double A0 = -a0 - a1 * c - a2 * c2 - a3 * c3, A1 = -3 * a0 - a1 * c + a2 * c2 + 3 * a3 * c3;
        const double A2 = -3 * a0 + a1 * c + a2 * c2 - 3 * a3 * c3, A3 = -a0 + a1 * c - a2 * c2 + a3 * c3;

        b[0] = B0 / A0; b[1] = B1 / A0; b[2] = B2 / A0; b[3] = B3 / A0;
        a[1] = A1 / A0; a[2] = A2 / A0; a[3] = A3 / A0;
    }

    void reset() noexcept   { s1 = s2 = s3 = 0.0; }

    float process (float xf) noexcept
    {
        const double x = xf;
        const double y = b[0] * x + s1;
        s1 = b[1] * x - a[1] * y + s2;
        s2 = b[2] * x - a[2] * y + s3;
        s3 = b[3] * x - a[3] * y;
        return (float) y;
    }

    /** Gain at a frequency (for tests and drawing). */
    double magnitude (double hz, double sampleRate) const
    {
        const auto z = std::polar (1.0, -2.0 * 3.141592653589793 * hz / sampleRate);
        const auto num = b[0] + z * (b[1] + z * (b[2] + z * b[3]));
        const auto den = 1.0 + z * (a[1] + z * (a[2] + z * a[3]));
        return std::abs (num / den);
    }

private:
    double b[4] { 1, 0, 0, 0 }, a[4] { 1, 0, 0, 0 };
    double s1 = 0, s2 = 0, s3 = 0;
};

//==============================================================================
/**
    A gain stage at work: the coupling capacitor into its grid, the drift of its bias when the
    grid conducts and charges that capacitor (the "blocking" that makes an overdriven stage
    sputter and sag), an optional partly bypassed cathode (more gain for highs than lows), and the
    stage's own transfer curve.
*/
class GainStage
{
public:
    /** couplingHz: the corner of the coupling capacitor into the grid leak. bypassHz > 0: the
        cathode capacitor only bypasses above about there, lowGain is the gain below it relative to above. */
    void prepare (const StageCircuit& c, double couplingHz, double sampleRate, double bypassHz = 0.0, double lowGain = 1.0)
    {
        table = StageTable::get (c);
        coupling.highPass (couplingHz, sampleRate);
        hasShelf = bypassHz > 0.0;
        if (hasShelf)
        {
            const double w = 2.0 * 3.141592653589793 * bypassHz;
            shelf.setAnalog (lowGain, 1.0 / w, 1.0, 1.0 / w, sampleRate);
        }
        // Blocking: the grid current charges the coupling cap quickly; it leaks off through the grid resistor
        charge = (float) (1.0 - std::exp (-1.0 / (0.0004 * sampleRate)));
        leak = (float) std::exp (-1.0 / (std::max (0.004, 1.0 / (2.0 * 3.141592653589793 * couplingHz)) * sampleRate * 4.0));
        reset();
    }

    void reset() noexcept   { coupling.reset(); shelf.reset(); shift = 0.0f; }

    float process (float x) noexcept
    {
        x = coupling.process (x);
        if (hasShelf) x = shelf.process (x);
        x -= shift;

        const float over = x - table->cathodeVolts;
        if (over > 0.0f)
            shift += over * charge * 0.5f;
        shift *= leak;

        return (*table) (x);
    }

    float gain() const noexcept     { return table != nullptr ? table->gainAtRest : -1.0f; }

private:
    std::shared_ptr<const StageTable> table;
    FirstOrder coupling, shelf;
    bool hasShelf = false;
    float shift = 0.0f, charge = 0.0f, leak = 0.0f;
};

/** A cathode follower: unity gain until its grid is driven above its cathode, then it squashes. */
inline float cathodeFollower (float x, float headroom) noexcept
{
    if (x <= headroom)
        return x;
    const float over = x - headroom;
    return headroom + over / (1.0f + over / (0.25f * headroom));
}

/** A transistor stage near its supply rails: straight up to about two thirds of the rail, then a
    quick, smooth flattening against it (sharper than a valve, softer than a hard clip). */
inline float solidStateRails (float x, float rail) noexcept
{
    const float u = x / rail;
    return rail * u / std::sqrt (std::sqrt (1.0f + u * u * u * u));
}

/** Two silicon diodes back to back across the signal: nothing below about 0.5 V, then a hard knee. */
inline float diodePair (float x) noexcept
{
    const float a = std::abs (x);
    const float y = a < 0.4f ? a : 0.4f + 0.2f * std::tanh ((a - 0.4f) * 5.0f);
    return x < 0.0f ? -y : y;
}

//==============================================================================
/**
    The push-pull power stage: a long-tailed-pair phase inverter (two triode halves) driving two
    banks of output valves, the output transformer, the global negative feedback loop with its
    presence and resonance controls, and the power supply, whose voltage sags under load through
    the rectifier. Cathode-biased stages also slide their own bias as they work harder. The
    feedback loop is solved within each sample (a few Newton steps), so it holds its gain
    and response however hard it's pushed, rather than ringing.

    The output is normalised so the valves at full current give about 1.
*/
struct PowerCircuit
{
    double cutoffVolts = 65.0;      // grid volts below the operating point where the valves cut off
    double biasVolts = -50.0;       // grid bias at rest
    bool cathodeBiased = false;
    double feedbackDb = 12.0;       // how much the loop cuts the gain (0 = no feedback)
    double sag = 0.08;              // supply drop at full current (rectifier and filter caps)
    double sagReleaseMs = 90.0;
    double transformerHz = 14000.0; // top of the output transformer, inside the loop
    double presenceHz = 2500.0, resonanceHz = 110.0;
    double speakerHz = 0.0;         // the speaker's resonance, as the load on the output (0: a plain resistor)
    double speakerBumpDb = 9.0;     // how far its impedance rises there, and at the top (the voice coil)
    double speakerTopDb = 5.0;
    double mismatch = 0.04;         // no two output valves are quite the same: a little even-order colour
    StageCircuit inverter { tubes::mediumMu, 330.0, 100.0e3, 10.0e3, false, 100.0e3, 60.0 };
};

class PowerStage
{
public:
    void prepare (const PowerCircuit& c, double sampleRate)
    {
        spec = c;
        fs = sampleRate;
        pi = StageTable::get (c.inverter);
        transformer = (float) std::exp (-2.0 * 3.141592653589793 * c.transformerHz / fs);
        presenceA = (float) std::exp (-2.0 * 3.141592653589793 * c.presenceHz / fs);
        resonanceA = (float) std::exp (-2.0 * 3.141592653589793 * c.resonanceHz / fs);
        hasLoad = c.speakerHz > 0.0;
        loadLow.set (Biquad::Type::bell, c.speakerHz, 1.6, c.speakerBumpDb, fs);
        loadHigh.set (Biquad::Type::highShelf, 3500.0, 0.6, c.speakerTopDb, fs);
        sagAttack = (float) (1.0 - std::exp (-1.0 / (0.004 * fs)));
        sagRelease = (float) (1.0 - std::exp (-1.0 / (c.sagReleaseMs * 0.001 * fs)));
        biasFollow = (float) (1.0 - std::exp (-1.0 / (0.03 * fs)));
        gridCharge = (float) (1.0 - std::exp (-1.0 / (0.0005 * fs)));
        gridLeak = (float) std::exp (-1.0 / (0.05 * fs));
        reset();

        idle = 2.0 * current (c.biasVolts);
        idleHalf = (float) (0.5 * idle);

        // The loop's strength from the small-signal gain at rest
        const float d = 1.0e-3f;
        const double slope = (open (d) - open (-d)) / (2.0 * d);
        beta = slope > 0.0 ? (float) ((std::pow (10.0, c.feedbackDb / 20.0) - 1.0) / slope) : 0.0f;
        reset();
    }

    void reset() noexcept
    {
        w = 0.0f; yl = 0.0f; sp = 0.0f; sr = 0.0f;
        loadLow.reset(); loadHigh.reset();
        supplyAvg = 0.0f; shiftA = shiftB = 0.0f;
        biasNow = (float) spec.biasVolts;
        currentAvg = (float) (2.0 * current (spec.biasVolts));
    }

    /** presence, resonance: 0 to 1. biasOffset: volts added to the grid bias (the tremolo). */
    void set (float presence, float resonance, float biasOffset) noexcept
    {
        p = 0.9f * presence;
        r = 0.85f * resonance;
        tremolo = biasOffset;
    }

    /** Volts at the phase inverter's grid in, normalised output out. */
    float process (float x) noexcept
    {
        // The feedback taken from the output, as fb = c0 + c1 * y with this sample's y
        const float A1 = transformer * yl, B1 = 1.0f - transformer;                 // transformer roll-off
        const float A2 = A1 * (1.0f - p * presenceA) + p * presenceA * sp;           // presence: less feedback of highs
        const float B2 = B1 * (1.0f - p * presenceA);
        const float k3 = 1.0f - r * (1.0f - resonanceA);                             // resonance: less feedback of lows
        const float c0 = (A2 * k3 - r * resonanceA * sr), c1 = B2 * k3;

        const float sat = 1.0f - (float) spec.sag * supplyAvg;
        bias = (spec.cathodeBiased ? (float) spec.biasVolts * currentAvg / (float) idle : (float) spec.biasVolts) + tremolo;

        // The speaker as the load: the valves push a current, and the voltage it makes follows the
        // speaker's impedance (up at its resonance and towards the top). This sample's voltage is
        // loadG * current + loadC; the feedback loop sees it, so a tightly held amp flattens it and a
        // loosely held one lets the speaker thump and bark, most of all when the valves run out.
        float loadG = 1.0f, loadC = 0.0f;
        if (hasLoad)
        {
            const float g1 = (float) loadLow.b0, g2 = (float) loadHigh.b0;
            loadG = g1 * g2;
            loadC = g2 * (float) loadLow.z1[0] + (float) loadHigh.z1[0];
        }

        // Solve w = x - beta * (c0 + c1 * y(w)) for the inverter's input
        float y = 0.0f, i = 0.0f;
        for (int it = 0; it < 3; ++it)
        {
            float di = 0.0f;
            i = outputAndSlope (w, sat, di);
            y = loadG * i + loadC;
            const float g = w - x + beta * (c0 + c1 * y);
            const float dg = 1.0f + beta * c1 * loadG * di;
            if (std::abs (dg) < 1.0e-6f) break;
            w -= g / dg;
        }
        float di = 0.0f;
        i = outputAndSlope (w, sat, di);
        y = hasLoad ? loadHigh.process (loadLow.process (i, 0), 0) : i;

        // Move the loop's filters on
        yl = A1 + B1 * y;
        const float fbp = A2 + B2 * y;
        sp = presenceA * sp + (1.0f - presenceA) * yl;
        sr = resonanceA * sr + (1.0f - resonanceA) * fbp;

        // Supply sag, cathode bias drift and grid blocking follow what the valves did
        const float drawn = lastA + lastB;
        supplyAvg += (drawn > supplyAvg ? sagAttack : sagRelease) * (drawn - supplyAvg);
        currentAvg += biasFollow * (drawn - currentAvg);
        shiftA = shiftA * gridLeak + (lastGa > 0.0f ? lastGa * gridCharge : 0.0f);
        shiftB = shiftB * gridLeak + (lastGb > 0.0f ? lastGb * gridCharge : 0.0f);

        if (! std::isfinite (y)) { reset(); return 0.0f; }
        return y;
    }

    /** The output at full drive, for setting levels. */
    float supplyNow() const noexcept    { return 1.0f - (float) spec.sag * supplyAvg; }

private:
    PowerCircuit spec;
    std::shared_ptr<const StageTable> pi;
    double fs = 48000.0, idle = 0.2;
    float idleHalf = 0.1f;
    float transformer = 0.5f, presenceA = 0.9f, resonanceA = 0.99f;
    float sagAttack = 0.01f, sagRelease = 0.001f, biasFollow = 0.001f, gridCharge = 0.01f, gridLeak = 0.999f;
    float beta = 0.0f, p = 0.0f, r = 0.0f, tremolo = 0.0f, bias = -50.0f, biasNow = -50.0f;
    float w = 0.0f, yl = 0.0f, sp = 0.0f, sr = 0.0f, supplyAvg = 0.0f, currentAvg = 0.0f;
    Biquad loadLow, loadHigh;
    bool hasLoad = false;
    float shiftA = 0.0f, shiftB = 0.0f, lastA = 0.0f, lastB = 0.0f, lastGa = 0.0f, lastGb = 0.0f;

    double current (double grid) const
    {
        const double v = (grid + spec.cutoffVolts) / spec.cutoffVolts;
        return v > 0.0 ? v * std::sqrt (v) : 0.0;
    }

    /** Output with no feedback, for measuring the loop. */
    float open (float in)
    {
        float dy = 0.0f;
        bias = (float) spec.biasVolts;
        return outputAndSlope (in, 1.0f, dy);
    }

    /** One bank of valves: grid volts in, current out (and its slope). */
    static float bank (float g, float cutoff, float sat, float& slope) noexcept
    {
        // The grid can't be driven far past the cathode: grid current through the grid stopper holds it
        float dg = 1.0f;
        if (g > 0.0f)
        {
            const float k = 1.0f + g / 6.0f;
            dg = 1.0f / (k * k);
            g = g / k;
        }

        const float v = (g + cutoff) / cutoff;
        if (v <= 0.0f) { slope = 0.0f; return 0.0f; }

        const float sv = std::sqrt (v);
        const float i = v * sv;
        const float di = 1.5f * sv / cutoff * dg;

        // The plate runs out of voltage: current levels off at the supply's limit
        const float s = 1.15f * sat;
        const float q = i / s;
        const float root = std::sqrt (1.0f + q * q);
        slope = di / (root * root * root);
        return i / root;
    }

    float outputAndSlope (float in, float sat, float& dy) noexcept
    {
        const float half = 0.5f * in;
        const float ua = (*pi) (half), ub = (*pi) (-half);
        const float dua = pi->slope (half) * 0.5f, dub = -pi->slope (-half) * 0.5f;

        lastGa = bias + ua - shiftA;
        lastGb = bias + ub - shiftB;
        const float cut = (float) spec.cutoffVolts;
        float sa = 0.0f, sb = 0.0f;
        lastA = bank (lastGa, cut, sat, sa);
        lastB = bank (lastGb, cut, sat, sb);
        // One side a touch stronger than the other (its idle current cancels in the transformer)
        const float mm = (float) spec.mismatch;
        dy = sb * (1.0f + mm) * dub - sa * dua;
        return (lastB * (1.0f + mm) - mm * idleHalf - lastA) * sat;
    }
};

//==============================================================================
/**
    A two-spring reverb tank with its driver and recovery. Each spring is a delay with a long
    chain of allpass filters in its loop, which delays low frequencies more than high ones: a
    click comes back as a falling chirp, then again and again, which is what makes a spring
    "drip". The driver valve saturates easily (the splash when you dig in), the drive
    transformer and the tank keep only a band of roughly 100 Hz to 4.5 kHz.
*/
class SpringTank
{
public:
    void prepare (double sampleRate)
    {
        fs = sampleRate;
        static constexpr double delaysMs[2] = { 31.7, 39.3 }, decay = 3.0;

        for (int s = 0; s < 2; ++s)
        {
            auto& sp = springs[(size_t) s];
            sp.line.setSize ((int) (0.06 * fs) + 8);
            sp.delay = (float) (delaysMs[s] * 0.001 * fs);
            sp.feedback = (float) std::pow (10.0, -3.0 * delaysMs[s] * 0.001 / decay);
            sp.lp.lowPass (4300.0, fs);
            sp.hp.highPass (90.0, fs);
            sp.ap.fill ({});
            sp.lfoStep = (float) (2.0 * 3.141592653589793 * (s == 0 ? 0.43 : 0.61) / fs);
        }

        sendHp1.highPass (320.0, fs);
        sendHp2.highPass (180.0, fs);
        sendLp.lowPass (5200.0, fs);
        returnHp.highPass (110.0, fs);
        reset();
    }

    void reset() noexcept
    {
        for (auto& s : springs)
        {
            s.line.clear();
            s.ap.fill ({});
            s.lp.reset(); s.hp.reset();
            s.lfo = 0.0f;
        }
        sendHp1.reset(); sendHp2.reset(); sendLp.reset(); returnHp.reset();
    }

    /** dwell: how hard the driver is hit (1 = as wired). */
    float process (float x, float dwell = 1.0f) noexcept
    {
        // Driver: a triode pair into a transformer that keeps only the middle of the band
        float drive = sendHp2.process (sendHp1.process (x)) * dwell;
        drive = std::tanh (drive * 1.6f) / 1.6f;
        drive = sendLp.process (drive);

        float out = 0.0f;
        for (size_t i = 0; i < springs.size(); ++i)
        {
            auto& s = springs[i];
            s.lfo += s.lfoStep;
            if (s.lfo > 6.2831853f) s.lfo -= 6.2831853f;
            const float back = s.line.read (s.delay + 0.0004f * (float) fs * (0.5f + 0.5f * std::sin (s.lfo)));

            // Dispersion: lows travel slower than highs along the spring
            float v = back;
            for (auto& a : s.ap)
            {
                const float y = apCoef * v + a.x - apCoef * a.y;
                a.x = v; a.y = y; v = y;
            }

            v = s.hp.process (s.lp.process (v));
            s.line.push (drive + s.feedback * v);
            out += i == 0 ? v : -v;
        }

        return returnHp.process (out) * 2.0f;
    }

private:
    static constexpr int numAllpass = 36;
    static constexpr float apCoef = -0.62f;

    struct Allpass { float x = 0.0f, y = 0.0f; };
    struct Spring
    {
        DelayLine line;
        float delay = 1000.0f, feedback = 0.5f, lfo = 0.0f, lfoStep = 0.0f;
        std::array<Allpass, numAllpass> ap {};
        FirstOrder lp, hp;
    };

    double fs = 48000.0;
    std::array<Spring, 2> springs;
    FirstOrder sendHp1, sendHp2, sendLp, returnHp;
};

//==============================================================================
/** The tremolo's oscillator: a phase-shift oscillator's slightly lopsided sine, -1 to 1. */
struct TremoloOscillator
{
    double phase = 0.0;

    float next (double hz, double sampleRate) noexcept
    {
        phase += hz / sampleRate;
        if (phase >= 1.0) phase -= 1.0;
        const double t = 2.0 * 3.141592653589793 * phase;
        return (float) ((std::sin (t) + 0.12 * std::sin (2.0 * t)) / 1.06);
    }
};

} // namespace elsewhere::amp
