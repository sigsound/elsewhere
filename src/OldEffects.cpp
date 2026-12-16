// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "OldEffects.h"
#include "engine/SongUpgrades.h"
#include "engine/adapters/EditHistory.h"
#include "engine/adapters/ValueTreeMirror.h"

namespace elsewhere::OldEffects
{
namespace
{
    //==============================================================================
    /** An old effect's saved settings, with Tracktion's defaults for any it didn't save. */
    struct Old
    {
        juce::NamedValueSet values;

        float operator() (const char* name, float fallback) const
        {
            if (auto* v = values.getVarPointer (name))
                return (float) *v;

            return fallback;
        }
    };

    /** Where one automatable control of the old effect goes, and how its values change. */
    struct Rule
    {
        juce::String oldParam, newParam;
        std::function<float (float)> convert;
    };

    /** What an old effect becomes: the device's settings, and where its controls go. */
    struct Translated
    {
        std::vector<std::pair<juce::String, float>> settings;
        std::vector<Rule> rules;

        void set (const juce::String& id, float v)      { settings.push_back ({ id, v }); }
        void rule (const juce::String& from, const juce::String& to, std::function<float (float)> f)    { rules.push_back ({ from, to, std::move (f) }); }
    };

    float clampTo (float v, float lo, float hi)     { return juce::jlimit (lo, hi, std::isfinite (v) ? v : lo); }
    float dbToGain (float db)                       { return std::pow (10.0f, db / 20.0f); }
    float gainToDb (float g)                        { return g > 0.0f ? 20.0f * std::log10 (g) : -100.0f; }
    float noteToHz (float note)                     { return 440.0f * std::pow (2.0f, (note - 69.0f) / 12.0f); }
    float seconds (float s)                         { return clampTo (s, 0.001f, 10.0f); }

    //==============================================================================
    // Simple EQ (4 band): its low and high shelves and two bells land on the EQ's Low, Mid,
    // Upper Mid and High bands; the other bands stay flat
    Translated eq (const Old& o)
    {
        Translated t;
        struct Band { const char* freqProp; const char* gainProp; const char* qProp; float freq;
                      const char* freqParam; const char* gainParam; const char* qParam; int band; };

        const Band bands[] = {
            { "loFreq",   "loGain",   "loQ",   80.0f,    "Low-pass freq",  "Low-pass gain",  "Low-pass Q",  2 },
            { "midFreq1", "midGain1", "midQ1", 3000.0f,  "Mid freq 1",     "Mid gain 1",     "Mid Q 1",     4 },
            { "midFreq2", "midGain2", "midQ2", 5000.0f,  "Mid freq 2",     "Mid gain 2",     "Mid Q 2",     5 },
            { "hiFreq",   "hiGain",   "hiQ",   17000.0f, "High-pass freq", "High-pass gain", "High-pass Q", 7 },
        };

        auto freq = [] (float v) { return clampTo (v, 20.0f, 20000.0f); };
        auto gain = [] (float v) { return clampTo (v, -24.0f, 24.0f); };
        auto q    = [] (float v) { return clampTo (v, 0.1f, 18.0f); };

        for (auto& b : bands)
        {
            const auto id = "b" + juce::String (b.band);
            t.set (id + "on", 1.0f);
            t.set (id + "freq", freq (o (b.freqProp, b.freq)));
            t.set (id + "gain", gain (o (b.gainProp, 0.0f)));
            t.set (id + "q", q (o (b.qProp, 0.5f)));
            t.rule (b.freqParam, id + "freq", freq);
            t.rule (b.gainParam, id + "gain", gain);
            t.rule (b.qParam, id + "q", q);
        }

        return t;
    }

    //==============================================================================
    // Simple Compressor: a hard knee, its output gain as make-up, nothing automatic
    Translated compressor (const Old& o)
    {
        Translated t;
        auto threshold = [] (float g) { return clampTo (gainToDb (g), -60.0f, 0.0f); };
        auto ratio     = [] (float v) { return clampTo (v > 0.001f ? 1.0f / v : 30.0f, 1.0f, 30.0f); };
        auto attack    = [] (float v) { return clampTo (v, 0.05f, 200.0f); };
        auto release   = [] (float v) { return clampTo (v, 5.0f, 2000.0f); };
        auto makeup    = [] (float v) { return clampTo (v, -12.0f, 24.0f); };

        t.set ("threshold", threshold (o ("threshold", dbToGain (-6.0f))));
        t.set ("ratio", ratio (o ("ratio", 0.5f)));
        t.set ("attack", attack (o ("attack", 100.0f)));
        t.set ("release", release (o ("release", 100.0f)));
        t.set ("makeup", makeup (o ("outputDb", 0.0f)));
        t.set ("knee", 0.0f);
        t.set ("autogain", 0.0f);
        t.set ("mix", 100.0f);
        t.set ("drive", 0.0f);
        t.set ("output", 0.0f);

        t.rule ("threshold", "threshold", threshold);
        t.rule ("ratio", "ratio", ratio);
        t.rule ("attack", "attack", attack);
        t.rule ("release", "release", release);
        t.rule ("output gain", "makeup", makeup);
        return t;
    }

    //==============================================================================
    // Simple Reverb: room size sets the decay, damping the high-frequency decay, and its wet
    // and dry levels become one dry/wet balance. No predelay, motion, low or high cut
    Translated reverb (const Old& o)
    {
        Translated t;
        constexpr float wetScale = 3.0f, dryScale = 2.0f;   // the levels it heard them at

        auto decay   = [] (float room) { return clampTo (0.4f * std::pow (25.0f, room), 0.2f, 30.0f); };
        auto damping = [] (float d)    { return clampTo (20000.0f * std::pow (0.05f, d), 1000.0f, 20000.0f); };
        auto width   = [] (float w)    { return clampTo (w * 100.0f, 0.0f, 150.0f); };
        auto freeze  = [] (float m)    { return m >= 0.5f ? 1.0f : 0.0f; };
        auto balance = [] (float wet, float dry)
        {
            const auto w = std::max (0.0f, wet), d = std::max (0.0f, dry);
            return w + d > 0.0f ? clampTo (100.0f * w / (w + d), 0.0f, 100.0f) : 0.0f;
        };

        const auto room = o ("roomSize", 0.3f);
        const auto wet = o ("wet", 1.0f / wetScale) * wetScale, dry = o ("dry", 0.5f) * dryScale;

        t.set ("decay", decay (room));
        t.set ("size", clampTo (5.0f + 95.0f * room, 5.0f, 100.0f));
        t.set ("damping", damping (o ("damp", 0.5f)));
        t.set ("width", width (o ("width", 1.0f)));
        t.set ("freeze", freeze (o ("mode", 0.0f)));
        t.set ("mix", balance (wet, dry));
        t.set ("predelay", 0.0f);
        t.set ("mod", 0.0f);
        t.set ("lowcut", 20.0f);
        t.set ("highcut", 20000.0f);

        t.rule ("room size", "decay", decay);
        t.rule ("damping", "damping", damping);
        t.rule ("width", "width", width);
        t.rule ("mode", "freeze", freeze);
        t.rule ("wet level", "mix", [=] (float w) { return balance (w * wetScale, dry); });
        t.rule ("dry level", "mix", [=] (float d) { return balance (wet, d * dryScale); });
        return t;
    }

    //==============================================================================
    // Delay: one clean tape head at its length (40 to 600 ms), its feedback as intensity and its
    // mix as the echo level beside the dry signal
    Translated delay (const Old& o)
    {
        Translated t;
        const auto mix = clampTo (o ("mix", 0.3f), 0.0f, 1.0f);
        const auto dryGain = std::sin ((1.0f - mix) * juce::MathConstants<float>::halfPi);
        const bool dryOn = dryGain >= 0.05f;

        auto intensity = [] (float db) { return clampTo ((db > -30.0f ? dbToGain (db) : 0.0f) / 1.25f * 100.0f, 0.0f, 100.0f); };
        auto echo = [dryOn] (float m)
        {
            m = clampTo (m, 0.0f, 1.0f);
            const auto wet = std::sin (m * juce::MathConstants<float>::halfPi);
            const auto dry = std::sin ((1.0f - m) * juce::MathConstants<float>::halfPi);
            return clampTo (dryOn ? 100.0f * wet / std::max (dry, 0.01f) : 100.0f * wet, 0.0f, 100.0f);
        };

        t.set ("time", clampTo (o ("length", 150.0f), 40.0f, 600.0f));
        t.set ("sync", 0.0f);
        t.set ("intensity", intensity (o ("feedback", -6.0f)));
        t.set ("echo", echo (mix));
        t.set ("dry", dryOn ? 1.0f : 0.0f);

        for (auto* clean : { "drive", "bass", "treble", "wow", "flutter", "wear", "noise", "spread", "head2", "head3" })
            t.set (clean, 0.0f);

        t.set ("head1", 1.0f);
        t.rule ("feedback", "intensity", intensity);
        t.rule ("mix proportion", "echo", echo);
        return t;
    }

    //==============================================================================
    // 4OSC: Poly's Quad model. Its first two sounding oscillators become Quad's two (a random
    // wave becomes noise), its filter Quad's low- or high-pass, and its envelopes, glide, level
    // and chorus come across. Its third and fourth oscillators, LFOs, mod envelopes and
    // reverb and delay have nowhere to go
    Translated fourOsc (const Old& o)
    {
        Translated t;
        enum { none, sine, triangle, sawUp, sawDown, square, random };

        std::vector<int> oscs;
        float noise = 0.0f;

        for (int i = 1; i <= 4; ++i)
        {
            const auto shape = juce::roundToInt (o (("waveShape" + juce::String (i)).toRawUTF8(), i == 1 ? 1.0f : 0.0f));
            const auto level = dbToGain (o (("level" + juce::String (i)).toRawUTF8(), 0.0f));

            if (shape == random)
                noise += level * 10.0f;
            else if (shape != none && oscs.size() < 2)
                oscs.push_back (i);
        }

        auto mixOf = [] (float db) { return clampTo (dbToGain (db) * 10.0f, 0.0f, 10.0f); };
        auto tune  = [] (float st) { return clampTo (st, -24.0f, 24.0f); };
        auto width = [] (float pw) { auto w = pw * 100.0f; return clampTo (w > 50.0f ? 100.0f - w : w, 5.0f, 50.0f); };

        for (int n = 0; n < 2; ++n)
        {
            const auto q = "q" + juce::String (n + 1);

            if (n >= (int) oscs.size())
            {
                t.set ("qmix" + juce::String (n + 1), 0.0f);
                continue;
            }

            const auto i = juce::String (oscs[(size_t) n]);
            const auto shape = juce::roundToInt (o (("waveShape" + i).toRawUTF8(), 0.0f));
            t.set (q + "wave", shape == square ? 1.0f : (shape == sine || shape == triangle) ? 2.0f : 0.0f);
            t.set (q + "pw", width (o (("pulseWidth" + i).toRawUTF8(), 0.5f)));
            t.set (q + "tune", tune (o (("tune" + i).toRawUTF8(), 0.0f)));
            t.set ("qmix" + juce::String (n + 1), mixOf (o (("level" + i).toRawUTF8(), 0.0f)));

            t.rule ("tune" + i, q + "tune", tune);
            t.rule ("pulseWidth" + i, q + "pw", width);
            t.rule ("level" + i, "qmix" + juce::String (n + 1), mixOf);
        }

        if (oscs.size() == 2)
            t.set ("q2detune", clampTo (o (("fineTune" + juce::String (oscs[1])).toRawUTF8(), 0.0f)
                                          - o (("fineTune" + juce::String (oscs[0])).toRawUTF8(), 0.0f), -50.0f, 50.0f));

        t.set ("qsub", 0.0f);
        t.set ("qnoise", clampTo (noise, 0.0f, 10.0f));

        // The filter
        const auto type = juce::roundToInt (o ("filterType", 0.0f));
        const bool highPass = type == 2;
        auto hz   = [highPass] (float note) { return highPass ? clampTo (noteToHz (note), 20.0f, 4000.0f) : clampTo (noteToHz (note), 20.0f, 20000.0f); };
        auto res  = [] (float pct) { return clampTo (pct / 10.0f, 0.0f, 10.0f); };
        auto env  = [] (float amt) { return clampTo (amt * 10.0f, -10.0f, 10.0f); };

        t.set ("qlp", 20000.0f);
        t.set ("qlpres", 0.0f);
        t.set ("qenvlp", 0.0f);
        t.set ("qhp", 20.0f);
        t.set ("qhpres", 0.0f);
        t.set ("qenvhp", 0.0f);

        if (type != 0)
        {
            const auto prefix = highPass ? juce::String ("qhp") : juce::String ("qlp");
            const auto envId = highPass ? juce::String ("qenvhp") : juce::String ("qenvlp");
            t.set (prefix, hz (o ("filterFreq", 69.0f)));
            t.set (prefix + "res", res (o ("filterResonance", 0.5f)));
            t.set (envId, env (o ("filterAmount", 0.0f)));
            t.rule ("filterFreq", prefix, hz);
            t.rule ("filterResonance", prefix + "res", res);
            t.rule ("filterAmount", envId, env);
        }

        t.set ("qkey", (float) juce::jlimit (0, 3, juce::roundToInt (o ("filterKey", 0.0f) / 100.0f * 3.0f)));
        t.set ("qdrive", o ("distortionOn", 0.0f) > 0.5f ? clampTo (o ("distortion", 0.0f) * 100.0f, 0.0f, 100.0f) : 0.0f);
        t.set ("qlfoamt", 0.0f);

        // Envelopes
        auto sustain = [] (float pct) { return clampTo (pct / 10.0f, 0.0f, 10.0f); };
        const std::pair<const char*, const char*> stages[] = {
            { "ampAttack", "qaa" }, { "ampDecay", "qad" }, { "ampRelease", "qar" },
            { "filterAttack", "qfa" }, { "filterDecay", "qfd" }, { "filterRelease", "qfr" },
        };

        for (auto& [from, to] : stages)
        {
            t.set (to, seconds (o (from, 0.1f)));
            t.rule (from, to, seconds);
        }

        t.set ("qas", sustain (o ("ampSustain", 80.0f)));
        t.set ("qfs", sustain (o ("filterSustain", 80.0f)));
        t.rule ("ampSustain", "qas", sustain);
        t.rule ("filterSustain", "qfs", sustain);

        // Playing
        auto volume = [] (float db) { return clampTo (db - 8.0f, -60.0f, 6.0f); };   // Poly's level runs hotter
        const auto mode = juce::roundToInt (o ("voiceMode", 2.0f));
        t.set ("model", 1.0f);                          // Quad
        t.set ("vmode", mode == 2 ? 0.0f : 2.0f);       // poly, or mono for mono and legato
        t.set ("glide", mode == 2 ? 0.0f : clampTo (o ("legato", 0.0f) / 1000.0f, 0.0f, 3.0f));
        t.set ("volume", volume (o ("masterLevel", 0.0f)));
        t.set ("vel", clampTo (o ("ampVelocity", 100.0f), 0.0f, 100.0f));
        t.set ("chorus", o ("chorusOn", 0.0f) > 0.5f ? 1.0f : 0.0f);
        t.rule ("masterLevel", "volume", volume);
        t.rule ("ampVelocity", "vel", [] (float v) { return clampTo (v, 0.0f, 100.0f); });
        return t;
    }

    //==============================================================================
    struct Kind
    {
        const char* oldType;
        const char* newType;
        Translated (*translate) (const Old&);
    };

    const Kind kinds[] = {
        { "4bandEq",    "elsewhereEQ",         eq },
        { "compressor", "elsewhereCompressor", compressor },
        { "reverb",     "elsewhereReverb",     reverb },
        { "delay",      "elsewhereEcho",       delay },
        { "4osc",       "elsewherePoly",       fourOsc },
    };

    const Kind* kindFor (const juce::String& type)
    {
        for (auto& k : kinds)
            if (type == k.oldType)
                return &k;

        return nullptr;
    }

    /** The properties every plug-in has, which stay as they are. */
    bool isPluginProperty (const juce::Identifier& name)
    {
        static const char* const keep[] = { "type", "id", "enabled", "frozen", "process", "quickParamName", "customName",
                                            "sidechainSourceID", "srcChan", "dstChan", "masterPluginID", "windowX", "windowY",
                                            "windowLocked", "remapOnTempoChange", "manualAdjustMs", "gainMatch" };

        for (auto* k : keep)
            if (name.toString() == k)
                return true;

        // Elsewhere's own, such as Match Level
        return name.toString().startsWith ("elsewhere");
    }

    const Rule* ruleFor (const Translated& t, const juce::String& oldParam)
    {
        for (auto& r : t.rules)
            if (r.oldParam == oldParam)
                return &r;

        return nullptr;
    }

    void translate (juce::ValueTree plugin, const Kind& kind)
    {
        Old old;

        for (int i = plugin.getNumProperties(); --i >= 0;)
        {
            const auto name = plugin.getPropertyName (i);

            if (! isPluginProperty (name))
            {
                old.values.set (name, plugin[name]);
                plugin.removeProperty (name, nullptr);
            }
        }

        const auto t = kind.translate (old);
        plugin.setProperty (te::IDs::type, kind.newType, nullptr);

        for (auto& [id, value] : t.settings)
            plugin.setProperty (juce::Identifier (id), value, nullptr);

        // Automation and modulation follow the controls they were on, or go with them
        for (int i = plugin.getNumChildren(); --i >= 0;)
        {
            auto child = plugin.getChild (i);

            if (child.hasType (te::IDs::AUTOMATIONCURVE))
            {
                if (auto* r = ruleFor (t, child[te::IDs::paramID].toString()))
                {
                    child.setProperty (te::IDs::paramID, r->newParam, nullptr);

                    for (auto point : child)
                        if (point.hasProperty (te::IDs::v))
                            point.setProperty (te::IDs::v, r->convert ((float) point[te::IDs::v]), nullptr);
                }
                else
                {
                    plugin.removeChild (i, nullptr);
                }
            }
            else if (child.hasType (te::IDs::MODIFIERASSIGNMENTS))
            {
                for (int j = child.getNumChildren(); --j >= 0;)
                {
                    auto assignment = child.getChild (j);

                    if (auto* r = ruleFor (t, assignment[te::IDs::paramID].toString()))
                        assignment.setProperty (te::IDs::paramID, r->newParam, nullptr);
                    else
                        child.removeChild (j, nullptr);
                }
            }
        }
    }

    juce::String trackNameFor (juce::ValueTree plugin)
    {
        for (auto v = plugin.getParent(); v.isValid(); v = v.getParent())
            if (te::TrackList::isTrack (v))
                return v[te::IDs::name].toString();

        return {};
    }

    void walk (juce::ValueTree v, Report& report)
    {
        if (v.hasType (te::IDs::PLUGIN))
        {
            const auto type = v[te::IDs::type].toString();

            if (auto* kind = kindFor (type))
            {
                translate (v, *kind);
                ++report.translated;
            }
            else if (type == "sampler")
            {
                auto name = trackNameFor (v);
                report.quietTracks.addIfNotAlreadyThere (name.isNotEmpty() ? name : juce::String ("a track"));

                if (auto parent = v.getParent(); parent.isValid())
                    parent.removeChild (v, nullptr);

                return;
            }
        }

        for (int i = v.getNumChildren(); --i >= 0;)
            walk (v.getChild (i), report);
    }
}

//==============================================================================
// Chorus, phaser, low/high pass and pitch shift become Chorus, Phaser, Filter and Pitch. Beyond
// the settings, automation, macro and modifier assignments and MIDI controller mappings on the
// two old controls that were automatable (the filter's frequency and the pitch shifter's
// semitones) carry over.
namespace ChorusPhaserFilterPitch
{
    namespace OldEffect
    {
        // The new devices' type names and parameter ids, as the devices declare them
        // (DeviceTests checks a translated device opens with these values).
        inline constexpr const char* chorus = "elsewhereChorus";
        inline constexpr const char* phaser = "elsewherePhaser";
        inline constexpr const char* filter = "elsewhereFilter";
        inline constexpr const char* pitch  = "elsewherePitch";

        inline float prop (const juce::ValueTree& v, const char* name, float fallback)
        {
            return v.hasProperty (name) ? (float) v[name] : fallback;
        }

        /** Points automation, macro and modifier assignments for one control at a new id. */
        inline void renameParameter (juce::ValueTree v, const juce::String& from, const juce::String& to)
        {
            for (int i = 0; i < v.getNumChildren(); ++i)
            {
                auto c = v.getChild (i);

                if (c[te::IDs::paramID].toString() == from)
                    c.setProperty (te::IDs::paramID, to, nullptr);

                // (curves saved by much older versions named their control in "name")
                if (c.hasType (te::IDs::AUTOMATIONCURVE) && c[te::IDs::name].toString() == from)
                    c.setProperty (te::IDs::name, to, nullptr);

                renameParameter (c, from, to);
            }
        }

        inline void clear (juce::ValueTree& v, std::initializer_list<const char*> names)
        {
            for (auto* n : names)
                v.removeProperty (n, nullptr);
        }

        /** Chorus: Depth, Rate and Mix carry over; it read 20 ms back with one voice a side,
            the right side `width` of half a cycle behind the left, with no feedback. */
        inline void toChorus (juce::ValueTree& v)
        {
            const float depthMs = prop (v, "depthMs", 3.0f), speedHz = prop (v, "speedHz", 1.0f);
            const float width = prop (v, "width", 0.5f), mix = prop (v, "mixProportion", 0.5f);
            clear (v, { "depthMs", "speedHz", "width", "mixProportion" });

            v.setProperty (te::IDs::type, chorus, nullptr);
            v.setProperty ("rate",     juce::jlimit (0.02f, 10.0f, speedHz), nullptr);
            v.setProperty ("depth",    juce::jlimit (0.0f, 25.0f, depthMs), nullptr);
            v.setProperty ("delay",    20.0f, nullptr);
            v.setProperty ("voices",   1.0f, nullptr);
            v.setProperty ("width",    juce::jlimit (0.0f, 100.0f, width * 100.0f), nullptr);
            v.setProperty ("feedback", 0.0f, nullptr);
            v.setProperty ("tone",     20000.0f, nullptr);
            v.setProperty ("mix",      juce::jlimit (0.0f, 100.0f, mix * 100.0f), nullptr);
        }

        /** Phaser: four all-pass stages swept from 100 Hz up `depth` octaves and back at `rate`
            Hz, `feedback` round the stages, the sound and the stages added at full level. */
        inline void toPhaser (juce::ValueTree& v)
        {
            const float depth = prop (v, "depth", 5.0f), rate = prop (v, "rate", 0.4f);
            const float feedback = prop (v, "feedback", 0.7f);
            clear (v, { "depth", "rate", "feedback" });

            // Phase mode's Manual runs 60 Hz to 7 octaves up and centres the sweep: put the
            // centre half the range above 100 Hz, so the sweep starts there as it used to
            const float range = juce::jlimit (0.0f, 8.0f, depth);
            const double centreHz = 100.0 * std::pow (2.0, range * 0.5);
            const float manual = (float) (100.0 * std::log2 (centreHz / 60.0) / 7.0);

            v.setProperty (te::IDs::type, phaser, nullptr);
            v.setProperty ("mode",   1.0f, nullptr);     // Phase
            v.setProperty ("hold",   0.0f, nullptr);
            v.setProperty ("rate",   juce::jlimit (0.02f, 10.0f, rate), nullptr);
            v.setProperty ("range",  range, nullptr);
            v.setProperty ("manual", juce::jlimit (0.0f, 100.0f, manual), nullptr);
            v.setProperty ("colour", juce::jlimit (-100.0f, 100.0f, feedback * 100.0f), nullptr);
            v.setProperty ("stages", 0.0f, nullptr);     // 4
            v.setProperty ("stereo", 0.0f, nullptr);
            v.setProperty ("mix",    50.0f, nullptr);
            v.setProperty ("output", 3.0103f, nullptr);  // (an equal-power half mix, back to both at full level)
        }

        /** Low/high pass: Frequency stays as it is (same id, same range); `mode` is Type; it
            was 12 dB an octave at a Q of 0.71, which is where Resonance starts. */
        inline void toFilter (juce::ValueTree& v)
        {
            const float frequency = prop (v, "frequency", 4000.0f);
            const bool highPass = v["mode"].toString() == "highpass";
            clear (v, { "mode" });

            v.setProperty (te::IDs::type, filter, nullptr);
            v.setProperty ("filterType", highPass ? 1.0f : 0.0f, nullptr);
            v.setProperty ("slope",      0.0f, nullptr);  // 12 dB
            v.setProperty ("frequency",  juce::jlimit (10.0f, 22000.0f, frequency), nullptr);
            v.setProperty ("resonance",  0.70710678f, nullptr);
            v.setProperty ("drive",      0.0f, nullptr);
            v.setProperty ("mix",        100.0f, nullptr);
        }

        /** Pitch shift: `semitonesUp` is Semitones plus Fine, and its automation goes to
            Semitones; it always moved MIDI notes (Notes on). Its stretch mode becomes Character:
            Tight for the percussive modes, Smooth for the rest. Options specific to those
            modes (formants, mid/side) have no counterpart. */
        inline void toPitch (juce::ValueTree& v)
        {
            const float total = juce::jlimit (-24.0f, 24.0f, prop (v, "semitonesUp", 0.0f));
            const int mode = (int) v.getProperty ("mode", 0);
            clear (v, { "semitonesUp", "mode", "elastiqueOptions" });

            const float semis = (float) juce::roundToInt (total);
            const bool percussive = mode == 1 || mode == 11;    // (the old transient and percussive modes)

            v.setProperty (te::IDs::type, pitch, nullptr);
            v.setProperty ("semitones", semis, nullptr);
            v.setProperty ("cents",     (float) juce::roundToInt ((total - semis) * 100.0f), nullptr);
            v.setProperty ("character", percussive ? 0.0f : 1.0f, nullptr);
            v.setProperty ("mix",       100.0f, nullptr);
            v.setProperty ("notes",     1.0f, nullptr);
            renameParameter (v, "semitones up", "semitones");
        }

        struct Renamed { juce::String oldName, newName; };

        /** Translates one device if it's one of the old effects. Returns how a MIDI controller
            mapping's name for its automatable control changes (empty if none needs to). */
        inline std::optional<Renamed> translate (juce::ValueTree& v)
        {
            const auto type = v[te::IDs::type].toString();

            if (type == "chorus")        { toChorus (v); return Renamed {}; }
            if (type == "phaser")        { toPhaser (v); return Renamed {}; }
            if (type == "lowpass")       { toFilter (v); return Renamed { "LPF/HPF >> Frequency", "Elsewhere Filter >> Frequency" }; }
            if (type == "pitchShifter")  { toPitch (v);  return Renamed { "Pitch Shifter >> Semitones", "Elsewhere Pitch >> Semitones" }; }
            return std::nullopt;
        }

        inline void translateAll (juce::ValueTree v, std::map<juce::String, Renamed>& renamed, int& count)
        {
            if (v.hasType (te::IDs::PLUGIN))
                if (auto r = translate (v))
                {
                    ++count;
                    if (r->oldName.isNotEmpty())
                        renamed[v[te::IDs::id].toString()] = *r;
                }

            for (int i = 0; i < v.getNumChildren(); ++i)
                translateAll (v.getChild (i), renamed, count);
        }
    }

    /** Replaces the old built-in effects in a saved edit, preset or chain with Elsewhere's
        devices (see above), in place. Returns how many it replaced. */
    inline int upgradeOldEffects (juce::ValueTree v)
    {
        std::map<juce::String, OldEffect::Renamed> renamed;
        int count = 0;
        OldEffect::translateAll (v, renamed, count);

        // MIDI controller mappings name the control as "<track> >> <device> >> <control>"
        if (auto mappings = v.getChildWithName (te::IDs::CONTROLLERMAPPINGS); mappings.isValid())
            for (auto map : mappings)
                if (auto it = renamed.find (map[te::IDs::pluginID].toString()); it != renamed.end())
                {
                    const auto name = map[te::IDs::param].toString();
                    if (name.endsWith (it->second.oldName))
                        map.setProperty (te::IDs::param, name.dropLastCharacters (it->second.oldName.length()) + it->second.newName, nullptr);
                }

        return count;
    }
}

//==============================================================================
static Report upgradeAsBefore (juce::ValueTree v)
{
    Report report;

    if (v.isValid())
    {
        walk (v, report);
        report.translated += ChorusPhaserFilterPitch::upgradeOldEffects (v);
    }

    return report;
}

Report upgrade (juce::ValueTree v)
{
    Report report;

    if (! v.isValid())
        return report;

    auto node = engine::toNode (v);
    const auto done = engine::upgrades::upgradeOldEffects (*node);
    report.translated = done.translated;

    for (auto& t : done.quietTracks)
        report.quietTracks.add (juce::String::fromUTF8 (t.c_str()));

    if (done.changedAnything())
        v.copyPropertiesAndChildrenFrom (engine::toValueTree (*node), nullptr);

    return report;
}

bool sameAsBefore (const juce::ValueTree& v, juce::String& detail)
{
    auto before = v.createCopy(), now = v.createCopy();
    const auto a = upgradeAsBefore (before), b = upgrade (now);
    const bool same = engine::toNode (before)->sameAs (*engine::toNode (now))
                        && a.translated == b.translated && a.quietTracks == b.quietTracks;
    detail = juce::String (b.translated) + " translated, " + juce::String (b.quietTracks.size()) + " quiet"
               + (same ? juce::String() : ": differs\n" + before.toXmlString() + "\nvs\n" + now.toXmlString());
    return same;
}

juce::String deviceTypeFor (const juce::String& oldType)
{
    return juce::String::fromUTF8 (engine::upgrades::deviceTypeForOldEffect (oldType.toStdString()).c_str());
}

juce::String describeQuietTracks (const juce::StringArray& tracks)
{
    if (tracks.isEmpty())
        return {};

    juce::String list;

    for (auto& t : tracks)
        list << "    " << t << "\n";

    return juce::String (tracks.size() == 1 ? "This track played" : "These tracks played")
             + " through the Sampler, which Elsewhere no longer has, so "
             + (tracks.size() == 1 ? "it keeps its notes but is" : "they keep their notes but are") + " quiet now:\n\n"
             + list + "\nGive " + (tracks.size() == 1 ? "it" : "them") + " an instrument, or play the sounds from Somewhere.";
}

} // namespace elsewhere::OldEffects
