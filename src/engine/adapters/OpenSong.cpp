// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "OpenSong.h"
#include "EditSongWriter.h"
#include "SongState.h"
#include "SongTempo.h"
#include "EditTransport.h"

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

        clipIndex.clear();

        for (auto& t : song::tracksOf (root()))
            if (auto k = t.kind(); k == song::Track::Kind::audio || k == song::Track::Kind::folder || k == song::Track::Kind::master)
                trackIndex[idOf (t.node)] = &t.node;

        root().visit ([this] (const Node& n)
        {
            if (song::Clip::isClip (n))
                clipIndex[song::Clip { n }.id()] = &n;
        });

        indexValid = true;
    }

    auto it = trackIndex.find (id);
    return it != trackIndex.end() ? it->second : nullptr;
}

const Node* OpenSong::clip (uint64_t id) const
{
    track (0);  // (brings the index up to date)
    auto it = clipIndex.find (id);
    return it != clipIndex.end() ? it->second : nullptr;
}

const Node* OpenSong::trackOf (const Node& clip)
{
    for (auto* p = clip.parent(); p != nullptr; p = p->parent())
        if (song::Track::isTrack (*p))
            return p;

    return nullptr;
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

SongTransport& OpenSong::transport() const
{
    return transportOf (edit);
}

double OpenSong::lengthSeconds() const
{
    double end = 0.0;

    // Every track's clips, the markers' and chords' too, as Tracktion measured it
    root().visit ([&] (const Node& n)
    {
        if (song::Track::isTrack (n))
            for (auto* c : song::Track { n }.clips())
                end = std::max (end, song::Clip { *c }.endSeconds());
    });

    return end;
}

std::shared_ptr<const TempoMap> OpenSong::tempo() const
{
    return tempoOf (edit);
}

void OpenSong::newStep (const juce::String& undoName)
{
    edit.getUndoManager().beginNewTransaction (undoName);
}

te::Track* OpenSong::tracktionTrack (uint64_t id) const
{
    return te::findTrackForID (edit, te::EditItemID::fromRawID (id));
}

te::Clip* OpenSong::tracktionClip (uint64_t id) const
{
    return te::findClipForID (edit, te::EditItemID::fromRawID (id));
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
    // Tracks and clips are found again only when they may have come, gone or moved (or an id
    // changed): not for what changes inside a clip (its notes), which is most changes
    if (op.kind == Op::Kind::set || op.kind == Op::Kind::remove)
    {
        if (op.name == "id")
            indexValid = false;
    }
    else if (indexValid)
    {
        bool insideAClip = false;

        for (auto* p = root().at (op.path); p != nullptr && ! insideAClip; p = p->parent())
            insideAClip = song::Clip::isClip (*p);

        if (! insideAClip)
            indexValid = false;
    }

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
