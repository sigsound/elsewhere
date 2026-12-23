// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongDevices.h"
#include "../../devices/DeviceBase.h"
#include "DevicePresets.h"
#include "HostedSound.h"
#include "SongState.h"
#include "ValueTreeMirror.h"
#include "../Values.h"
#include <charconv>

namespace elsewhere
{
//==============================================================================
SongDeviceHost::SongDeviceHost (te::Edit& e, juce::ValueTree s) : edit (&e), state (std::move (s)) {}

void SongDeviceHost::beginUndoStep (const juce::String& name)
{
    if (auto* e = edit.get())
        e->getUndoManager().beginNewTransaction (name);
}

void SongDeviceHost::setSetting (const juce::ValueTree& tree, const juce::Identifier& id, const juce::var& v, Undo undo)
{
    if (auto* e = edit.get())
        engine::edits::setProperty (*e, tree, id, v, undo.undoable());
}

void SongDeviceHost::removeSetting (const juce::ValueTree& tree, const juce::Identifier& id, Undo undo)
{
    if (auto* e = edit.get())
        engine::edits::removeProperty (*e, tree, id, undo.undoable());
}

void SongDeviceHost::addPart (const juce::ValueTree& parent, const juce::ValueTree& child, int index, Undo undo)
{
    if (auto* e = edit.get())
        engine::edits::insertChild (*e, parent, child, index, undo.undoable());
}

void SongDeviceHost::removePart (const juce::ValueTree& child, Undo undo)
{
    if (auto* e = edit.get())
        engine::edits::removeChild (*e, child, undo.undoable());
}

juce::File SongDeviceHost::resolveFile (const juce::String& path) const
{
    auto* e = edit.get();
    return e != nullptr && e->filePathResolver ? e->filePathResolver (path) : juce::File (path);
}

juce::File SongDeviceHost::projectFile() const
{
    auto* e = edit.get();
    return e != nullptr && e->editFileRetriever ? e->editFileRetriever() : juce::File();
}

juce::ValueTree SongDeviceHost::trackOf (const juce::ValueTree& device)
{
    for (auto v = device.getParent(); v.isValid(); v = v.getParent())
        if (te::TrackList::isTrack (v))
            return v;

    return {};
}

bool SongDeviceHost::onDrumTrack() const
{
    auto t = trackOf (state);
    return t.isValid() && (bool) t.getProperty ("elsewhereDrumTrack", false);
}

bool SongDeviceHost::keyed() const
{
    return te::EditItemID::fromProperty (state, te::IDs::sidechainSourceID).isValid();
}

juce::String SongDeviceHost::presetFolder() const
{
    auto* e = edit.get();
    return e != nullptr ? presets::folderOf (*e, SongDevices::idOf (state)) : juce::String();
}

std::unique_ptr<engine::Node> SongDeviceHost::preset() const
{
    auto* e = edit.get();
    return e != nullptr ? presets::presetOf (*e, SongDevices::idOf (state)) : nullptr;
}

bool SongDeviceHost::putPreset (const juce::ValueTree& preset)
{
    auto* e = edit.get();
    return e != nullptr && presets::put (*e, SongDevices::idOf (state), preset);
}

std::function<std::shared_ptr<ElsewhereDevice>()> SongDeviceHost::finder() const
{
    return [song = edit, id = SongDevices::idOf (state)]
    {
        auto* e = song.get();
        return e != nullptr ? SongDevices::of (*e).findDevice (id) : nullptr;
    };
}

//==============================================================================
namespace
{
    std::atomic<int> devicesMade { 0 };

    std::map<const te::Edit*, std::unique_ptr<SongDevices>>& songs()
    {
        static std::map<const te::Edit*, std::unique_ptr<SongDevices>> s;
        return s;
    }
}

int SongDevices::getNumMade() noexcept      { return devicesMade.load(); }

SongDevices& SongDevices::of (te::Edit& e)
{
    auto& all = songs();
    auto& d = all[&e];

    // Another song where a closed one was: start again (nothing's kept for a song that's gone,
    // since its plug-ins went with it)
    if (d == nullptr || d->edit.get() != &e)
        d.reset (new SongDevices (e));

    for (auto i = all.begin(); i != all.end();)
        i = i->second->edit.get() == nullptr && i->second->kept.empty() ? all.erase (i) : std::next (i);

    return *d;
}

uint64_t SongDevices::idOf (const juce::ValueTree& v)
{
    return te::EditItemID::fromProperty (v, te::IDs::id).getRawID();
}

bool SongDevices::inSong (const juce::ValueTree& v) const
{
    auto* e = edit.get();
    return e != nullptr && v.isAChildOf (e->state);
}

//==============================================================================
struct SongDevices::FollowsSong final : engine::Tree::Listener
{
    FollowsSong (SongDevices& o, te::Edit& e) : owner (o), mirror (engine::songMirrorOf (e))
    {
        tree().addListener (this);
    }

    ~FollowsSong() override         { tree().removeListener (this); }

    engine::Tree& tree() const      { return const_cast<engine::Tree&> (mirror->tree()); }   // (listened to, not changed)

    void changed (const engine::Tree& t, const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;
        auto* n = t.root().at (op.path);

        if (n == nullptr)
            return;

        if (op.kind == Kind::set || op.kind == Kind::remove)
        {
            if (n->hasType ("PLUGIN"))
                owner.setControlsFrom (*n);
        }
        else if (op.kind == Kind::insert && op.index < n->numChildren())
        {
            // A device put back (an undo, a collaborator's), or a track or clip holding some
            n->child (op.index).visit ([this] (const engine::Node& d) { if (d.hasType ("PLUGIN")) owner.setControlsFrom (d); });
        }
    }

    void reset (const engine::Tree& t) override
    {
        t.root().visit ([this] (const engine::Node& d) { if (d.hasType ("PLUGIN")) owner.setControlsFrom (d); });
    }

    SongDevices& owner;
    std::shared_ptr<engine::ValueTreeMirror> mirror;
};

SongDevices::SongDevices (te::Edit& e) : edit (&e) {}

void SongDevices::followSong (const juce::ValueTree& state)
{
    auto* e = edit.get();

    if (e == nullptr)
        return;

    if (following == nullptr)
        following = std::make_unique<FollowsSong> (*this, *e);

    // One in the song takes its controls from it now; one that isn't yet, once it's put in
    if (auto* node = following->mirror->nodeFor (state))
        setControlsFrom (*node);
}
SongDevices::~SongDevices() = default;

void SongDevices::setControlsFrom (const engine::Node& node)
{
    const auto text = node.get ("id");
    uint64_t id = 0;

    if (std::from_chars (text.data(), text.data() + text.size(), id).ec != std::errc() || id == 0)
        return;

    if (auto device = findDevice (id))
        for (size_t i = 0; i < device->getNumControls(); ++i)
        {
            auto& control = device->getEngineControl (i);
            const auto& controlId = control.getId();
            control.follow (nullptr);       // (the song has it now)
            control.set (node.has (controlId) ? (float) engine::Values::toDouble (node.get (controlId)) : control.getDefault());
        }
}

std::shared_ptr<engine::Processor> SongDevices::keep (const juce::ValueTree& state,
                                                      const std::function<std::shared_ptr<engine::Processor> (DeviceHost&)>& make)
{
    for (auto& k : kept)
        if (k.state == state)
        {
            ++k.shownBy;
            return k.device;
        }

    auto* e = edit.get();
    jassert (e != nullptr);

    Kept k;
    k.state = state;
    k.host = std::make_unique<SongDeviceHost> (*e, state);
    k.device = make (*k.host);
    k.shownBy = 1;
    jassert (k.device != nullptr);
    ++devicesMade;

    auto device = k.device;
    kept.push_back (std::move (k));

    // From the first device on, its controls (and every one kept after it) follow the song
    if (following == nullptr)
        following = std::make_unique<FollowsSong> (*this, *e);

    return device;
}

std::shared_ptr<ElsewhereDevice> SongDevices::deviceFor (const juce::ValueTree& state, bool isNew, const Make& make)
{
    return std::dynamic_pointer_cast<ElsewhereDevice> (keep (state, [&] (DeviceHost& host) -> std::shared_ptr<engine::Processor>
    {
        return make ({ state, host, isNew });
    }));
}

std::shared_ptr<HostedSound> SongDevices::soundFor (const juce::ValueTree& state)
{
    return std::dynamic_pointer_cast<HostedSound> (keep (state, [&] (DeviceHost&) -> std::shared_ptr<engine::Processor>
    {
        return std::make_shared<HostedSound> (state);
    }));
}

SongDevices::FoundControl SongDevices::controlOf (uint64_t deviceId, const std::string& id) const
{
    auto device = find (deviceId);

    if (auto* d = dynamic_cast<ElsewhereDevice*> (device.get()))
    {
        for (size_t i = 0; i < d->getNumControls(); ++i)
            if (d->getEngineControl (i).getId() == id)
                return { device, &d->getEngineControl (i), false };
    }
    else if (auto* h = dynamic_cast<HostedSound*> (device.get()))
    {
        for (size_t i = 0; i < h->getNumControls(); ++i)
            if (h->getEngineControl (i).getId() == id)
                return { device, &h->getEngineControl (i), true };
    }

    return {};
}

std::shared_ptr<ElsewhereDevice> SongDevices::findDevice (const juce::ValueTree& state) const
{
    return std::dynamic_pointer_cast<ElsewhereDevice> (find (state));
}

std::shared_ptr<HostedSound> SongDevices::findSound (const juce::ValueTree& state) const
{
    return std::dynamic_pointer_cast<HostedSound> (find (state));
}

std::shared_ptr<ElsewhereDevice> SongDevices::findDevice (uint64_t id) const
{
    return std::dynamic_pointer_cast<ElsewhereDevice> (find (id));
}

std::shared_ptr<HostedSound> SongDevices::findSound (uint64_t id) const
{
    return std::dynamic_pointer_cast<HostedSound> (find (id));
}

std::optional<juce::String> SongDevices::nameOf (uint64_t id) const
{
    if (auto d = findDevice (id))
        return d->getName();

    if (auto s = findSound (id))
        return s->getDescription().name;

    return {};
}

std::optional<bool> SongDevices::isInstrument (uint64_t id) const
{
    if (auto d = findDevice (id))
        return d->kind().isInstrument();

    if (auto s = findSound (id))
        return s->getDescription().isInstrument;

    return {};
}

std::optional<SongDevices::Channels> SongDevices::channelsOf (uint64_t id) const
{
    if (auto d = findDevice (id))
        return Channels { d->kind().keyed ? 4 : 2, 2 };

    if (auto s = findSound (id))
    {
        if (auto* p = s->getHostedPlugin())
            return Channels { (int) p->getMainInputChannels(), (int) p->getMainOutputChannels() };

        return Channels {};
    }

    return {};
}

std::shared_ptr<engine::Processor> SongDevices::find (uint64_t id) const
{
    const Kept* found = nullptr;

    for (auto& k : kept)
        if (idOf (k.state) == id && (found == nullptr || inSong (k.state)))
            found = &k;

    return found != nullptr ? found->device : nullptr;
}

std::shared_ptr<engine::Processor> SongDevices::find (const juce::ValueTree& state) const
{
    for (auto& k : kept)
        if (k.state == state)
            return k.device;

    return find (idOf (state));
}

void SongDevices::shownNoLonger (const juce::ValueTree& state)
{
    for (auto i = kept.begin(); i != kept.end(); ++i)
        if (i->state == state)
        {
            if (--i->shownBy <= 0)
            {
                // The device goes before its host, which it may call as it goes
                auto gone = std::move (*i);
                kept.erase (i);
                gone.device.reset();
            }

            return;
        }
}

} // namespace elsewhere
