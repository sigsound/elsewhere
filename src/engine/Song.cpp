// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Song.h"

#include "Grooves.h"
#include "Collaboration.h"
#include "TempoMap.h"
#include "Values.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine::song
{
namespace
{
    uint64_t idOf (const Node& n) noexcept
    {
        if (auto* id = n.find ("id"))
            return Collaboration::ItemIds::parse (*id);

        return 0;
    }

    void addTracks (const Node& parent, std::vector<Track>& tracks)
    {
        for (size_t i = 0; i < parent.numChildren(); ++i)
        {
            auto& c = parent.child (i);
            Track::Kind kind;

            if (! Track::kindOf (c, kind))
                continue;

            tracks.push_back ({ c });

            if (kind == Track::Kind::folder)
                addTracks (c, tracks);
        }
    }
}

//==============================================================================
bool Track::kindOf (const Node& n, Kind& kind) noexcept
{
    const auto& t = n.type();

    if (t == "TRACK")                    kind = Kind::audio;
    else if (t == "FOLDERTRACK")         kind = Kind::folder;
    else if (t == "AUTOMATIONTRACK")     kind = Kind::automation;
    else if (t == "MARKERTRACK")         kind = Kind::marker;
    else if (t == "TEMPOTRACK")          kind = Kind::tempo;
    else if (t == "CHORDTRACK")          kind = Kind::chord;
    else if (t == "ARRANGERTRACK")       kind = Kind::arranger;
    else if (t == "MASTERTRACK")         kind = Kind::master;
    else                                 return false;

    return true;
}

bool Track::isTrack (const Node& n) noexcept
{
    Kind k;
    return kindOf (n, k);
}

Track::Kind Track::kind() const noexcept
{
    Kind k = Kind::audio;
    kindOf (node, k);
    return k;
}

uint64_t Track::id() const noexcept                 { return idOf (node); }
std::string_view Track::name() const noexcept       { return node.get ("name"); }
bool Track::muted() const noexcept                  { return Values::getBool (node, "mute", false); }
bool Track::soloed() const noexcept                 { return Values::getBool (node, "solo", false); }
bool Track::soloIsolated() const noexcept           { return Values::getBool (node, "soloIsolate", false); }
bool Track::processing() const noexcept             { return Values::getBool (node, "process", true); }

std::string Track::displayName() const
{
    const bool isFolder = node.hasType ("FOLDERTRACK");

    if (auto n = name(); ! n.empty() || ! (isFolder || node.hasType ("TRACK")))
        return std::string (n);

    // Numbered among the tracks of its kind, in the song's order (a track is in folders, which
    // are in the song's root)
    auto* root = &node;

    while (root->parent() != nullptr)
        root = root->parent();

    int number = 1;

    for (auto& t : tracksOf (*root))
    {
        if (&t.node == &node)
            break;

        if (t.node.hasType (node.type()))
            ++number;
    }

    if (! isFolder)
        return "Track " + std::to_string (number);

    // A folder with a device of its own (other than a VCA or a note) is a submix
    bool submix = false;

    for (size_t i = 0; i < node.numChildren() && ! submix; ++i)
        if (auto& c = node.child (i); c.hasType ("PLUGIN") && c.get ("type") != "vca" && c.get ("type") != "text")
            submix = true;

    return (submix ? "Submix " : "Folder ") + std::to_string (number);
}

const Node* Track::folder() const noexcept
{
    auto* p = node.parent();
    return p != nullptr && p->hasType ("FOLDERTRACK") ? p : nullptr;
}

std::vector<const Node*> Track::clips() const
{
    std::vector<const Node*> clips;

    for (size_t i = 0; i < node.numChildren(); ++i)
        if (Clip::isClip (node.child (i)))
            clips.push_back (&node.child (i));

    return clips;
}

std::vector<Track> tracksOf (const Node& edit)
{
    std::vector<Track> tracks;
    addTracks (edit, tracks);
    return tracks;
}

//==============================================================================
namespace
{
    /** The number at the end of some text, as it's always been read ("track 12" is 12). */
    int trailingNumber (std::string_view text)
    {
        auto end = text.size(), start = end;

        while (start > 0 && text[start - 1] >= '0' && text[start - 1] <= '9')
            --start;

        if (start == end)
            return 0;

        long long n = 0;

        for (auto i = start; i < end && n < 100000000; ++i)
            n = n * 10 + (text[i] - '0');

        return (start > 0 && text[start - 1] == '-') ? (int) -n : (int) n;
    }

    /** The track a track's output is set to: "track N" (up to any bracket), or 0. */
    int outputNumber (const Node& track)
    {
        auto* devices = track.firstChild ("OUTPUTDEVICES");
        auto* device = devices != nullptr ? devices->firstChild ("DEVICE") : nullptr;

        if (device == nullptr)
            return 0;

        auto name = device->get ("name");

        if (name.substr (0, 6) != "track ")
            return 0;

        if (auto bracket = name.find ('('); bracket != std::string_view::npos)
            name = name.substr (0, bracket);

        while (! name.empty() && (unsigned char) name.back() <= ' ')
            name.remove_suffix (1);

        return trailingNumber (name);
    }
}

int outputTrackNumber (const Node& track)     { return outputNumber (track); }

Routing::Routing (const Node& edit) : all (tracksOf (edit))
{
    int n = 0;
    std::map<int, const Node*> byNumber;

    for (auto& t : all)
        if (t.kind() == Track::Kind::audio)
        {
            numbers[&t.node] = ++n;
            byNumber[n] = &t.node;
        }

    // Where each is set to go, then without anything that would go round in a circle
    std::map<const Node*, const Node*> wanted;

    for (auto& t : all)
        if (t.kind() == Track::Kind::audio)
            if (auto i = byNumber.find (outputNumber (t.node)); i != byNumber.end() && i->second != &t.node)
                wanted[&t.node] = i->second;

    for (auto& [from, to] : wanted)
    {
        bool circle = false;
        size_t steps = 0;

        for (auto* t = to; t != nullptr && ! circle && steps <= wanted.size(); ++steps)
        {
            circle = t == from;
            auto i = wanted.find (t);
            t = i != wanted.end() ? i->second : nullptr;
        }

        if (! circle)
            destinations[from] = to;
    }

    for (auto& t : all)
        if (isSoloed (t.node, true))
            anySolo = true;
}

int Routing::audioTrackNumber (const Node& track) const
{
    auto i = numbers.find (&track);
    return i != numbers.end() ? i->second : 0;
}

const Node* Routing::folderOf (const Node& track) const
{
    auto* p = track.parent();
    return p != nullptr && p->hasType ("FOLDERTRACK") ? p : nullptr;
}

bool Routing::isSubmix (const Node& folder) const
{
    if (! folder.hasType ("FOLDERTRACK"))
        return false;

    for (size_t i = 0; i < folder.numChildren(); ++i)
        if (auto& c = folder.child (i); c.hasType ("PLUGIN") && c.get ("type") != "vca" && c.get ("type") != "text")
            return true;

    return false;
}

bool Routing::isPartOfSubmix (const Node& track) const
{
    for (auto* p = folderOf (track); p != nullptr; p = folderOf (*p))
        if (isSubmix (*p))
            return true;

    return false;
}

const Node* Routing::outputTrackOf (const Node& track) const
{
    if (track.hasType ("TRACK"))
    {
        auto i = destinations.find (&track);
        return i != destinations.end() ? i->second : nullptr;
    }

    // A submix folder's goes where the first track in it that plays clips sends its own
    if (track.hasType ("FOLDERTRACK") && isSubmix (track))
    {
        const Node* first = nullptr;

        track.visit ([&first, &track] (const Node& n)
        {
            if (first == nullptr && &n != &track && n.hasType ("TRACK"))
                first = &n;
        });

        return first != nullptr ? outputTrackOf (*first) : nullptr;
    }

    return nullptr;
}

const Node* Routing::destination (const Node& track) const      { return outputTrackOf (track); }

bool Routing::isMuted (const Node& track, bool includingWhatItGoesTo) const
{
    if (Values::getBool (track, "mute", false))
        return true;

    if (! includingWhatItGoesTo)
        return false;

    if (track.hasType ("TRACK"))
    {
        if (auto* p = folderOf (track))
            return isMuted (*p, true);

        if (auto* d = outputTrackOf (track))
            return isMuted (*d, true);
    }
    else if (track.hasType ("FOLDERTRACK"))
    {
        if (auto* p = folderOf (track))
            return isMuted (*p, true);
    }

    return false;
}

namespace
{
    /** Whether anything in a folder (however deep) has a switch set on itself. */
    bool anyInside (const Node& folder, std::string_view property)
    {
        bool found = false;

        folder.visit ([&] (const Node& n)
        {
            if (! found && &n != &folder && (n.hasType ("TRACK") || n.hasType ("FOLDERTRACK")))
                found = Values::getBool (n, property, false);
        });

        return found;
    }
}

bool Routing::isSoloed (const Node& track, bool includingIndirect) const
{
    if (! (track.hasType ("TRACK") || track.hasType ("FOLDERTRACK")))
        return false;

    if (Values::getBool (track, "solo", false))
        return true;

    if (! includingIndirect)
        return false;

    for (auto* p = folderOf (track); p != nullptr; p = folderOf (*p))
        if (Values::getBool (*p, "solo", false))
            return true;

    if (! isPartOfSubmix (track))
        if (auto* d = outputTrackOf (track))
            return isSoloed (*d, true);

    return track.hasType ("FOLDERTRACK") && anyInside (track, "solo");
}

bool Routing::isSoloIsolated (const Node& track, bool includingIndirect) const
{
    if (! (track.hasType ("TRACK") || track.hasType ("FOLDERTRACK")))
        return false;

    if (Values::getBool (track, "soloIsolate", false))
        return true;

    if (! includingIndirect)
        return false;

    for (auto* p = folderOf (track); p != nullptr; p = folderOf (*p))
        if (Values::getBool (*p, "soloIsolate", false))
            return true;

    if (! isPartOfSubmix (track))
        if (auto* d = outputTrackOf (track))
            return isSoloIsolated (*d, true);

    return track.hasType ("FOLDERTRACK") && anyInside (track, "soloIsolate");
}

bool Routing::feedsInto (const Node& track, const Node& into) const
{
    size_t steps = 0;

    for (auto* d = outputTrackOf (track); d != nullptr && steps <= all.size(); d = outputTrackOf (*d), ++steps)
        if (d == &into)
            return true;

    return false;
}

bool Routing::isHeard (const Node& track) const
{
    // A track something soloed goes into is heard (not counting what's in a submix, which
    // goes in through its folder)
    if (anySolo && track.hasType ("TRACK"))
        for (auto& t : all)
            if (&t.node != &track && (t.node.hasType ("TRACK") || isSubmix (t.node)) && ! isPartOfSubmix (t.node)
                 && feedsInto (t.node, track) && isSoloed (t.node, true))
                return true;

    if (anySolo && ! (isSoloed (track, true) || isSoloIsolated (track, true)))
        return false;

    return ! isMuted (track, true);
}

bool Routing::isProcessing (const Node& track) const
{
    for (auto* p = track.parent(); p != nullptr && Track::isTrack (*p); p = p->parent())
        if (! Values::getBool (*p, "process", true))
            return false;

    return Values::getBool (track, "process", true);
}

//==============================================================================
bool Clip::kindOf (const Node& n, Kind& kind) noexcept
{
    const auto& t = n.type();

    if (t == "AUDIOCLIP")                kind = Kind::audio;
    else if (t == "MIDICLIP")            kind = Kind::midi;
    else if (t == "STEPCLIP")            kind = Kind::step;
    else if (t == "MARKERCLIP")          kind = Kind::marker;
    else if (t == "CHORDCLIP")           kind = Kind::chord;
    else if (t == "ARRANGERCLIP")        kind = Kind::arranger;
    else if (t == "EDITCLIP")            kind = Kind::edit;
    else if (t == "CONTAINERCLIP")       kind = Kind::container;
    else                                 return false;

    return true;
}

bool Clip::isClip (const Node& n) noexcept
{
    Kind k;
    return kindOf (n, k);
}

Clip::Kind Clip::kind() const noexcept
{
    Kind k = Kind::audio;
    kindOf (node, k);
    return k;
}

uint64_t Clip::id() const noexcept                  { return idOf (node); }
double Clip::startSeconds() const noexcept          { return Values::getDouble (node, "start", 0.0); }
double Clip::lengthSeconds() const noexcept
{
    // As it's always been read: nothing for a length that can't be one
    const auto length = Values::getDouble (node, "length", 0.0);
    return std::isnan (length) || length < 0.0 || length >= 1.0e10 ? 0.0 : length;
}
double Clip::offsetSeconds() const noexcept         { return Values::getDouble (node, "offset", 0.0); }
double Clip::loopStartBeats() const noexcept        { return Values::getDouble (node, "loopStartBeats", 0.0); }
double Clip::loopLengthBeats() const noexcept       { return Values::getDouble (node, "loopLengthBeats", 0.0); }
double Clip::speed() const noexcept                 { return Values::getDouble (node, "speed", 1.0); }
bool Clip::disabled() const noexcept                { return Values::getBool (node, "disabled", false); }
bool Clip::muted() const noexcept                   { return Values::getBool (node, "mute", false); }
double Clip::gainDb() const noexcept                { return Values::getDouble (node, "volDb", 0.0); }

//==============================================================================
double AudioClip::gainDb() const noexcept           { return Values::getDouble (node, "gain", 0.0); }
double AudioClip::pan() const noexcept              { return Values::getDouble (node, "pan", 0.0); }
bool AudioClip::autoTempo() const noexcept          { return Values::getBool (node, "autoTempo", false); }
bool AudioClip::reversed() const noexcept           { return Values::getBool (node, "isReversed", false); }
bool AudioClip::autoPitch() const noexcept          { return Values::getBool (node, "autoPitch", false); }
double AudioClip::pitchChange() const noexcept      { return Values::getDouble (node, "pitchChange", 0.0); }
bool AudioClip::proxyAllowed() const noexcept       { return Values::getBool (node, "proxyAllowed", true); }
bool AudioClip::autoCrossfade() const noexcept      { return Values::getBool (node, "autoCrossfade", false); }
bool AudioClip::fadeInSlows() const noexcept        { return Values::getInt (node, "fadeInBehaviour", 0) == 1; }
bool AudioClip::fadeOutSlows() const noexcept       { return Values::getInt (node, "fadeOutBehaviour", 0) == 1; }

bool AudioClip::looping() const noexcept
{
    return autoTempo() ? loopLengthBeats() > 0.0 : Values::getDouble (node, "loopLength", 0.0) > 0.0;
}

AudioClip::Range AudioClip::loopRange (const TempoMap& tempo) const noexcept
{
    if (! (looping() && autoTempo()))
    {
        const auto start = Values::getDouble (node, "loopStart", 0.0);
        return { start, start + Values::getDouble (node, "loopLength", 0.0) };
    }

    const auto bps = tempo.bpmAt (startSeconds()) / 60.0;     // whatever the time signature, as it always has been
    return { loopStartBeats() / bps, (loopStartBeats() + loopLengthBeats()) / bps };
}

namespace
{
    AudioClip::Curve curveFrom (int n) noexcept
    {
        return n >= 1 && n <= 4 ? (AudioClip::Curve) n : AudioClip::Curve::linear;
    }
}

AudioClip::Curve AudioClip::fadeInCurve() const noexcept    { return curveFrom (Values::getInt (node, "fadeInType", 1)); }
AudioClip::Curve AudioClip::fadeOutCurve() const noexcept   { return curveFrom (Values::getInt (node, "fadeOutType", 1)); }

double AudioClip::fadeInSeconds() const noexcept
{
    const auto in = Values::getDouble (node, "fadeIn", 0.0), out = Values::getDouble (node, "fadeOut", 0.0);
    const auto length = lengthSeconds();
    return in + out > length ? in * length / (in + out) : in;
}

double AudioClip::fadeOutSeconds() const noexcept
{
    const auto in = Values::getDouble (node, "fadeIn", 0.0), out = Values::getDouble (node, "fadeOut", 0.0);
    const auto length = lengthSeconds();
    return in + out > length ? out * length / (in + out) : out;
}

//==============================================================================
int Note::pitch() const noexcept                { return std::clamp (Values::getInt (node, "p", 0), 0, 127); }
double Note::startBeat() const noexcept         { return Values::getDouble (node, "b", 0.0); }
double Note::lengthBeats() const noexcept       { return std::max (0.0, Values::getDouble (node, "l", 0.0)); }
int Note::velocity() const noexcept             { return std::clamp (Values::getInt (node, "v", 0), 0, 127); }
int Note::releaseVelocity() const noexcept      { return std::min (127, (int) (uint8_t) Values::getInt (node, "lift", 0)); }
bool Note::muted() const noexcept               { return Values::getBool (node, "m", false); }

//==============================================================================
const Node* MidiClip::sequence() const noexcept
{
    if (auto* takes = node.firstChild ("TAKES"); takes != nullptr && takes->numChildren() > 0)
    {
        const auto take = Values::getInt (node, "currentTake", 0);
        return take >= 0 && (size_t) take < takes->numChildren() ? &takes->child ((size_t) take) : nullptr;
    }

    return node.firstChild ("SEQUENCE");
}

int MidiClip::channel() const noexcept
{
    // Missing or 0 is the first; anything past 16 is the last
    auto* seq = sequence();
    const int n = seq != nullptr ? (int) (uint8_t) Values::getInt (*seq, "channelNumber", 0) : 0;
    return std::clamp (n, 1, 16);
}

bool MidiClip::mpe() const noexcept                 { return Values::getBool (node, "mpeMode", false); }

bool MidiClip::comped() const noexcept
{
    auto* seq = sequence();
    return seq != nullptr && Values::getBool (*seq, "isComp", false);
}

std::string_view MidiClip::groove() const noexcept
{
    auto* g = node.firstChild ("GROOVE");
    return g != nullptr ? g->get ("current") : std::string_view();
}

namespace
{
    struct NoteEvent
    {
        double beat = 0.0, length = 0.0;
        int pitch = 0, velocity = 0, lift = 0;
        bool muted = false;

        /** Where its expression is (MPE), and how many beats of its start a loop cut off. */
        const Node* node = nullptr;
        double cut = 0.0;

        double end() const noexcept     { return beat + length; }
    };

    struct ControlEvent
    {
        double beat = 0.0;
        int type = 0, value = 0, metadata = 0;
    };

    struct SysexEvent
    {
        double beat = 0.0;
        std::vector<uint8_t> bytes;
    };

    struct Sequence
    {
        std::vector<NoteEvent> notes;
        std::vector<ControlEvent> controls;
        std::vector<SysexEvent> sysex;

        /** By beat, as a sequence has always been sorted (not keeping ties in order, so not
            stable: the same sort on the same events gives the same order it always has). */
        void sort()
        {
            std::sort (notes.begin(), notes.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
            std::sort (controls.begin(), controls.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
            std::sort (sysex.begin(), sysex.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
        }
    };

    /** Pairs of hex digits, as a message's bytes have always been read: anything else is
        skipped (and letters past f count on from it). */
    std::vector<uint8_t> fromHex (std::string_view hex)
    {
        std::vector<uint8_t> bytes;
        size_t i = 0;

        for (;;)
        {
            uint32_t byte = 0;

            for (int digit = 0; digit < 2; ++digit)
            {
                byte <<= 4;

                for (;;)
                {
                    if (i >= hex.size())
                        return bytes;

                    const auto c = (unsigned char) hex[i++];

                    if (c >= '0' && c <= '9')     { byte |= (uint32_t) (c - '0'); break; }
                    if (c >= 'a' && c <= 'z')     { byte |= (uint32_t) (c - ('a' - 10)); break; }
                    if (c >= 'A' && c <= 'Z')     { byte |= (uint32_t) (c - ('A' - 10)); break; }
                }
            }

            bytes.push_back ((uint8_t) byte);
        }
    }

    Sequence read (const Node& seq)
    {
        Sequence s;

        for (size_t i = 0; i < seq.numChildren(); ++i)
        {
            auto& c = seq.child (i);

            if (c.hasType ("NOTE"))
            {
                const Note n { c };
                s.notes.push_back ({ n.startBeat(), n.lengthBeats(), n.pitch(), n.velocity(), n.releaseVelocity(), n.muted(), &c });
            }
            else if (c.hasType ("CONTROL"))
            {
                s.controls.push_back ({ Values::getDouble (c, "b", 0.0), Values::getInt (c, "type", 0),
                                        Values::getInt (c, "val", 0), Values::getInt (c, "metadata", 0) });
            }
            else if (c.hasType ("SYSEX"))
            {
                auto bytes = fromHex (c.get ("data"));

                if (bytes.empty())
                    bytes = { 0xf0, 0xf7 };

                s.sysex.push_back ({ Values::getDouble (c, "time", 0.0), std::move (bytes) });
            }
        }

        s.sort();
        return s;
    }

    int roundedUp (double x) noexcept
    {
        const auto c = std::ceil (x);
        return std::isfinite (c) ? (int) c : 0;
    }

    /** Every repetition of the loop laid end to end, each cut to the loop. */
    Sequence looped (const Sequence& source, double loopStart, double loopLength, double lengthInBeats, double offsetInBeats)
    {
        Sequence out;
        const auto extraLoops = roundedUp (offsetInBeats / loopLength);
        const auto loopTimes = roundedUp (lengthInBeats / loopLength) + extraLoops;

        for (int i = 0; i < loopTimes; ++i)
        {
            const auto loopPos = loopLength * i;
            const auto nextLoopPos = loopLength * (i + 1);

            for (auto& n : source.notes)
            {
                auto start = (n.beat - loopStart) + loopPos;
                auto length = n.length;
                auto cutHere = 0.0;

                if (start < loopPos)
                {
                    const auto cut = loopPos - start;
                    length = length - cut;
                    start = start + cut;
                    cutHere = cut;
                }

                if (start + length > nextLoopPos)
                    length = length - ((start + length) - nextLoopPos);

                if (start >= loopPos && start < nextLoopPos && length > 0.0)
                {
                    auto copy = n;
                    copy.beat = start;
                    copy.length = length;
                    copy.cut = n.cut + cutHere;
                    out.notes.push_back (copy);
                }
            }

            for (auto& e : source.sysex)
                if (const auto b = (e.beat - loopStart) + loopPos; b >= loopPos && b < nextLoopPos)
                    out.sysex.push_back ({ b, e.bytes });

            for (auto& e : source.controls)
                if (const auto b = (e.beat - loopStart) + loopPos; b >= loopPos && b < nextLoopPos)
                {
                    auto copy = e;
                    copy.beat = b;
                    out.controls.push_back (copy);
                }
        }

        out.sort();
        return out;
    }

    /** The messages a controller sends, as it always has: a program change with its bank
        first (if the clip sends banks). */
    std::vector<std::vector<uint8_t>> messagesFor (const ControlEvent& e, uint8_t status, bool sendBank,
                                                   const std::function<int (int)>& bankFor)
    {
        std::vector<std::vector<uint8_t>> out;
        const auto v = e.value;

        if (e.type >= 0 && e.type < 128)
        {
            out.push_back ({ (uint8_t) (0xb0 | status), (uint8_t) (e.type & 127), (uint8_t) ((v >> 7) & 127) });
        }
        else if (e.type == 0x1001)      // program change
        {
            if (sendBank)
            {
                const auto id = bankFor ? bankFor (e.metadata) : e.metadata;
                out.push_back ({ (uint8_t) (0xb0 | status), 0x00, (uint8_t) (((id & 0xff00) >> 8) & 127) });
                out.push_back ({ (uint8_t) (0xb0 | status), 0x20, (uint8_t) ((id & 0xff) & 127) });
            }

            out.push_back ({ (uint8_t) (0xc0 | status), (uint8_t) ((v >> 7) & 127) });
        }
        else if (e.type == 0x1004)      // aftertouch
        {
            out.push_back ({ (uint8_t) (0xa0 | status), (uint8_t) (e.metadata & 127), (uint8_t) ((v >> 7) & 127) });
        }
        else if (e.type == 0x1005)      // pitch wheel
        {
            out.push_back ({ (uint8_t) (0xe0 | status), (uint8_t) (v & 127), (uint8_t) ((v >> 7) & 127) });
        }
        else if (e.type == 0x1007)      // channel pressure
        {
            out.push_back ({ (uint8_t) (0xd0 | status), (uint8_t) ((v >> 7) & 127) });
        }

        return out;
    }

    /** The beat fraction a clip's quantising rounds to, or 0 for none, from its type's name
        as it's always been matched ("1/16 beat", or just the fraction). */
    double quantiseFraction (std::string_view name)
    {
        if (auto bracket = name.find (" ("); bracket != std::string_view::npos)
            name = name.substr (0, bracket);

        std::string fraction;

        for (char c : name)
            if ((c >= '0' && c <= '9') || c == '/')
                fraction += c;

        static constexpr std::pair<std::string_view, double> types[] {
            { "", 0.0 }, { "1/64", 1.0 / 64.0 }, { "1/32", 1.0 / 32.0 }, { "1/24", 1.0 / 24.0 }, { "1/16", 1.0 / 16.0 },
            { "1/12", 1.0 / 12.0 }, { "1/9", 1.0 / 9.0 }, { "1/8", 1.0 / 8.0 }, { "1/6", 1.0 / 6.0 }, { "1/4", 1.0 / 4.0 },
            { "1/3", 1.0 / 3.0 }, { "1/2", 1.0 / 2.0 }, { "1", 1.0 }
        };

        for (auto i = std::size (types); i-- > 0;)
            if (fraction == types[i].first)
                return types[i].second;

        return 0.0;
    }
}

namespace
{
    //==============================================================================
    // Notes with expression of their own (MPE): each on a member channel of the lower zone

    constexpr int mpeFirstChannel = 2, mpeEndChannel = 17;

    /** 0 to 1 as a 7-bit value, worked out as a float and rounded to the nearest (to even on
        a tie), as it always has been. */
    uint8_t unitToByte (double v) noexcept
    {
        const auto f = (float) v * 127.0f;
        return std::isfinite (f) ? (uint8_t) std::clamp ((int) std::lrint (f), 0, 127) : 0;
    }

    /** A bend in semitones as a pitch wheel position, over a range of 48 semitones either
        way (held at its ends rather than wrapping round past them). */
    int bendToWheel (double semitones) noexcept
    {
        auto b = (float) semitones;

        if (! std::isfinite (b))
            b = 0.0f;

        b = std::clamp (b, -48.0f, 48.0f);
        const auto pos = b > 0.0f ? 8192.0f + ((16383.0f - 8192.0f) * b) / 48.0f
                                  : ((8192.0f - 0.0f) * (b + 48.0f)) / 48.0f;
        return std::clamp ((int) pos, 0, 16383);
    }

    std::vector<uint8_t> bendMessage (int channel, double semitones)
    {
        const auto pos = bendToWheel (semitones);
        return { (uint8_t) (0xe0 | (channel - 1)), (uint8_t) (pos & 127), (uint8_t) ((pos >> 7) & 127) };
    }

    std::vector<uint8_t> pressureMessage (int channel, double v)   { return { (uint8_t) (0xd0 | (channel - 1)), unitToByte (v) }; }
    std::vector<uint8_t> timbreMessage (int channel, double v)     { return { (uint8_t) (0xb0 | (channel - 1)), 74, unitToByte (v) }; }

    /** A note's expression: what it starts with, and how it changes, in beats from its start
        (what a loop cut off its start is folded into what it starts with). */
    struct Expression
    {
        enum class Kind { bend, pressure, timbre };
        struct Change { double beat = 0.0; Kind kind = Kind::bend; double value = 0.0; };

        double bend = 0.0, pressure = 0.0, timbre = 0.5;
        std::vector<Change> changes;

        explicit Expression (const NoteEvent& n)
        {
            if (n.node == nullptr)
                return;

            const auto& node = *n.node;
            bend = Values::getDouble (node, "bend", 0.0);
            pressure = Values::getDouble (node, "pres", 0.0);
            timbre = Values::getDouble (node, "timb", 0.5);

            for (size_t i = 0; i < node.numChildren(); ++i)
            {
                auto& c = node.child (i);
                Kind kind;

                if (c.hasType ("PITCHBEND"))        kind = Kind::bend;
                else if (c.hasType ("PRESSURE"))    kind = Kind::pressure;
                else if (c.hasType ("TIMBRE"))      kind = Kind::timbre;
                else                                continue;

                const auto beat = Values::getDouble (c, "b", 0.0) - n.cut;
                const auto value = Values::getDouble (c, "v", 0.0);

                if (n.cut > 0.0 && beat <= 0.0)
                    (kind == Kind::bend ? bend : kind == Kind::pressure ? pressure : timbre) = value;
                else
                    changes.push_back ({ beat, kind, value });
            }
        }
    };

    /** Which member channel each note plays on: a free one that last played the same note,
        else the next free one round from the last given, else the one playing the nearest
        other note (as notes have always been given channels). */
    class MpeChannels
    {
    public:
        int channelFor (int pitch, double down, double up)
        {
            for (int i = first; i < end; ++i)
                held[i].erase (std::remove_if (held[i].begin(), held[i].end(), [down] (auto& h) { return h.second < down; }),
                               held[i].end());

            const auto i = pick (pitch);
            held[i].push_back ({ pitch, up });
            lastPitch[i] = pitch;
            return i + 1;
        }

    private:
        static constexpr int first = mpeFirstChannel - 1, end = mpeEndChannel - 1;
        std::vector<std::pair<int, double>> held[16];
        int lastPitch[16] { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
        int lastGiven = end - 1;

        int pick (int pitch)
        {
            for (int i = first; i < end; ++i)
                if (held[i].empty() && lastPitch[i] == pitch)
                    return i;

            for (int i = lastGiven + 1; ; ++i)
            {
                if (i == end)
                    i = first;

                if (held[i].empty())
                    return lastGiven = i;

                if (i == lastGiven)
                    break;
            }

            int nearest = first, nearestDistance = 127;

            for (int i = first; i < end; ++i)
                for (auto& h : held[i])
                    if (const auto d = std::abs (h.first - pitch); d > 0 && d < nearestDistance)
                    {
                        nearestDistance = d;
                        nearest = i;
                    }

            return lastGiven = nearest;
        }
    };

    /** A note with its expression on its channel: what it starts with, the note-on, how its
        expression changes (none past its end) and the note-off. `at` gives the time of a beat
        from the note's start. */
    template <typename Add, typename At>
    void addExpressive (const NoteEvent& n, int channel, double down, double up, double lengthInBeats, At&& at, Add&& add)
    {
        const Expression x { n };
        const auto status = (uint8_t) (channel - 1);
        const auto lift = n.node != nullptr ? std::clamp (Values::getInt (*n.node, "lift", 0), 0, 127) : 0;

        add (down, bendMessage (channel, x.bend));
        add (down, pressureMessage (channel, x.pressure));
        add (down, timbreMessage (channel, x.timbre));
        add (down, { (uint8_t) (0x90 | status), (uint8_t) n.pitch, (uint8_t) std::max (1, n.velocity) });

        for (auto& c : x.changes)
        {
            if (c.beat > lengthInBeats)
                continue;

            const auto t = std::max (down, at (c.beat));

            switch (c.kind)
            {
                case Expression::Kind::bend:      add (t, bendMessage (channel, c.value)); break;
                case Expression::Kind::pressure:  add (t, pressureMessage (channel, c.value)); break;
                case Expression::Kind::timbre:    add (t, timbreMessage (channel, c.value)); break;
            }
        }

        add (up, { (uint8_t) (0x80 | status), (uint8_t) n.pitch, (uint8_t) lift });
    }
}

bool MidiClip::playback (const TempoMap& tempo, const std::function<int (int)>& bankFor,
                         std::vector<MidiEvent>& events, std::string& whyNot) const
{
    events.clear();

    if (comped())
    {
        whyNot = "a comped MIDI clip";
        return false;
    }

    const auto* seq = sequence();
    Sequence source = seq != nullptr ? read (*seq) : Sequence();

    const auto start = startSeconds(), length = lengthSeconds();
    const auto loopStart = loopStartBeats(), loopLength = loopLengthBeats();
    const auto startBeat = tempo.toBeats (start);
    const auto endBeat = tempo.toBeats (start + length);

    if (loopLength > 0.0)
        source = looped (source, loopStart, loopLength, endBeat - startBeat, offsetSeconds() * (tempo.bpmAt (start) / 60.0));

    // Quantising, of beats in the song (by any amount, even none, as it always has been)
    const auto q = quantise();
    const auto fraction = q.fraction;
    const auto proportion = q.proportion;

    auto quantised = [fraction, proportion] (double beat)
    {
        if (fraction == 0.0)
            return beat;

        const auto rounded = fraction * std::floor (beat / fraction + 0.5);
        return proportion == 1.0 ? rounded : beat + proportion * (rounded - beat);
    };

    const auto contentStart = tempo.toBeats (start - offsetSeconds());
    const auto first = (startBeat - contentStart) - 0.5;
    const auto last = (endBeat - contentStart) + 0.5;
    const auto status = (uint8_t) (channel() - 1);

    // Each in time order, those at the same time in the order they're added
    std::vector<MidiEvent> timed;

    auto add = [&timed] (double seconds, std::vector<uint8_t> bytes)
    {
        timed.push_back ({ seconds, std::move (bytes) });
    };

    // Controllers and system exclusive have the loop's start taken off again (as they always
    // have), so a looped clip's come that much earlier than its notes
    auto controlTime = [&] (double beat)
    {
        return std::max (0.0, tempo.toSeconds (quantised (beat - loopStart + contentStart)) - start);
    };

    const bool sendBank = Values::getBool (node, "sendBankChange", true);

    auto addControl = [&] (const ControlEvent& e)
    {
        const auto t = controlTime (e.beat);

        for (auto& m : messagesFor (e, status, sendBank, bankFor))
            add (t, std::move (m));
    };

    // What it starts with: the first of each kind of controller before it
    {
        std::vector<int> seen;

        for (auto& e : source.controls)
        {
            if (e.beat >= first)
                continue;

            if (std::find (seen.begin(), seen.end(), e.type) == seen.end())
            {
                seen.push_back (e.type);
                addControl (e);
            }
        }
    }

    for (auto& e : source.controls)
        if (e.beat >= first && e.beat < last)
            addControl (e);

    // Its notes
    const auto end = start + length;

    // Played with a groove, each note's start and end land where the groove moves them
    const auto groove = grooveOf (node);
    const auto strength = grooveStrengthOf (node);

    auto grooved = [&] (double seconds)
    {
        return groove ? tempo.toSeconds (groove->groovy (tempo.toBeats (seconds), strength)) : seconds;
    };

    auto noteOn = [&] (const NoteEvent& n)    { return grooved (tempo.toSeconds (quantised (n.beat + contentStart))) - start; };
    auto noteOff = [&] (const NoteEvent& n)   { return grooved (std::min (tempo.toSeconds (quantised (n.beat + contentStart) + n.length), end) - 0.0001) - start; };

    if (mpe())
    {
        // Each on a channel of its own with its expression, timed by beats from where it starts
        MpeChannels channels;

        for (auto& n : source.notes)
        {
            if (n.muted || n.length <= 0.00001)
                continue;

            const auto down = noteOn (n), up = noteOff (n);

            if (up < down || up <= 0.0)
                continue;

            const auto startBeat = tempo.toBeats (down + start);
            const auto lengthInBeats = tempo.toBeats (up + start) - startBeat;
            const auto channel = channels.channelFor (n.pitch, down, up);

            addExpressive (n, channel, std::max (0.0, down), up, lengthInBeats,
                           [&] (double beat) { return tempo.toSeconds (startBeat + beat) - start; },
                           add);
        }
    }

    for (size_t i = 0; i < source.notes.size() && ! mpe(); ++i)
    {
        auto& n = source.notes[i];

        if (n.beat >= last)
            break;

        const NoteEvent* next = nullptr;

        for (size_t j = i + 1; j < source.notes.size(); ++j)
        {
            auto& o = source.notes[j];

            if (! (o.beat < last && o.beat < n.end()))
                break;

            if (o.pitch == n.pitch)
            {
                next = &o;
                break;
            }
        }

        if (! (n.end() > first) || n.muted || n.length <= 0.00001)
            continue;

        const auto down = noteOn (n);
        auto up = noteOff (n);

        if (next != nullptr)
            up = std::min (up, noteOn (*next));

        if (up > down && up > 0.0)
        {
            add (std::max (0.0, down), { (uint8_t) (0x90 | status), (uint8_t) n.pitch, (uint8_t) n.velocity });
            add (up, { (uint8_t) (0x80 | status), (uint8_t) n.pitch, (uint8_t) n.lift });
        }
    }

    for (auto& e : source.sysex)
        if (e.beat >= first && e.beat < last)
            add (controlTime (e.beat), e.bytes);

    std::stable_sort (timed.begin(), timed.end(), [] (auto& a, auto& b) { return a.seconds < b.seconds; });
    events = std::move (timed);
    return true;
}

//==============================================================================
MidiClip::Quantise MidiClip::quantise() const noexcept
{
    std::string_view name;
    float proportion = 1.0f;

    if (auto* legacy = node.find ("quantisation"))
        name = *legacy;

    if (auto* q = node.firstChild ("QUANTISATION"))
    {
        if (node.find ("quantisation") == nullptr)
            name = q->get ("type");

        proportion = (float) Values::getDouble (*q, "amount", 1.0);
    }

    const auto fraction = quantiseFraction (name);
    return { fraction != 0.0 && proportion > 0.0f, fraction, proportion };
}

double MidiClip::offsetInBeats (const TempoMap& tempo) const noexcept
{
    return offsetSeconds() * (tempo.bpmAt (startSeconds()) / 60.0);
}

bool MidiClip::playbackInBeats (const std::function<int (int bank)>& bankFor, std::vector<MidiEvent>& events, std::string& whyNot) const
{
    events.clear();

    if (comped())
    {
        whyNot = "a comped MIDI clip";
        return false;
    }

    const auto* seq = sequence();
    const Sequence source = seq != nullptr ? read (*seq) : Sequence();
    const auto status = (uint8_t) (channel() - 1);
    const bool sendBank = Values::getBool (node, "sendBankChange", true);
    std::vector<MidiEvent> timed;

    // Everything it has, each at its own beat: controllers first, then its notes (each cut
    // short by the next of the same pitch), then system exclusive
    for (auto& e : source.controls)
        for (auto& m : messagesFor (e, status, sendBank, bankFor))
            timed.push_back ({ e.beat, std::move (m) });

    if (mpe())
    {
        MpeChannels channels;

        for (auto& n : source.notes)
        {
            if (n.muted || n.length <= 0.00001 || n.end() <= 0.0)
                continue;

            const auto channel = channels.channelFor (n.pitch, n.beat, n.end());

            addExpressive (n, channel, std::max (0.0, n.beat), n.end(), n.length,
                           [&] (double beat) { return n.beat + beat; },
                           [&timed] (double beat, std::vector<uint8_t> bytes) { timed.push_back ({ beat, std::move (bytes) }); });
        }
    }

    for (size_t i = 0; i < source.notes.size() && ! mpe(); ++i)
    {
        auto& n = source.notes[i];
        const NoteEvent* next = nullptr;

        for (size_t j = i + 1; j < source.notes.size(); ++j)
        {
            auto& o = source.notes[j];

            if (o.beat >= n.end())
                break;

            if (o.pitch == n.pitch)
            {
                next = &o;
                break;
            }
        }

        if (n.muted || n.length <= 0.00001)
            continue;

        auto up = n.end();

        if (next != nullptr)
            up = std::min (up, next->beat);

        if (up > n.beat && up > 0.0)
        {
            timed.push_back ({ std::max (0.0, n.beat), { (uint8_t) (0x90 | status), (uint8_t) n.pitch, (uint8_t) n.velocity } });
            timed.push_back ({ up, { (uint8_t) (0x80 | status), (uint8_t) n.pitch, (uint8_t) n.lift } });
        }
    }

    for (auto& e : source.sysex)
        timed.push_back ({ e.beat, e.bytes });

    std::stable_sort (timed.begin(), timed.end(), [] (auto& a, auto& b) { return a.seconds < b.seconds; });
    events = std::move (timed);
    return true;
}

} // namespace elsewhere::engine::song
