// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere
{
//==============================================================================
/**
    Older projects can use the engine's own chorus, phaser, low/high-pass filter and pitch
    shifter. As a project or preset is read, each of those becomes the Elsewhere device that
    replaces it (Chorus, Phaser, Filter, Pitch), with its settings on the new device's controls,
    so the project saves with the new device. It will sound a little different; that's
    intended.

    What carries over, beyond the settings: the device's id (so its place in the chain, sends
    and racks stay as they were), whether it's on, its window position, and automation, macro
    and modifier assignments and MIDI controller mappings on the two old controls that were
    automatable (the filter's frequency and the pitch shifter's semitones).

    The old effects aren't offered in the plug-in menu any more. Collaboration edits arriving
    from someone else aren't translated, so both sides of a shared session keep the same
    devices.
*/
namespace Legacy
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

} // namespace elsewhere
