// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SynthCore.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>

namespace elsewhere
{
//==============================================================================
/**
    How Haze wears in. Haze is built like a tape-replay instrument: under every key there's a
    strip of tape of its own, read by a head and pressed against a capstan by a pinch roller.
    Playing it wears it, the way playing a physical instrument does, so after a while no two
    are alike.

    Under each key:
    - **Oxide** sheds from the strip: the key goes dull, and its sound drops out now and then.
    - The strip **stretches**: the key drifts out of tune, flat more often than sharp. tune()
      brings every key back to pitch, near enough, the way tuning by hand does, and the strips
      go on stretching from there, so it drifts again as it's played.
    - It **creases**: once in each pass of the strip, the note hiccups in pitch and level.
    - The key **sticks**: its note starts a little late.
    - Strips rub against their neighbours, so wear on one key sometimes spreads to the next.

    The capstan and the head are shared: the more the whole instrument is played, the more it
    flutters and hisses, and the older it sounds.

    Wear comes in chance events, not a steady slope. How long and how hard a key is played
    sets how often they come, and a worn strip wears faster than a fresh one. Which kind each
    one is, and how big, is down to chance (mostly small, sometimes large). Every instrument has
    its own serial number, which starts its chance, so two instruments played the same way
    wear differently, while one instrument played the same way twice wears the same way.

    The model runs away from the audio: whatever owns it feeds it playing time (play) and
    hands what the wear does to the sound to the engine (publish), which reads it while it
    renders. Nothing here uses JUCE, so it runs anywhere Haze does.
*/
class HazeWear
{
public:
    static constexpr int numKeys = 128;

    /** One key's wear, as the sound is changed by it. The engine reads these while it renders. */
    struct KeySound
    {
        std::atomic<float> cents { 0.0f };          // out of tune by this much
        std::atomic<float> dull { 0.0f };           // 0..1: how much of its brightness is gone
        std::atomic<float> dropouts { 0.0f };       // dropouts a second
        std::atomic<float> crease { 0.0f };         // 0..1: how deep the hiccup is, once a pass
        std::atomic<float> creaseRate { 1.0f };     // passes a second
        std::atomic<float> lagMs { 0.0f };          // the most a note starts late by
    };

    /** The whole instrument's wear, as the sound is changed by it. */
    struct Sound
    {
        std::array<KeySound, numKeys> keys;
        std::atomic<float> flutter { 0.0f }, hiss { 0.0f }, age { 0.0f };     // added to the controls, in percent
    };

    /** One key's strip. */
    struct Key
    {
        double played = 0.0;        // seconds played, weighted by how hard
        double debt = 0.0, next = 1.0;
        float oxide = 0.0f, stretch = 0.0f, crease = 0.0f, creaseRate = 0.0f, sticky = 0.0f;
        float tuning = 0.0f;        // cents the key was last tuned by, against its stretch
        int direction = 0;          // which way the strip stretches, once it has

        /** Cents out of tune, as heard. */
        float cents() const noexcept    { return std::clamp (stretch + tuning, -maxCents, maxCents); }

        bool isWorn() const noexcept    { return oxide > 0.0f || stretch != 0.0f || crease > 0.0f || sticky > 0.0f; }
    };

    explicit HazeWear (std::int64_t serialNumber = 1)   { reset (serialNumber); }

    /** Fresh tape: no wear, and a new serial number, so it wears its own way from here. */
    void reset (std::int64_t serialNumber)
    {
        serial = serialNumber & 0xffffffffffffLL;
        rng.setSeed (serial == 0 ? 1 : serial);
        keys = {};
        for (auto& k : keys)
            k.next = 0.35 + 1.3 * rng.nextFloat();
        capstan = head = 0.0f;
        totalPlayed = 0.0;
    }

    std::int64_t getSerial() const noexcept         { return serial; }
    const Key& key (int k) const                    { return keys[(size_t) std::clamp (k, 0, numKeys - 1)]; }
    double getTotalPlayed() const noexcept          { return totalPlayed; }
    float getCapstan() const noexcept               { return capstan; }
    float getHead() const noexcept                  { return head; }

    /** How worn a key is, 0..1, all its kinds of wear together (for drawing). */
    float amount (int k) const
    {
        auto& w = key (k);
        return std::clamp ((w.oxide + std::min (1.0f, std::abs (w.stretch) / maxCents) + w.crease + w.sticky) / 2.2f, 0.0f, 1.0f);
    }

    bool isFresh() const
    {
        for (auto& k : keys)
            if (k.isWorn())
                return false;
        return capstan <= 0.0f && head <= 0.0f;
    }

    /** Tunes every key back to pitch, near enough (within a cent or two, as by hand). Only the
        tuning changes: the strips stay as worn as they are, and go on stretching. */
    void tune()
    {
        for (auto& k : keys)
            if (k.stretch != 0.0f || k.tuning != 0.0f)
                k.tuning = -k.stretch + (rng.nextFloat() - 0.5f) * 3.0f;
    }

    /** True if no key is more than `cents` out of tune. */
    bool isInTune (float cents = 2.0f) const
    {
        for (auto& k : keys)
            if (std::abs (k.cents()) > cents)
                return false;
        return true;
    }

    //==============================================================================
    /** Wears the instrument by a stretch of playing: seconds[k] is how long key k was played
        (weighted by how hard), rate how fast it wears (0 none, 1 as designed, 2 twice as fast).
        Returns true if anything changed. */
    bool play (const std::array<float, numKeys>& seconds, float rate)
    {
        if (rate <= 0.0f)
            return false;

        bool changed = false;
        double all = 0.0;

        for (int k = 0; k < numKeys; ++k)
        {
            const double s = seconds[(size_t) k];
            if (s <= 0.0)
                continue;

            auto& w = keys[(size_t) k];
            w.played += s;
            all += s;

            // Worn tape wears faster: it sheds more, and a crease catches
            w.debt += s * rate * eventsPerSecond * (1.0 + 2.5 * w.oxide + 1.5 * w.crease);

            while (w.debt >= w.next)
            {
                w.debt -= w.next;
                w.next = 0.35 + 1.3 * rng.nextFloat();
                wearEvent (k, 1.0f);
                changed = true;
            }
        }

        if (all > 0.0)
        {
            totalPlayed += all;
            capstan = std::min (1.0f, capstan + (float) (all * rate * capstanPerSecond));
            head = std::min (1.0f, head + (float) (all * rate * headPerSecond));
            changed = true;
        }

        return changed;
    }

    /** What the wear does to the sound, for the engine. */
    void publish (Sound& s) const
    {
        for (int k = 0; k < numKeys; ++k)
        {
            auto& w = keys[(size_t) k];
            auto& out = s.keys[(size_t) k];
            out.cents = w.cents();
            out.dull = w.oxide * 0.8f;
            out.dropouts = w.oxide * w.oxide * 3.5f + w.crease * 0.4f;
            out.crease = w.crease;
            out.creaseRate = w.creaseRate > 0.0f ? w.creaseRate : 1.0f;
            out.lagMs = w.sticky * w.sticky * 35.0f;
        }
        s.flutter = capstan * 35.0f;
        s.hiss = head * 30.0f;
        s.age = head * 25.0f;
    }

    //==============================================================================
    /** Whether wear that has travelled here from another copy of the instrument (the phone, or
        Elsewhere) should take this one's place. The same tape (serial number) played less than
        this one is an older copy, and is left; anything else is newer: the same tape played as
        much or more (tuned, say), or a different tape altogether (Fresh Tape on the other side). */
    bool isReplacedBy (const HazeWear& incoming) const
    {
        if (incoming.serial == serial && incoming.totalPlayed < totalPlayed)
            return false;
        return incoming.save() != save();
    }

    /** The wear as text, to save with the instrument or send it somewhere else. */
    std::string save() const
    {
        std::ostringstream o;
        o.precision (17);
        o << "haze-wear 2 " << serial << " " << rng.seed << " " << capstan << " " << head << " " << totalPlayed << "\n";
        for (int k = 0; k < numKeys; ++k)
        {
            auto& w = keys[(size_t) k];
            if (w.played <= 0.0 && ! w.isWorn())
                continue;
            o << k << " " << w.played << " " << w.debt << " " << w.next << " " << w.oxide << " " << w.stretch << " "
              << w.crease << " " << w.creaseRate << " " << w.sticky << " " << w.direction << " " << w.tuning << "\n";
        }
        return o.str();
    }

    /** Takes back wear saved by save(). Returns false (and changes nothing) if the text isn't wear. */
    bool load (const std::string& text)
    {
        std::istringstream in (text);
        std::string tag;
        int version = 0;
        HazeWear w;

        if (! (in >> tag >> version >> w.serial >> w.rng.seed >> w.capstan >> w.head >> w.totalPlayed) || tag != "haze-wear" || version < 1 || version > 2)
            return false;

        for (auto& k : w.keys)
            k = {};

        // Keys the text doesn't mention are as reset() leaves them
        SynthCore::Random fill (w.serial == 0 ? 1 : w.serial);
        for (auto& key : w.keys)
            key.next = 0.35 + 1.3 * fill.nextFloat();

        int index = 0;
        Key k;
        while (in >> index >> k.played >> k.debt >> k.next >> k.oxide >> k.stretch >> k.crease >> k.creaseRate >> k.sticky >> k.direction)
        {
            k.tuning = 0.0f;
            if (version >= 2 && ! (in >> k.tuning))     // (version 1, from before tuning, has none)
                break;
            if (index >= 0 && index < numKeys)
                w.keys[(size_t) index] = k;
        }

        *this = w;
        return true;
    }

private:
    static constexpr double eventsPerSecond = 1.0 / 150.0;      // fresh tape: about one event every two and a half minutes of playing a key
    static constexpr double capstanPerSecond = 1.0 / 14400.0;   // all keys together: worn through in four hours
    static constexpr double headPerSecond = 1.0 / 21600.0;      // six
    static constexpr float maxCents = 35.0f;            // the furthest a key is heard out of tune
    static constexpr float maxStretch = 400.0f;         // how far a strip can stretch (tuning takes up all but the last 35)

    std::int64_t serial = 1;
    SynthCore::Random rng { 1 };
    std::array<Key, numKeys> keys {};
    float capstan = 0.0f, head = 0.0f;
    double totalPlayed = 0.0;

    /** One piece of wear on a key: mostly small, sometimes large. */
    void wearEvent (int k, float scale)
    {
        auto& w = keys[(size_t) k];
        const float r = rng.nextFloat();
        const float size = scale * (0.03f + 0.3f * r * r * r);
        const float kind = rng.nextFloat();

        if (kind < 0.34f)
        {
            w.oxide = std::min (1.0f, w.oxide + size * 0.7f);
        }
        else if (kind < 0.58f)
        {
            if (w.direction == 0)
                w.direction = rng.nextFloat() < 0.7f ? -1 : 1;

            // (Now and then it springs back a little instead)
            const float by = (rng.nextFloat() < 0.12f ? -0.7f : 1.0f) * (float) w.direction * size * 28.0f;
            w.stretch = std::clamp (w.stretch + by, -maxStretch, maxStretch);
        }
        else if (kind < 0.78f)
        {
            if (w.creaseRate <= 0.0f)
                w.creaseRate = 0.35f + 2.2f * rng.nextFloat();
            else if (rng.nextFloat() < 0.3f)
                w.creaseRate = std::clamp (w.creaseRate * (0.85f + 0.3f * rng.nextFloat()), 0.2f, 3.0f);

            w.crease = std::min (1.0f, w.crease + size * 1.1f);
        }
        else if (kind < 0.9f)
        {
            w.sticky = std::min (1.0f, w.sticky + size * 0.9f);
        }
        else if (scale > 0.2f)
        {
            // Strips rub against their neighbours
            const int n = k + (rng.nextFloat() < 0.5f ? -1 : 1);
            if (n >= 0 && n < numKeys)
                wearEvent (n, scale * 0.5f);
        }
    }
};

} // namespace elsewhere
