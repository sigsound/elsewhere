// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongUpgrades.h"

namespace elsewhere::engine::upgrades
{
std::string renamedFromTandem (std::string_view name)
{
    if (name.starts_with ("tandem"))     return "elsewhere" + std::string (name.substr (6));
    if (name.starts_with ("TANDEM_"))    return "ELSEWHERE_" + std::string (name.substr (7));
    return {};
}

namespace
{
    int renameIn (Node& n)
    {
        int count = 0;

        // Properties renamed where they are, so their order's kept
        for (size_t i = 0; i < n.properties().size(); ++i)
        {
            const auto p = n.properties()[i];

            if (auto newName = renamedFromTandem (p.name); ! newName.empty())
            {
                n.remove (p.name);
                n.set (newName, p.value, i);
                ++count;
            }
        }

        if (auto newType = renamedFromTandem (n.get ("type")); ! newType.empty())
        {
            n.set ("type", newType);
            ++count;
        }

        for (size_t i = 0; i < n.numChildren(); ++i)
        {
            auto child = n.take (i);
            int inChild = 0;
            n.insert (renameTandemNames (std::move (child), &inChild), i);
            count += inChild;
        }

        return count;
    }
}

std::unique_ptr<Node> renameTandemNames (std::unique_ptr<Node> node, int* renamed)
{
    if (node == nullptr)
        return node;

    int count = 0;

    if (auto newType = renamedFromTandem (node->type()); ! newType.empty())
    {
        auto replaced = std::make_unique<Node> (newType);

        for (auto& p : node->properties())
            replaced->set (p.name, p.value);

        while (node->numChildren() > 0)
            replaced->insert (node->take (0));

        node = std::move (replaced);
        ++count;
    }

    count += renameIn (*node);

    if (renamed != nullptr)
        *renamed = count;

    return node;
}

} // namespace elsewhere::engine::upgrades

//==============================================================================
// The old effects. Every number's worked out in floats, as it always was, so a project
// upgraded here saves exactly as it did when the upgrade was made on Tracktion's tree.
#include "Values.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>

namespace elsewhere::engine::upgrades
{
namespace
{
    /** A number set on a song, as a project saves it. */
    std::string text (float v)                      { return Values::fromDouble ((double) v); }

    /** A number read from a song, as it's always been read. */
    float number (std::string_view v)               { return (float) Values::toDouble (v); }

    /** Rounded to the nearest whole number, halves to even, as the app always rounded. */
    int roundToInt (float v)                        { return (int) std::lrint ((double) v); }

    float limit (float lo, float hi, float v)       { return v < lo ? lo : (hi < v ? hi : v); }
    int limit (int lo, int hi, int v)               { return v < lo ? lo : (hi < v ? hi : v); }

    constexpr float halfPi = (float) (3.141592653589793238 / 2.0);

    //==============================================================================
    /** An old effect's saved settings, with Tracktion's defaults for any it didn't save. */
    struct Old
    {
        std::map<std::string, std::string, std::less<>> values;

        float operator() (std::string_view name, float fallback) const
        {
            if (auto f = values.find (name); f != values.end())
                return number (f->second);

            return fallback;
        }
    };

    /** Where one automatable control of the old effect goes, and how its values change. */
    struct Rule
    {
        std::string oldParam, newParam;
        std::function<float (float)> convert;
    };

    /** What an old effect becomes: the device's settings, and where its controls go. */
    struct Translated
    {
        std::vector<std::pair<std::string, float>> settings;
        std::vector<Rule> rules;

        void set (const std::string& id, float v)       { settings.push_back ({ id, v }); }
        void rule (const std::string& from, const std::string& to, std::function<float (float)> f)    { rules.push_back ({ from, to, std::move (f) }); }
    };

    float clampTo (float v, float lo, float hi)     { return limit (lo, hi, std::isfinite (v) ? v : lo); }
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
            const auto id = "b" + std::to_string (b.band);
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
        const auto dryGain = std::sin ((1.0f - mix) * halfPi);
        const bool dryOn = dryGain >= 0.05f;

        auto intensity = [] (float db) { return clampTo ((db > -30.0f ? dbToGain (db) : 0.0f) / 1.25f * 100.0f, 0.0f, 100.0f); };
        auto echo = [dryOn] (float m)
        {
            m = clampTo (m, 0.0f, 1.0f);
            const auto wet = std::sin (m * halfPi);
            const auto dry = std::sin ((1.0f - m) * halfPi);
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
            const auto shape = roundToInt (o ("waveShape" + std::to_string (i), i == 1 ? 1.0f : 0.0f));
            const auto level = dbToGain (o ("level" + std::to_string (i), 0.0f));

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
            const auto q = "q" + std::to_string (n + 1);

            if (n >= (int) oscs.size())
            {
                t.set ("qmix" + std::to_string (n + 1), 0.0f);
                continue;
            }

            const auto i = std::to_string (oscs[(size_t) n]);
            const auto shape = roundToInt (o ("waveShape" + i, 0.0f));
            t.set (q + "wave", shape == square ? 1.0f : (shape == sine || shape == triangle) ? 2.0f : 0.0f);
            t.set (q + "pw", width (o ("pulseWidth" + i, 0.5f)));
            t.set (q + "tune", tune (o ("tune" + i, 0.0f)));
            t.set ("qmix" + std::to_string (n + 1), mixOf (o ("level" + i, 0.0f)));

            t.rule ("tune" + i, q + "tune", tune);
            t.rule ("pulseWidth" + i, q + "pw", width);
            t.rule ("level" + i, "qmix" + std::to_string (n + 1), mixOf);
        }

        if (oscs.size() == 2)
            t.set ("q2detune", clampTo (o ("fineTune" + std::to_string (oscs[1]), 0.0f)
                                          - o ("fineTune" + std::to_string (oscs[0]), 0.0f), -50.0f, 50.0f));

        t.set ("qsub", 0.0f);
        t.set ("qnoise", clampTo (noise, 0.0f, 10.0f));

        // The filter
        const auto type = roundToInt (o ("filterType", 0.0f));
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
            const std::string prefix = highPass ? "qhp" : "qlp";
            const std::string envId = highPass ? "qenvhp" : "qenvlp";
            t.set (prefix, hz (o ("filterFreq", 69.0f)));
            t.set (prefix + "res", res (o ("filterResonance", 0.5f)));
            t.set (envId, env (o ("filterAmount", 0.0f)));
            t.rule ("filterFreq", prefix, hz);
            t.rule ("filterResonance", prefix + "res", res);
            t.rule ("filterAmount", envId, env);
        }

        t.set ("qkey", (float) limit (0, 3, roundToInt (o ("filterKey", 0.0f) / 100.0f * 3.0f)));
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
        const auto mode = roundToInt (o ("voiceMode", 2.0f));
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

    const Kind* kindFor (std::string_view type)
    {
        for (auto& k : kinds)
            if (type == k.oldType)
                return &k;

        return nullptr;
    }

    /** The properties every plug-in has, which stay as they are. */
    bool isPluginProperty (std::string_view name)
    {
        static const char* const keep[] = { "type", "id", "enabled", "frozen", "process", "quickParamName", "customName",
                                            "sidechainSourceID", "srcChan", "dstChan", "masterPluginID", "windowX", "windowY",
                                            "windowLocked", "remapOnTempoChange", "manualAdjustMs", "gainMatch" };

        for (auto* k : keep)
            if (name == k)
                return true;

        // Elsewhere's own, such as Match Level
        return name.starts_with ("elsewhere");
    }

    const Rule* ruleFor (const Translated& t, std::string_view oldParam)
    {
        for (auto& r : t.rules)
            if (r.oldParam == oldParam)
                return &r;

        return nullptr;
    }

    void translate (Node& plugin, const Kind& kind)
    {
        Old old;

        for (size_t i = plugin.properties().size(); i-- > 0;)
        {
            const auto p = plugin.properties()[i];

            if (! isPluginProperty (p.name))
            {
                old.values[p.name] = p.value;
                plugin.remove (p.name);
            }
        }

        const auto t = kind.translate (old);
        plugin.set ("type", kind.newType);

        for (auto& [id, value] : t.settings)
            plugin.set (id, text (value));

        // Automation and modulation follow the controls they were on, or go with them
        for (size_t i = plugin.numChildren(); i-- > 0;)
        {
            auto& child = plugin.child (i);

            if (child.hasType ("AUTOMATIONCURVE"))
            {
                if (auto* r = ruleFor (t, child.get ("paramID")))
                {
                    child.set ("paramID", r->newParam);

                    for (size_t j = 0; j < child.numChildren(); ++j)
                        if (auto& point = child.child (j); point.has ("v"))
                            point.set ("v", text (r->convert (number (point.get ("v")))));
                }
                else
                {
                    plugin.take (i);
                }
            }
            else if (child.hasType ("MODIFIERASSIGNMENTS"))
            {
                for (size_t j = child.numChildren(); j-- > 0;)
                {
                    auto& assignment = child.child (j);

                    if (auto* r = ruleFor (t, assignment.get ("paramID")))
                        assignment.set ("paramID", r->newParam);
                    else
                        child.take (j);
                }
            }
        }
    }

    bool isTrack (const Node& n)
    {
        for (auto* t : { "TRACK", "FOLDERTRACK", "AUTOMATIONTRACK", "MARKERTRACK", "TEMPOTRACK", "CHORDTRACK", "ARRANGERTRACK", "MASTERTRACK" })
            if (n.hasType (t))
                return true;

        return false;
    }

    std::string trackNameFor (const Node& plugin)
    {
        for (auto* n = plugin.parent(); n != nullptr; n = n->parent())
            if (isTrack (*n))
                return std::string (n->get ("name"));

        return {};
    }

    void walk (Node& n, OldEffectsReport& report)
    {
        if (n.hasType ("PLUGIN"))
        {
            const auto type = std::string (n.get ("type"));

            if (auto* kind = kindFor (type))
            {
                translate (n, *kind);
                ++report.translated;
            }
            else if (type == "sampler")
            {
                auto name = trackNameFor (n);

                if (name.empty())
                    name = "a track";

                if (std::find (report.quietTracks.begin(), report.quietTracks.end(), name) == report.quietTracks.end())
                    report.quietTracks.push_back (name);

                if (auto* parent = n.parent())
                    parent->take ((size_t) parent->indexOf (n));

                return;
            }
        }

        for (size_t i = n.numChildren(); i-- > 0;)
            walk (n.child (i), report);
    }

    //==============================================================================
    // Chorus, phaser, low/high pass and pitch shift become Chorus, Phaser, Filter and Pitch.
    // Beyond the settings, automation, macro and modifier assignments and MIDI controller
    // mappings on the two old controls that were automatable (the filter's frequency and the
    // pitch shifter's semitones) carry over.
    namespace Later
    {
        // The new devices' type names, as the devices declare them (DeviceTests checks a
        // translated device opens with these values)
        constexpr const char* chorus = "elsewhereChorus";
        constexpr const char* phaser = "elsewherePhaser";
        constexpr const char* filter = "elsewhereFilter";
        constexpr const char* pitch  = "elsewherePitch";

        float prop (const Node& n, std::string_view name, float fallback)
        {
            return n.has (name) ? number (n.get (name)) : fallback;
        }

        /** Points automation, macro and modifier assignments for one control at a new id. */
        void renameParameter (Node& n, std::string_view from, const std::string& to)
        {
            for (size_t i = 0; i < n.numChildren(); ++i)
            {
                auto& c = n.child (i);

                if (c.get ("paramID") == from)
                    c.set ("paramID", to);

                // (curves saved by much older versions named their control in "name")
                if (c.hasType ("AUTOMATIONCURVE") && c.get ("name") == from)
                    c.set ("name", to);

                renameParameter (c, from, to);
            }
        }

        void clear (Node& n, std::initializer_list<const char*> names)
        {
            for (auto* name : names)
                n.remove (name);
        }

        void set (Node& n, const char* name, float v)       { n.set (name, text (v)); }

        /** Chorus: Depth, Rate and Mix carry over; it read 20 ms back with one voice a side,
            the right side `width` of half a cycle behind the left, with no feedback. */
        void toChorus (Node& n)
        {
            const float depthMs = prop (n, "depthMs", 3.0f), speedHz = prop (n, "speedHz", 1.0f);
            const float width = prop (n, "width", 0.5f), mix = prop (n, "mixProportion", 0.5f);
            clear (n, { "depthMs", "speedHz", "width", "mixProportion" });

            n.set ("type", chorus);
            set (n, "rate",     limit (0.02f, 10.0f, speedHz));
            set (n, "depth",    limit (0.0f, 25.0f, depthMs));
            set (n, "delay",    20.0f);
            set (n, "voices",   1.0f);
            set (n, "width",    limit (0.0f, 100.0f, width * 100.0f));
            set (n, "feedback", 0.0f);
            set (n, "tone",     20000.0f);
            set (n, "mix",      limit (0.0f, 100.0f, mix * 100.0f));
        }

        /** Phaser: four all-pass stages swept from 100 Hz up `depth` octaves and back at `rate`
            Hz, `feedback` round the stages, the sound and the stages added at full level. */
        void toPhaser (Node& n)
        {
            const float depth = prop (n, "depth", 5.0f), rate = prop (n, "rate", 0.4f);
            const float feedback = prop (n, "feedback", 0.7f);
            clear (n, { "depth", "rate", "feedback" });

            // Phase mode's Manual runs 60 Hz to 7 octaves up and centres the sweep: put the
            // centre half the range above 100 Hz, so the sweep starts there as it used to
            const float range = limit (0.0f, 8.0f, depth);
            const double centreHz = 100.0 * std::pow (2.0, range * 0.5);
            const float manual = (float) (100.0 * std::log2 (centreHz / 60.0) / 7.0);

            n.set ("type", phaser);
            set (n, "mode",   1.0f);     // Phase
            set (n, "hold",   0.0f);
            set (n, "rate",   limit (0.02f, 10.0f, rate));
            set (n, "range",  range);
            set (n, "manual", limit (0.0f, 100.0f, manual));
            set (n, "colour", limit (-100.0f, 100.0f, feedback * 100.0f));
            set (n, "stages", 0.0f);     // 4
            set (n, "stereo", 0.0f);
            set (n, "mix",    50.0f);
            set (n, "output", 3.0103f);  // (an equal-power half mix, back to both at full level)
        }

        /** Low/high pass: Frequency stays as it is (same id, same range); `mode` is Type; it
            was 12 dB an octave at a Q of 0.71, which is where Resonance starts. */
        void toFilter (Node& n)
        {
            const float frequency = prop (n, "frequency", 4000.0f);
            const bool highPass = n.get ("mode") == "highpass";
            clear (n, { "mode" });

            n.set ("type", filter);
            set (n, "filterType", highPass ? 1.0f : 0.0f);
            set (n, "slope",      0.0f);  // 12 dB
            set (n, "frequency",  limit (10.0f, 22000.0f, frequency));
            set (n, "resonance",  0.70710678f);
            set (n, "drive",      0.0f);
            set (n, "mix",        100.0f);
        }

        /** Pitch shift: `semitonesUp` is Semitones plus Fine, and its automation goes to
            Semitones; it always moved MIDI notes (Notes on). Its stretch mode becomes Character:
            Tight for the percussive modes, Smooth for the rest. Options specific to those
            modes (formants, mid/side) have no counterpart. */
        void toPitch (Node& n)
        {
            const float total = limit (-24.0f, 24.0f, prop (n, "semitonesUp", 0.0f));
            const int mode = n.has ("mode") ? Values::toInt (n.get ("mode")) : 0;
            clear (n, { "semitonesUp", "mode", "elastiqueOptions" });

            const float semis = (float) roundToInt (total);
            const bool percussive = mode == 1 || mode == 11;    // (the old transient and percussive modes)

            n.set ("type", pitch);
            set (n, "semitones", semis);
            set (n, "cents",     (float) roundToInt ((total - semis) * 100.0f));
            set (n, "character", percussive ? 0.0f : 1.0f);
            set (n, "mix",       100.0f);
            set (n, "notes",     1.0f);
            renameParameter (n, "semitones up", "semitones");
        }

        struct Renamed { std::string oldName, newName; };

        /** Translates one device if it's one of the old effects. Returns how a MIDI controller
            mapping's name for its automatable control changes (empty if none needs to). */
        std::optional<Renamed> translate (Node& n)
        {
            const auto type = n.get ("type");

            if (type == "chorus")        { toChorus (n); return Renamed {}; }
            if (type == "phaser")        { toPhaser (n); return Renamed {}; }
            if (type == "lowpass")       { toFilter (n); return Renamed { "LPF/HPF >> Frequency", "Elsewhere Filter >> Frequency" }; }
            if (type == "pitchShifter")  { toPitch (n);  return Renamed { "Pitch Shifter >> Semitones", "Elsewhere Pitch >> Semitones" }; }
            return std::nullopt;
        }

        void translateAll (Node& n, std::map<std::string, Renamed>& renamed, int& count)
        {
            if (n.hasType ("PLUGIN"))
                if (auto r = translate (n))
                {
                    ++count;
                    if (! r->oldName.empty())
                        renamed[std::string (n.get ("id"))] = *r;
                }

            for (size_t i = 0; i < n.numChildren(); ++i)
                translateAll (n.child (i), renamed, count);
        }

        int upgrade (Node& n)
        {
            std::map<std::string, Renamed> renamed;
            int count = 0;
            translateAll (n, renamed, count);

            // MIDI controller mappings name the control as "<track> >> <device> >> <control>"
            if (auto* mappings = n.firstChild ("CONTROLLERMAPPINGS"))
                for (size_t i = 0; i < mappings->numChildren(); ++i)
                {
                    auto& map = mappings->child (i);

                    if (auto it = renamed.find (std::string (map.get ("pluginID"))); it != renamed.end())
                    {
                        const auto name = std::string (map.get ("param"));
                        const auto& old = it->second.oldName;

                        if (name.ends_with (old))
                            map.set ("param", name.substr (0, name.size() - old.size()) + it->second.newName);
                    }
                }

            return count;
        }
    }
}

OldEffectsReport upgradeOldEffects (Node& n)
{
    OldEffectsReport report;
    walk (n, report);
    report.translated += Later::upgrade (n);
    return report;
}

std::string deviceTypeForOldEffect (std::string_view oldType)
{
    if (auto* k = kindFor (oldType))
        return k->newType;

    if (oldType == "chorus")        return Later::chorus;
    if (oldType == "phaser")        return Later::phaser;
    if (oldType == "lowpass")       return Later::filter;
    if (oldType == "pitchShifter")  return Later::pitch;

    return {};
}

} // namespace elsewhere::engine::upgrades
