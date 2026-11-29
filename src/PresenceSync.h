// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Collab.h"
#include "Live.h"
#include "EditViewState.h"
#include "ViewLayout.h"

namespace elsewhere
{
//==============================================================================
/**
    Being in a shared project together, many times a second: where everyone is (their view,
    scroll, open clip and mouse pointer) goes over the live connection, and comes back as their
    pointers on your screen (CollabPresence draws them).

    Follow someone and your view goes where theirs does: the same view, the same stretch of the
    song, the same clip open. It's for showing someone around: the person learning follows the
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
        the arrangement or a piano roll. */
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

        o->setProperty ("w", p.where == EditViewState::Pointer::Where::arrangement ? "arr" : "piano");
        o->setProperty ("b", p.beat);
        o->setProperty ("t", p.track.toVar());

        if (p.where == EditViewState::Pointer::Where::arrangement)
            o->setProperty ("y", p.yInTrack);
        else
        {
            o->setProperty ("n", p.pitch);
            o->setProperty ("c", p.clip.toVar());
        }

        return juce::var (o.get());
    }

    static EditViewState::Pointer pointerFrom (const juce::var& v)
    {
        EditViewState::Pointer p;
        auto w = v["w"].toString();

        if (w == "arr")         p.where = EditViewState::Pointer::Where::arrangement;
        else if (w == "piano")  p.where = EditViewState::Pointer::Where::pianoRoll;
        else                    return p;

        p.beat = (double) v["b"];
        p.track = te::EditItemID::fromVar (v["t"]);
        p.yInTrack = (float) (double) v["y"];
        p.pitch = (float) (double) v["n"];
        p.clip = te::EditItemID::fromVar (v["c"]);
        return p;
    }

private:
    EditViewState& viewState;
    Collab::Session& collab;
    Live::Session& live;
    Hooks hooks;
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

        if (auto* c = viewState.getSelectedClip())
            o->setProperty ("clip", c->itemID.toVar());

        if (auto p = toVar (viewState.localPointer); ! p.isVoid())
            o->setProperty ("pointer", p);

        return juce::var (o.get());
    }

    void sendPresence (bool force)
    {
        collab.activity = makeActivity();
        collab.focusedTrack = viewState.focusedTrack != nullptr ? viewState.focusedTrack->itemID : te::EditItemID();

        if (live.getNumConnected() == 0)
            return;

        // Only when something changed, and once a second anyway (so they know we're here)
        auto summary = juce::JSON::toString (collab.activity, true) + collab.focusedTrack.toString()
                        + (viewState.edit.getTransport().isPlaying() ? "p" : "");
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

        sendPresence (false);
        readOthers();
        applyFollowing();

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
            signature << c.userId << c.name << c.colour.toString() << c.focusedTrack.toString() << ";";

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
        auto clipId = te::EditItemID::fromVar (activity["clip"]);
        auto detail = (EditViewState::DetailMode) juce::jlimit (0, 3, (int) activity["detail"]);

        if (clipId.isValid())
        {
            if (auto* clip = te::findClipForID (viewState.edit, clipId); clip != nullptr && viewState.getSelectedClip() != clip)
            {
                viewState.selectionManager.selectOnly (clip);
                changed = true;
            }
        }

        if (detail != viewState.detailMode && detail != EditViewState::DetailMode::live)
        {
            viewState.detailMode = detail;
            changed = true;
        }

        if (changed)
            viewState.sendChangeMessage();
    }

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
