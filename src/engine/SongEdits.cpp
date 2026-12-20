// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongEdits.h"
#include "TempoMap.h"
#include "Song.h"
#include "Values.h"
#include "Collaboration.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace elsewhere::engine::song
{
namespace
{
    // A switch is saved as "1" or "0"
    std::string switchText (bool on)    { return on ? "1" : "0"; }

    void setSwitch (Writer& w, const Node& track, const char* name, bool on)
    {
        if (! canMute (track))
            return;

        // Set even when it's missing and would read the same, as it always has been
        w.apply (Op::set (track.path(), name, switchText (on)), Writer::Undo::no);
    }

    // The node for a path in the writer's song as it is now
    const Node* now (Writer& w, const std::vector<size_t>& path)
    {
        return w.root().at (path);
    }
}

void Writer::moveTo (const Node& child, const Node& newParent, size_t index, Undo undo)
{
    auto* parent = child.parent();

    if (parent == nullptr)
        return;

    std::shared_ptr<const Node> copy = child.clone();
    apply (Op::erase (parent->path(), (size_t) parent->indexOf (child)), undo);
    apply (Op::insert (newParent.path(), std::min (index, newParent.numChildren()), std::move (copy)), undo);
}

uint64_t Writer::newItemId()
{
    return Collaboration::ItemIds::next (root());
}

bool canMute (const Node& track) noexcept
{
    Track::Kind kind;
    return Track::kindOf (track, kind) && (kind == Track::Kind::audio || kind == Track::Kind::folder);
}

void setMuted (Writer& w, const Node& track, bool muted)            { setSwitch (w, track, "mute", muted); }
void setSoloed (Writer& w, const Node& track, bool soloed)          { setSwitch (w, track, "solo", soloed); }
void setSoloIsolated (Writer& w, const Node& track, bool isolated)  { setSwitch (w, track, "soloIsolate", isolated); }

void clickSolo (Writer& w, const Node& track, bool justThisOne)
{
    if (! justThisOne)
    {
        setSoloed (w, track, ! Track { track }.soloed());
        return;
    }

    // Paths, as each change made through the writer may change the nodes it hands back
    const auto self = track.path();
    bool onlyThisOne = Track { track }.soloed();
    std::vector<std::vector<size_t>> others;

    for (const auto& t : tracksOf (w.root()))
        if (&t.node != &track && canMute (t.node) && t.soloed())
            others.push_back (t.node.path());

    for (const auto& path : others)
    {
        onlyThisOne = false;

        if (auto* n = now (w, path))
            setSoloed (w, *n, false);
    }

    if (auto* n = now (w, self))
        setSoloed (w, *n, ! onlyThisOne);
}

//==============================================================================
namespace
{
    bool isTrackOrFolder (const Node& n) noexcept       { return n.hasType ("TRACK") || n.hasType ("FOLDERTRACK"); }

    /** The track a track is in (a folder, or an automation track's own), or null at the top. */
    const Node* parentTrack (const Node& n) noexcept
    {
        auto* p = n.parent();
        return p != nullptr && Track::isTrack (*p) ? p : nullptr;
    }

    std::map<const Node*, size_t> orderOf (const Node& song)
    {
        std::map<const Node*, size_t> order;

        for (auto& t : tracksOf (song))
            order.emplace (&t.node, order.size());

        return order;
    }

    bool isOrIsIn (const Node& n, const Node& outer) noexcept
    {
        for (auto* p = &n; p != nullptr; p = p->parent())
            if (p == &outer)
                return true;

        return false;
    }

    /** The child of a parent with a type and id (an item that was moved there), near an index. */
    const Node* itemIn (const Node& parent, const std::string& type, const std::string& id, size_t near)
    {
        auto is = [&] (const Node& n) { return n.type() == type && n.get ("id") == id; };

        if (near < parent.numChildren() && is (parent.child (near)))
            return &parent.child (near);

        for (size_t i = 0; i < parent.numChildren(); ++i)
            if (is (parent.child (i)))
                return &parent.child (i);

        return nullptr;
    }
}

int returnBus (const Node& track) noexcept
{
    return track.has ("elsewhereReturnBus") ? Values::getInt (track, "elsewhereReturnBus", -1) : -1;
}

std::vector<const Node*> tracksIn (const Node& folderOrSong)
{
    std::vector<const Node*> tracks;

    for (size_t i = 0; i < folderOrSong.numChildren(); ++i)
        if (Track::isTrack (folderOrSong.child (i)))
            tracks.push_back (&folderOrSong.child (i));

    return tracks;
}

std::vector<const Node*> movableTracks (const Node& song, std::vector<const Node*> tracks)
{
    const auto all = tracks;
    auto contains = [&all] (const Node* n) { return std::find (all.begin(), all.end(), n) != all.end(); };

    std::erase_if (tracks, [&] (const Node* t)
    {
        if (t == nullptr || ! isTrackOrFolder (*t) || isReturnTrack (*t))
            return true;

        for (auto* p = parentTrack (*t); p != nullptr; p = parentTrack (*p))
            if (contains (p))
                return true;

        return false;
    });

    // In the song's order (anything not in it first, as it's never been found there)
    const auto order = orderOf (song);
    auto place = [&order] (const Node* n) { auto i = order.find (n); return i != order.end() ? (long) i->second : -1L; };
    std::sort (tracks.begin(), tracks.end(), [&] (const Node* a, const Node* b) { return place (a) < place (b); });
    return tracks;
}

bool canMoveTracks (const Node& song, const std::vector<const Node*>& tracks, const Node& target, Drop where)
{
    const auto moving = movableTracks (song, tracks);
    auto isMoving = [&moving] (const Node* n) { return std::find (moving.begin(), moving.end(), n) != moving.end(); };

    if (moving.empty() || ! isTrackOrFolder (target))
        return false;

    if (isReturnTrack (target))
    {
        const auto top = tracksIn (song);
        const auto at = std::find (top.begin(), top.end(), &target);
        const Node* before = at != top.end() && at != top.begin() ? *(at - 1) : nullptr;

        if (where != Drop::before || (before != nullptr && isReturnTrack (*before)))
            return false;
    }

    if (where == Drop::into && ! target.hasType ("FOLDERTRACK"))
        return false;

    for (auto* t = &target; t != nullptr; t = parentTrack (*t))
        if (isMoving (t))
            return false;

    return true;
}

//==============================================================================
namespace
{
    /**
        A track's output names another by its number among the tracks that play clips ("track
        3"), so adding, taking out or moving a track would quietly send it somewhere else. Made
        before such a change, this notes the track each output leads to, and after it, writes
        each one's new number (or, where that track's gone, sends it to the song's output), in
        the same step, so the song keeps saying where its sound goes.
    */
    struct KeepOutputs
    {
        explicit KeepOutputs (Writer& w_) : w (w_)
        {
            const auto numbered = byNumber (w.root());

            for (auto& t : tracksOf (w.root()))
                if (t.node.hasType ("TRACK"))
                    if (const auto n = outputTrackNumber (t.node); n > 0)
                        if (auto i = numbered.find (n); i != numbered.end())
                            leadsTo.emplace_back (t.id(), i->second);
        }

        ~KeepOutputs()
        {
            if (leadsTo.empty())
                return;

            std::map<uint64_t, int> numbers;
            std::map<uint64_t, const Node*> nodes;

            for (auto& [n, id] : byNumber (w.root()))
                numbers[id] = n;

            for (auto& t : tracksOf (w.root()))
                nodes[t.id()] = &t.node;

            for (auto& [from, to] : leadsTo)
            {
                auto i = nodes.find (from);

                if (i == nodes.end())
                    continue;

                const auto j = numbers.find (to);
                const int want = j != numbers.end() ? j->second : 0;

                if (outputTrackNumber (*i->second) != want)
                    setTrackOutput (w, *i->second, want > 0 ? "track " + std::to_string (want) : std::string());
            }
        }

        static std::map<int, uint64_t> byNumber (const Node& edit)
        {
            std::map<int, uint64_t> numbered;
            int n = 0;

            for (auto& t : tracksOf (edit))
                if (t.node.hasType ("TRACK"))
                    numbered[++n] = t.id();

            return numbered;
        }

        Writer& w;
        std::vector<std::pair<uint64_t, uint64_t>> leadsTo;
    };
}

const Node* moveTrack (Writer& w, const Node& track, const Node* folder, const Node* preceding)
{
    KeepOutputs keep (w);
    auto* oldParent = track.parent();
    const Node& newParent = folder != nullptr ? *folder : w.root();

    if (oldParent == nullptr || isOrIsIn (newParent, track))
        return &track;

    const int currentIndex = oldParent->indexOf (track);
    const int precedingIndex = preceding != nullptr ? newParent.indexOf (*preceding) : 0;

    if (oldParent != &newParent)
    {
        // Put in just after the one it follows (at the start, if that isn't there)
        const auto index = (size_t) std::max (0, precedingIndex + 1);
        const auto near = std::min (index, newParent.numChildren());
        const auto type = track.type();
        const auto id = std::string (track.get ("id"));
        w.moveTo (track, newParent, index);   // (track is gone now, if the writer made a copy)
        return itemIn (newParent, type, id, near);
    }

    int newIndex = precedingIndex < currentIndex ? precedingIndex + 1 : precedingIndex;

    if (currentIndex < 0 || newIndex < 0)
        return &track;

    newIndex = std::min (newIndex, (int) oldParent->numChildren() - 1);

    if (newIndex != currentIndex)
        w.apply (Op::move (oldParent->path(), (size_t) currentIndex, (size_t) newIndex));

    return &track;
}

void moveTracks (Writer& w, const std::vector<const Node*>& tracks, const Node& target, Drop where, const Moved& moved)
{
    KeepOutputs keep (w);
    if (! canMoveTracks (w.root(), tracks, target, where))
        return;

    // Each track is found again by its id before it's used, as whoever holds the song may
    // change it as tracks come and go
    struct Item { std::string type, id; };
    auto itemOf = [] (const Node* n) { return n != nullptr ? std::optional<Item> ({ n->type(), std::string (n->get ("id")) }) : std::nullopt; };
    auto find = [&w] (const std::optional<Item>& item) -> const Node*
    {
        if (item)
            for (auto& t : tracksOf (w.root()))
                if (t.node.type() == item->type && t.node.get ("id") == item->id)
                    return &t.node;

        return nullptr;
    };

    const auto moving = movableTracks (w.root(), tracks);
    auto isMoving = [&moving] (const Node* n) { return std::find (moving.begin(), moving.end(), n) != moving.end(); };

    const Node* folder = where == Drop::into ? &target : parentTrack (target);
    const auto siblings = tracksIn (folder != nullptr ? *folder : w.root());

    // The track they go after, skipping any that are themselves moving
    const auto at = std::find (siblings.begin(), siblings.end(), &target);
    const long targetIndex = at != siblings.end() ? (long) (at - siblings.begin()) : -1L;
    long from = where == Drop::into ? (long) siblings.size() - 1
                                    : targetIndex - (where == Drop::before ? 1 : 0);
    const Node* preceding = nullptr;

    for (long i = from; i >= 0; --i)
    {
        if (! isMoving (siblings[(size_t) i]))
        {
            preceding = siblings[(size_t) i];
            break;
        }
    }

    std::vector<std::optional<Item>> items;

    for (auto* t : moving)
        items.push_back (itemOf (t));

    const auto folderItem = itemOf (folder);
    auto precedingItem = itemOf (preceding);

    for (auto& item : items)
    {
        auto* track = find (item);

        if (track == nullptr)
            continue;

        const bool wasGrouped = Routing (w.root()).isPartOfSubmix (*track);
        auto* now = moveTrack (w, *track, find (folderItem), find (precedingItem));

        if (now == nullptr)
            continue;

        precedingItem = item;

        if (moved)
            moved (*now, wasGrouped);
    }
}

//==============================================================================
std::vector<int> returnBuses (const Node& song)
{
    std::vector<int> buses;

    for (auto& t : tracksOf (song))
        if (t.node.hasType ("TRACK"))
            if (const int bus = returnBus (t.node); bus >= 0 && std::find (buses.begin(), buses.end(), bus) == buses.end())
                buses.push_back (bus);

    std::sort (buses.begin(), buses.end());
    return buses;
}

std::vector<const Node*> devicesOf (const Node& track)
{
    std::vector<const Node*> devices;

    for (size_t i = 0; i < track.numChildren(); ++i)
        if (track.child (i).hasType ("PLUGIN"))
            devices.push_back (&track.child (i));

    return devices;
}

namespace
{
    bool isSend (const Node& device)                { return device.get ("type") == "auxsend"; }
    int busOf (const Node& send)                    { return Values::getInt (send, "busNum", 0); }

    /** Where a device goes in a track's tree to be at a place among its devices, as devices
        have always been put in: before the one there, or after the last (or on the end). */
    size_t treeIndexFor (const Node& track, const std::vector<const Node*>& devices, size_t place)
    {
        if (place < devices.size())
            return (size_t) track.indexOf (*devices[place]);

        if (! devices.empty())
            return (size_t) track.indexOf (*devices.back()) + 1;

        return track.numChildren();
    }

    /** Where a send goes after the fader: before the (last) meter, or on the end. */
    size_t afterFaderPlace (const std::vector<const Node*>& devices)
    {
        size_t place = devices.size();

        for (size_t i = 0; i < devices.size(); ++i)
            if (devices[i]->get ("type") == "level")
                place = i;

        return place;
    }

    const Node* faderOf (const std::vector<const Node*>& devices)
    {
        for (auto* d : devices)
            if (d->get ("type") == "volume")
                return d;

        return nullptr;
    }
}

const Node* sendFor (const Node& track, int bus)
{
    for (auto* d : devicesOf (track))
        if (isSend (*d) && busOf (*d) == bus)
            return d;

    return nullptr;
}

bool sendsOnItsOwn (const Node& song, const Node& track)
{
    return isTrackOrFolder (track) && ! isReturnTrack (track) && ! Routing (song).isPartOfSubmix (track);
}

void ensureSends (Writer& w, const Node& track)
{
    if (! sendsOnItsOwn (w.root(), track))
        return;

    const auto path = track.path();

    for (const int bus : returnBuses (w.root()))
    {
        auto* t = w.root().at (path);

        if (t == nullptr || sendFor (*t, bus) != nullptr)
            continue;

        // A send as one has always been made: silent (its fader at the bottom)
        auto send = std::make_shared<Node> ("PLUGIN");
        send->set ("type", "auxsend");
        send->set ("id", std::to_string (w.newItemId()));
        send->set ("enabled", "1");
        send->set ("quickParamName", "send level");

        if (w.devicesFollowTempoChanges())
            send->set ("remapOnTempoChange", "1");

        send->set ("busNum", std::to_string (bus));
        send->set ("auxSendSliderPos", "0.0");

        const auto devices = devicesOf (*t);
        w.apply (Op::insert (path, treeIndexFor (*t, devices, afterFaderPlace (devices)), std::move (send)));
    }
}

void ensureSendsOnAllTracks (Writer& w)
{
    // Each found again by its id, as a send put in a folder moves what's in it along
    std::vector<std::pair<std::string, std::string>> items;

    for (auto& t : tracksOf (w.root()))
        items.emplace_back (t.node.type(), std::string (t.node.get ("id")));

    for (auto& [type, id] : items)
        for (auto& t : tracksOf (w.root()))
            if (t.node.type() == type && t.node.get ("id") == id)
            {
                ensureSends (w, t.node);
                break;
            }
}

void removeSends (Writer& w, const Node& track)
{
    const auto path = track.path();

    for (;;)
    {
        auto* t = w.root().at (path);
        const Node* send = nullptr;

        for (auto* d : t != nullptr ? devicesOf (*t) : std::vector<const Node*>())
            if (isSend (*d))
                send = send == nullptr ? d : send;

        if (send == nullptr)
            return;

        removeDevice (w, *send);
    }
}

const Node* deviceOrModulatorWithId (const Node& edit, uint64_t id)
{
    const Node* found = nullptr;
    const auto text = std::to_string (id);

    edit.visit ([&] (const Node& n)
    {
        if (found == nullptr && n.get ("id") == text
             && (n.hasType ("PLUGIN") || (n.parent() != nullptr && n.parent()->hasType ("MODIFIERS"))))
            found = &n;
    });

    return found;
}

std::optional<std::string> keptValueOf (const Node& owner, std::string_view id, bool ownDevice)
{
    if (owner.hasType ("PLUGIN"))
    {
        const auto type = owner.get ("type");

        if (type == "volume")
        {
            if (id == "volume" || id == "master volume")    return "volume";
            if (id == "pan" || id == "master pan")          return "pan";
            return std::nullopt;
        }

        if (type == "auxsend")
            return id == "send level" ? std::optional<std::string> ("auxSendSliderPos") : std::nullopt;

        return ownDevice ? std::optional<std::string> (std::string (id)) : std::nullopt;
    }

    // A modulator: whether it's on; an LFO, its settings too
    if (id == "enabled")
        return "enabled";

    if (owner.hasType ("LFO"))
    {
        if (id == "biopolar")   // (Tracktion's spelling of its control; the setting's right)
            return "bipolar";

        for (auto* setting : { "wave", "syncType", "rate", "rateType", "depth", "phase", "offset" })
            if (id == setting)
                return std::string (id);
    }

    return std::nullopt;
}

void removeDevice (Writer& w, const Node& device)
{
    if (auto* parent = device.parent())
        w.apply (Op::erase (parent->path(), (size_t) parent->indexOf (device)));
}

void deleteDevice (Writer& w, const Node& device)
{
    // The ids its lanes are shown by: its own, and its macros'
    std::vector<std::string> ids { std::string (device.get ("id")) };

    for (size_t i = 0; i < device.numChildren(); ++i)
        if (auto& list = device.child (i); list.hasType ("MACROPARAMETERS"))
            for (size_t j = 0; j < list.numChildren(); ++j)
                if (list.child (j).has ("id"))
                    ids.emplace_back (list.child (j).get ("id"));

    const auto shows = [&] (const Node& n)
    {
        if (! (n.has ("currentAutoParamPluginID") || n.has ("currentAutoParamTag")))
            return false;

        for (auto& id : ids)
            if (n.get ("currentAutoParamPluginID") == id || n.get ("currentAutoParamTag") == id)
                return true;

        return false;
    };

    const Node* song = &device;

    while (song->parent() != nullptr)
        song = song->parent();

    // One at a time, found afresh after each change
    for (int guard = 0; guard < 10000; ++guard)
    {
        const Node* found = nullptr;
        std::vector<const Node*> todo { song };

        while (found == nullptr && ! todo.empty())
        {
            auto* n = todo.back();
            todo.pop_back();

            if (n != &device && shows (*n))
                found = n;
            else
                for (size_t i = 0; i < n->numChildren(); ++i)
                    todo.push_back (&n->child (i));
        }

        if (found == nullptr)
            break;

        if (found->hasType ("AUTOMATIONTRACK") && found->parent() != nullptr)
            w.apply (Op::erase (found->parent()->path(), (size_t) found->parent()->indexOf (*found)));
        else
            for (auto* name : { "currentAutoParamPluginID", "currentAutoParamTag" })
                if (found->has (name))
                    removeProperty (w, *found, name);
    }

    removeDevice (w, device);
}

bool isPreFader (const Node& track, const Node& send)
{
    const auto devices = devicesOf (track);
    auto* fader = faderOf (devices);
    return fader != nullptr && track.indexOf (send) < track.indexOf (*fader);
}

void setPreFader (Writer& w, const Node& track, const Node& send, bool pre)
{
    if (faderOf (devicesOf (track)) == nullptr || isPreFader (track, send) == pre)
        return;

    // Where it goes among the devices once it's taken out
    auto devices = devicesOf (track);
    std::erase (devices, &send);

    const size_t place = pre ? (size_t) (std::find (devices.begin(), devices.end(), faderOf (devices)) - devices.begin())
                             : afterFaderPlace (devices);

    // The tree index as it'll be with the send out
    size_t index = treeIndexFor (track, devices, place);
    const auto at = (size_t) track.indexOf (send);

    if (index > at)
        --index;

    w.moveTo (send, track, index);
}

//==============================================================================
const Node* insertTrack (Writer& w, std::string_view type, const Node* folder, const Node* preceding)
{
    KeepOutputs keep (w);
    const Node& parent = folder != nullptr ? *folder : w.root();

    // Just after the one it follows, if that's one of the folder's own; otherwise first
    const int at = preceding != nullptr ? parent.indexOf (*preceding) : -1;
    const auto index = (size_t) (at + 1);
    const auto id = std::to_string (w.newItemId());

    auto track = std::make_shared<Node> (std::string (type));
    track->set ("id", id);

    const auto path = parent.path();
    w.apply (Op::insert (path, index, std::move (track)));

    if (auto* p = w.root().at (path))
        return itemIn (*p, std::string (type), id, index);

    return nullptr;
}

void addDefaultDevices (Writer& w, const Node& track, bool vca)
{
    const auto path = track.path();

    auto add = [&] (const char* type)
    {
        auto* t = w.root().at (path);

        if (t == nullptr)
            return;

        // A device as one has always been made: its type, an id, switched on
        auto device = std::make_shared<Node> ("PLUGIN");
        device->set ("type", type);
        device->set ("id", std::to_string (w.newItemId()));
        device->set ("enabled", "1");

        // On the end of its devices
        const auto devices = devicesOf (*t);
        w.apply (Op::insert (path, treeIndexFor (*t, devices, devices.size()), std::move (device)));
    };

    if (vca)
    {
        add ("vca");
    }
    else
    {
        add ("volume");
        add ("level");
    }

    // Marked to follow changes of tempo once they're all in, as they always have been
    if (w.devicesFollowTempoChanges())
        if (auto* t = w.root().at (path))
            for (auto* d : devicesOf (*t))
                if (d->get ("type") == (vca ? "vca" : "volume"))
                {
                    w.apply (Op::set (d->path(), "remapOnTempoChange", "1"));
                    break;
                }
}

const Node* insertAudioTrack (Writer& w, const Node* folder, const Node* preceding, bool withDevices)
{
    auto* track = insertTrack (w, "TRACK", folder, preceding);

    if (track != nullptr && withDevices)
    {
        const auto path = track->path();
        addDefaultDevices (w, *track, false);
        track = w.root().at (path);
    }

    return track;
}

const Node* insertFolderTrack (Writer& w, const Node* folder, const Node* preceding, bool asSubmix)
{
    auto* track = insertTrack (w, "FOLDERTRACK", folder, preceding);

    if (track != nullptr)
    {
        const auto path = track->path();
        addDefaultDevices (w, *track, ! asSubmix);
        track = w.root().at (path);
    }

    return track;
}

//==============================================================================
namespace
{
    /** The ids in a list of them ("1001,1002", or with "|" between), in order. */
    std::vector<std::string> idsIn (std::string_view list)
    {
        std::vector<std::string> ids;
        size_t start = 0;

        for (size_t i = 0; i <= list.size(); ++i)
            if (i == list.size() || list[i] == ',' || list[i] == '|')
            {
                if (i > start)
                    ids.emplace_back (list.substr (start, i - start));

                start = i + 1;
            }

        return ids;
    }

    std::string listOf (const std::vector<std::string>& ids)
    {
        std::string list;

        for (auto& id : ids)
            list += (list.empty() ? "" : ",") + id;

        return list;
    }

    // What names something with an id of its own, what points to another's, and what lists them
    bool declaresId (std::string_view name) noexcept   { return name == "id" || name == "groupID"; }

    bool isClip (const Node& n) noexcept
    {
        for (auto* t : { "AUDIOCLIP", "MIDICLIP", "MARKERCLIP", "STEPCLIP", "CHORDCLIP", "ARRANGERCLIP", "EDITCLIP", "CONTAINERCLIP" })
            if (n.hasType (t))
                return true;

        return false;
    }

    bool refersToId (const Node& n, std::string_view name) noexcept
    {
        for (auto* p : { "currentAutoParamPluginID", "currentAutoParamTag", "targetID", "sourceTrack",
                         "src", "dst", "pluginID", "rackType", "paramID" })
            if (name == p)
                return true;

        return (name == "source" && ! isClip (n)) || (name == "track" && n.hasType ("COMPSECTION"));
    }

    bool listsIds (std::string_view name) noexcept
    {
        return name == "hiddenClips" || name == "lockedClips" || name == "ghostTracks" || name == "renderTracks";
    }

    void collectIds (const Node& n, std::vector<std::string>& order)
    {
        for (auto& p : n.properties())
            if (declaresId (p.name) && ! p.value.empty() && std::find (order.begin(), order.end(), p.value) == order.end())
                order.push_back (p.value);

        for (size_t i = 0; i < n.numChildren(); ++i)
            collectIds (n.child (i), order);
    }

    void applyIds (Node& n, const std::map<std::string, std::string>& newIds)
    {
        // Copied, as setting one changes the list
        const auto props = n.properties();

        for (auto& p : props)
        {
            if (declaresId (p.name) || refersToId (n, p.name))
            {
                // One that points outside what's being given new ids keeps pointing there
                if (auto i = newIds.find (p.value); i != newIds.end())
                    n.set (p.name, i->second);
            }
            else if (listsIds (p.name))
            {
                // Lists keep only what's being given new ids
                std::vector<std::string> kept;

                for (auto& id : idsIn (p.value))
                    if (auto i = newIds.find (id); i != newIds.end())
                        kept.push_back (i->second);

                n.set (p.name, listOf (kept));
            }
        }

        for (size_t i = 0; i < n.numChildren(); ++i)
            applyIds (n.child (i), newIds);
    }
}

void giveNewIds (Node& copy, const std::function<uint64_t()>& newId)
{
    std::vector<std::string> order;
    collectIds (copy, order);

    std::map<std::string, std::string> newIds;
    uint64_t last = 0;

    for (auto& old : order)
    {
        // Each a different one, even from a writer that hands out the same until it's used
        auto id = newId();
        id = std::max (id, last + 1);
        last = id;
        newIds[old] = std::to_string (id);
    }

    applyIds (copy, newIds);
}

const Node* duplicateTrack (Writer& w, const Node& track)
{
    KeepOutputs keep (w);
    auto* parent = track.parent();

    if (parent == nullptr || ! track.hasType ("TRACK"))
        return nullptr;

    // A copy with ids of its own (pointing among themselves), just after the one it copies
    auto copy = track.clone();
    giveNewIds (*copy, [&w] { return w.newItemId(); });

    const auto id = std::string (copy->get ("id"));
    const auto path = parent->path();
    const auto index = (size_t) parent->indexOf (track) + 1;

    w.apply (Op::insert (path, index, std::shared_ptr<const Node> (std::move (copy))));

    if (auto* p = w.root().at (path))
        return itemIn (*p, "TRACK", id, index);

    return nullptr;
}

bool canDelete (const Node& track) noexcept
{
    for (auto* t : { "MASTERTRACK", "MARKERTRACK", "TEMPOTRACK", "CHORDTRACK" })
        if (track.hasType (t))
            return false;

    return track.parent() != nullptr;
}

void deleteTrack (Writer& w, const Node& track)
{
    auto* parent = track.parent();

    if (parent == nullptr || ! canDelete (track))
        return;

    KeepOutputs keep (w);

    const auto type = track.type();
    const auto id = std::string (track.get ("id"));
    const auto path = parent->path();

    // Other tracks stop showing it as a ghost (as ever, not a step that undoes)
    std::vector<std::vector<size_t>> ghosting;

    w.root().visit ([&] (const Node& n)
    {
        if (n.hasType ("TRACK") && type == "TRACK" && ! id.empty())
        {
            const auto ids = idsIn (n.get ("ghostTracks"));

            if (std::find (ids.begin(), ids.end(), id) != ids.end())
                ghosting.push_back (n.path());
        }
    });

    for (auto& at : ghosting)
        if (auto* n = w.root().at (at))
        {
            auto ids = idsIn (n->get ("ghostTracks"));
            std::erase (ids, id);

            // A list left empty goes altogether, as it always has
            if (ids.empty())
                w.apply (Op::remove (at, "ghostTracks"), Writer::Undo::no);
            else
                w.apply (Op::set (at, "ghostTracks", listOf (ids)), Writer::Undo::no);
        }

    // Then out it goes (found again, as the song may have changed)
    if (auto* p = w.root().at (path))
        if (auto* t = itemIn (*p, type, id, 0))
            w.apply (Op::erase (path, (size_t) p->indexOf (*t)));
}

//==============================================================================
namespace
{
    /** The first `n` characters of UTF-8 text (whole characters, not bytes). */
    std::string_view firstCharacters (std::string_view text, size_t n) noexcept
    {
        size_t i = 0;

        for (size_t count = 0; i < text.size() && count < n; ++count)
        {
            ++i;

            while (i < text.size() && (static_cast<unsigned char> (text[i]) & 0xc0) == 0x80)
                ++i;
        }

        return text.substr (0, i);
    }

    uint32_t parseHex (std::string_view text) noexcept
    {
        // Any hex digits in it, as colours have always been read
        uint32_t value = 0;

        for (char ch : text)
        {
            int digit = -1;

            if (ch >= '0' && ch <= '9')         digit = ch - '0';
            else if (ch >= 'a' && ch <= 'f')    digit = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F')    digit = ch - 'A' + 10;

            if (digit >= 0)
                value = (value << 4) | (uint32_t) digit;
        }

        return value;
    }

    std::string hexOf (uint32_t value)
    {
        static const char digits[] = "0123456789abcdef";
        std::string text;

        do
        {
            text.insert (text.begin(), digits[value & 15]);
            value >>= 4;
        }
        while (value != 0);

        return text;
    }
}

void setName (Writer& w, const Node& track, std::string_view name)
{
    const auto kept = firstCharacters (name, 64);

    if (track.get ("name") != kept)
        w.apply (Op::set (track.path(), "name", std::string (kept)));
}

uint32_t colourOf (const Node& track) noexcept
{
    return parseHex (track.get ("colour"));
}

void setColour (Writer& w, const Node& track, uint32_t argb)
{
    if (! track.has ("colour") || colourOf (track) != argb)
        w.apply (Op::set (track.path(), "colour", hexOf (argb)));
}

//==============================================================================
namespace
{
    // As Tracktion limited them, so the same numbers come out
    double limit (double lo, double hi, double v) noexcept      { return v < lo ? lo : (hi < v ? hi : v); }
    double larger (double a, double b) noexcept                 { return a < b ? b : a; }

    void setSeconds (Writer& w, const Node& n, const char* name, double v)
    {
        if (auto* text = n.find (name); text == nullptr || Values::toDouble (*text) != v)
            w.apply (Op::set (n.path(), name, Values::fromDouble (v)));
    }
}

ClipPlace placeOf (const Node& clip) noexcept
{
    const auto start = Values::getDouble (clip, "start", 0.0);
    return { start, start + Values::getDouble (clip, "length", 0.0), Values::getDouble (clip, "offset", 0.0) };
}

void place (Writer& w, const Node& clip, ClipPlace p)
{
    const auto start = limit (0.0, longestSong, p.start);
    const auto end = limit (start, longestSong, p.end);
    const auto offset = larger (0.0, p.offset);
    const auto path = clip.path();

    // Each found again, as whoever holds the song may change it as each is set
    for (auto [name, value] : { std::pair { "start", start }, { "length", end - start }, { "offset", offset } })
        if (auto* c = w.root().at (path))
            setSeconds (w, *c, name, value);
}

void setClipStart (Writer& w, const Node& clip, double newStart, bool keepContent, bool keepLength)
{
    auto p = placeOf (clip);
    const auto delta = limit (0.0, longestSong, newStart) - p.start;

    if (keepLength)
    {
        p.start = p.start + delta;
        p.end = p.end + delta;
    }
    else
    {
        p.start = p.start + delta;
        p.end = p.end < p.start ? p.start : p.end;
    }

    if (keepContent)
        p.offset = larger (0.0, p.offset + delta);

    place (w, clip, p);
}

void setClipEnd (Writer& w, const Node& clip, double newEnd, bool keepContent)
{
    auto p = placeOf (clip);
    const auto delta = limit (p.start, longestSong, newEnd) - p.end;

    if (! keepContent)
        p.offset = p.offset - delta;

    p.end = p.end + delta;
    p.start = p.end < p.start ? p.end : p.start;
    place (w, clip, p);
}

void setClipLength (Writer& w, const Node& clip, double length, bool keepContent)
{
    setClipEnd (w, clip, placeOf (clip).start + length, keepContent);
}

void setClipOffset (Writer& w, const Node& clip, double offset)
{
    auto p = placeOf (clip);
    p.offset = larger (0.0, offset);
    place (w, clip, p);
}

void removeClip (Writer& w, const Node& clip)
{
    if (auto* parent = clip.parent())
        w.apply (Op::erase (parent->path(), (size_t) parent->indexOf (clip)));
}

//==============================================================================
void setClipState (Node& clip, std::string_view name, uint64_t id, ClipPlace p)
{
    clip.set ("name", std::string (name));
    clip.set ("start", Values::fromDouble (p.start));
    clip.set ("length", Values::fromDouble (p.end - p.start));
    clip.set ("offset", Values::fromDouble (p.offset));
    clip.set ("id", std::to_string (id));
}

std::unique_ptr<Node> newClip (std::string_view type, std::string_view name, uint64_t id, ClipPlace p)
{
    if (p.start >= longestSong)
        return {};

    p.end = std::min (p.end, longestSong);

    auto clip = std::make_unique<Node> (std::string (type));
    setClipState (*clip, name, id, p);
    return clip;
}

void fillInClipDefaults (Node& clip, const ClipDefaults& d)
{
    // "sync" is 0 to keep to bars and beats, 1 to stay put in time
    auto syncFor = [] (bool followsTempo) { return std::string (followsTempo ? "0" : "1"); };

    if (clip.hasType ("MIDICLIP"))
    {
        if (! clip.has ("sync"))
            clip.set ("sync", syncFor (d.midiFollowsTempo));
    }
    else if (clip.hasType ("AUDIOCLIP") || clip.hasType ("EDITCLIP"))
    {
        if (! clip.has ("sync"))
            clip.set ("sync", syncFor (Values::getBool (clip, "autoTempo", false) ? d.stretchedFollowsTempo
                                                                                     : d.audioFollowsTempo));

        if (! clip.has ("autoCrossfade") && d.crossfade)
            clip.set ("autoCrossfade", "1");
    }
}

const Node* duplicateClip (Writer& w, const Node& clip)
{
    const Node* track = clip.parent();

    while (track != nullptr && ! Track::isTrack (*track))
        track = track->parent();

    if (track == nullptr)
        return nullptr;

    auto copy = clip.clone();
    giveNewIds (*copy, [&w] { return w.newItemId(); });
    return insertClip (w, *track, std::move (copy));
}

const Node* insertClip (Writer& w, const Node& owner, std::unique_ptr<Node> clip)
{
    if (clip == nullptr)
        return nullptr;

    fillInClipDefaults (*clip, w.clipDefaults());

    const auto path = owner.path();

    // A clip slot holds one clip: a new one takes the place of what was there
    if (owner.hasType ("CLIPSLOT"))
    {
        for (auto* o = now (w, path); o != nullptr; o = now (w, path))
        {
            size_t i = 0;

            while (i < o->numChildren() && ! Clip::isClip (o->child (i)))
                ++i;

            if (i == o->numChildren())
                break;

            w.apply (Op::erase (path, i));
        }
    }

    auto* o = now (w, path);

    if (o == nullptr)
        return nullptr;

    const auto index = o->numChildren();
    w.apply (Op::insert (path, index, std::shared_ptr<const Node> (std::move (clip))));

    o = now (w, path);
    return o != nullptr && index < o->numChildren() ? &o->child (index) : nullptr;
}

//==============================================================================
ClipBeats beatsOf (const Node& clip, const TempoMap& tempo)
{
    const MidiClip c { clip };
    ClipBeats b;
    b.start = tempo.toBeats (c.startSeconds());
    b.end = tempo.toBeats (c.endSeconds());
    b.offset = c.offsetInBeats (tempo);
    b.contentStart = tempo.toBeats (c.startSeconds() - c.offsetSeconds());

    // An audio clip that doesn't follow the tempo loops in seconds, counted in beats at the
    // tempo where it starts
    if ((clip.hasType ("AUDIOCLIP") || clip.hasType ("EDITCLIP")) && ! Values::getBool (clip, "autoTempo", false))
    {
        const auto beatsPerSecond = tempo.bpmAt (c.startSeconds()) / 60.0;

        if (const auto length = Values::getDouble (clip, "loopLength", 0.0); length > 0.0)
        {
            b.loopStart = Values::getDouble (clip, "loopStart", 0.0) * beatsPerSecond;
            b.loopLength = length * beatsPerSecond;
        }
    }
    else if (c.looping())
    {
        b.loopStart = c.loopStartBeats();
        b.loopLength = c.loopLengthBeats();
    }

    return b;
}

void playedNotes (const Node& clip, const TempoMap& tempo, double shift, double from, double to, std::vector<PlayedNote>& out)
{
    const auto beats = beatsOf (clip, tempo);
    const auto spanStart = beats.start - beats.contentStart;
    const auto spanEnd = beats.end - beats.contentStart;
    const auto* seq = MidiClip { clip }.sequence();

    if (seq == nullptr || std::min (spanEnd, to - shift) <= std::max (spanStart, from - shift))
        return;

    // Notes are cut at the clip's ends, and kept if any of them is in view
    auto add = [&] (const Node& n, int pitch, double s, double e)
    {
        s = std::max (s, spanStart);
        e = std::min (e, spanEnd);

        if (e > s && e + shift > from && s + shift < to)
            out.push_back ({ &n, s + shift, e - s, pitch });
    };

    for (size_t i = 0; i < seq->numChildren(); ++i)
    {
        auto& n = seq->child (i);

        if (! n.hasType ("NOTE"))
            continue;

        const Note note { n };
        const auto ns = note.startBeat(), end = ns + note.lengthBeats();

        if (MidiClip { clip }.looping())
        {
            const auto loopStart = beats.loopStart, loopLen = beats.loopLength;

            if (loopLen <= 0.0 || ns < loopStart || ns >= loopStart + loopLen)
                continue;

            // Each pass ends at the loop's end, so a note is cut there
            const auto ne = std::min (end, loopStart + loopLen);

            for (auto k = std::floor ((std::max (spanStart, from - shift) - ne) / loopLen); ns + k * loopLen < std::min (spanEnd, to - shift); k += 1.0)
                add (n, note.pitch(), ns + k * loopLen, ne + k * loopLen);
        }
        else
        {
            add (n, note.pitch(), ns, end);
        }
    }
}

void setNote (Writer& w, const Node& note, int pitch, double startBeat, double lengthBeats)
{
    const Note n { note };
    const auto path = note.path();
    startBeat = std::max (0.0, startBeat);

    if (lengthBeats <= 0.0)
        lengthBeats = 1.0 / 960.0;

    if (Values::getDouble (note, "b", 0.0) != startBeat)
        setProperty (w, note, "b", Values::fromDouble (startBeat));

    if (auto* now = elsewhere::engine::song::now (w, path); now != nullptr && Values::getDouble (*now, "l", 0.0) != lengthBeats)
        setProperty (w, *now, "l", Values::fromDouble (lengthBeats));

    pitch = std::clamp (pitch, 0, 127);

    if (auto* now = elsewhere::engine::song::now (w, path); now != nullptr && Note { *now }.pitch() != pitch)
        setProperty (w, *now, "p", std::to_string (pitch));
}

void removeNote (Writer& w, const Node& note)
{
    if (auto* parent = note.parent())
        w.apply (Op::erase (parent->path(), (size_t) parent->indexOf (note)));
}

void setVelocity (Writer& w, const Node& note, int velocity, Writer::Undo undo)
{
    velocity = std::clamp (velocity, 0, 127);

    if (Note { note }.velocity() != velocity)
        setProperty (w, note, "v", std::to_string (velocity), undo);
}

std::vector<Controller> controllersOf (const Node& sequence, int type)
{
    std::vector<Controller> out;

    for (size_t i = 0; i < sequence.numChildren(); ++i)
        if (auto& c = sequence.child (i); c.hasType ("CONTROL") && Values::getInt (c, "type", 0) == type)
            out.push_back ({ &c, Values::getDouble (c, "b", 0.0), type, Values::getInt (c, "val", 0) });

    std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
    return out;
}

void addController (Writer& w, const Node& sequence, double beat, int type, int value, Writer::Undo undo)
{
    auto n = std::make_shared<Node> ("CONTROL");
    n->set ("b", Values::fromDouble (beat));
    n->set ("type", std::to_string (type));
    n->set ("val", std::to_string (value));
    w.apply (Op::insert (sequence.path(), sequence.numChildren(), std::move (n)), undo);
}

void setController (Writer& w, const Node& change, double beat, int value, Writer::Undo undo)
{
    const auto path = change.path();
    beat = std::max (0.0, beat);

    if (Values::getDouble (change, "b", 0.0) != beat)
        setProperty (w, change, "b", Values::fromDouble (beat), undo);

    if (auto* c = now (w, path); c != nullptr && Values::getInt (*c, "val", 0) != value)
        setProperty (w, *c, "val", std::to_string (value), undo);
}

void removeController (Writer& w, const Node& change, Writer::Undo undo)
{
    if (auto* parent = change.parent())
        w.apply (Op::erase (parent->path(), (size_t) parent->indexOf (change)), undo);
}

void removeControllersBetween (Writer& w, const Node& sequence, int type, double from, double to, Writer::Undo undo)
{
    const auto path = sequence.path();

    for (auto i = sequence.numChildren(); i-- > 0;)
        if (auto* s = now (w, path))
            if (auto& c = s->child (i); c.hasType ("CONTROL") && Values::getInt (c, "type", 0) == type)
                if (const auto b = Values::getDouble (c, "b", 0.0); b >= from && b < to)
                    w.apply (Op::erase (path, i), undo);
}

Automation automationOf (const Node& curve, bool inBeats)
{
    Automation a;
    a.inBeats = inBeats;

    for (size_t i = 0; i < curve.numChildren(); ++i)
        if (auto& p = curve.child (i); p.hasType ("POINT"))
            a.points.push_back ({ Values::getDouble (p, "t", 0.0), (float) Values::getDouble (p, "v", 0.0), (float) Values::getDouble (p, "c", 0.0) });

    return a;
}

void clearPoints (Writer& w, const Node& curve)
{
    const auto path = curve.path();

    for (auto i = curve.numChildren(); i-- > 0;)
        w.apply (Op::erase (path, i));
}

void setClipMuted (Writer& w, const Node& clip, bool muted)
{
    if (Clip { clip }.disabled() != muted)
        setProperty (w, clip, "disabled", muted ? "1" : "0");
}

void setAutoTempo (Writer& w, const Node& clip, bool on)
{
    if (AudioClip { clip }.autoTempo() != on)
        setProperty (w, clip, "autoTempo", on ? "1" : "0");
}

void setReversed (Writer& w, const Node& clip, bool on)
{
    if (AudioClip { clip }.reversed() != on)
        setProperty (w, clip, "isReversed", on ? "1" : "0");
}

const Node* clipWithId (const Node& edit, uint64_t id)
{
    const Node* found = nullptr;

    edit.visit ([&] (const Node& n)
    {
        if (found == nullptr && Clip::isClip (n) && Clip { n }.id() == id)
            found = &n;
    });

    return found;
}

const Node* markerTrackOf (const Node& edit) noexcept
{
    return edit.firstChild ("MARKERTRACK");
}

std::vector<Marker> markersOf (const Node& edit)
{
    std::vector<Marker> markers;

    if (auto* track = markerTrackOf (edit))
        for (size_t i = 0; i < track->numChildren(); ++i)
            if (auto& c = track->child (i); c.hasType ("MARKERCLIP"))
            {
                const auto place = placeOf (c);
                markers.push_back ({ &c, Values::getInt (c, "markerID", 0), place.start, place.end - place.start, c.get ("name") });
            }

    std::stable_sort (markers.begin(), markers.end(), [] (const Marker& a, const Marker& b) { return a.start < b.start; });
    return markers;
}

const Node* markerNumbered (const Node& edit, int number)
{
    for (auto& m : markersOf (edit))
        if (m.number == number)
            return m.node;

    return nullptr;
}

const Node* markerAfter (const Node& edit, double seconds)
{
    const Marker* next = nullptr;
    const auto markers = markersOf (edit);

    for (auto& m : markers)
        if (m.start - seconds > 0.001 && (next == nullptr || m.start < next->start))
            next = &m;

    return next != nullptr ? next->node : nullptr;
}

const Node* markerBefore (const Node& edit, double seconds)
{
    const Marker* previous = nullptr;
    const auto markers = markersOf (edit);

    for (auto& m : markers)
        if (m.start - seconds < -0.001 && (previous == nullptr || m.start > previous->start))
            previous = &m;

    return previous != nullptr ? previous->node : nullptr;
}

int nextMarkerNumber (const Node& edit, int from)
{
    const auto markers = markersOf (edit);

    while (std::any_of (markers.begin(), markers.end(), [from] (const Marker& m) { return m.number == from; }))
        ++from;

    return from;
}

double barFrom (const TempoMap& tempo, double seconds)
{
    const auto beat = tempo.toBeats (seconds);
    return tempo.toSeconds (beat + tempo.timeSignatureAt (seconds).numerator) - seconds;
}

const Node* addMarker (Writer& w, const Node& edit, double start, double length, std::string_view name, int number, bool followsBars)
{
    auto* track = markerTrackOf (edit);

    if (track == nullptr)
        return nullptr;

    auto clip = newClip ("MARKERCLIP", name, w.newItemId(), { start, start + length, 0.0 });

    if (clip == nullptr)
        return nullptr;

    // Numbered (the lowest number free unless it's given one), then as markers have always
    // been saved: a speed they don't use, and whether they keep to bars and beats
    clip->set ("markerID", std::to_string (number >= 0 ? number : nextMarkerNumber (edit)));
    clip->set ("speed", "1.0");
    clip->set ("sync", followsBars ? "0" : "1");

    return insertClip (w, *track, std::move (clip));
}

//==============================================================================
namespace
{
    // New ids for the modifiers of automation curves, children first (a curve itself
    // and what's in it are left be)
    void giveModifiersNewIds (Node& n, const std::function<uint64_t()>& newId)
    {
        if (n.hasType ("AUTOMATIONCURVE"))
            return;

        for (size_t i = 0; i < n.numChildren(); ++i)
        {
            auto& child = n.child (i);
            giveModifiersNewIds (child, newId);

            if (child.hasType ("AUTOMATIONCURVEMODIFIER"))
                child.set ("id", std::to_string (newId()));
        }
    }
}

std::unique_ptr<Node> splitCopy (const Node& clip, const std::function<uint64_t()>& newId)
{
    auto copy = clip.clone();
    copy->set ("id", std::to_string (newId()));
    giveModifiersNewIds (*copy, newId);
    return copy;
}

Covered covered (ClipPlace p, double from, double to) noexcept
{
    // (Touching isn't overlapping: a clip of no length at the region's start isn't covered)
    if (! (from < p.end && p.start < to))
        return Covered::none;

    if (from <= p.start && p.end <= to)
        return Covered::all;

    if (p.start < from && p.end > to)
        return Covered::middle;

    return Covered::end;
}

void trimAway (Writer& w, const Node& clip, double from, double to)
{
    const auto p = placeOf (clip);

    if (! (from < p.end && p.start < to))
        return;

    if (to < p.end)
        setClipStart (w, clip, to, true, false);
    else if (p.start < from)
        setClipEnd (w, clip, from, true);
}

//==============================================================================
namespace
{
    // Writes a number if it's not there or differs, as the clip's own values always have
    void setNumber (Writer& w, const Node& clip, const char* name, double v)
    {
        setSeconds (w, clip, name, v);
    }

    bool isAudio (const Node& clip) noexcept
    {
        return clip.hasType ("AUDIOCLIP") || clip.hasType ("EDITCLIP");
    }
}

void setClipGain (Writer& w, const Node& clip, float db)
{
    const bool audio = isAudio (clip);
    const auto* name = audio ? "gain" : "volDb";
    const float highest = audio ? 24.0f : 0.0f;
    const float kept = db < -100.0f ? -100.0f : (highest < db ? highest : db);

    if (auto* text = clip.find (name); text == nullptr || (float) Values::toDouble (*text) != kept)
        w.apply (Op::set (clip.path(), name, Values::fromDouble ((double) kept)));
}

namespace
{
    void setFade (Writer& w, const Node& clip, double seconds, bool in)
    {
        if (! isAudio (clip))
            return;

        const auto path = clip.path();
        const auto len = placeOf (clip).end - placeOf (clip).start;
        const auto mine = in ? "fadeIn" : "fadeOut", other = in ? "fadeOut" : "fadeIn";
        const auto v = limit (0.0, len, seconds);
        const auto otherNow = Values::getDouble (clip, other, 0.0);

        // Fades that would overlap are both scaled back to fit, this one first
        if (v + otherNow > len)
        {
            const double scale = len / (v + otherNow);
            setNumber (w, clip, "fadeIn", (in ? v : otherNow) * scale);

            if (auto* c = now (w, path))
                setNumber (w, *c, "fadeOut", (in ? otherNow : v) * scale);
        }
        else if (Values::getDouble (clip, mine, 0.0) != v)
        {
            setNumber (w, clip, mine, v);
        }
    }

    // A clip set to play at its own speed
    void ownSpeed (Writer& w, const Node& clip)
    {
        if (Values::getDouble (clip, "speed", 1.0) != 1.0)
            w.apply (Op::set (clip.path(), "speed", Values::fromDouble (1.0)));
    }

    void setLoopBeats (Writer& w, const std::vector<size_t>& path, double start, double length)
    {
        if (auto* c = now (w, path))
            setNumber (w, *c, "loopStartBeats", start);

        if (auto* c = now (w, path))
            setNumber (w, *c, "loopLengthBeats", length);
    }
}

void setFadeIn (Writer& w, const Node& clip, double seconds)    { setFade (w, clip, seconds, true); }
void setFadeOut (Writer& w, const Node& clip, double seconds)   { setFade (w, clip, seconds, false); }

bool isLooping (const Node& clip) noexcept
{
    if (isAudio (clip) && ! Values::getBool (clip, "autoTempo", false))
        return Values::getDouble (clip, "loopLength", 0.0) > 0.0;

    return Values::getDouble (clip, "loopLengthBeats", 0.0) > 0.0;
}

void setMidiLoop (Writer& w, const Node& clip, double startBeats, double lengthBeats, double clipLengthBeats)
{
    const auto start = larger (0.0, startBeats), length = larger (0.0, lengthBeats);

    if (Values::getDouble (clip, "loopStartBeats", 0.0) == start && Values::getDouble (clip, "loopLengthBeats", 0.0) == length)
        return;

    const auto path = clip.path();
    const bool wasLooping = isLooping (clip);
    ownSpeed (w, clip);

    if (! wasLooping)
        if (auto* c = now (w, path))
            setNumber (w, *c, "originalLength", clipLengthBeats);

    setLoopBeats (w, path, start, length);
}

void setAudioLoop (Writer& w, const Node& clip, double startBeats, double lengthBeats, double loopBeats)
{
    const auto start = limit (0.0, loopBeats, startBeats), length = limit (0.0, loopBeats * 2.0, lengthBeats);

    if (Values::getDouble (clip, "loopStartBeats", 0.0) == start && Values::getDouble (clip, "loopLengthBeats", 0.0) == length)
        return;

    const auto path = clip.path();
    ownSpeed (w, clip);

    // Stretched to the tempo (written if it isn't already, or isn't there)
    if (auto* c = now (w, path); c != nullptr && (! c->has ("autoTempo") || ! Values::getBool (*c, "autoTempo", false)))
        w.apply (Op::set (path, "autoTempo", "1"));

    setLoopBeats (w, path, start, length);
}

void setAudioLoopTime (Writer& w, const Node& clip, double start, double length)
{
    if (Values::getDouble (clip, "loopStart", 0.0) == start && Values::getDouble (clip, "loopLength", 0.0) == length)
        return;

    const auto path = clip.path();
    setNumber (w, clip, "loopStart", start);

    if (auto* c = now (w, path))
        setNumber (w, *c, "loopLength", length);
}

//==============================================================================
const Node* takesOf (const Node& track) noexcept
{
    return track.firstChild ("ELSEWHERE_TAKES");
}

const Node* addTake (Writer& w, const Node& track, std::string_view cid, std::string_view source,
                     double start, double length, double offset)
{
    const auto path = track.path();

    if (takesOf (track) == nullptr)
    {
        auto list = std::make_shared<Node> ("ELSEWHERE_TAKES");
        list->set ("cid", "takes");
        list->set ("next", "1");
        w.apply (Op::insert (path, track.numChildren(), std::move (list)));
    }

    auto* t = now (w, path);
    auto* list = t != nullptr ? takesOf (*t) : nullptr;

    if (list == nullptr)
        return nullptr;

    const auto number = std::max (1, Values::getInt (*list, "next", 0));
    const auto listPath = list->path();
    w.apply (Op::set (listPath, "next", std::to_string (number + 1)));

    auto take = std::make_shared<Node> ("TAKE");
    take->set ("cid", std::string (cid));
    take->set ("number", std::to_string (number));
    take->set ("source", std::string (source));
    take->set ("start", Values::fromDouble (start));
    take->set ("length", Values::fromDouble (length));
    take->set ("offset", Values::fromDouble (offset));

    list = now (w, listPath);
    const auto index = list != nullptr ? list->numChildren() : 0;
    w.apply (Op::insert (listPath, index, std::move (take)));

    list = now (w, listPath);
    return list != nullptr && index < list->numChildren() ? &list->child (index) : nullptr;
}

void removeTake (Writer& w, const Node& take)
{
    if (auto* list = take.parent(); list != nullptr && list->hasType ("ELSEWHERE_TAKES") && take.hasType ("TAKE"))
        w.apply (Op::erase (list->path(), (size_t) list->indexOf (take)));
}

//==============================================================================
const Node* commentsOf (const Node& edit) noexcept
{
    return edit.firstChild ("ELSEWHERE_COMMENTS");
}

const Node* addComment (Writer& w, const Node& edit, const std::vector<std::pair<std::string, std::string>>& properties)
{
    const auto path = edit.path();

    if (commentsOf (edit) == nullptr)
        w.apply (Op::insert (path, edit.numChildren(), std::make_shared<Node> ("ELSEWHERE_COMMENTS")), Writer::Undo::no);

    auto* e = now (w, path);
    auto* list = e != nullptr ? commentsOf (*e) : nullptr;

    if (list == nullptr)
        return nullptr;

    auto comment = std::make_shared<Node> ("COMMENT");

    for (auto& [name, value] : properties)
        comment->set (name, value);

    const auto listPath = list->path();
    const auto index = list->numChildren();
    w.apply (Op::insert (listPath, index, std::move (comment)));

    auto* after = now (w, listPath);
    return after != nullptr && index < after->numChildren() ? &after->child (index) : nullptr;
}

void removeComment (Writer& w, const Node& comment)
{
    if (auto* list = comment.parent(); list != nullptr && list->hasType ("ELSEWHERE_COMMENTS") && comment.hasType ("COMMENT"))
        w.apply (Op::erase (list->path(), (size_t) list->indexOf (comment)));
}

//==============================================================================
void setProperty (Writer& w, const Node& n, std::string_view name, std::string_view value, Writer::Undo undo)
{
    if (auto* text = n.find (name); text == nullptr || *text != value)
        w.apply (Op::set (n.path(), std::string (name), std::string (value)), undo);
}

void removeProperty (Writer& w, const Node& n, std::string_view name, Writer::Undo undo)
{
    if (n.has (name))
        w.apply (Op::remove (n.path(), std::string (name)), undo);
}

//==============================================================================
void clearSequence (Writer& w, const Node& sequence, Writer::Undo undo)
{
    const auto path = sequence.path();

    for (auto i = sequence.numChildren(); i > 0; --i)
        w.apply (Op::erase (path, i - 1), undo);
}

void addNote (Writer& w, const Node& sequence, const NewNote& note, Writer::Undo undo)
{
    auto n = std::make_shared<Node> ("NOTE");
    n->set ("p", std::to_string (note.pitch));
    n->set ("b", Values::fromDouble (note.beat));
    n->set ("l", Values::fromDouble (larger (0.0, note.length)));
    n->set ("v", std::to_string (note.velocity));
    n->set ("c", std::to_string (note.colour));
    w.apply (Op::insert (sequence.path(), sequence.numChildren(), std::move (n)), undo);
}

void replaceNotes (Writer& w, const Node& sequence, const std::vector<NewNote>& notes, Writer::Undo undo)
{
    const auto path = sequence.path();
    clearSequence (w, sequence, undo);

    for (auto& note : notes)
        if (auto* s = now (w, path))
            addNote (w, *s, note, undo);
}

//==============================================================================
size_t deviceSlot (const Node& list, int index) noexcept
{
    const Node* last = nullptr;
    int n = 0;

    for (size_t i = 0; i < list.numChildren(); ++i)
    {
        if (! list.child (i).hasType ("PLUGIN"))
            continue;

        if (n++ == index)
            return i;

        last = &list.child (i);
    }

    return last != nullptr ? (size_t) list.indexOf (*last) + 1 : list.numChildren();
}

const Node* insertDevice (Writer& w, const Node& list, std::shared_ptr<const Node> device, int index,
                          std::shared_ptr<const void> source)
{
    if (device == nullptr || ! device->hasType ("PLUGIN"))
        return nullptr;

    const auto path = list.path();
    const auto slot = deviceSlot (list, index);
    auto op = Op::insert (path, slot, std::move (device));
    op.source = std::move (source);
    w.apply (op);

    auto* l = now (w, path);
    return l != nullptr && slot < l->numChildren() ? &l->child (slot) : nullptr;
}

const Node* moveDevice (Writer& w, const Node& device, const Node& list, int index)
{
    if (! device.hasType ("PLUGIN") || device.parent() == nullptr)
        return nullptr;

    const auto listPath = list.path();
    auto slot = deviceSlot (list, index);
    w.moveTo (device, list, slot);

    // Put in where it was worked out, unless taking it out left that past the end
    auto* l = now (w, listPath);

    if (l == nullptr)
        return nullptr;

    slot = std::min (slot, l->numChildren() - 1);
    return slot < l->numChildren() && l->child (slot).hasType ("PLUGIN") ? &l->child (slot) : nullptr;
}

void setDeviceEnabled (Writer& w, const Node& device, bool on)
{
    setProperty (w, device, "enabled", on || ! canBeTurnedOff (device) ? "1" : "0");
}

bool canBeTurnedOff (const Node& device) noexcept
{
    const auto type = device.get ("type");
    return ! (type == "level" || type == "freezePoint" || type == "patchbay");
}

//==============================================================================
std::unique_ptr<Node> presetOf (const Node& device, const std::vector<PresetValue>& controls)
{
    auto preset = device.clone();

    // (a list from the device as it was, which a newer one replaces)
    if (auto* old = preset->firstChild ("ELSEWHERE_PARAMS"))
        preset->take ((size_t) preset->indexOf (*old));

    auto params = std::make_unique<Node> ("ELSEWHERE_PARAMS");

    for (auto& c : controls)
    {
        auto item = std::make_unique<Node> ("PARAM");
        item->set ("id", c.id);
        item->set ("value", c.value);
        params->insert (std::move (item));
    }

    preset->insert (std::move (params));
    return preset;
}

std::vector<PresetValue> putPreset (Writer& w, const Node& device, const Node& preset, bool ownDevice)
{
    const auto path = device.path();
    auto at = [&] { return w.root().at (path); };

    for (auto& p : preset.properties())
        if (p.name != "id" && p.name != "type" && ! p.name.starts_with ("window"))
            if (auto* d = at())
                setProperty (w, *d, p.name, p.value);

    std::vector<PresetValue> notKept;

    if (auto* params = preset.firstChild ("ELSEWHERE_PARAMS"))
        for (size_t i = 0; i < params->numChildren(); ++i)
        {
            const auto& item = params->child (i);
            const PresetValue value { std::string (item.get ("id")), std::string (item.get ("value")) };

            if (auto* d = at())
            {
                if (auto property = keptValueOf (*d, value.id, ownDevice))
                    setProperty (w, *d, *property, value.value);
                else
                    notKept.push_back (value);
            }
        }

    return notKept;
}

//==============================================================================
const Node* moveClip (Writer& w, const Node& clip, const Node& track)
{
    if (! Clip::isClip (clip) || clip.parent() == nullptr || clip.parent() == &track)
        return nullptr;

    const auto path = track.path();
    w.moveTo (clip, track, track.numChildren());

    auto* t = now (w, path);
    return t != nullptr && t->numChildren() > 0 ? &t->child (t->numChildren() - 1) : nullptr;
}

//==============================================================================
namespace
{
    void setWhole (Writer& w, const Node& n, const char* name, int v)
    {
        if (auto* text = n.find (name); text == nullptr || Values::getInt (n, name, 0) != v)
            w.apply (Op::set (n.path(), name, std::to_string (v)));
    }

    // The last of a kind of change starting on or before a beat (the first, if none do)
    const Node* inForce (const Node& sequence, const char* type, double beat)
    {
        const Node* first = nullptr;
        const Node* found = nullptr;

        for (size_t i = 0; i < sequence.numChildren(); ++i)
        {
            auto& c = sequence.child (i);

            if (! c.hasType (type))
                continue;

            if (first == nullptr)
                first = &c;

            if (Values::getDouble (c, "startBeat", 0.0) <= beat)
                found = &c;
        }

        return found != nullptr ? found : first;
    }
}

bool setTempo (Writer& w, const Node& tempo, double bpm, double curve)
{
    const auto newBpm = limit (minBpm, maxBpm, bpm);
    const auto newCurve = (float) limit (-1.0, 1.0, (double) (float) curve);

    if (newBpm == Values::getDouble (tempo, "bpm", 120.0) && newCurve == (float) Values::getDouble (tempo, "curve", 0.0))
        return false;

    const auto path = tempo.path();
    setNumber (w, tempo, "bpm", newBpm);

    if (auto* t = now (w, path))
        setNumber (w, *t, "curve", (double) newCurve);

    if (auto* t = now (w, path))
        setNumber (w, *t, "startBeat", Values::getDouble (*t, "startBeat", 0.0));

    return true;
}

const Node* insertTempo (Writer& w, const Node& sequence, double beat, double bpm, double curve)
{
    const auto path = sequence.path();
    auto* at = inForce (sequence, "TEMPO", beat);
    const auto slot = at != nullptr ? (size_t) sequence.indexOf (*at) + 1 : sequence.numChildren();

    auto tempo = std::make_shared<Node> ("TEMPO");
    tempo->set ("startBeat", Values::fromDouble (beat));
    tempo->set ("bpm", Values::fromDouble (bpm));
    tempo->set ("curve", Values::fromDouble ((double) (float) curve));
    w.apply (Op::insert (path, slot, std::move (tempo)));

    auto* s = now (w, path);
    return s != nullptr && slot < s->numChildren() ? &s->child (slot) : nullptr;
}

const Node* insertTimeSignature (Writer& w, const Node& sequence, double beat)
{
    const auto path = sequence.path();
    std::shared_ptr<Node> sig;
    size_t slot = sequence.numChildren();
    double startBeat = 0.0;

    if (auto* prev = inForce (sequence, "TIMESIG", 0.0); prev != nullptr)
    {
        startBeat = std::nearbyint (beat);
        prev = inForce (sequence, "TIMESIG", startBeat);

        if (Values::getDouble (*prev, "startBeat", 0.0) == startBeat)
            return prev;    // don't put one where another already starts

        slot = (size_t) sequence.indexOf (*prev) + 1;
        sig = prev->clone();
    }
    else
    {
        sig = std::make_shared<Node> ("TIMESIG");
        sig->set ("numerator", "4");
        sig->set ("denominator", "4");
    }

    sig->set ("startBeat", Values::fromDouble (startBeat));
    w.apply (Op::insert (path, slot, std::move (sig)));

    auto* s = now (w, path);
    return s != nullptr && slot < s->numChildren() ? &s->child (slot) : nullptr;
}

void setTimeSignature (Writer& w, const Node& timeSignature, int numerator, int denominator)
{
    const auto path = timeSignature.path();
    setWhole (w, timeSignature, "numerator", numerator);

    if (auto* t = now (w, path))
        setWhole (w, *t, "denominator", denominator);
}

//==============================================================================
namespace
{
    double pointTime (const Node& curve, size_t i)      { return Values::getDouble (curve.child (i), "t", 0.0); }
}

size_t pointSlot (const Node& curve, double seconds) noexcept
{
    auto i = curve.numChildren();

    while (i > 0 && pointTime (curve, i - 1) > seconds)
        --i;

    return i;
}

size_t addPoint (Writer& w, const Node& curve, double seconds, float value, float curveValue)
{
    const auto slot = pointSlot (curve, seconds);
    auto point = std::make_shared<Node> ("POINT");
    point->set ("t", Values::fromDouble (seconds));
    point->set ("v", Values::fromDouble ((double) value));
    point->set ("c", Values::fromDouble ((double) curveValue));
    w.apply (Op::insert (curve.path(), slot, std::move (point)));
    return slot;
}

void removePoint (Writer& w, const Node& curve, size_t index)
{
    if (index < curve.numChildren())
        w.apply (Op::erase (curve.path(), index));
}

int movePoint (Writer& w, const Node& curveNode, int index, double seconds, float value, bool removeInterveningPoints)
{
    const auto path = curveNode.path();
    const auto* curve = &curveNode;

    if (index < 0 || (size_t) index >= curve->numChildren())
        return index;

    if (removeInterveningPoints)
    {
        const auto oldTime = pointTime (*curve, (size_t) index);
        const bool movingBack = seconds < oldTime;
        const auto t1 = std::min (seconds, oldTime) - 0.00001;
        const auto t2 = std::max (seconds, oldTime) + 0.00001;

        for (auto i = (int) curve->numChildren(); --i >= 0;)
        {
            const auto t = pointTime (*curve, (size_t) i);

            if (t < t1)
                break;

            // Points at the same time stay
            if (t == oldTime && (movingBack ? index < i : index > i))
                break;

            if (t < t2 && i != index)
            {
                if (i < index)
                    --index;

                w.apply (Op::erase (path, (size_t) i));

                if ((curve = now (w, path)) == nullptr)
                    return index;
            }
        }
    }

    seconds = index > 0 ? std::max (pointTime (*curve, (size_t) index - 1), seconds) : std::max (0.0, seconds);

    if ((size_t) index + 1 < curve->numChildren())
        seconds = std::min (seconds, pointTime (*curve, (size_t) index + 1));

    const auto pointPath = curve->child ((size_t) index).path();
    setProperty (w, curve->child ((size_t) index), "t", Values::fromDouble (seconds));

    if (auto* p = now (w, pointPath))
        setProperty (w, *p, "v", Values::fromDouble ((double) value));

    return index;
}

//==============================================================================
namespace
{
    // A child of a kind, made on the end if it isn't there; returns its path
    std::vector<size_t> childPath (Writer& w, const Node& parent, const char* type)
    {
        if (auto* c = parent.firstChild (type))
            return c->path();

        const auto path = parent.path();
        const auto slot = parent.numChildren();
        w.apply (Op::insert (path, slot, std::make_shared<Node> (type)));
        auto p = path;
        p.push_back (slot);
        return p;
    }
}

void setTrackOutput (Writer& w, const Node& track, std::string_view destination)
{
    const auto outputs = childPath (w, track, "OUTPUTDEVICES");

    if (auto* o = now (w, outputs))
    {
        const auto device = childPath (w, *o, "DEVICE");

        if (auto* d = now (w, device))
            setProperty (w, *d, "name", destination);
    }
}

void setOutputToTrack (Writer& w, const Node& edit, const Node& track, const Node* destination)
{
    const int number = destination != nullptr ? Routing (edit).audioTrackNumber (*destination) : 0;
    setTrackOutput (w, track, number > 0 ? "track " + std::to_string (number) : std::string());
}

//==============================================================================
namespace
{
    const Node* trackById (const Node& song, std::string_view id)
    {
        for (auto& t : tracksOf (song))
            if (t.node.get ("id") == id)
                return &t.node;

        return nullptr;
    }
}

const Node* trackOfDevice (const Node& device) noexcept
{
    auto* p = device.parent();
    return p != nullptr && Track::isTrack (*p) && ! p->hasType ("MASTERTRACK") ? p : nullptr;
}

std::vector<const Node*> inputsOf (const Node& song, const Node& track)
{
    std::vector<const Node*> inputs;
    auto add = [&inputs] (const Node* n) { if (n != nullptr && std::find (inputs.begin(), inputs.end(), n) == inputs.end()) inputs.push_back (n); };
    const Routing routing (song);

    // Tracks playing into it, and a submix folder's own tracks
    for (auto& t : routing.tracks())
    {
        if (&t.node == &track)
            continue;

        if (t.node.hasType ("TRACK") && track.hasType ("TRACK") && routing.destination (t.node) == &track)
            add (&t.node);

        if (t.node.parent() == &track && routing.isPartOfSubmix (t.node))
            add (&t.node);
    }

    // Keys and sends to the returns it carries
    for (auto* d : devicesOf (track))
    {
        if (const auto key = d->get ("sidechainSourceID"); ! key.empty() && key != "0")
            add (trackById (song, key));

        if (d->get ("type") == "auxreturn")
            for (auto& t : routing.tracks())
                if (&t.node != &track && sendFor (t.node, Values::getInt (*d, "busNum", 0)) != nullptr)
                    add (&t.node);
    }

    return inputs;
}

bool dependsOn (const Node& song, const Node& a, const Node& b)
{
    std::vector<const Node*> seen, todo { &a };

    while (! todo.empty())
    {
        auto* t = todo.back();
        todo.pop_back();

        for (auto* in : inputsOf (song, *t))
        {
            if (in == &b)
                return true;

            if (std::find (seen.begin(), seen.end(), in) == seen.end())
            {
                seen.push_back (in);
                todo.push_back (in);
            }
        }
    }

    return false;
}

bool isBus (const Node& song, const Node& track)
{
    if (Values::getBool (track, "elsewhereBus", false))
        return true;

    const Routing routing (song);

    for (auto& t : routing.tracks())
        if (&t.node != &track && t.node.hasType ("TRACK") && routing.destination (t.node) == &track)
            return true;

    return false;
}

bool canOutputTo (const Node& song, const Node& track, const Node& destination)
{
    return &track != &destination && ! Routing (song).isPartOfSubmix (track) && ! dependsOn (song, track, destination);
}

bool canKeyFrom (const Node& song, const Node& device, const Node& source)
{
    auto* owner = trackOfDevice (device);
    return owner != nullptr && owner != &source && ! dependsOn (song, source, *owner);
}

const Node* faderOf (const Node& song, const Node& track)
{
    if (track.hasType ("MASTERTRACK"))
    {
        auto* mv = song.firstChild ("MASTERVOLUME");
        return mv != nullptr ? mv->firstChild ("PLUGIN") : nullptr;
    }

    const Node* fader = nullptr;

    for (auto* d : devicesOf (track))
        if (d->get ("type") == "volume")
            fader = d;

    return fader;
}

const Node* levelMeterOf (const Node& song, const Node& track)
{
    const Node* list = &track;

    if (track.hasType ("MASTERTRACK"))
        list = song.firstChild ("MASTERPLUGINS");

    if (list != nullptr)
        for (auto* d : devicesOf (*list))
            if (d->get ("type") == "level")
                return d;

    return nullptr;
}

//==============================================================================
void setSidechainSource (Writer& w, const Node& device, std::string_view trackId)
{
    setProperty (w, device, "sidechainSourceID", trackId);
}

void addSidechainWires (Writer& w, const Node& device, int numInputs)
{
    static constexpr int one[][2]   = { { 0, 0 }, { 1, 0 } };
    static constexpr int two[][2]   = { { 0, 0 }, { 1, 0 }, { 2, 1 }, { 3, 1 } };
    static constexpr int three[][2] = { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 2 } };
    static constexpr int more[][2]  = { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 } };

    const auto wire = [&] (int src, int dst)
    {
        const auto device_ = device.path();

        if (auto* d = now (w, device_))
            if (auto* list = d->firstChild ("SIDECHAINCONNECTIONS"))
                for (size_t i = 0; i < list->numChildren(); ++i)
                    if (auto& c = list->child (i); c.hasType ("SIDECHAINCONNECTION")
                         && Values::getInt (c, "srcChan", 0) == src && Values::getInt (c, "dstChan", 0) == dst)
                        return;

        auto* d = now (w, device_);

        if (d == nullptr)
            return;

        const auto list = childPath (w, *d, "SIDECHAINCONNECTIONS");

        if (auto* l = now (w, list))
        {
            auto c = std::make_shared<Node> ("SIDECHAINCONNECTION");
            c->set ("srcChan", std::to_string (src));
            c->set ("dstChan", std::to_string (dst));
            w.apply (Op::insert (list, l->numChildren(), std::move (c)));
        }
    };

    auto each = [&] (const auto& pairs) { for (auto& p : pairs) wire (p[0], p[1]); };

    if (numInputs == 1)         each (one);
    else if (numInputs == 2)    each (two);
    else if (numInputs == 3)    each (three);
    else                        each (more);
}

//==============================================================================
bool isModulator (const Node& n) noexcept
{
    for (auto* type : { "LFO", "BREAKPOINTOSCILLATOR", "STEP", "ENVELOPEFOLLOWER", "RANDOM", "MIDITRACKER" })
        if (n.hasType (type))
            return true;

    return false;
}

const Node* insertModulator (Writer& w, const Node& list, std::shared_ptr<const Node> modulator, int index,
                             std::shared_ptr<const void> source)
{
    if (modulator == nullptr || ! isModulator (*modulator))
        return nullptr;

    size_t slot = list.numChildren();
    int n = 0;

    for (size_t i = 0; i < list.numChildren(); ++i)
        if (isModulator (list.child (i)) && n++ == index)
        {
            slot = i;
            break;
        }

    const auto path = list.path();
    auto op = Op::insert (path, slot, std::move (modulator));
    op.source = std::move (source);
    w.apply (op);

    auto* l = now (w, path);
    return l != nullptr && slot < l->numChildren() ? &l->child (slot) : nullptr;
}

std::vector<const Node*> assignmentsOf (const Node& song, std::string_view modulator)
{
    std::vector<const Node*> found;

    song.visit ([&] (const Node& n)
    {
        if (n.parent() != nullptr && n.parent()->hasType ("MODIFIERASSIGNMENTS") && n.get ("source") == modulator)
            found.push_back (&n);
    });

    return found;
}

const Node* assignmentFor (const Node& device, std::string_view modulator, std::string_view control)
{
    if (auto* list = device.firstChild ("MODIFIERASSIGNMENTS"))
        for (size_t i = 0; i < list->numChildren(); ++i)
            if (auto& a = list->child (i); a.get ("source") == modulator && a.get ("paramID") == control)
                return &a;

    return nullptr;
}

const Node* modulate (Writer& w, const Node& device, const Node& modulator, std::string_view control, std::string amount)
{
    const std::string id (modulator.get ("id"));

    if (&device == &modulator || assignmentFor (device, id, control) != nullptr)
        return assignmentFor (device, id, control);

    const auto devicePath = device.path();

    if (device.firstChild ("MODIFIERASSIGNMENTS") == nullptr)
        w.apply (Op::insert (devicePath, device.numChildren(), std::make_shared<Node> ("MODIFIERASSIGNMENTS")));

    auto* d = now (w, devicePath);
    auto* list = d != nullptr ? d->firstChild ("MODIFIERASSIGNMENTS") : nullptr;

    if (list == nullptr)
        return nullptr;

    auto a = std::make_shared<Node> (std::string (modulator.type()));
    a->set ("source", id);
    a->set ("paramID", std::string (control));
    a->set ("value", std::move (amount));

    const auto listPath = list->path();
    w.apply (Op::insert (listPath, list->numChildren(), std::move (a)));

    auto* l = now (w, listPath);
    return l != nullptr && l->numChildren() > 0 ? &l->child (l->numChildren() - 1) : nullptr;
}

void removeModulator (Writer& w, const Node& modulator)
{
    const auto path = modulator.path();
    const std::string id (modulator.get ("id"));

    // (each found again, as taking one out moves the rest along)
    for (;;)
    {
        const auto found = assignmentsOf (w.root(), id);

        if (found.empty())
            break;

        auto* a = found.front();
        w.apply (Op::erase (a->parent()->path(), (size_t) a->parent()->indexOf (*a)));
    }

    if (auto* m = now (w, path); m != nullptr && m->parent() != nullptr)
        w.apply (Op::erase (m->parent()->path(), (size_t) m->parent()->indexOf (*m)));
}

//==============================================================================
void setInputTarget (Writer& w, const Node& inputNode, std::string_view targetId, bool only, std::optional<int> index, Writer::Undo undo)
{
    const auto path = inputNode.path();

    if (only)
    {
        for (auto i = inputNode.numChildren(); i > 0; --i)
            if (auto* input = now (w, path); input != nullptr && input->child (i - 1).hasType ("INPUTDEVICEDESTINATION"))
                w.apply (Op::erase (path, i - 1), undo);
    }
    else
    {
        removeInputTarget (w, inputNode, targetId, undo);
    }

    auto destination = std::make_shared<Node> ("INPUTDEVICEDESTINATION");
    destination->set ("targetID", std::string (targetId));

    if (index.has_value())
        destination->set ("targetIndex", std::to_string (*index));

    if (auto* input = now (w, path))
        w.apply (Op::insert (path, input->numChildren(), std::move (destination)), undo);
}

void removeInputTarget (Writer& w, const Node& inputNode, std::string_view targetId, Writer::Undo undo)
{
    const auto path = inputNode.path();

    for (auto i = inputNode.numChildren(); i > 0; --i)
        if (auto* input = now (w, path))
            if (auto& d = input->child (i - 1); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") == targetId)
                w.apply (Op::erase (path, i - 1), undo);
}

void setInputArmed (Writer& w, const Node& inputNode, std::string_view targetId, bool armed)
{
    const auto path = inputNode.path();

    for (size_t i = 0; i < inputNode.numChildren(); ++i)
        if (auto* input = now (w, path))
            if (auto& d = input->child (i); d.hasType ("INPUTDEVICEDESTINATION") && d.get ("targetID") == targetId)
                setProperty (w, d, "armed", armed ? "1" : "0", Writer::Undo::no);
}

//==============================================================================
void setLoopRange (Writer& w, const Node& transport, double start, double end, double latest)
{
    const auto path = transport.path();
    setProperty (w, transport, "loopPoint1", Values::fromDouble (limit (0.0, latest, start)), Writer::Undo::no);

    if (auto* t = now (w, path))
        setProperty (w, *t, "loopPoint2", Values::fromDouble (limit (0.0, latest, end)), Writer::Undo::no);
}

void setLooping (Writer& w, const Node& transport, bool on)
{
    const auto path = transport.path();

    if (on)
        setProperty (w, transport, "recordPunchInOut", "0", Writer::Undo::no);

    if (auto* t = now (w, path))
        setProperty (w, *t, "looping", on ? "1" : "0", Writer::Undo::no);
}

LoopBrace loopBraceOf (const Node& song)
{
    LoopBrace b;

    if (auto* t = song.firstChild ("TRANSPORT"))
    {
        const auto a = Values::getDouble (*t, "loopPoint1", 0.0), z = Values::getDouble (*t, "loopPoint2", 0.0);
        b.looping = Values::getBool (*t, "looping", false);
        b.punching = Values::getBool (*t, "recordPunchInOut", false);
        b.start = std::min (a, z);
        b.end = std::max (a, z);
    }

    return b;
}

bool snapsOf (const Node& song)
{
    if (auto* t = song.firstChild ("TRANSPORT"))
        return Values::getBool (*t, "snapToTimecode", true);

    return true;
}

double putPositionOf (const Node& song)
{
    if (auto* t = song.firstChild ("TRANSPORT"))
        return Values::getDouble (*t, "position", 0.0);

    return 0.0;
}

void setPutPosition (Writer& w, const Node& transport, double seconds)
{
    setProperty (w, transport, "position", Values::fromDouble (seconds), Writer::Undo::no);
}

void setPunching (Writer& w, const Node& transport, bool on)
{
    const auto path = transport.path();

    if (on)
        setProperty (w, transport, "looping", "0", Writer::Undo::no);

    if (auto* t = now (w, path))
        setProperty (w, *t, "recordPunchInOut", on ? "1" : "0", Writer::Undo::no);
}

//==============================================================================
namespace
{
    const Node* warpListOf (const Node& clip) noexcept
    {
        auto* time = clip.firstChild ("WARPTIME");
        return time != nullptr ? time->firstChild ("WARPMARKERS") : nullptr;
    }
}

bool warps (const Node& clip) noexcept
{
    return Values::getBool (clip, "warpTime", false);
}

std::vector<WarpMarker> warpMarkersOf (const Node& clip)
{
    std::vector<WarpMarker> markers;

    if (auto* list = warpListOf (clip))
        for (size_t i = 0; i < list->numChildren(); ++i)
            if (auto& m = list->child (i); m.type() == "WARPMARKER")
                markers.push_back ({ Values::getDouble (m, "sourceTime", 0.0), Values::getDouble (m, "warpTime", 0.0) });

    return markers;
}

double warpEndOf (const Node& clip) noexcept
{
    auto* time = clip.firstChild ("WARPTIME");
    return time != nullptr ? Values::getDouble (*time, "warpEndMarkerTime", 0.0) : 0.0;
}

namespace
{
    /** A place on one side mapped to the other, as the engine plays a warped clip: between two
        markers stretched to fit, before the first and after the last as it is. */
    template <typename From, typename To>
    double mapWarp (const std::vector<WarpMarker>& markers, double t, From from, To to) noexcept
    {
        if (markers.empty())
            return t;

        const auto& first = markers.front();
        const auto& last = markers.back();

        if (t <= from (first))  return to (first) + (t - from (first));
        if (t >= from (last))   return to (last) + (t - from (last));

        size_t i = 1;
        while (i < markers.size() && from (markers[i]) < t)
            ++i;

        const auto& a = markers[i - 1];
        const auto& b = markers[i];
        const auto length = from (b) - from (a);

        return length > 0.0 ? to (a) + (to (b) - to (a)) * ((t - from (a)) / length) : to (a);
    }
}

double warpedOf (const std::vector<WarpMarker>& markers, double source) noexcept
{
    return mapWarp (markers, source, [] (const WarpMarker& m) { return m.source; }, [] (const WarpMarker& m) { return m.warped; });
}

double sourceOf (const std::vector<WarpMarker>& markers, double warped) noexcept
{
    return mapWarp (markers, warped, [] (const WarpMarker& m) { return m.warped; }, [] (const WarpMarker& m) { return m.source; });
}

void ensureWarpMarkers (Writer& w, const Node& clip, double fileSeconds)
{
    if (auto* list = warpListOf (clip); list != nullptr && list->numChildren() > 0)
        return;

    const auto path = clip.path();

    if (clip.firstChild ("WARPTIME") == nullptr)
        w.apply (Op::insert (path, clip.numChildren(), std::make_shared<Node> ("WARPTIME")));

    auto* c = now (w, path);
    auto* time = c != nullptr ? c->firstChild ("WARPTIME") : nullptr;

    if (time == nullptr)
        return;

    if (time->firstChild ("WARPMARKERS") == nullptr)
        w.apply (Op::insert (time->path(), time->numChildren(), std::make_shared<Node> ("WARPMARKERS")));

    if (auto* cl = now (w, path))
    {
        insertWarpMarker (w, *cl, { 0.0, 0.0 });

        if (auto* again = now (w, path))
            insertWarpMarker (w, *again, { fileSeconds, fileSeconds });
    }

    if (fileSeconds > 0.0)
        if (auto* cl = now (w, path))
            if (auto* t = cl->firstChild ("WARPTIME"))
                setProperty (w, *t, "warpEndMarkerTime", Values::fromDouble (fileSeconds));
}

void setWarps (Writer& w, const Node& clip, bool on, double fileSeconds)
{
    // Its markers first, so whatever follows the switch finds them there
    const auto path = clip.path();

    if (on)
        ensureWarpMarkers (w, clip, fileSeconds);

    if (auto* c = now (w, path))
        setProperty (w, *c, "warpTime", on ? "1" : "0");
}

int insertWarpMarker (Writer& w, const Node& clip, WarpMarker marker)
{
    auto* list = warpListOf (clip);

    if (list == nullptr)
        return -1;

    size_t index = 0;
    const auto markers = warpMarkersOf (clip);

    while (index < markers.size() && markers[index].warped < marker.warped)
        ++index;

    auto m = std::make_shared<Node> ("WARPMARKER");
    m->set ("sourceTime", Values::fromDouble (marker.source));
    m->set ("warpTime", Values::fromDouble (marker.warped));
    w.apply (Op::insert (list->path(), index, std::move (m)));
    return (int) index;
}

double moveWarpMarker (Writer& w, const Node& clip, int index, double warped)
{
    auto* list = warpListOf (clip);
    const auto markers = warpMarkersOf (clip);

    if (list == nullptr || index < 0 || (size_t) index >= markers.size())
        return warped;

    const auto i = (size_t) index;

    if (i > 0)
    {
        const auto& a = markers[i - 1];
        const auto sourceLength = markers[i].source - a.source;
        const auto ratio = (warped - a.warped) / sourceLength;

        if (ratio < 0.10001)        warped = a.warped + sourceLength * 0.10001;
        else if (ratio > 19.9999)   warped = a.warped + sourceLength * 19.9999;
    }

    if (i + 1 < markers.size())
    {
        const auto& b = markers[i + 1];
        const auto sourceLength = b.source - markers[i].source;
        const auto ratio = (b.warped - warped) / sourceLength;

        if (ratio < 0.10001)        warped = b.warped - sourceLength * 0.10001;
        else if (ratio > 19.9999)   warped = b.warped - sourceLength * 19.9999;
    }

    // Nothing lands before the clip's start (the last marker may go past the file's end: that
    // stretches the end of it longer)
    if (warped < 0.0)
        warped = 0.0;

    setProperty (w, list->child (i), "warpTime", Values::fromDouble (warped));
    return warped;
}

void removeWarpMarker (Writer& w, const Node& clip, int index)
{
    auto* list = warpListOf (clip);
    const auto markers = warpMarkersOf (clip);

    if (list == nullptr || index < 0 || (size_t) index >= markers.size())
        return;

    if (index == 0 || (size_t) index + 1 == markers.size())
        moveWarpMarker (w, clip, index, markers[(size_t) index].source);
    else
        w.apply (Op::erase (list->path(), (size_t) index));
}

//==============================================================================
std::vector<const Node*> slotsOf (const Node& track)
{
    std::vector<const Node*> slots;

    if (auto* list = track.firstChild ("CLIPSLOTS"))
        for (size_t i = 0; i < list->numChildren(); ++i)
            if (list->child (i).hasType ("CLIPSLOT"))
                slots.push_back (&list->child (i));

    return slots;
}

const Node* clipInSlot (const Node& slot) noexcept
{
    for (size_t i = 0; i < slot.numChildren(); ++i)
        if (Clip::isClip (slot.child (i)))
            return &slot.child (i);

    return nullptr;
}

std::vector<const Node*> scenesOf (const Node& edit)
{
    std::vector<const Node*> scenes;

    if (auto* list = edit.firstChild ("SCENES"))
        for (size_t i = 0; i < list->numChildren(); ++i)
            if (list->child (i).hasType ("SCENE"))
                scenes.push_back (&list->child (i));

    return scenes;
}

const Node* slotWithId (const Node& edit, uint64_t id)
{
    const Node* found = nullptr;
    const auto text = std::to_string (id);

    edit.visit ([&] (const Node& n)
    {
        if (found == nullptr && n.hasType ("CLIPSLOT") && n.get ("id") == text)
            found = &n;
    });

    return found;
}

void ensureSlots (Writer& w, const Node& track, size_t count, Writer::Undo undo)
{
    const auto path = track.path();

    if (track.firstChild ("CLIPSLOTS") == nullptr)
        w.apply (Op::insert (path, track.numChildren(), std::make_shared<Node> ("CLIPSLOTS")), undo);

    for (;;)
    {
        auto* t = now (w, path);
        auto* list = t != nullptr ? t->firstChild ("CLIPSLOTS") : nullptr;

        if (list == nullptr || slotsOf (*t).size() >= count)
            return;

        auto slot = std::make_shared<Node> ("CLIPSLOT");
        slot->set ("id", std::to_string (w.newItemId()));
        w.apply (Op::insert (list->path(), list->numChildren(), std::move (slot)), undo);
    }
}

void ensureScenes (Writer& w, const Node& edit, size_t count, Writer::Undo undo)
{
    const auto path = edit.path();

    if (edit.firstChild ("SCENES") == nullptr)
        w.apply (Op::insert (path, edit.numChildren(), std::make_shared<Node> ("SCENES")), undo);

    for (;;)
    {
        auto* e = now (w, path);
        auto* list = e != nullptr ? e->firstChild ("SCENES") : nullptr;

        if (list == nullptr || scenesOf (*e).size() >= count)
            break;

        w.apply (Op::insert (list->path(), list->numChildren(), std::make_shared<Node> ("SCENE")), undo);
    }

    // Every track a slot for each scene (found again each time: adding moves nothing, but the
    // song a writer holds may be a new one after each change)
    std::vector<std::vector<size_t>> tracks;

    if (auto* e = now (w, path))
    {
        const auto total = scenesOf (*e).size();
        count = total > count ? total : count;

        e->visit ([&] (const Node& n)
        {
            if (n.hasType ("TRACK"))
                tracks.push_back (n.path());
        });
    }

    for (auto& t : tracks)
        if (auto* track = now (w, t))
            ensureSlots (w, *track, count, undo);
}

} // namespace elsewhere::engine::song
