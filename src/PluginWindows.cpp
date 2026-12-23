// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginWindows.h"
#include "Theme.h"
#include "PluginWindow.h"
#include "engine/WindowPlacement.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/SongDevice.h"
#include "devices/DeviceBase.h"

namespace elsewhere
{
namespace w = engine::windows;

namespace
{
    w::Rect toRect (juce::Rectangle<int> r)     { return { r.getX(), r.getY(), r.getWidth(), r.getHeight() }; }

    w::Displays displays()
    {
        w::Displays d;
        auto& all = juce::Desktop::getInstance().getDisplays();

        if (auto* main = all.getPrimaryDisplay())
            d.push_back (toRect (main->userBounds.toNearestInt()));

        for (auto& display : all.displays)
            if (&display != all.getPrimaryDisplay())
                d.push_back (toRect (display.userBounds.toNearestInt()));

        return d;
    }

    /** The top-left of the window in front of Elsewhere's, if there is one. */
    std::optional<w::Point> inFront()
    {
        if (auto focused = juce::Component::getCurrentlyFocusedComponent())
        {
            auto p = focused->getTopLevelComponent()->getPosition();
            return w::Point { p.x, p.y };
        }

        for (int i = juce::ComponentPeer::getNumPeers(); --i >= 0;)
            if (auto peer = juce::ComponentPeer::getPeer (i); peer != nullptr && peer->isFocused())
                return w::Point { peer->getBounds().getX(), peer->getBounds().getY() };

        return {};
    }

    /** A device by its song and id, which is how its window is kept. */
    using DeviceKey = std::pair<const te::Edit*, uint64_t>;
    DeviceKey keyOf (const te::Plugin& p)       { return { &p.edit, p.itemID.getRawID() }; }

    /** Where a device's window was left, as its node in the song has it. */
    std::optional<w::Point> positionIn (const engine::Node* device)
    {
        auto text = [&] (std::string_view name)
        {
            return device->has (name) ? std::optional<std::string> (device->get (name)) : std::nullopt;
        };

        if (device == nullptr)
            return {};

        return w::savedPosition (text ("windowX"), text ("windowY"));
    }

    /** The open windows, one for each device that has one. */
    std::map<DeviceKey, std::unique_ptr<PluginWindow>>& open()
    {
        static std::map<DeviceKey, std::unique_ptr<PluginWindow>> windows;
        return windows;
    }
}

//==============================================================================
std::unique_ptr<PluginWindow> PluginWindow::create (te::Plugin& plugin, std::function<void (te::Plugin&)> closed)
{
    if (hosted::isHosted (plugin) && ! hosted::isLoaded (plugin))
        return {};

    std::unique_ptr<PluginWindow> win (new PluginWindow (plugin, std::move (closed)));
    return win->editor != nullptr ? std::move (win) : nullptr;
}

PluginWindow::PluginWindow (te::Plugin& p, std::function<void (te::Plugin&)> closed)
    : DocumentWindow (p.getName(), juce::Colours::black, DocumentWindow::closeButton, true),
      plugin (p), deviceId (p.itemID.getRawID()), onClosed (std::move (closed))
{
    getConstrainer()->setMinimumOnscreenAmounts (0x10000, 50, 30, 50);
    setResizeLimits (100, 50, 4000, 4000);
    setUsingNativeTitleBar (true);

    recreateEditor();

    // Where it was left, else beside the window in front; somewhere it can be grabbed either way
    const auto saved = positionIn (SongDevice::find (engine::EditSongWriter (plugin.edit).root(), deviceId));
    const auto at = w::placeWindow (getWidth(), getHeight(), saved, inFront(), displays());
    setTopLeftPosition (at.x, at.y);
    updateStoredBounds = true;

    plugin.addSelectableListener (this);
    watched = plugin.state;
    watched.addListener (this);

    // A plug-in's window floats above the project while Elsewhere is in front, so clicking
    // the arrangement doesn't send it behind; it stops floating when another app is in front
    keepInFront();
    floatTimer.startTimer (250);
}

PluginWindow::~PluginWindow()
{
    updateStoredBounds = false;
    watched.removeListener (this);

    if (! pluginGoing)
    {
        if (savePositionSoon.isTimerRunning())
            savePosition();

        plugin.removeSelectableListener (this);
        plugin.edit.flushPluginStateIfNeeded (plugin);
    }

    setEditor (nullptr);
}

void PluginWindow::setEditor (std::unique_ptr<DeviceEditor> newEditor)
{
    JUCE_AUTORELEASEPOOL
    {
        setConstrainer (nullptr);
        editor.reset();

        if (newEditor != nullptr)
        {
            editor = std::move (newEditor);
            setContentNonOwned (editor.get(), true);
        }

        setResizable (editor == nullptr || editor->allowWindowResizing(), false);

        if (editor != nullptr && editor->allowWindowResizing())
            setConstrainer (editor->getBoundsConstrainer());
    }
}

void PluginWindow::recreateEditor()
{
    setEditor (nullptr);

    if (hosted::isHosted (plugin))
        setEditor (hosted::createEditor (plugin));
    else if (auto d = SongDevices::of (plugin.edit).findDevice (deviceId))
        setEditor (std::make_unique<ElsewhereDeviceEditor> (*d));
    else
        setEditor (std::make_unique<GenericParameterEditor> (SongDevice::controlsOf (plugin.edit, deviceId)));
}

void PluginWindow::recreateEditorAsync()
{
    setEditor (nullptr);
    juce::Timer::callAfterDelay (50, [sp = SafePointer<PluginWindow> (this)]
    {
        if (sp != nullptr)
            sp->recreateEditor();
    });
}

void PluginWindow::moved()
{
    // Until Tracktion goes (15h), its own copy kept the same, as it writes it back on saving
    if (updateStoredBounds)
    {
        plugin.windowState->lastWindowBounds = getBounds();
        savePositionSoon.startTimer (400);
    }
}

void PluginWindow::savePosition()
{
    savePositionSoon.stopTimer();

    if (pluginGoing)
        return;

    // Kept with the song, as it always has been, once it's settled (not every step of a
    // drag), and not as a change to undo
    const auto [x, y] = w::toSaved ({ getX(), getY() });
    engine::EditSongWriter writer (plugin.edit);

    if (auto* device = SongDevice::find (writer.root(), deviceId))
        if (device->get ("windowX") != x || device->get ("windowY") != y)
        {
            engine::song::setProperty (writer, *device, "windowX", x, engine::song::Writer::Undo::no);
            engine::song::setProperty (writer, *device, "windowY", y, engine::song::Writer::Undo::no);
        }
}

void PluginWindow::keepInFront()
{
    auto front = juce::Process::isForegroundProcess();

    if (isAlwaysOnTop() != front)
        setAlwaysOnTop (front);
}

void PluginWindow::selectableObjectAboutToBeDeleted (te::Selectable*)
{
    // Its device is going: closed now, before its editor's plug-in goes, touching nothing of it
    pluginGoing = true;
    updateStoredBounds = false;
    setEditor (nullptr);

    auto& windows = open();

    if (auto i = windows.find (keyOf (plugin)); i != windows.end() && i->second.get() == this)
    {
        auto self = std::move (i->second);
        windows.erase (i);
        self.reset();
    }
}

void PluginWindow::valueTreeParentChanged (juce::ValueTree& v)
{
    if (v != watched || v.getParent().isValid())
        return;

    juce::MessageManager::callAsync ([sp = SafePointer<PluginWindow> (this)]
    {
        if (sp != nullptr && ! sp->watched.getParent().isValid())
            PluginWindows::close (sp->plugin);
    });
}

//==============================================================================
namespace PluginWindows
{
    void show (te::Plugin& plugin)
    {
        auto& windows = open();

        if (auto i = windows.find (keyOf (plugin)); i != windows.end())
        {
            // (A window still open for the device as it was, before an undo brought it back,
            // goes for one of the device as it is)
            if (&i->second->getPlugin() != &plugin)
            {
                auto old = std::move (i->second);
                windows.erase (i);
            }
            else
            {
                i->second->setVisible (true);
                i->second->toFront (true);
                return;
            }
        }

        // The control that asked keeps the keyboard
        auto oldFocus = juce::Component::SafePointer<juce::Component> (juce::Component::getCurrentlyFocusedComponent());

        if (auto win = PluginWindow::create (plugin, [] (te::Plugin& p) { close (p); }))
        {
            win->setVisible (true);
            win->toFront (oldFocus == nullptr);
            windows[keyOf (plugin)] = std::move (win);
        }

        if (oldFocus != nullptr)
            oldFocus->grabKeyboardFocus();
    }

    void close (te::Plugin& plugin)
    {
        auto& windows = open();

        if (auto i = windows.find (keyOf (plugin)); i != windows.end() && &i->second->getPlugin() == &plugin)
        {
            auto win = std::move (i->second);
            windows.erase (i);
        }
    }

    bool isShowing (te::Plugin& plugin)
    {
        auto* win = windowFor (plugin);
        return win != nullptr && win->isVisible();
    }

    juce::DocumentWindow* windowFor (te::Plugin& plugin)
    {
        auto& windows = open();
        auto i = windows.find (keyOf (plugin));
        return i != windows.end() && &i->second->getPlugin() == &plugin ? i->second.get() : nullptr;
    }

    void recreateContentAsync (te::Plugin& plugin)
    {
        if (auto* win = dynamic_cast<PluginWindow*> (windowFor (plugin)))
            win->recreateEditorAsync();
    }

    int numOpen()
    {
        return (int) open().size();
    }

    void closeAll()
    {
        auto windows = std::move (open());
        open().clear();
        windows.clear();
    }

    std::optional<juce::Point<int>> savedPosition (engine::OpenSong& song, uint64_t device)
    {
        if (auto p = positionIn (SongDevice::find (song.root(), device)))
            return juce::Point<int> { p->x, p->y };

        return {};
    }

    namespace
    {
        te::Plugin::Ptr deviceFor (engine::OpenSong& song, uint64_t device)
        {
            return te::findPluginForID (song.tracktionEdit(), te::EditItemID::fromRawID (device));
        }
    }

    void show (engine::OpenSong& song, uint64_t device)        { if (auto p = deviceFor (song, device)) show (*p); }

    // By the device's id alone, as the window's kept
    void close (engine::OpenSong& song, uint64_t device)
    {
        auto& windows = open();

        if (auto i = windows.find ({ &song.tracktionEdit(), device }); i != windows.end())
        {
            auto win = std::move (i->second);
            windows.erase (i);
        }
    }

    bool isShowing (engine::OpenSong& song, uint64_t device)
    {
        auto i = open().find ({ &song.tracktionEdit(), device });
        return i != open().end() && i->second->isVisible();
    }
}

} // namespace elsewhere
