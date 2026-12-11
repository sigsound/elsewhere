// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "OpenSong.h"
#include "EditSongWriter.h"
#include "SongState.h"

namespace elsewhere::engine
{
OpenSong::OpenSong (te::Edit& e, EditSelection& s) : edit (e), selected (s)
{
    listenedTo = &songTreeOf (edit);
    listenedTo->addListener (this);
}

OpenSong::~OpenSong()
{
    if (listenedTo != nullptr)
        listenedTo->removeListener (this);
}

const Node& OpenSong::root() const
{
    return songOf (edit);
}

std::vector<const Node*> OpenSong::tracks() const
{
    std::vector<const Node*> found;

    for (auto& t : song::tracksOf (root()))
        if (auto k = t.kind(); k == song::Track::Kind::audio || k == song::Track::Kind::folder)
            found.push_back (&t.node);

    return found;
}

const Node* OpenSong::track (uint64_t id) const
{
    if (! indexValid)
    {
        trackIndex.clear();

        for (auto& t : song::tracksOf (root()))
            if (auto k = t.kind(); k == song::Track::Kind::audio || k == song::Track::Kind::folder || k == song::Track::Kind::master)
                trackIndex[idOf (t.node)] = &t.node;

        indexValid = true;
    }

    auto it = trackIndex.find (id);
    return it != trackIndex.end() ? it->second : nullptr;
}

const Node* OpenSong::master() const
{
    for (auto& t : song::tracksOf (root()))
        if (t.kind() == song::Track::Kind::master)
            return &t.node;

    return nullptr;
}

int OpenSong::depthOf (const Node& track)
{
    int depth = 0;

    for (auto* p = song::Track { track }.folder(); p != nullptr; p = song::Track { *p }.folder())
        ++depth;

    return depth;
}

void OpenSong::change (const juce::String& undoName, const std::function<void (song::Writer&)>& f)
{
    if (undoName.isNotEmpty())
        edit.getUndoManager().beginNewTransaction (undoName);

    EditSongWriter w (edit);
    f (w);
}

te::Track* OpenSong::tracktionTrack (uint64_t id) const
{
    return te::findTrackForID (edit, te::EditItemID::fromRawID (id));
}

//==============================================================================
void OpenSong::addListener (Listener* l)
{
    if (l != nullptr && std::find (listeners.begin(), listeners.end(), l) == listeners.end())
        listeners.push_back (l);
}

void OpenSong::removeListener (Listener* l)
{
    std::erase (listeners, l);
}

void OpenSong::changed (const Tree&, const Op& op)
{
    // Nodes are made and let go of only as children come and go (or an id changes)
    if (op.kind != Op::Kind::set && op.kind != Op::Kind::remove)
        indexValid = false;
    else if (op.name == "id")
        indexValid = false;

    for (auto* l : std::vector<Listener*> (listeners))
        if (std::find (listeners.begin(), listeners.end(), l) != listeners.end())
            l->songChanged (op);
}

void OpenSong::reset (const Tree&)
{
    indexValid = false;

    for (auto* l : std::vector<Listener*> (listeners))
        if (std::find (listeners.begin(), listeners.end(), l) != listeners.end())
            l->songReset();
}

} // namespace elsewhere::engine
