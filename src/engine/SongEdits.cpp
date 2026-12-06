// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongEdits.h"
#include "Song.h"
#include "Values.h"
#include "Collaboration.h"

#include <algorithm>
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

const Node* moveTrack (Writer& w, const Node& track, const Node* folder, const Node* preceding)
{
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

void removeDevice (Writer& w, const Node& device)
{
    if (auto* parent = device.parent())
        w.apply (Op::erase (parent->path(), (size_t) parent->indexOf (device)));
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

} // namespace elsewhere::engine::song
