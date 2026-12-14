// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongFromTree.h"

#include <algorithm>
#include <map>
#include <string_view>
#include <optional>
#include <cmath>
#include <cctype>
#include <set>
#include <string>

#include "Values.h"

namespace elsewhere::engine
{
    std::vector<PlayedTrack> playedTracksOf (const Node& edit)
    {
        const song::Routing routing (edit);

        // Every track some device takes its sidechain from (wherever the device is: a track's,
        // a clip's, the song's output's)
        std::set<std::string, std::less<>> keying;

        edit.visit ([&] (const Node& n)
        {
            if (n.hasType ("PLUGIN"))
                if (const auto source = n.get ("sidechainSourceID"); ! source.empty() && source != "0")
                    keying.insert (std::string (source));
        });

        std::map<const Node*, int> ids;

        for (auto& t : routing.tracks())
            if (const auto kind = t.kind(); kind == song::Track::Kind::audio || kind == song::Track::Kind::folder)
                ids[&t.node] = (int) ids.size() + 1;

        auto idOf = [&] (const Node* n)
        {
            const auto i = n != nullptr ? ids.find (n) : ids.end();
            return i != ids.end() ? i->second : 0;
        };

        std::vector<PlayedTrack> played;

        for (auto& t : routing.tracks())
        {
            const auto id = idOf (&t.node);

            if (id == 0)
                continue;

            PlayedTrack p;
            p.node = &t.node;

            auto& track = p.track;
            track.id = id;
            track.folder = idOf (t.folder());
            track.heard = routing.isHeard (t.node);
            track.plays = routing.isProcessing (t.node);
            track.output = idOf (routing.destination (t.node));

            if (t.kind() == song::Track::Kind::audio)
            {
                track.kind = Song::Track::Kind::audio;
                track.keepsPlaying = keying.contains (t.node.get ("id"));

                p.frozenWithOthers = Values::getBool (t.node, "frozen", false);
                p.frozenAlone = Values::getBool (t.node, "frozenIndividually", false);
                p.comped = Values::getInt (t.node, "compGroup", -1) != -1;
            }
            else
            {
                track.kind = Song::Track::Kind::folder;
                track.submix = routing.isSubmix (t.node);
            }

            played.push_back (std::move (p));
        }

        return played;
    }

    //==============================================================================
    namespace
    {
        // The ways of stretching a clip's sound, as the song keeps them
        constexpr int noStretching = 0, stretchedInPlugin = 5;

        /** The channels a clip's set to play: "l", "r" or "L R", or a list of each one's index
            in the file (and the speaker it's for) as {"index": 0, "type": "L"}, ... Nothing if
            it can't be read. */
        std::optional<std::vector<int>> setChannels (std::string_view s)
        {
            auto trim = [] (std::string_view v)
            {
                while (! v.empty() && std::isspace ((unsigned char) v.front())) v.remove_prefix (1);
                while (! v.empty() && std::isspace ((unsigned char) v.back()))  v.remove_suffix (1);
                return v;
            };

            auto lower = [] (std::string_view v)
            {
                std::string l (v);
                for (auto& ch : l) ch = (char) std::tolower ((unsigned char) ch);
                return l;
            };

            s = trim (s);
            const auto l = lower (s);

            if (l == "r")      return std::vector<int> { 1 };
            if (l == "l")      return std::vector<int> { 0 };
            if (l == "l r")    return std::vector<int> { 0, 1 };

            if (s.empty() || s.front() != '[' || s.back() != ']')
                return {};

            std::vector<int> picked;
            size_t at = 0;
            constexpr std::string_view key = "\"index\"";

            while ((at = s.find (key, at)) != std::string_view::npos)
            {
                at += key.size();

                while (at < s.size() && (std::isspace ((unsigned char) s[at]) || s[at] == ':'))
                    ++at;

                size_t end = at;

                if (end < s.size() && s[end] == '-')
                    ++end;

                while (end < s.size() && std::isdigit ((unsigned char) s[end]))
                    ++end;

                if (end == at)
                    return {};

                picked.push_back (Values::toInt (s.substr (at, end - at)));
                at = end;
            }

            return picked;
        }

        /** Whether one of its clip effects makes it mono (a clip has its effects only while
            it isn't warped or reversed; the first set of them counts). */
        bool madeMono (const Node& clip)
        {
            if (Values::getBool (clip, "warpTime", false) || Values::getBool (clip, "isReversed", false))
                return false;

            for (size_t i = 0; i < clip.numChildren(); ++i)
                if (const auto& effects = clip.child (i); effects.hasType ("EFFECTS"))
                {
                    for (size_t e = 0; e < effects.numChildren(); ++e)
                        if (effects.child (e).hasType ("EFFECT") && effects.child (e).get ("type") == "makeMono")
                            return true;

                    return false;
                }

            return false;
        }
    }

    AudioClipPlaying audioClipPlayingOf (const Node& node, int fileChannels)
    {
        const song::AudioClip clip { { node } };
        const auto mode = Values::getInt (node, "elastiqueMode", noStretching);

        AudioClipPlaying p;
        p.inBeats = ! clip.proxyAllowed();
        p.editedInPlugin = mode == stretchedInPlugin;
        p.stretched = clip.proxyAllowed()
                       && (clip.autoTempo() || clip.autoPitch() || clip.pitchChange() != 0.0 || p.editedInPlugin
                            || (std::abs (clip.speed() - 1.0) > 0.00001 && mode != noStretching));

        if (fileChannels < 1 || fileChannels > 2)
            return p;

        std::vector<int> all;

        for (int c = 0; c < fileChannels; ++c)
            all.push_back (c);

        if (madeMono (node))
        {
            p.channels = std::vector<int> { 0 };
            return p;
        }

        const auto set = node.get ("channels");

        if (set.find_first_not_of (" \t\r\n") == std::string_view::npos)
            p.channels = all;
        else if (auto picked = setChannels (set))
            p.channels = picked->size() > all.size() ? all : *picked;
        else
            p.channels = std::vector<int>();

        return p;
    }

    //==============================================================================
    PlayedFades fadesOf (const Node& node)
    {
        const song::AudioClip clip { { node } };

        if (! clip.autoCrossfade() || node.parent() == nullptr)
            return { clip.fadeInSeconds(), clip.fadeOutSeconds() };

        // The audio clips beside it, in the order they start
        struct Placed { const Node* node; double start, end; };
        std::vector<Placed> beside;
        const auto& parent = *node.parent();

        for (size_t i = 0; i < parent.numChildren(); ++i)
        {
            const auto& n = parent.child (i);
            song::Clip::Kind kind;

            if (song::Clip::kindOf (n, kind)
                 && (kind == song::Clip::Kind::audio || kind == song::Clip::Kind::edit || kind == song::Clip::Kind::container))
            {
                const song::Clip c { n };
                beside.push_back ({ &n, c.startSeconds(), c.endSeconds() });
            }
        }

        std::stable_sort (beside.begin(), beside.end(), [] (const Placed& a, const Placed& b) { return a.start < b.start; });

        const auto start = clip.startSeconds(), end = clip.endSeconds(), length = end - start;
        auto within = [&] (double t) { return t >= start && t < end; };
        const auto at = (size_t) (std::find_if (beside.begin(), beside.end(), [&] (const Placed& p) { return p.node == &node; }) - beside.begin());

        const Placed* before = nullptr;
        const Placed* after = nullptr;

        for (size_t i = at; i-- > 0 && at < beside.size();)
            if (within (beside[i].end - 0.001) && ! within (beside[i].start))
            {
                before = &beside[i];
                break;
            }

        for (size_t i = at + 1; i < beside.size(); ++i)
            if (within (beside[i].start + 0.001) && ! within (beside[i].end))
            {
                after = &beside[i];
                break;
            }

        auto autoIn = before != nullptr ? before->end - start : Values::getDouble (node, "fadeIn", 0.0);
        auto autoOut = after != nullptr ? end - after->start : Values::getDouble (node, "fadeOut", 0.0);

        if (autoIn + autoOut > length)
        {
            const auto scale = length / (autoIn + autoOut);
            autoIn *= scale;
            autoOut *= scale;
        }

        return { before != nullptr ? autoIn : clip.fadeInSeconds(),
                 after != nullptr ? autoOut : clip.fadeOutSeconds() };
    }

    //==============================================================================
    bool ClipLevel::levelIsGain (const Node& clip) noexcept
    {
        return ! (clip.hasType ("MIDICLIP") || clip.hasType ("STEPCLIP"));
    }

    void ClipLevel::set (const Node& clip)
    {
        if (levelIsGain (clip))
        {
            const song::AudioClip a { { clip } };
            set ((float) a.gainDb(), (float) a.pan(), a.muted());
        }
        else
        {
            const song::Clip c { clip };
            set ((float) c.gainDb(), 0.0f, c.muted());
        }
    }

    void ClipLevel::set (float newGainDb, float newPan, bool muted) noexcept
    {
        gainDb.store (newGainDb, std::memory_order_relaxed);
        panValue.store (newPan, std::memory_order_relaxed);
        mute.store (muted, std::memory_order_relaxed);
    }

    float ClipLevel::gain() const noexcept
    {
        return std::pow (10.0f, gainDb.load (std::memory_order_relaxed) * (1.0f / 20.0f));
    }
}
