// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DevicePresets.h"
#include "OpenSong.h"
#include "SongControl.h"
#include "../Values.h"

namespace elsewhere
{
/**
    One of the song's devices as the device chain and its window work it: known by its id, read
    from the song (whether it's on, whether it matches its level, where its window was left)
    and changed on the song, each change a step to undo.

    The device that plays is still made by Tracktion until 15h: tracktion() finds it, for what
    only the running device knows (its name and panel, a hosted plug-in's own editor, its
    presets) and what's still Tracktion's (its key input, until 15f-9c-5b-4).
*/
class SongDevice
{
public:
    SongDevice (engine::OpenSong& s, uint64_t deviceId) : song (&s), id (deviceId) {}

    uint64_t getId() const noexcept                 { return id; }
    engine::OpenSong& getSong() const noexcept      { return *song; }

    /** The device in the song, or null once it's gone. */
    const engine::Node* node() const                { return find (song->root(), id); }
    bool exists() const                             { return node() != nullptr; }

    /** The device playing (Tracktion's, until 15h), or null. */
    te::Plugin* tracktion() const
    {
        auto p = te::findPluginForID (song->tracktionEdit(), te::EditItemID::fromRawID (id));
        return p.get();
    }

    /** The engine's device for it, if it's one of Elsewhere's (null for any other). Ask what
        kind it is with is<EqDevice>() and the like. */
    std::shared_ptr<ElsewhereDevice> elsewhereDevice() const
    {
        return SongDevices::of (song->tracktionEdit()).findDevice (id);
    }

    /** The same as one of its kind (as<EqDevice>()), or null if it's another. */
    template <typename Kind>
    std::shared_ptr<Kind> as() const                { return std::dynamic_pointer_cast<Kind> (elsewhereDevice()); }

    template <typename Kind>
    bool is() const                                 { return as<Kind>() != nullptr; }

    /** Its name, as the engine has it (a hosted plug-in's own, or the device's kind). */
    juce::String name() const
    {
        if (auto kept = SongDevices::of (song->tracktionEdit()).nameOf (id))
            return *kept;

        if (auto* p = tracktion())
            return p->getName();

        if (auto* n = node())
            return juce::String::fromUTF8 (std::string (n->get ("type")).c_str());

        return {};
    }

    bool isOn() const
    {
        auto* n = node();
        return n == nullptr || engine::Values::getBool (*n, "enabled", true);
    }

    bool matchesLevel() const
    {
        auto* n = node();
        return n != nullptr && engine::Values::getBool (*n, "gainMatch", false);
    }

    bool isInstrument() const
    {
        if (auto kept = SongDevices::of (song->tracktionEdit()).isInstrument (id))
            return *kept;

        auto* p = tracktion();
        return p != nullptr && p->isSynth();
    }
    bool canBeTurnedOff() const                     { auto* n = node(); return n == nullptr || engine::song::canBeTurnedOff (*n); }

    /** Turns it on or off, a step to undo. */
    void setOn (bool on) const
    {
        if (auto* n = node())
            song->change (on ? "Turn Device On" : "Turn Device Off", [&] (engine::song::Writer& w)
            {
                engine::song::setDeviceEnabled (w, *n, on);
            });
    }

    /** Keeps its output as loud as its input (or stops), a step to undo. */
    void setMatchesLevel (bool match) const
    {
        if (auto* n = node())
            song->change (match ? "Match Level" : "Stop Matching Level", [&] (engine::song::Writer& w)
            {
                engine::song::setProperty (w, *n, "gainMatch", engine::toText (juce::var (match)));
            });
    }

    /** Moves it to be the `index`th device on its list (the list's devices counted as the song
        keeps them, the fader and meter included), a step to undo. */
    void moveTo (int index) const
    {
        if (auto* n = node(); n != nullptr && n->parent() != nullptr)
            song->change ("Move Device", [&] (engine::song::Writer& w) { engine::song::moveDevice (w, *n, *n->parent(), index); });
    }

    /** Takes it out of the song (its window closed), a step to undo named as given. */
    void remove (const juce::String& undoName) const
    {
        if (auto* n = node())
            song->change (undoName, [&] (engine::song::Writer& w) { engine::song::deleteDevice (w, *n); });
    }

    /** Where it is among its list's devices (the fader and meter included), or -1. */
    int index() const
    {
        auto* n = node();

        if (n == nullptr || n->parent() == nullptr)
            return -1;

        const auto devices = engine::song::devicesOf (*n->parent());
        const auto it = std::find (devices.begin(), devices.end(), n);
        return it != devices.end() ? (int) (it - devices.begin()) : -1;
    }

    /** Its presets, as Library keeps them in files (DevicePresets.h): the folder they're in,
        one made of it as it is now (null once it's gone), and one put on it as one step to undo
        (false if it's another kind of device's). */
    juce::String presetFolder() const               { return presets::folderOf (song->tracktionEdit(), id); }
    std::unique_ptr<engine::Node> preset() const    { return presets::presetOf (song->tracktionEdit(), id); }
    bool putPreset (const juce::ValueTree& preset) const    { return presets::put (song->tracktionEdit(), id, preset); }

    /** Its controls, as the views work them. */
    std::vector<SongControl> controls() const       { return controlsOf (song->tracktionEdit(), id); }

    static std::vector<SongControl> controlsOf (te::Edit& edit, uint64_t deviceId)
    {
        std::vector<SongControl> out;

        if (auto p = te::findPluginForID (edit, te::EditItemID::fromRawID (deviceId)))
            for (auto* c : p->getAutomatableParameters())
                out.emplace_back (*c);

        return out;
    }

    /** One of its controls, by its id (none if it hasn't one). */
    SongControl control (const std::string& controlId) const
    {
        if (auto* p = tracktion())
            if (auto c = p->getAutomatableParameterByID (juce::String (controlId)))
                return SongControl (*c);

        return {};
    }

    /** The device with an id, anywhere in the song. */
    static const engine::Node* find (const engine::Node& root, uint64_t deviceId)
    {
        const engine::Node* found = nullptr;
        const auto text = std::to_string (deviceId);

        root.visit ([&] (const engine::Node& n)
        {
            if (found == nullptr && n.hasType ("PLUGIN") && n.get ("id") == text)
                found = &n;
        });

        return found;
    }

    /** The devices the chain shows for a track: not its fader, meter, sends and returns, which
        the mixer shows. The master's are the song's master devices. */
    static std::vector<const engine::Node*> chainOf (const engine::Node& root, const engine::Node& track)
    {
        const auto* list = track.hasType ("MASTERTRACK") ? root.firstChild ("MASTERPLUGINS") : &track;
        std::vector<const engine::Node*> out;

        if (list == nullptr)
            return out;

        const auto devices = engine::song::devicesOf (*list);
        const engine::Node* fader = nullptr;

        // (a track's fader is its last volume device)
        if (! track.hasType ("MASTERTRACK"))
            for (auto* d : devices)
                if (d->get ("type") == "volume")
                    fader = d;

        for (auto* d : devices)
        {
            const auto type = d->get ("type");

            if (d != fader && type != "level" && type != "elsewhereLiveTap" && type != "auxsend" && type != "auxreturn")
                out.push_back (d);
        }

        return out;
    }

private:
    engine::OpenSong* song;
    uint64_t id;
};

} // namespace elsewhere
