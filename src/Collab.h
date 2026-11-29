// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Project.h"

namespace elsewhere
{
//==============================================================================
/**
    Collaboration over a shared folder (Dropbox, iCloud Drive, Google Drive...).

    Instead of two people saving the same .elsewhere file (which makes cloud services create
    "conflicted copies"), every change you make is recorded as a small operation and
    appended to *your own* log file in the project folder:

        My Song Project/Collab/ops/<your-id>.jsonl
        My Song Project/Collab/presence/<your-id>.json

    Each person only ever writes their own files, so the cloud service never sees a
    conflict. Elsewhere reads the other logs as they sync in and applies those operations
    to your open project, so both copies converge while you both work.

    Operations are ValueTree edits (set property / add child / remove child / move child)
    addressed by item IDs, merged with last-writer-wins using Lamport clocks. The same
    operations can later be sent over a network connection for live sessions (Phase 3).
*/
namespace Collab
{
    //==============================================================================
    struct Identity
    {
        juce::String userId, name;
        juce::Colour colour;

        /** The short tag used in file names, e.g. recordings. */
        juce::String getShortTag() const    { return userId.substring (0, 6); }

        static juce::Colour colourFor (const juce::String& userId)
        {
            static const juce::uint32 palette[] = { 0xffff6b6b, 0xff4fb3ff, 0xff9ad64b, 0xffe06cd8, 0xfff3d34a, 0xff4cc9a6, 0xffff9a3c, 0xff8f7cff };
            return juce::Colour (palette[(size_t) (userId.hashCode64() & 0x7fffffff) % std::size (palette)]);
        }

        static Identity load (juce::PropertiesFile& props)
        {
            Identity id;
            id.userId = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_USER_ID", props.getValue ("collabUserId"));

            if (id.userId.isEmpty())
            {
                id.userId = juce::Uuid().toDashedString().removeCharacters ("-").substring (0, 16);
                props.setValue ("collabUserId", id.userId);
            }

            auto defaultName = juce::SystemStats::getFullUserName().upToFirstOccurrenceOf (" ", false, false);
            id.name = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_USER_NAME", props.getValue ("collabName", defaultName));
            id.colour = colourFor (id.userId);
            return id;
        }
    };

    inline const juce::Identifier collabEnabledProp { "elsewhereCollab" };
    inline const juce::Identifier collabClockProp   { "elsewhereCollabClock" };

    inline const juce::Identifier cidProp           { "cid" };   // string IDs for Elsewhere's own items (comments)

    inline bool isEnabled (const te::Edit& edit)    { return (bool) edit.state[collabEnabledProp]; }

    //==============================================================================
    /** What another collaborator is doing: from their presence file, or many times a second
        over the live connection when there is one. */
    struct Presence
    {
        juce::String userId, name;
        juce::Colour colour;
        te::EditItemID focusedTrack;
        double playheadSeconds = 0.0;
        bool playing = false, recording = false;
        juce::Time lastSeen;
        juce::int64 sentAt = 0;     // their clock: newer presence replaces older, whichever way it came

        /** Where they are and what they're pointing at (view, scroll, pointer, open clip): filled in
            and read by the UI (see MainComponent), so Collab doesn't need to know its shape. */
        juce::var activity;

        bool isOnline() const   { return juce::Time::getCurrentTime() - lastSeen < juce::RelativeTime::seconds (30.0); }
    };

    //==============================================================================
    class Session : private juce::ValueTree::Listener,
                    private juce::Timer
    {
    public:
        Session (Project& p, Identity me) : project (p), edit (p.getEdit()), identity (std::move (me))
        {
            if (isEnabled (edit))
                start();
        }

        ~Session() override
        {
            *aliveToken = false;
            stop();
        }

        const Identity& getIdentity() const         { return identity; }
        bool isActive() const                       { return active; }

        /** True while a collaborator's changes are being applied (not a local edit). */
        bool isApplyingRemote() const               { return applyingRemote; }

        /** Turns collaboration on for this project (stored in the project, so it syncs). */
        void enable()
        {
            if (active)
                return;

            edit.state.setProperty (collabEnabledProp, true, nullptr);
            start();
            flush();
            project.save();
        }

        /** Returns the people who have this project open right now. */
        std::vector<Presence> getOthersOnline() const
        {
            std::vector<Presence> result;

            for (auto& [uid, p] : others)
                if (p.isOnline())
                    result.push_back (p);

            return result;
        }

        /** Our own presence details, published to the others. */
        te::EditItemID focusedTrack;
        juce::var activity;

        //==============================================================================
        // The live connection (Live.cpp). While someone is connected, every change goes straight
        // to them as well as into the log: it arrives in well under a second instead of whenever
        // the cloud service syncs. The logs stay the record; the same ops never apply twice.

        /** Called with each batch of our own newly stamped ops (log lines), to send to whoever's connected. */
        std::function<void (const juce::String& lines)> onLocalOps;

        /** How many collaborators are connected: while there are any, changes go out every 50 ms. */
        void setNumConnected (int n)                { numConnected = n; }

        /** Ops another collaborator sent over the connection. Each person's ops apply in order:
            one that comes before an earlier one has arrived waits for it. */
        void receiveOps (const juce::String& lines)
        {
            if (! active)
                return;

            flush();    // ours are stamped first, as when reading the logs
            std::vector<Op> ready;

            for (auto& line : juce::StringArray::fromLines (lines))
            {
                auto json = juce::JSON::parse (line);

                if (! json.isObject())
                    continue;

                Op op { json["u"].toString(), (juce::int64) json["s"], (juce::int64) json["t"], json["o"] };
                lamport = std::max (lamport, op.lamport);

                if (op.user.isEmpty() || op.user == identity.userId || op.seq <= processedSeq[op.user])
                    continue;

                waiting[op.user][op.seq] = std::move (op);
            }

            takeContiguous (ready);
            applyIncoming (ready);
        }

        /** How far we've got with each person's changes (sent when a connection opens). */
        juce::var getProgress() const
        {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();

            for (auto& [user, seq] : processedSeq)
                o->setProperty (juce::Identifier (user), (juce::int64) seq);

            o->setProperty (juce::Identifier (identity.userId), (juce::int64) mySeq);
            return juce::var (o.get());
        }

        /** Our own ops the other side hasn't had yet, given its progress: they may have been
            made before it connected, while its cloud copy of our log is behind. */
        juce::String getOwnOpsAfter (const juce::var& theirProgress)
        {
            flush();
            auto have = (juce::int64) theirProgress.getProperty (juce::Identifier (identity.userId), 0);

            if (have >= mySeq)
                return {};

            juce::String result;

            for (auto& line : juce::StringArray::fromLines (getMyLog().loadFileAsString()))
                if (auto json = juce::JSON::parse (line); json.isObject() && (juce::int64) json["s"] > have)
                    result << line << "\n";

            return result;
        }

        /** Presence sent over the connection (it replaces what the presence file said, if newer). */
        void receivePresence (const juce::String& userId, const juce::var& json)
        {
            if (userId.isEmpty() || userId == identity.userId)
                return;

            updatePresence (userId, json, juce::Time::getCurrentTime());
        }

        /** Our presence, as sent to others. */
        juce::var makePresence() const
        {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty ("name", identity.name);
            o->setProperty ("colour", identity.colour.toString());
            o->setProperty ("track", focusedTrack.toVar());
            o->setProperty ("playhead", edit.getTransport().getPosition().inSeconds());
            o->setProperty ("playing", edit.getTransport().isPlaying());
            o->setProperty ("recording", edit.getTransport().isRecording());
            o->setProperty ("time", juce::Time::currentTimeMillis());

            if (! activity.isVoid())
                o->setProperty ("activity", activity);

            return juce::var (o.get());
        }

        /** Whether we're the one who writes the project file (and its history) right now: of
            everyone here, whoever's user ID sorts first. One writer means a sync service never
            has two versions of it to keep (see Project::save). */
        bool isKeeperOfProjectFile() const
        {
            if (! active)
                return true;

            for (auto& p : getOthersOnline())
                if (p.userId < identity.userId)
                    return false;

            return true;
        }

        /** Called on the message thread after remote changes were applied. */
        std::function<void()> onRemoteChanges;

        /** Writes pending ops and records how far each log has been applied (call before saving). */
        void prepareForSave()
        {
            if (! active)
                return;

            flush();

            juce::DynamicObject::Ptr clock = new juce::DynamicObject();
            for (auto& [uid, seq] : appliedSeq)
                clock->setProperty (juce::Identifier (uid), (juce::int64) seq);

            // Not sent as an op: every user writes their own view of the clock
            juce::ScopedValueSetter<bool> svs (applyingRemote, true);
            edit.state.setProperty (collabClockProp, juce::JSON::toString (juce::var (clock.get()), true), nullptr);
        }

        juce::File getFolder() const        { return project.getFolder().getChildFile ("Collab"); }

        /** Writes our own copy of the project, which only we ever write (see Project::chooseFileToLoad). */
        void writeSnapshot()
        {
            if (! active)
                return;

            auto folder = getFolder().getChildFile ("snapshots");
            folder.createDirectory();

            if (auto xml = edit.state.createXml())
                xml->writeTo (folder.getChildFile (identity.userId + project.getEditFile().getFileExtension()));
        }

        //==============================================================================
        // Exposed for the self-tests
        int getNumPendingRemote() const     { return (int) pendingRemote.size(); }
        void pollNow()                      { readRemoteOps(); retryPending(); }
        void flushNow()                     { flush(); }

    private:
        //==============================================================================
        struct Op
        {
            juce::String user;
            juce::int64 seq = 0, lamport = 0;
            juce::var data;             // { k: "set"|"add"|"remove"|"move", p: path, ... }
            juce::int64 firstTried = 0; // ms, for ops waiting on something that hasn't synced yet
        };

        struct LastWrite { juce::int64 lamport = 0; juce::String user; };

        Project& project;
        te::Edit& edit;
        Identity identity;
        bool active = false, applyingRemote = false;
        std::shared_ptr<bool> aliveToken = std::make_shared<bool> (true);   // for callbacks that outlive us

        juce::int64 lamport = 0, mySeq = 0;
        std::map<juce::String, juce::int64> appliedSeq;       // highest seq applied per user
        std::map<juce::String, juce::int64> readOffsets;      // bytes read per remote log
        std::map<juce::String, LastWrite> lastWrites;         // LWW register per node+property
        std::map<juce::String, juce::var> lastRemoteValues;   // to avoid echoing values we just received
        std::map<juce::String, LastWrite> insertStamps;       // when each item was inserted (for ordering)
        std::map<juce::String, Presence> others;

        juce::Array<juce::var> pendingLocal;
        std::map<int, juce::ValueTree> pendingSubtrees;   // index in pendingLocal -> added subtree
        std::vector<Op> pendingRemote;
        int tick = 0, numConnected = 0;

        // Every op is taken in exactly once and, per person, in order, whether it came from their
        // log or over the connection: processedSeq is how far each person's ops have been taken in
        // (applied, or waiting in pendingRemote for something they refer to); `waiting` holds ops
        // that arrived ahead of an earlier one.
        std::map<juce::String, juce::int64> processedSeq;
        std::map<juce::String, std::map<juce::int64, Op>> waiting;

        /** Moves ops that are next in line (per person) from `waiting` into `ready`. */

        void takeContiguous (std::vector<Op>& ready)
        {
            for (auto& [user, ops] : waiting)
            {
                auto& done = processedSeq[user];

                for (auto it = ops.begin(); it != ops.end();)
                {
                    if (it->first <= done)
                    {
                        it = ops.erase (it);
                    }
                    else if (it->first == done + 1)
                    {
                        done = it->first;
                        ready.push_back (std::move (it->second));
                        it = ops.erase (it);
                    }
                    else
                    {
                        break;   // a gap: the op before it hasn't arrived yet
                    }
                }
            }
        }

        /** Applies ops in causal order across people; any that refer to something that hasn't
            arrived yet wait in pendingRemote. */
        void applyIncoming (std::vector<Op>& incoming)
        {
            if (incoming.empty())
                return;

            std::sort (incoming.begin(), incoming.end(), [] (const Op& a, const Op& b)
            {
                return a.lamport != b.lamport ? a.lamport < b.lamport : a.user < b.user;
            });

            bool anyApplied = false;

            {
                juce::ScopedValueSetter<bool> svs (applyingRemote, true);

                for (auto& op : incoming)
                {
                    if (apply (op))
                    {
                        anyApplied = true;
                        appliedSeq[op.user] = std::max (appliedSeq[op.user], op.seq);
                    }
                    else
                    {
                        // Something it refers to hasn't arrived yet (different files sync at different times)
                        op.firstTried = juce::Time::currentTimeMillis();
                        pendingRemote.push_back (op);
                    }
                }
            }

            if (anyApplied && onRemoteChanges)
                onRemoteChanges();
        }

        //==============================================================================
        juce::File getOpsFolder() const             { return getFolder().getChildFile ("ops"); }
        juce::File getPresenceFolder() const        { return getFolder().getChildFile ("presence"); }
        juce::File getMyLog() const                 { return getOpsFolder().getChildFile (identity.userId + ".jsonl"); }

        void start()
        {
            active = true;
            getOpsFolder().createDirectory();
            getPresenceFolder().createDirectory();

            claimIDRange();

            // Where the saved file is up to, per user
            if (auto clock = juce::JSON::parse (edit.state[collabClockProp].toString()); auto* obj = clock.getDynamicObject())
                for (auto& prop : obj->getProperties())
                    appliedSeq[prop.name.toString()] = (juce::int64) prop.value;

            processedSeq = appliedSeq;

            // Replay everything newer than the saved file, including our own unsaved changes
            readRemoteOps (true);
            retryPending();

            mySeq = std::max (appliedSeq[identity.userId], processedSeq[identity.userId]);

            edit.state.addListener (this);
            startTimer (50);
            writePresence();
        }

        void stop()
        {
            if (! active)
                return;

            flush();
            stopTimer();
            edit.state.removeListener (this);
            getPresenceFolder().getChildFile (identity.userId + ".json").deleteFile();
            active = false;
        }

        /** Each collaborator allocates new item IDs from their own range, so things created
            at the same time on two machines can never get the same ID. */
        void claimIDRange()
        {
            const juce::uint64 slot = 1 + ((juce::uint64) (identity.userId.hashCode64() & 0x7fffffff) % 4000);
            const juce::uint64 base = slot << 40, top = base + (1ull << 40);
            juce::uint64 highest = base;

            for (auto id : te::EditItemID::findAllIDs (edit.state))
                if (id.getRawID() >= base && id.getRawID() < top)
                    highest = std::max (highest, id.getRawID());

            edit.setNextItemIDRaw (highest + 1);
        }

        //==============================================================================
        // Addressing nodes: a path of steps from the edit root. Items with an "id" are
        // found by ID, anything else by its index among siblings of the same type.
        static juce::var stepFor (const juce::ValueTree& node)
        {
            juce::DynamicObject::Ptr step = new juce::DynamicObject();
            step->setProperty ("t", node.getType().toString());

            if (node.hasProperty (te::IDs::id))
            {
                step->setProperty ("id", node[te::IDs::id]);
            }
            else if (node.hasProperty (cidProp))
            {
                step->setProperty ("cid", node[cidProp]);
            }
            else
            {
                auto parent = node.getParent();
                int n = 0;

                for (int i = 0; i < parent.getNumChildren(); ++i)
                {
                    auto c = parent.getChild (i);
                    if (c == node) break;
                    if (c.getType() == node.getType()) ++n;
                }

                step->setProperty ("n", n);
            }

            return juce::var (step.get());
        }

        juce::var pathTo (juce::ValueTree node) const
        {
            juce::Array<juce::var> steps;

            while (node.isValid() && node != edit.state)
            {
                steps.insert (0, stepFor (node));
                node = node.getParent();
            }

            if (node != edit.state)
                return {};   // not part of this edit

            return steps;
        }

        static juce::ValueTree findChild (const juce::ValueTree& parent, const juce::var& step)
        {
            juce::Identifier type (step["t"].toString());

            if (step.hasProperty ("id"))
            {
                auto id = step["id"].toString();

                for (int i = 0; i < parent.getNumChildren(); ++i)
                    if (auto c = parent.getChild (i); c.hasType (type) && c[te::IDs::id].toString() == id)
                        return c;

                return {};
            }

            if (step.hasProperty ("cid"))
            {
                auto cid = step["cid"].toString();

                for (int i = 0; i < parent.getNumChildren(); ++i)
                    if (auto c = parent.getChild (i); c.hasType (type) && c[cidProp].toString() == cid)
                        return c;

                return {};
            }

            int n = (int) step["n"];

            for (int i = 0; i < parent.getNumChildren(); ++i)
                if (auto c = parent.getChild (i); c.hasType (type) && n-- == 0)
                    return c;

            return {};
        }

        juce::ValueTree resolve (const juce::var& path) const
        {
            auto node = edit.state;

            if (auto* steps = path.getArray())
                for (auto& step : *steps)
                    if (! (node = findChild (node, step)).isValid())
                        return {};

            return node;
        }

        /** Identifies an item (anything with an engine ID or an Elsewhere cid) across machines. */
        static juce::String itemKey (const juce::ValueTree& node)
        {
            if (node.hasProperty (te::IDs::id))   return node.getType().toString() + ":" + node[te::IDs::id].toString();
            if (node.hasProperty (cidProp))       return node.getType().toString() + ":" + node[cidProp].toString();
            return {};
        }

        // Values are written with their type and full precision, so a fader at 0.5488116145133972
        // arrives as exactly that (JSON would round it)
        static juce::var encodeValue (const juce::var& v)
        {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();

            if (v.isDouble())        { o->setProperty ("d", juce::String::formatted ("%.17g", (double) v)); }
            else if (v.isInt64())    { o->setProperty ("l", juce::String ((juce::int64) v)); }
            else if (v.isInt())      { o->setProperty ("i", (int) v); }
            else if (v.isBool())     { o->setProperty ("b", (bool) v); }
            else                     { o->setProperty ("s", v.toString()); }

            return juce::var (o.get());
        }

        static juce::var decodeValue (const juce::var& e)
        {
            if (e.hasProperty ("d"))  return e["d"].toString().getDoubleValue();
            if (e.hasProperty ("l"))  return e["l"].toString().getLargeIntValue();
            if (e.hasProperty ("i"))  return (int) e["i"];
            if (e.hasProperty ("b"))  return (bool) e["b"];
            return e["s"].toString();
        }

        /** Subtrees are sent as XML, which stores every value as text; parsing it back gives
            the same strings the engine itself would read from a saved file. */
        static juce::String encodeTree (const juce::ValueTree& v)
        {
            return v.toXmlString (juce::XmlElement::TextFormat().singleLine());
        }

        /** Names a property of a node the same way on every machine. IDs are written as text:
            the same item can hold its ID as a number on the machine that made it and as text on
            one that read it from another's log, and the two must still be the same property for
            last-writer-wins (and undo) to compare them. Worked out from the path, so ops from
            any version name things alike. */
        static juce::String keyFor (const juce::var& path, const juce::String& prop)
        {
            juce::String key;

            if (auto* steps = path.getArray())
            {
                for (auto& step : *steps)
                {
                    key << step["t"].toString();

                    if (step.hasProperty ("id"))        key << "#" << step["id"].toString();
                    else if (step.hasProperty ("cid"))  key << "@" << step["cid"].toString();
                    else                                key << "[" << (int) step["n"] << "]";

                    key << "/";
                }
            }

            return key + prop;
        }

        static juce::String keyOf (const juce::var& opData)
        {
            return keyFor (opData["p"], opData["prop"].toString());
        }

        //==============================================================================
        // What not to sync: things that are per-machine or per-session
        static bool isExcludedTree (juce::ValueTree v)
        {
            for (; v.isValid(); v = v.getParent())
            {
                if (v.hasType (te::IDs::INPUTDEVICES) || v.hasType (te::IDs::TRANSPORT)
                     || (v.hasType (te::IDs::PLUGIN) && v[te::IDs::type].toString() == "elsewhereLiveTap"))   // per-machine
                    return true;

                // A drum section's notes are derived from its settings: every machine generates
                // them itself (deterministically), so only the settings are shared. Otherwise two
                // people changing a section at once would merge both sets of notes.
                if (v.hasType (te::IDs::SEQUENCE) && (bool) v.getParent().getProperty ("tdSection", false))
                    return true;
            }

            return false;
        }

        /** Child types that only ever appear once under their parent. */
        static bool isSingletonType (const juce::Identifier& type)
        {
            static const juce::StringArray singletons { "MODIFIERS", "MODIFIERASSIGNMENTS", "MACROPARAMETERS", "CLIPSLOTS", "OUTPUTDEVICES",
                                                        "SEQUENCE", "LOOPINFO", "WARPTIME", "EFFECTS", "PATTERNGENERATOR", "ELSEWHERE_COMMENTS" };
            return singletons.contains (type.toString());
        }

        static bool isExcludedProperty (const juce::Identifier& prop)
        {
            static const juce::StringArray excluded { "lastSignificantChange", "modifiedBy", "windowX", "windowY", "windowLocked",
                                                      "elsewhereCollabClock", "creationTime", "appVersion", "elsewhereSavedBy",
                                                      "playSlotClips" };   // Session vs Arrangement playback is per performer
            return excluded.contains (prop.toString());
        }

        //==============================================================================
        // Capturing local changes

        /** True if the last change to this property came from someone else (and we haven't
            changed it since, even in a change not yet stamped). */
        bool changedByOtherSinceUs (const juce::String& key) const
        {
            auto it = lastWrites.find (key);

            if (it == lastWrites.end() || it->second.user.isEmpty() || it->second.user == identity.userId)
                return false;

            for (auto& op : pendingLocal)
                if (op["k"] == "set" && op["key"].toString() == key)
                    return false;

            return true;
        }

        void addLocal (juce::DynamicObject::Ptr op)
        {
            // Coalesce rapid changes to the same property (e.g. dragging a fader)
            if (op->getProperty ("k") == "set" && ! pendingLocal.isEmpty())
            {
                auto& last = pendingLocal.getReference (pendingLocal.size() - 1);

                if (last["k"] == "set" && last["key"] == op->getProperty ("key"))
                {
                    last = juce::var (op.get());
                    return;
                }
            }

            pendingLocal.add (juce::var (op.get()));
        }

        /** The transport is per machine (where your playhead is, what you're recording), apart
            from the loop: that's part of the song everyone's working on. */
        static bool isSharedTransportProperty (const juce::ValueTree& v, const juce::Identifier& prop)
        {
            return v.hasType (te::IDs::TRANSPORT) && v.getParent().hasType (te::IDs::EDIT)
                    && (prop == te::IDs::loopPoint1 || prop == te::IDs::loopPoint2 || prop == te::IDs::looping);
        }

        void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& prop) override
        {
            if (applyingRemote || isExcludedProperty (prop) || (isExcludedTree (v) && ! isSharedTransportProperty (v, prop)))
                return;

            auto path = pathTo (v);
            if (path.isVoid())
                return;

            auto key = keyFor (path, prop.toString());
            auto value = v.getProperty (prop);

            // Undo and redo only take back your own changes. The undo history only ever holds
            // yours (other people's are applied without it), but undoing a change of yours that
            // someone has changed again since would put back what was there before you, over
            // theirs. So theirs stays.
            // (Theirs goes back once the undo is over: the engine's parameters don't take a change
            // made while they're still being told about the undo's own)
            if (edit.getUndoManager().isPerformingUndoRedo() && changedByOtherSinceUs (key))
            {
                auto theirs = lastRemoteValues.find (key);
                auto theirValue = theirs != lastRemoteValues.end() ? theirs->second : juce::var();

                juce::MessageManager::callAsync ([node = v, prop, theirValue, alive = aliveToken, this] () mutable
                {
                    if (! *alive)
                        return;

                    juce::ScopedValueSetter<bool> svs (applyingRemote, true);

                    if (theirValue.isVoid())
                        node.removeProperty (prop, nullptr);
                    else
                        node.setProperty (prop, theirValue, nullptr);

                    updatePluginParameters (node);
                });

                return;
            }

            // Don't bounce back a value we just received from someone else
            if (auto it = lastRemoteValues.find (key); it != lastRemoteValues.end() && it->second == value)
                return;

            juce::DynamicObject::Ptr op = new juce::DynamicObject();
            op->setProperty ("k", "set");
            op->setProperty ("p", path);
            op->setProperty ("prop", prop.toString());
            op->setProperty ("key", key);

            if (v.hasProperty (prop))
                op->setProperty ("v", encodeValue (value));
            else
                op->setProperty ("del", true);

            addLocal (op);
        }

        void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child) override
        {
            if (applyingRemote || isExcludedTree (child))
                return;

            auto path = pathTo (parent);
            if (path.isVoid())
                return;

            juce::DynamicObject::Ptr op = new juce::DynamicObject();
            op->setProperty ("k", "add");
            op->setProperty ("p", path);
            op->setProperty ("i", parent.indexOf (child));

            // Position relative to the previous sibling, so concurrent inserts order consistently
            auto index = parent.indexOf (child);
            if (index > 0)
                op->setProperty ("after", stepFor (parent.getChild (index - 1)));

            if (auto key = itemKey (child); key.isNotEmpty())
                op->setProperty ("item", key);
            // The XML is written at flush time: the engine often fills in new items (e.g. a track's
            // clip slots) right after adding them, and those contents must travel with the item
            addLocal (op);
            pendingSubtrees[pendingLocal.size() - 1] = child;
        }

        void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int index) override
        {
            if (applyingRemote || isExcludedTree (parent))
                return;

            auto path = pathTo (parent);
            if (path.isVoid())
                return;

            juce::DynamicObject::Ptr step = new juce::DynamicObject();
            step->setProperty ("t", child.getType().toString());

            if (child.hasProperty (te::IDs::id))
            {
                step->setProperty ("id", child[te::IDs::id]);
            }
            else if (child.hasProperty (cidProp))
            {
                step->setProperty ("cid", child[cidProp]);
            }
            else
            {
                // Index among same-type siblings at the time it was removed
                int n = 0;
                for (int i = 0; i < index && i < parent.getNumChildren(); ++i)
                    if (parent.getChild (i).hasType (child.getType()))
                        ++n;
                step->setProperty ("n", n);
            }

            juce::DynamicObject::Ptr op = new juce::DynamicObject();
            op->setProperty ("k", "remove");
            op->setProperty ("p", path);
            op->setProperty ("c", juce::var (step.get()));
            addLocal (op);
        }

        void valueTreeChildOrderChanged (juce::ValueTree& parent, int, int newIndex) override
        {
            if (applyingRemote || isExcludedTree (parent))
                return;

            auto path = pathTo (parent);
            auto child = parent.getChild (newIndex);

            if (path.isVoid() || ! child.isValid())
                return;

            juce::DynamicObject::Ptr op = new juce::DynamicObject();
            op->setProperty ("k", "move");
            op->setProperty ("p", path);
            op->setProperty ("c", stepFor (child));
            op->setProperty ("i", newIndex);

            if (newIndex > 0)
                op->setProperty ("after", stepFor (parent.getChild (newIndex - 1)));

            addLocal (op);
        }

        //==============================================================================
        void flush()
        {
            if (pendingLocal.isEmpty())
                return;

            juce::FileOutputStream out (getMyLog());   // appends

            if (! out.openedOk())
                return;

            juce::String sent;

            for (int opIndex = 0; opIndex < pendingLocal.size(); ++opIndex)
            {
                auto& opData = pendingLocal.getReference (opIndex);

                // Added items are described as they are now: the engine often assigns IDs and
                // fills in contents just after adding them
                if (auto it = pendingSubtrees.find (opIndex); it != pendingSubtrees.end())
                {
                    if (auto* obj = opData.getDynamicObject())
                    {
                        auto& child = it->second;
                        obj->setProperty ("xml", encodeTree (child));

                        if (auto key = itemKey (child); key.isNotEmpty())
                            obj->setProperty ("item", key);

                        auto parent = child.getParent();
                        auto index = parent.isValid() ? parent.indexOf (child) : -1;

                        if (index > 0)
                            obj->setProperty ("after", stepFor (parent.getChild (index - 1)));
                    }
                }

                ++lamport;
                ++mySeq;

                juce::DynamicObject::Ptr line = new juce::DynamicObject();
                line->setProperty ("u", identity.userId);
                line->setProperty ("s", mySeq);
                line->setProperty ("t", lamport);
                line->setProperty ("o", opData);

                if (opData["k"] == "set")
                    lastWrites[keyOf (opData)] = { lamport, identity.userId };
                else if (opData["k"] == "add" && opData["item"].toString().isNotEmpty())
                    insertStamps[opData["item"].toString()] = { lamport, identity.userId };

                auto text = juce::JSON::toString (juce::var (line.get()), true);
                out << text << "\n";
                sent << text << "\n";
            }

            out.flush();
            appliedSeq[identity.userId] = mySeq;
            processedSeq[identity.userId] = mySeq;
            pendingLocal.clear();
            pendingSubtrees.clear();

            if (onLocalOps)
                onLocalOps (sent);
        }

        //==============================================================================
        // Reading and applying other people's changes
        void readRemoteOps (bool includeOwnLog = false)
        {
            // Our own pending changes must be stamped first, so concurrent inserts from others
            // are ordered against them the same way on every machine
            if (! includeOwnLog)
                flush();

            std::vector<Op> incoming;

            for (auto f : getOpsFolder().findChildFiles (juce::File::findFiles, false, "*.jsonl"))
            {
                auto user = f.getFileNameWithoutExtension();

                if (user == identity.userId && ! includeOwnLog)
                    continue;

                // Only read new bytes, and only whole lines (the file may be mid-sync)
                auto& offset = readOffsets[user];
                auto size = f.getSize();

                if (size <= offset)
                    continue;

                juce::FileInputStream in (f);
                if (! in.openedOk())
                    continue;

                in.setPosition (offset);
                auto chunk = in.readString();
                auto lastNewline = chunk.lastIndexOfChar ('\n');

                if (lastNewline < 0)
                    continue;

                offset += (juce::int64) chunk.substring (0, lastNewline + 1).getNumBytesAsUTF8();

                for (auto& line : juce::StringArray::fromLines (chunk.substring (0, lastNewline)))
                {
                    auto json = juce::JSON::parse (line);

                    if (! json.isObject())
                        continue;

                    Op op { json["u"].toString(), (juce::int64) json["s"], (juce::int64) json["t"], json["o"] };
                    lamport = std::max (lamport, (juce::int64) json["t"]);

                    // (Ops that came over the connection first are already in)
                    if (op.seq > processedSeq[op.user])
                        waiting[op.user][op.seq] = std::move (op);
                }
            }

            takeContiguous (incoming);
            applyIncoming (incoming);
        }

        void retryPending()
        {
            if (pendingRemote.empty())
                return;

            auto now = juce::Time::currentTimeMillis();
            std::vector<Op> stillWaiting;
            bool anyApplied = false;

            {
                juce::ScopedValueSetter<bool> svs (applyingRemote, true);

                for (auto& op : pendingRemote)
                {
                    if (apply (op))
                    {
                        anyApplied = true;
                        appliedSeq[op.user] = std::max (appliedSeq[op.user], op.seq);
                    }
                    else if (now - op.firstTried < 60000)
                    {
                        stillWaiting.push_back (op);
                    }
                    else
                    {
                        // Refers to something that no longer exists (e.g. deleted meanwhile)
                        appliedSeq[op.user] = std::max (appliedSeq[op.user], op.seq);
                    }
                }
            }

            pendingRemote = std::move (stillWaiting);

            if (anyApplied && onRemoteChanges)
                onRemoteChanges();
        }

        /** A plug-in's parameters read their values from its state only when the plug-in asks, so
            a change from someone else (a fader, a knob) would be saved but not heard. After setting
            a property on a plug-in, or inside one, this has its parameters pick the new values up. */
        void updatePluginParameters (juce::ValueTree v)
        {
            for (; v.isValid(); v = v.getParent())
            {
                if (v.hasType (te::IDs::PLUGIN))
                {
                    if (auto plugin = edit.getPluginCache().getPluginFor (v))
                        for (auto p : plugin->getAutomatableParameters())
                            p->updateFromAttachedValue();

                    return;
                }
            }
        }

        /** Returns false if the op can't be applied yet (its target doesn't exist). */
        bool apply (const Op& op)
        {
            auto& d = op.data;
            auto kind = d["k"].toString();
            auto target = resolve (d["p"]);

            if (! target.isValid())
                return false;

            if (kind == "set")
            {
                auto key = keyOf (d);
                auto& lw = lastWrites[key];

                // Last writer wins: ignore changes older than what we already have
                if (op.lamport < lw.lamport || (op.lamport == lw.lamport && op.user < lw.user))
                    return true;

                lw = { op.lamport, op.user };
                juce::Identifier prop (d["prop"].toString());

                if (d["del"])
                {
                    lastRemoteValues[key] = juce::var();
                    target.removeProperty (prop, nullptr);
                }
                else
                {
                    auto value = decodeValue (d["v"]);
                    lastRemoteValues[key] = value;
                    target.setProperty (prop, value, nullptr);
                }

                updatePluginParameters (target);
                return true;
            }

            if (kind == "add")
            {
                auto child = Legacy::upgradeIdentifiers (juce::ValueTree::fromXml (d["xml"].toString()));

                if (! child.isValid())
                    return true;   // malformed: skip

                // Already there? Items with IDs match by ID. For ID-less nodes (the engine
                // sometimes adds these itself, e.g. MODIFIERS), skip identical duplicates.
                for (int i = 0; i < target.getNumChildren(); ++i)
                {
                    auto existing = target.getChild (i);

                    if (! existing.hasType (child.getType()))
                        continue;

                    if (child.hasProperty (te::IDs::id) || child.hasProperty (cidProp))
                    {
                        if ((child.hasProperty (te::IDs::id) && existing[te::IDs::id] == child[te::IDs::id])
                             || (child.hasProperty (cidProp) && existing[cidProp] == child[cidProp]))
                            return true;
                    }
                    else if (existing.isEquivalentTo (child) || isSingletonType (child.getType()))
                    {
                        return true;
                    }
                }

                // Insert after the same sibling it followed on the other machine. If several
                // items were inserted there concurrently, newer inserts go first (by Lamport
                // time, then user ID) so every copy ends up with the same order.
                int pos = juce::jlimit (0, target.getNumChildren(), (int) d["i"]);

                if (d.hasProperty ("after"))
                {
                    auto after = findChild (target, d["after"]);
                    pos = after.isValid() ? target.indexOf (after) + 1 : pos;
                }
                else if (d.hasProperty ("item"))
                {
                    pos = 0;
                }

                if (d.hasProperty ("item"))
                {
                    while (pos < target.getNumChildren())
                    {
                        auto it = insertStamps.find (itemKey (target.getChild (pos)));

                        if (it == insertStamps.end())
                            break;

                        bool existingIsNewer = it->second.lamport > op.lamport
                                                || (it->second.lamport == op.lamport && it->second.user > op.user);
                        if (! existingIsNewer)
                            break;

                        ++pos;
                    }

                    insertStamps[d["item"].toString()] = { op.lamport, op.user };
                }

                target.addChild (child, pos, nullptr);
                noteArrivingClips (child);
                return true;
            }

            if (kind == "remove")
            {
                auto child = findChild (target, d["c"]);

                if (child.isValid())
                    target.removeChild (child, nullptr);

                return true;   // already gone is fine
            }

            if (kind == "move")
            {
                auto child = findChild (target, d["c"]);

                if (! child.isValid())
                    return true;

                // Move to just after the same sibling as on the other machine
                int newIndex = 0;

                if (d.hasProperty ("after"))
                {
                    auto after = findChild (target, d["after"]);

                    if (! after.isValid() || after == child)
                        return true;

                    newIndex = target.indexOf (after) + 1;
                }

                auto current = target.indexOf (child);

                if (current < newIndex)
                    --newIndex;

                if (current != newIndex)
                    target.moveChild (current, juce::jlimit (0, target.getNumChildren() - 1, newIndex), nullptr);

                return true;
            }

            return true;
        }

        //==============================================================================
        // Presence
        void writePresence()
        {
            getPresenceFolder().getChildFile (identity.userId + ".json").replaceWithText (juce::JSON::toString (makePresence()));
        }

        void updatePresence (const juce::String& uid, const juce::var& json, juce::Time seen)
        {
            auto sentAt = (juce::int64) json["time"];
            auto& p = others[uid];

            if (sentAt < p.sentAt)
                return;     // the presence file is behind what came over the connection

            p.userId = uid;
            p.name = json["name"].toString();
            p.colour = juce::Colour::fromString (json["colour"].toString());
            p.focusedTrack = te::EditItemID::fromVar (json["track"]);
            p.playheadSeconds = (double) json["playhead"];
            p.playing = (bool) json["playing"];
            p.recording = (bool) json["recording"];
            p.activity = json["activity"];
            p.sentAt = sentAt;
            p.lastSeen = std::max (p.lastSeen, seen);
        }

        void readPresence()
        {
            for (auto f : getPresenceFolder().findChildFiles (juce::File::findFiles, false, "*.json"))
            {
                auto uid = f.getFileNameWithoutExtension();

                if (uid == identity.userId)
                    continue;

                auto json = juce::JSON::parse (f.loadFileAsString());

                if (! json.isObject())
                    continue;

                updatePresence (uid, json, juce::Time ((juce::int64) json["time"]));
            }
        }

        //==============================================================================
        /** Audio files arrive after the change that uses them: through the cloud service, maybe
            minutes later, or over the connection (Live asks for them; see getWaitingMedia). A
            file can also be there before it's whole: a placeholder, or still downloading. So a
            clip waits until its file exists, has stopped changing and opens, and then the engine
            reads it again, so it plays without opening the project again. Clips someone else
            added are always read again once their file is ready: the engine may have tried it
            while it was half there. */
        struct MediaWait
        {
            juce::int64 size = -1;
            bool wasWaiting = false;    // seen missing, changing or unreadable
        };

        std::map<te::EditItemID, MediaWait> mediaWaits;      // clips not known to be playable yet
        std::set<te::EditItemID> playableClips, arrivingClips;
        juce::StringArray waitingMedia;                       // relative to the project folder

        /** Clips in something someone else just added: read their audio again once it's ready. */
        void noteArrivingClips (const juce::ValueTree& v)
        {
            if (v.hasProperty (te::IDs::source) && v.hasProperty (te::IDs::id))
            {
                auto id = te::EditItemID::fromID (v);
                arrivingClips.insert (id);
                playableClips.erase (id);
            }

            for (auto child : v)
                noteArrivingClips (child);
        }

    public:
        /** Audio files clips are waiting for, relative to the project folder ("Samples/..."). */
        juce::StringArray getWaitingMedia() const   { return waitingMedia; }

        /** Checks waiting clips now (a file just arrived over the connection). */
        void checkMediaNow()                        { refreshArrivedMedia (true); }

    private:
        void refreshArrivedMedia (bool arrivedJustNow = false)
        {
            bool anyChanged = false;
            juce::StringArray nowWaiting;
            auto folder = project.getFolder();

            juce::Array<te::Clip*> clips;

            for (auto ct : te::getClipTracks (edit))
            {
                clips.addArray (ct->getClips());

                if (auto at = dynamic_cast<te::AudioTrack*> (ct))
                    for (auto slot : at->getClipSlotList().getClipSlots())
                        if (auto c = slot->getClip())
                            clips.add (c);
            }

            for (auto clip : clips)
            {
                auto ac = dynamic_cast<te::AudioClipBase*> (clip);

                if (ac == nullptr || playableClips.count (ac->itemID) > 0)
                    continue;

                auto file = ac->getOriginalFile();
                auto& wait = mediaWaits[ac->itemID];
                auto size = file.existsAsFile() ? file.getSize() : (juce::int64) -1;

                auto noteWaiting = [&]
                {
                    wait.wasWaiting = true;

                    if (file.isAChildOf (folder))
                        nowWaiting.addIfNotAlreadyThere (file.getRelativePathFrom (folder).replaceCharacter ('\\', '/'));
                };

                // Missing, or still growing (checked again next time; a file sent over the
                // connection is whole when it appears, so it needn't wait)
                if (size <= 0 || (size != wait.size && ! arrivedJustNow))
                {
                    wait.size = size;
                    noteWaiting();
                    continue;
                }

                te::AudioFile af (edit.engine, file);
                edit.engine.getAudioFileManager().forceFileUpdate (af);

                if (! af.isValid() || af.getLength() <= 0.0)
                {
                    noteWaiting();
                    continue;
                }

                if (wait.wasWaiting || arrivingClips.count (ac->itemID) > 0)
                {
                    ac->sourceMediaChanged();
                    anyChanged = true;
                }

                playableClips.insert (ac->itemID);
                arrivingClips.erase (ac->itemID);
                mediaWaits.erase (ac->itemID);
            }

            waitingMedia = nowWaiting;

            if (anyChanged)
            {
                edit.restartPlayback();

                if (onRemoteChanges)
                    onRemoteChanges();
            }
        }

        //==============================================================================
        void timerCallback() override
        {
            ++tick;

            if (numConnected > 0 || tick % 5 == 0)  // every 50 ms while someone's connected, else 250 ms
                flush();

            if (tick % 20 == 0)                 // every second
            {
                readRemoteOps();
                retryPending();
            }

            if (tick % 40 == 0)                 // every 2 seconds
                refreshArrivedMedia();

            if (tick % 60 == 0)                 // every 3 seconds
            {
                writePresence();
                readPresence();
            }
        }
    };
}

} // namespace elsewhere
