// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Collab.h"
#include "Live.h"
#include "EditViewState.h"
#include "ViewLayout.h"
#include "CollabPresence.h"

namespace elsewhere
{
//==============================================================================
/**
    Being in a shared project together, many times a second: where everyone is (their view,
    scroll, open clip and mouse pointer) goes over the live connection, and comes back as their
    pointers on your screen (CollabPresence draws them).

    Follow someone and your view goes where theirs does: the same view, the same stretch of the
    song, the same clip open. Their playback too: when they play, so do you, from where they are. It's for showing someone around: the person learning follows the
    person showing, who can also bring everyone to where they are. Doing anything yourself (a
    click, a scroll) stops following.

    Pointing (P) puts a ring where your pointer is, on everyone's screen.
*/
class PresenceSync : private juce::Timer,
                     private juce::MouseListener
{
public:
    struct Hooks
    {
        std::function<ViewLayout::MainView()> getView;
        std::function<void (ViewLayout::MainView)> setView;
        std::function<void (const juce::String& text)> showStatus;          // a short note in the transport bar
        juce::Component* root = nullptr;                                    // clicks in here stop following...
        juce::Component* except = nullptr;                                  // ...except in here (the chips)
    };

    /** The parts of the window a pointer can be over, by name, for pointers that aren't over
        the tracks or a piano roll. The same names on every computer. */
    void setRegions (std::vector<std::pair<juce::String, juce::Component*>> r)   { regions = std::move (r); }

    /** The component for a region name (see Hooks::regions), if it's showing. */
    juce::Component* findRegion (const juce::String& name) const
    {
        for (auto& [n, c] : regions)
            if (n == name && c != nullptr && c->isShowing())
                return c;

        return nullptr;
    }

    PresenceSync (EditViewState& vs, Collab::Session& c, Live::Session& l, Hooks h)
        : viewState (vs), collab (c), live (l), hooks (std::move (h))
    {
        if (hooks.root != nullptr)
            hooks.root->addMouseListener (this, true);

        startTimerHz (15);
    }

    ~PresenceSync() override
    {
        if (hooks.root != nullptr)
            hooks.root->removeMouseListener (this);
    }

    /** Who's in the project, for the transport bar's chips (called when it changes). */
    std::function<void (const std::vector<EditViewState::Collaborator>&, const juce::String& following)> onPeopleChanged;

    //==============================================================================
    void follow (const juce::String& userId)
    {
        viewState.followingUserId = userId;
        lastApplied = juce::var();
        theyWerePlaying = false;        // if they're playing already, we join in
        startedByFollowing = false;
        notifyPeople();

        if (auto* p = find (userId))
            if (hooks.showStatus)
                hooks.showStatus ("Following " + p->name + ". Click anywhere to stop");
    }

    void stopFollowing()
    {
        if (viewState.followingUserId.isEmpty())
            return;

        viewState.followingUserId = {};
        notifyPeople();

        if (hooks.showStatus)
            hooks.showStatus ({});
    }

    bool isFollowing() const    { return viewState.followingUserId.isNotEmpty(); }

    /** (Screenshots) leave the collaborators, pings and following as they've been set up by hand. */
    bool staged = false;

    /** Brings everyone to where you are: they all start following you. */
    void bringEveryoneHere()
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("kind", "summon");
        live.sendEvent (juce::var (o.get()));
        sendPresence (true);
    }

    /** P: a ring where your pointer is, on everyone's screen (yours too). False if it isn't over
        the window. */
    bool point()
    {
        auto& p = viewState.localPointer;

        if (p.where == EditViewState::Pointer::Where::none)
            return false;

        addPing (collab.getIdentity().name, collab.getIdentity().colour, p);

        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("kind", "point");
        o->setProperty ("at", toVar (p));
        live.sendEvent (juce::var (o.get()));
        return true;
    }

    /** An event from someone (Live::Session::onEvent). */
    void handleEvent (const juce::String& fromUserId, const juce::var& e)
    {
        auto* from = find (fromUserId);
        auto kind = e["kind"].toString();

        if (kind == "point")
        {
            addPing (from != nullptr ? from->name : juce::String(), from != nullptr ? from->colour : juce::Colours::grey, pointerFrom (e["at"]));
        }
        else if (kind == "summon" && fromUserId != viewState.followingUserId)
        {
            follow (fromUserId);
        }
    }

    //==============================================================================
    static juce::var toVar (const EditViewState::Pointer& p)
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();

        if (p.where == EditViewState::Pointer::Where::none)
            return {};

        if (p.where == EditViewState::Pointer::Where::window)
        {
            o->setProperty ("w", "win");
            o->setProperty ("r", p.region);
            o->setProperty ("x", p.fx);
            o->setProperty ("y", p.fy);
            return juce::var (o.get());
        }

        o->setProperty ("w", p.where == EditViewState::Pointer::Where::arrangement ? "arr" : "piano");
        o->setProperty ("b", p.beat);
        o->setProperty ("t", juce::String ((juce::int64) p.track));

        if (p.where == EditViewState::Pointer::Where::arrangement)
            o->setProperty ("y", p.yInTrack);
        else
        {
            o->setProperty ("n", p.pitch);
            o->setProperty ("c", juce::String ((juce::int64) p.clip));
        }

        return juce::var (o.get());
    }

    static EditViewState::Pointer pointerFrom (const juce::var& v)
    {
        EditViewState::Pointer p;
        auto w = v["w"].toString();

        if (w == "arr")         p.where = EditViewState::Pointer::Where::arrangement;
        else if (w == "piano")  p.where = EditViewState::Pointer::Where::pianoRoll;
        else if (w == "win")
        {
            p.where = EditViewState::Pointer::Where::window;
            p.region = v["r"].toString();
            p.fx = (float) (double) v["x"];
            p.fy = (float) (double) v["y"];
            return p;
        }
        else                    return p;

        p.beat = (double) v["b"];
        p.track = (uint64_t) v["t"].toString().getLargeIntValue();
        p.yInTrack = (float) (double) v["y"];
        p.pitch = (float) (double) v["n"];
        p.clip = (uint64_t) v["c"].toString().getLargeIntValue();
        return p;
    }

private:
    EditViewState& viewState;
    Collab::Session& collab;
    Live::Session& live;
    Hooks hooks;
    std::vector<std::pair<juce::String, juce::Component*>> regions;
    juce::String lastSent, lastPeople;
    juce::uint32 lastSentMs = 0;
    juce::var lastApplied;

    const EditViewState::Collaborator* find (const juce::String& userId) const
    {
        for (auto& c : viewState.collaborators)
            if (c.userId == userId)
                return &c;

        return nullptr;
    }

    void addPing (const juce::String& name, juce::Colour colour, const EditViewState::Pointer& at)
    {
        if (at.where == EditViewState::Pointer::Where::none)
            return;

        viewState.pings.push_back ({ name, colour, at, juce::Time::getMillisecondCounter() });
    }

    //==============================================================================
    /** What we're looking at, for the others (and for following). */
    juce::var makeActivity() const
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();

        if (hooks.getView)
            o->setProperty ("view", ViewLayout::getName (hooks.getView()));

        o->setProperty ("start", viewState.viewStartBeat);
        o->setProperty ("ppb", viewState.pixelsPerBeat);
        o->setProperty ("detail", (int) viewState.detailMode);

        if (auto clips = viewState.selectionManager.getSelection().ofKind (engine::Selection::Kind::clip); ! clips.empty())
            o->setProperty ("clip", juce::String ((juce::int64) clips.front().id));

        if (auto p = toVar (viewState.localPointer); ! p.isVoid())
            o->setProperty ("pointer", p);

        return juce::var (o.get());
    }

    void sendPresence (bool force)
    {
        collab.activity = makeActivity();
        collab.focusedTrack = viewState.focusedTrackId();

        if (live.getNumConnected() == 0)
            return;

        // Only when something changed, and once a second anyway (so they know we're here)
        // (The playhead too while stopped, so moving it shows straight away; while playing it moves
        // all the time, and the others work out where it's got to)
        Playback transport (viewState.edit);
        auto summary = juce::JSON::toString (collab.activity, true) + juce::String ((juce::int64) collab.focusedTrack)
                        + (transport.isPlaying() ? juce::String ("p") : juce::String (transport.getPosition().inSeconds(), 3))
                        + (transport.isRecording() ? "r" : "");
        auto now = juce::Time::getMillisecondCounter();

        if (! force && summary == lastSent && now - lastSentMs < 1000)
            return;

        lastSent = summary;
        lastSentMs = now;
        live.sendPresence (collab.makePresence());
    }

    void timerCallback() override
    {
        if (staged)
            return;

        trackWindowPointer();
        sendPresence (false);
        readOthers();
        applyFollowing();
        followPlayback();

        // Pings that have faded out
        viewState.pings.erase (std::remove_if (viewState.pings.begin(), viewState.pings.end(),
                                               [] (auto& p) { return p.age() >= 1.0f; }), viewState.pings.end());
    }

    void readOthers()
    {
        std::vector<EditViewState::Collaborator> people;
        auto now = juce::Time::getCurrentTime();

        for (auto& p : collab.getOthersOnline())
        {
            EditViewState::Collaborator c { p.name, p.colour, p.focusedTrack, p.userId, {} };

            // A pointer is only worth showing while it's fresh (from the connection, not a
            // presence file that synced a while ago)
            if (now - p.lastSeen < juce::RelativeTime::seconds (3.0))
                c.pointer = pointerFrom (p.activity["pointer"]);

            people.push_back (c);
        }

        // Track focus and names change the layout; pointers only need the overlays (they poll)
        juce::String signature;
        for (auto& c : people)
            signature << c.userId << c.name << c.colour.toString() << juce::String ((juce::int64) c.focusedTrack) << ";";

        viewState.collaborators = std::move (people);

        if (isFollowing() && find (viewState.followingUserId) == nullptr)
            stopFollowing();    // they left

        if (signature != lastPeople)
        {
            lastPeople = signature;
            viewState.sendChangeMessage();
            notifyPeople();
        }
    }

    void notifyPeople()
    {
        if (onPeopleChanged)
            onPeopleChanged (viewState.collaborators, viewState.followingUserId);
    }

    /** Takes our view to where theirs is. */
    void applyFollowing()
    {
        if (! isFollowing())
            return;

        juce::var activity;

        for (auto& p : collab.getOthersOnline())
            if (p.userId == viewState.followingUserId)
                activity = p.activity;

        if (! activity.isObject() || juce::JSON::toString (activity, true) == juce::JSON::toString (lastApplied, true))
            return;

        lastApplied = activity;
        bool changed = false;

        if (hooks.getView && hooks.setView)
        {
            auto name = activity["view"].toString();

            for (auto v : { ViewLayout::MainView::arrangement, ViewLayout::MainView::session, ViewLayout::MainView::mixer })
                if (ViewLayout::getName (v) == name && hooks.getView() != v)
                    hooks.setView (v);
        }

        auto start = (double) activity["start"], ppb = (double) activity["ppb"];

        if (ppb > 0.0 && (! juce::approximatelyEqual (start, viewState.viewStartBeat) || ! juce::approximatelyEqual (ppb, viewState.pixelsPerBeat)))
        {
            viewState.viewStartBeat = juce::jmax (0.0, start);
            viewState.pixelsPerBeat = juce::jlimit (1.0, 800.0, ppb);
            changed = true;
        }

        // The clip they have open, in the same panel
        const auto clipId = (uint64_t) activity["clip"].toString().getLargeIntValue();
        auto detail = (EditViewState::DetailMode) juce::jlimit (0, 3, (int) activity["detail"]);
        auto& selection = viewState.selectionManager.getSelection();
        const engine::Selection::Item theirs { engine::Selection::Kind::clip, clipId };

        if (clipId != 0 && viewState.song().clip (clipId) != nullptr
             && (selection.ofKind (engine::Selection::Kind::clip).empty() || ! (selection.ofKind (engine::Selection::Kind::clip).front() == theirs)))
        {
            selection.selectOnly (theirs);
            changed = true;
        }

        if (detail != viewState.detailMode && detail != EditViewState::DetailMode::live)
        {
            viewState.detailMode = detail;
            changed = true;
        }

        if (changed)
            viewState.sendChangeMessage();
    }

    /** Our pointer anywhere in the window the views don't place it themselves (they have it over
        the tracks and a piano roll): by the part of the window it's in. */
    void trackWindowPointer()
    {
        auto& local = viewState.localPointer;

        if (viewState.holdLocalPointer || hooks.root == nullptr
             || (local.where != EditViewState::Pointer::Where::none && local.where != EditViewState::Pointer::Where::window))
            return;

        if (! CollabPresence::mouseIsOver (*hooks.root))
        {
            if (local.where == EditViewState::Pointer::Where::window)
                local = {};

            return;
        }

        auto pos = hooks.root->getMouseXYRelative();
        juce::String name = "window";
        auto area = hooks.root->getLocalBounds();

        for (auto& [n, c] : regions)
        {
            if (c != nullptr && c->isShowing())
            {
                auto r = hooks.root->getLocalArea (c->getParentComponent(), c->getBounds());

                if (r.contains (pos))
                {
                    name = n;
                    area = r;
                    break;
                }
            }
        }

        local = {};
        local.where = EditViewState::Pointer::Where::window;
        local.region = name;
        local.fx = (float) (pos.x - area.getX()) / (float) juce::jmax (1, area.getWidth());
        local.fy = (float) (pos.y - area.getY()) / (float) juce::jmax (1, area.getHeight());
    }

    /** Plays and stops with them, from where they are. Stopping yourself while they play leaves
        you stopped until they start again. */
    void followPlayback()
    {
        Playback transport (viewState.edit);

        if (! isFollowing() || transport.isRecording())
        {
            startedByFollowing = false;
            return;
        }

        auto now = juce::Time::getCurrentTime();

        for (auto& p : collab.getOthersOnline())
        {
            if (p.userId != viewState.followingUserId || now - p.lastSeen > juce::RelativeTime::seconds (3.0))
                continue;

            // Where they are now: where they said, plus the time since (wrapped round the loop)
            auto theirs = p.playheadSeconds;

            if (p.playing)
            {
                theirs += juce::jlimit (0.0, 2.0, (now - p.lastSeen).inSeconds());
                auto loop = transport.getLoopRange();

                if (transport.isLooping() && loop.getLength() > te::TimeDuration::fromSeconds (0.1) && theirs > loop.getEnd().inSeconds())
                    theirs = loop.getStart().inSeconds() + std::fmod (theirs - loop.getStart().inSeconds(), loop.getLength().inSeconds());
            }

            auto ours = transport.getPosition().inSeconds();

            if (p.playing && ! theyWerePlaying && ! transport.isPlaying())
            {
                transport.setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, theirs)));
                transport.play();
                startedByFollowing = true;
            }
            else if (p.playing && transport.isPlaying())
            {
                // Keep up with them (after a jump, or if we've drifted)
                auto msNow = juce::Time::getMillisecondCounter();

                if (std::abs (ours - theirs) > 0.5 && msNow - lastResyncMs > 1500)
                {
                    transport.setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, theirs)));
                    lastResyncMs = msNow;
                }
            }
            else if (! p.playing && theyWerePlaying && transport.isPlaying() && startedByFollowing)
            {
                transport.stop();
                startedByFollowing = false;
            }
            else if (! p.playing && ! transport.isPlaying() && std::abs (ours - theirs) > 0.01)
            {
                transport.setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, theirs)));
            }

            if (! transport.isPlaying())
                startedByFollowing = false;

            theyWerePlaying = p.playing;
            return;
        }
    }

    bool theyWerePlaying = false, startedByFollowing = false;
    juce::uint32 lastResyncMs = 0;

    //==============================================================================
    // Doing anything yourself stops following
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (isFollowing() && ! (hooks.except != nullptr && (e.eventComponent == hooks.except || hooks.except->isParentOf (e.eventComponent))))
            stopFollowing();
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override     { stopFollowing(); }
    void mouseMagnify (const juce::MouseEvent&, float) override                                { stopFollowing(); }
};

} // namespace elsewhere
