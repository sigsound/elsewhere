// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ImportedFeatures.h"
#include "engine/SongUpgrades.h"
#include "engine/Values.h"
#include "engine/adapters/EditHistory.h"
#include "engine/adapters/ValueTreeMirror.h"

namespace elsewhere::ImportedFeatures
{
namespace
{
    namespace IDs = te::IDs;

    bool isClip (const juce::ValueTree& v)
    {
        return v.getType().toString().endsWith ("CLIP");
    }

    bool isInsideRacks (juce::ValueTree v)
    {
        for (; v.isValid(); v = v.getParent())
            if (v.hasType (IDs::RACKS))
                return true;

        return false;
    }

    void note (Report& report, const juce::String& sentence)
    {
        report.notes.addIfNotAlreadyThere (sentence);
    }

    uint64_t idOf (const juce::var& v)
    {
        return (uint64_t) v.toString().getLargeIntValue();
    }

    uint64_t largestID (const juce::ValueTree& v)
    {
        auto largest = idOf (v[IDs::id]);

        for (auto c : v)
            largest = std::max (largest, largestID (c));

        return largest;
    }

    //==============================================================================
    /** A rack's devices in the order sound goes through them, if it's a plain chain: the rack's
        input into the first, each into the next and the last into the rack's output, on the same
        pins all the way (the input on those or fewer), and nothing else. */
    std::optional<std::vector<juce::ValueTree>> chainIn (const juce::ValueTree& rack)
    {
        std::map<uint64_t, juce::ValueTree> plugins;

        for (auto c : rack)
            if (c.hasType (IDs::PLUGININSTANCE))
                if (auto p = c.getChildWithName (IDs::PLUGIN); p.isValid())
                    plugins[idOf (p[IDs::id])] = p;

        struct Hop { uint64_t to; std::set<int> pins; };
        std::map<uint64_t, Hop> next;   // 0 is the rack's input and output

        for (auto c : rack)
        {
            if (! c.hasType (IDs::CONNECTION))
                continue;

            const auto src = idOf (c[IDs::src]), dst = idOf (c[IDs::dst]);
            const int srcPin = c[IDs::srcPin], dstPin = c[IDs::dstPin];

            if (srcPin != dstPin || (src != 0 && ! plugins.count (src)) || (dst != 0 && ! plugins.count (dst)))
                return std::nullopt;

            auto [hop, added] = next.try_emplace (src, Hop { dst, {} });

            if (! added && hop->second.to != dst)
                return std::nullopt;

            hop->second.pins.insert (srcPin);
        }

        std::vector<juce::ValueTree> chain;
        std::set<uint64_t> visited;
        const std::set<int>* firstPins = nullptr;
        const std::set<int>* pins = nullptr;

        for (uint64_t at = 0;;)
        {
            auto hop = next.find (at);

            if (hop == next.end())
                return std::nullopt;

            // The same pins all the way, but the rack's input may feed only some of them (only
            // MIDI to an instrument, say)
            if (firstPins == nullptr)
                firstPins = &hop->second.pins;
            else if (pins == nullptr)
                pins = &hop->second.pins;
            else if (hop->second.pins != *pins)
                return std::nullopt;

            at = hop->second.to;

            if (at == 0)
                break;

            if (! visited.insert (at).second)
                return std::nullopt;

            chain.push_back (plugins[at]);
        }

        if (chain.size() != plugins.size() || next.size() != chain.size() + 1)
            return std::nullopt;

        if (pins != nullptr && ! std::includes (pins->begin(), pins->end(), firstPins->begin(), firstPins->end()))
            return std::nullopt;

        return chain;
    }

    /** Whether a rack's own controls leave its sound as its chain makes it: fully wet, no dry,
        no gain on its ins or outs, each channel to its own pin, and none of them automated. */
    bool passesItsChainStraight (const juce::ValueTree& instance, const juce::ValueTree& rack)
    {
        if ((float) instance.getProperty (IDs::dry, 0.0f) != 0.0f || (float) instance.getProperty (IDs::wet, 1.0f) != 1.0f)
            return false;

        for (auto [to, from, inDb, outDb, pin] : { std::tuple { IDs::leftTo, IDs::leftFrom, IDs::leftInDb, IDs::leftOutDb, 1 },
                                                   std::tuple { IDs::rightTo, IDs::rightFrom, IDs::rightInDb, IDs::rightOutDb, 2 } })
            if ((int) instance.getProperty (to, pin) != pin || (int) instance.getProperty (from, pin) != pin
                 || (float) instance.getProperty (inDb, 0.0f) != 0.0f || (float) instance.getProperty (outDb, 0.0f) != 0.0f)
                return false;

        int numMaps = 0;

        for (auto c : instance)
        {
            if (c.hasType (IDs::CHANNELMAP))
            {
                const int index = c[IDs::index];

                if (++numMaps > 2 || (int) c.getProperty (IDs::inputTo, index + 1) != index + 1
                     || (int) c.getProperty (IDs::outputFrom, index + 1) != index + 1
                     || (float) c.getProperty (IDs::inputGain, 0.0f) != 0.0f || (float) c.getProperty (IDs::outputGain, 0.0f) != 0.0f)
                    return false;
            }
            else if (c.hasType (IDs::AUTOMATIONCURVE) && c.getNumChildren() > 0)
            {
                return false;
            }
        }

        for (auto c : rack)
            if ((c.hasType (IDs::MODIFIERS) || c.hasType (IDs::MACROPARAMETERS)) && c.getNumChildren() > 0)
                return false;

        return true;
    }

    /** Puts the devices of each rack in its place where it's a plain chain; removes the rest. */
    void unrack (juce::ValueTree edit, Report& report)
    {
        auto racks = edit.getChildWithName (IDs::RACKS);
        auto nextID = largestID (edit) + 1;
        std::set<uint64_t> used;

        auto findInstance = [&] () -> juce::ValueTree
        {
            std::function<juce::ValueTree (juce::ValueTree)> find = [&] (juce::ValueTree v) -> juce::ValueTree
            {
                if (v.hasType (IDs::RACKS))
                    return {};

                if (v.hasType (IDs::PLUGIN) && v[IDs::type].toString() == "rack")
                    return v;

                for (auto c : v)
                    if (auto found = find (c); found.isValid())
                        return found;

                return {};
            };

            return find (edit);
        };

        for (auto instance = findInstance(); instance.isValid(); instance = findInstance())
        {
            auto parent = instance.getParent();
            const auto index = parent.indexOf (instance);
            const auto rackID = idOf (instance[IDs::rackType]);
            juce::ValueTree rack;

            for (auto r : racks)
                if (r.hasType (IDs::RACK) && idOf (r[IDs::id]) == rackID)
                    rack = r;

            parent.removeChild (instance, nullptr);

            // Switched off, it let its input straight through, as nothing in its place does
            if (! (bool) instance.getProperty (IDs::enabled, true))
                continue;

            auto chain = rack.isValid() ? chainIn (rack) : std::nullopt;

            if (! chain || ! passesItsChainStraight (instance, rack))
            {
                note (report, "Racks wired other than one device into the next were removed.");
                continue;
            }

            const bool firstUse = used.insert (rackID).second;
            int at = index;

            for (auto& device : *chain)
            {
                auto copy = device.createCopy();

                // Its devices keep their ids the first time the rack is used, so whatever points
                // at them still does; later copies get new ones
                if (! firstUse)
                    copy.setProperty (IDs::id, juce::String (nextID++), nullptr);

                parent.addChild (copy, at++, nullptr);
            }
        }

        if (racks.isValid())
            edit.removeChild (racks, nullptr);
    }

    //==============================================================================
    void upgradeClip (juce::ValueTree clip, Report& report)
    {
        // Effects on the clip itself, and the effects it was rendered through
        for (int i = clip.getNumChildren(); --i >= 0;)
        {
            if (clip.getChild (i).hasType (IDs::PLUGIN) || clip.getChild (i).hasType (IDs::EFFECTS))
            {
                clip.removeChild (i, nullptr);
                note (report, "Effects on clips were removed; the clips play as recorded.");
            }
        }

        clip.removeProperty (IDs::effectsVisible, nullptr);

        for (auto [behaviour, length] : { std::pair { IDs::fadeInBehaviour, IDs::fadeIn },
                                          std::pair { IDs::fadeOutBehaviour, IDs::fadeOut } })
        {
            if ((int) clip.getProperty (behaviour, 0) == 0)
                continue;

            clip.removeProperty (behaviour, nullptr);

            if ((double) clip[length] > 0.0)
                note (report, "Fades that slowed a clip down now fade its level.");
        }

        if (clip.hasProperty (IDs::resamplingQuality))
            clip.removeProperty (IDs::resamplingQuality, nullptr);

        if (clip.hasProperty (IDs::elastiqueMode))
        {
            const int mode = clip[IDs::elastiqueMode];

            if (mode != te::TimeStretcher::disabled && mode != te::TimeStretcher::signalsmithDefault
                 && mode != te::TimeStretcher::signalsmithCheaper)
                clip.setProperty (IDs::elastiqueMode, (int) te::TimeStretcher::signalsmithDefault, nullptr);

            // Edited inside a plug-in, which Elsewhere doesn't host: played as recorded
            if (mode == te::TimeStretcher::ara)
                note (report, "Clips edited inside a plug-in play as recorded.");
        }

        for (int i = clip.getNumChildren(); --i >= 0;)
            if (clip.getChild (i).hasType (IDs::ARAPLUGIN))
                clip.removeChild (i, nullptr);
    }

    void upgradeTree (juce::ValueTree v, Report& report)
    {
        for (int i = v.getNumChildren(); --i >= 0;)
        {
            auto c = v.getChild (i);

            if (c.hasType (IDs::CONTAINERCLIP))
            {
                v.removeChild (i, nullptr);
                note (report, "Clips holding other clips were removed.");
                continue;
            }

            if (c.hasType (IDs::PLUGIN) && c[IDs::type].toString() == "insert")
            {
                v.removeChild (i, nullptr);
                note (report, "Inserts sending to outboard gear were removed.");
                continue;
            }

            if (isClip (c))
                upgradeClip (c, report);

            if (c.hasType (IDs::TRACK))
            {
                // Frozen into the track they play to: each plays live instead, sounding the same
                c.removeProperty (IDs::frozen, nullptr);

                if ((int) c.getProperty (IDs::compGroup, -1) != -1)
                {
                    c.removeProperty (IDs::compGroup, nullptr);
                    note (report, "Comped tracks each play on their own now.");
                }
            }

            upgradeTree (c, report);
        }
    }
}

//==============================================================================
static void upgradeAsBefore (juce::ValueTree edit, Report& report)
{
    if (! edit.isValid())
        return;

    unrack (edit, report);
    upgradeTree (edit, report);

    if (auto master = edit.getChildWithName (IDs::MASTERVOLUME); master.isValid())
    {
        if ((double) master[IDs::fadeIn] > 0.0 || (double) master[IDs::fadeOut] > 0.0)
            note (report, "The fades on the song's output were removed.");

        master.removeProperty (IDs::fadeIn, nullptr);
        master.removeProperty (IDs::fadeOut, nullptr);
    }
}

void upgrade (juce::ValueTree edit, Report& report)
{
    if (! edit.isValid())
        return;

    auto node = engine::toNode (edit);
    const auto before = node->clone();
    std::vector<std::string> notes;
    engine::upgrades::upgradeImportedFeatures (*node, notes);

    for (auto& n : notes)
        report.notes.addIfNotAlreadyThere (juce::String::fromUTF8 (n.c_str()));

    if (! node->sameAs (*before))
        edit.copyPropertiesAndChildrenFrom (engine::toValueTree (*node), nullptr);
}

bool sameAsBefore (const juce::ValueTree& edit, juce::String& detail)
{
    auto before = edit.createCopy(), now = edit.createCopy();
    Report a, b;
    upgradeAsBefore (before, a);
    upgrade (now, b);
    const bool same = engine::toNode (before)->sameAs (*engine::toNode (now)) && a.notes == b.notes;
    detail = juce::String (b.notes.size()) + " notes" + (same ? juce::String() : ": differs\n" + before.toXmlString() + "\nvs\n" + now.toXmlString()
                                                                                 + "\n" + a.notes.joinIntoString ("|") + "\nvs\n" + b.notes.joinIntoString ("|"));
    return same;
}

static void fixKeysAsBefore (te::Edit& edit)
{
    // It only ever followed the key where it starts, so fixing that transpose sounds the same
    te::visitAllTrackItems (edit, [] (te::TrackItem& item)
    {
        if (auto* ac = dynamic_cast<te::AudioClipBase*> (&item); ac != nullptr && ac->getAutoPitch())
        {
            const auto semitones = ac->getTransposeSemiTones (true);
            ac->setAutoPitch (false);
            ac->setTranspose (semitones);
        }

        return true;
    });
}

void fixKeyFollowingClips (juce::ValueTree edit)
{
    if (! edit.isValid())
        return;

    auto node = engine::toNode (edit);

    if (engine::upgrades::fixKeyFollowingClips (*node) > 0)
        edit.copyPropertiesAndChildrenFrom (engine::toValueTree (*node), nullptr);
}

bool keysSameAsBefore (te::Engine& engine, const juce::ValueTree& state, juce::String& detail)
{
    // Each audio clip on a track, by id: whether it follows the key, and its transpose
    std::map<juce::String, std::pair<bool, int>> before, now;

    if (auto edit = te::Edit::createEdit ({ engine, state.createCopy(), te::ProjectItemID::createNewID (te::ProjectID{}),
                                            te::Edit::forEditing, nullptr, te::Edit::getDefaultNumUndoLevels(), {}, {} }))
    {
        fixKeysAsBefore (*edit);

        for (auto* t : te::getAudioTracks (*edit))
            for (auto* clip : t->getClips())
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (clip))
                    before[ac->itemID.toString()] = { ac->getAutoPitch(), ac->getTransposeSemiTones (false) };
    }

    auto node = engine::toNode (state);
    const int fixed = engine::upgrades::fixKeyFollowingClips (*node);

    for (size_t t = 0; t < node->numChildren(); ++t)
        if (auto& track = node->child (t); track.hasType ("TRACK"))
            for (size_t i = 0; i < track.numChildren(); ++i)
                if (auto& clip = track.child (i); clip.hasType ("AUDIOCLIP") || clip.hasType ("EDITCLIP"))
                    now[juce::String::fromUTF8 (std::string (clip.get ("id")).c_str())] = { engine::Values::getBool (clip, "autoPitch", false),
                                                                                         engine::Values::getInt (clip, "transpose", 0) };

    juce::String listed;

    for (auto& [id, v] : now)
        listed << id << (v.first ? " follows, " : " fixed at ") << v.second << "; ";

    detail = juce::String (fixed) + " fixed: " + listed;
    return before == now;
}

juce::String describe (const Report& report)
{
    if (report.isEmpty())
        return {};

    juce::String list;

    for (auto& n : report.notes)
        list << "    " << n << "\n";

    return "This project was made with things Elsewhere doesn't have, so it plays a little differently:\n\n" + list;
}

} // namespace elsewhere::ImportedFeatures
