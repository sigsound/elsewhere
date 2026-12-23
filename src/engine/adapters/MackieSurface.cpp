// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AutomationWriting.h"
#include "MackieSurface.h"
#include "Meters.h"
#include "EditSelection.h"
#include "EditSongWriter.h"
#include "OwnEngine.h"
#include "SongControl.h"
#include "../MackieDesk.h"
#include "../../Playback.h"
#include "../../io/adapters/DeviceLayer.h"
#include "InputSettings.h"
#include "../VolumeAndPan.h"
#include "../Values.h"

#include <atomic>
#include <mutex>

namespace elsewhere::engine::mackie
{
namespace
{
    class OwnSurface final : public te::ControlSurface,
                             private Host,
                             private juce::AsyncUpdater
    {
    public:
        explicit OwnSurface (te::ExternalControllerManager& ecm) : te::ControlSurface (ecm), surface (*this)
        {
            deviceDescription = surfaceName;
            needsMidiBackChannel = true;
            wantsClock = false;
            numberOfFaderChannels = 8;
            numCharactersForTrackNames = 6;
            numCharactersForAuxLabels = 6;
            numCharactersForParameterLabels = 6;
            numParameterControls = 8;
            numMarkers = 8;
            numCharactersForMarkerLabels = 6;
            deletable = false;
            wantsAuxBanks = true;
            needsMidiChannel = true;

            surface.oneTouchRecord = engine.getPropertyStorage().getProperty (te::SettingID::MCUoneTouchRecord, false);
        }

        ~OwnSurface() override
        {
            engine.getPropertyStorage().setProperty (te::SettingID::MCUoneTouchRecord, surface.oneTouchRecord);
            notifyListenersOfDeletion();

            for (auto& t : timers)
                t.stopTimer();

            cancelPendingUpdate();
        }

        //==============================================================================
        void initialiseDevice (bool) override       { surface.initialise(); }
        void shutDownDevice() override              { surface.shutDown(); }
        void updateMiscFeatures() override          { surface.updateMiscFeatures(); }

        void acceptMidiMessage (int, const juce::MidiMessage& m) override
        {
            surface.receive (0, m.getRawData(), (std::size_t) m.getRawDataSize());
        }

        void moveFader (int channel, float position) override
        {
            te::ControlSurface::moveFader (channel, position);
            surface.moveFader (channel, position);
        }

        void moveMasterLevelFader (float position) override
        {
            te::ControlSurface::moveMasterLevelFader (position);
            surface.moveMasterFader (position);
        }

        void movePanPot (int channel, float pan) override
        {
            te::ControlSurface::movePanPot (channel, pan);
            surface.movePan (channel, pan);
        }

        void moveAux (int channel, int auxNum, const char* bus, float position) override
        {
            te::ControlSurface::moveAux (channel, auxNum, bus, position);
            surface.moveAux (channel, auxNum, bus != nullptr ? bus : "", position);
        }

        void clearAux (int channel, int auxNum) override    { surface.clearAux (channel, auxNum); }

        void updateSoloAndMute (int channel, te::Track::MuteAndSoloLightState state, bool isBright) override
        {
            surface.updateSoloAndMute (channel, { (state & te::Track::soloLit) != 0, (state & te::Track::soloFlashing) != 0,
                                                  (state & te::Track::muteLit) != 0, (state & te::Track::muteFlashing) != 0 }, isBright);
        }

        void soloCountChanged (bool any) override                   { surface.soloCountChanged (any); }
        void trackSelectionChanged (int channel, bool on) override  { surface.trackSelectionChanged (channel, on); }
        void playStateChanged (bool on) override                    { surface.playStateChanged (on); }
        void recordStateChanged (bool on) override                  { surface.recordStateChanged (on); }
        void loopOnOffChanged (bool on) override                    { surface.loopChanged (on); }
        void punchOnOffChanged (bool on) override                   { surface.punchChanged (on); }
        void clickOnOffChanged (bool on) override                   { surface.clickChanged (on); }
        void snapOnOffChanged (bool on) override                    { surface.snapChanged (on); }
        void slaveOnOffChanged (bool on) override                   { surface.syncChanged (on); }
        void undoStatusChanged (bool u, bool r) override            { surface.undoStatusChanged (u, r); }
        void automationReadModeChanged (bool on) override           { surface.automationReadChanged (on); }
        void automationWriteModeChanged (bool on) override          { surface.automationWriteChanged (on); }

        void parameterChanged (int number, const te::ParameterSetting& setting) override
        {
            te::ControlSurface::parameterChanged (number, setting);
            surface.parameterChanged (number, setting.label, setting.valueDescription, setting.value);
        }

        void clearParameter (int number) override   { surface.clearParameter (number); }

        void faderBankChanged (int first, const juce::StringArray& names) override
        {
            std::vector<std::string> list;

            for (auto& n : names)
                list.push_back (n.toStdString());

            surface.faderBankChanged (first, list);
        }

        void channelLevelChanged (int channel, std::span<const float> levels) override  { surface.channelLevelChanged (channel, levels); }
        void masterLevelsChanged (std::span<const float>) override                      {}

        void timecodeChanged (int a, int b, int c, int ms, bool isBarsBeats, bool isFrames) override
        {
            surface.timecodeChanged (a, b, c, ms, isBarsBeats, isFrames);
        }

        void trackRecordEnabled (int channel, bool on) override     { surface.trackRecordEnabled (channel, on); }
        bool showingPluginParams() override                         { return surface.showingPluginParams(); }
        bool showingMarkers() override                              { return surface.showingMarkers(); }
        bool showingTracks() override                               { return true; }

        void markerChanged (int number, const te::MarkerSetting& m) override    { surface.markerChanged (number, m.number, m.label); }
        void clearMarker (int number) override                                  { surface.clearMarker (number); }
        void auxBankChanged (int bank) override                                 { surface.auxBankChanged (bank); }

        bool isWaiting() const
        {
            return timers[(size_t) Timer::assignment].isTimerRunning() || timers[(size_t) Timer::aux].isTimerRunning()
                     || isUpdatePending();
        }

    private:
        Surface surface;

        struct SurfaceTimer final : juce::Timer
        {
            std::function<void()> fire;
            void timerCallback() override   { fire(); }
        };

        std::array<SurfaceTimer, 3> timers;

        SurfaceTimer& timerFor (Timer t)
        {
            auto& timer = timers[(size_t) t];

            if (! timer.fire)
                timer.fire = [this, t] { surface.timerFired (t); };

            return timer;
        }

        bool canChange() const
        {
            if (auto tc = getTransport())
                return ! tc->isSafeRecording();

            return false;
        }

        //==============================================================================
        void send (int device, const std::uint8_t* data, std::size_t size) override
        {
            // No extenders: the main unit is the only device
            if (device == 0)
                sendMidiCommandToController (0, data, (int) size);
        }

        bool canChangeSong() override               { return canChange(); }
        bool playsInStop() override                 { auto* ed = getEdit(); return ed != nullptr && ed->playInStopEnabled; }
        bool showsBigInputMeters() override         { return engine.getUIBehaviour().getBigInputMetersMode(); }
        int firstParameter() override               { return getParamBankOffset(); }
        float zeroDbFaderPosition() override        { return Fader::positionFromDecibels (0.0f); }
        std::uint32_t nowMs() override              { return juce::Time::getMillisecondCounter(); }
        void pause (int ms) override                { juce::Thread::sleep (ms); }
        void startTimer (Timer t, int ms) override  { timerFor (t).startTimer (ms); }
        void stopTimer (Timer t) override           { timerFor (t).stopTimer(); }
        void displaysChanged() override             { triggerAsyncUpdate(); }
        void handleAsyncUpdate() override           { surface.showDisplays(); }

        bool isScrolling() override
        {
            auto& ecm = externalControllerManager;
            auto* ed = getEdit();
            return ed != nullptr && ecm.isScrollingEnabled ? ecm.isScrollingEnabled (*ed) : false;
        }

        int cpuPercent() override
        {
            return juce::roundToInt (DeviceLayer::getLoad (engine.getDeviceManager().deviceManager) * 100.0);
        }

        std::string describeAuxLevel (float position) override
        {
            return juce::Decibels::toString (Fader::decibelsFromPosition (position), 1, -96.0f).toStdString();
        }

        void perform (const Action& a) override
        {
            const int ch = a.channel;
            const float v = a.value;

            switch (a.command)
            {
                case Command::jogWheel:             userMovedJogWheel (v); break;
                case Command::fader:                userMovedFader (ch, v); break;
                case Command::masterFader:          userMovedMasterLevelFader (v); break;
                case Command::pan:                  userMovedPanPot (ch, v); break;
                case Command::parameter:            userMovedParameterControl (ch, v); break;
                case Command::aux:                  userMovedAux (ch, 0, v); break;
                case Command::pressParameter:       userPressedParameterControl (ch); break;
                case Command::pressAux:             userPressedAux (ch, 0); break;
                case Command::goToMarker:           userPressedGoToMarker (ch); break;
                case Command::rewind:               userChangedRewindButton (a.flag); break;
                case Command::fastForward:          userChangedFastForwardButton (a.flag); break;
                case Command::nudgeLeft:            userNudgedLeft(); break;
                case Command::nudgeRight:           userNudgedRight(); break;
                case Command::markerLeft:           userSkippedToNextMarkerLeft(); break;
                case Command::markerRight:          userSkippedToNextMarkerRight(); break;
                case Command::home:                 userPressedHome(); break;
                case Command::record:               userPressedRecord(); break;
                case Command::play:                 userPressedPlay(); break;
                case Command::stop:                 userPressedStop(); break;
                case Command::armAll:               userPressedArmAll(); break;
                case Command::solo:                 userPressedSolo (ch); break;
                case Command::soloIsolate:          userPressedSoloIsolate (ch); break;
                case Command::mute:                 userPressedMute (ch, a.flag); break;
                case Command::selectClip:           userSelectedClipInTrack (ch); break;
                case Command::selectPlugin:         userSelectedPluginInTrack (ch); break;
                case Command::recordEnable:         userPressedRecEnable (ch, a.flag); break;
                case Command::faderBanks:           userChangedFaderBanks (ch); break;
                case Command::beatsOrSeconds:       userToggledBeatsSecondsMode(); break;
                case Command::mutePluginsInTrack:   muteOrUnmutePluginsInTrack(); break;
                case Command::markIn:               userPressedMarkIn(); break;
                case Command::markOut:              userPressedMarkOut(); break;
                case Command::jumpToMarkIn:         userPressedJumpToMarkIn(); break;
                case Command::jumpToMarkOut:        userPressedJumpToMarkOut(); break;
                case Command::cut:                  userPressedCut(); break;
                case Command::copy:                 userPressedCopy(); break;
                case Command::paste:                userPressedPaste (a.flag); break;
                case Command::deleteSelected:       userPressedDelete (a.flag); break;
                case Command::zoomToFit:            userPressedZoomToFit(); break;
                case Command::zoomFitToTracks:      userPressedZoomFitToTracks(); break;
                case Command::previousMarker:       userPressedPreviousMarker(); break;
                case Command::nextMarker:           userPressedNextMarker(); break;
                case Command::createMarker:         userPressedCreateMarker(); break;
                case Command::insertTempo:          userPressedInsertTempoChange(); break;
                case Command::insertTimeSignature:  userPressedInsertTimeSigChange(); break;
                case Command::insertPitch:          userPressedInsertPitchChange(); break;
                case Command::save:                 userPressedSave(); break;
                case Command::saveAs:               userPressedSaveAs(); break;
                case Command::undo:                 userPressedUndo(); break;
                case Command::redo:                 userPressedRedo(); break;
                case Command::automationRead:       userPressedAutomationReading(); break;
                case Command::automationWrite:      userPressedAutomationWriting(); break;
                case Command::resetOverloads:       te::AppFunctions::resetOverloads(); break;
                case Command::freeze:               userPressedFreeze(); break;
                case Command::loop:                 userToggledLoopOnOff(); break;
                case Command::punch:                userToggledPunchOnOff(); break;
                case Command::click:                userToggledClickOnOff(); break;
                case Command::snap:                 userToggledSnapOnOff(); break;
                case Command::scroll:               userToggledScroll(); break;
                case Command::videoWindow:          userToggledVideoWindow(); break;
                case Command::sync:                 userToggledSlaveOnOff(); break;
                case Command::zoomTracksIn:         userZoomedTracksIn(); break;
                case Command::zoomTracksOut:        userZoomedTracksOut(); break;
                case Command::zoomIn:               userZoomedIn(); break;
                case Command::zoomOut:              userZoomedOut(); break;
                case Command::scrollTracksUp:       userScrolledTracksUp(); break;
                case Command::scrollTracksDown:     userScrolledTracksDown(); break;
                case Command::scrollTracksLeft:     userScrolledTracksLeft(); break;
                case Command::scrollTracksRight:    userScrolledTracksRight(); break;
                case Command::parameterBank:        userChangedParameterBank (ch); break;
                case Command::markerBank:           userChangedMarkerBank (ch); break;
                case Command::auxBank:              userChangedAuxBank (ch); break;
                case Command::updateDeviceState:    updateDeviceState(); break;
                case Command::redrawSelectedPlugin: redrawSelectedPlugin(); break;

                case Command::zoomToSelection:
                    if (canChange())
                        te::AppFunctions::zoomToSelection();
                    break;

                case Command::showProjects:
                    if (getEdit() == nullptr || canChange())
                        te::AppFunctions::showProjectScreen();
                    break;

                case Command::showSettings:
                    if (getEdit() == nullptr || canChange())
                        te::AppFunctions::showSettingsScreen();
                    break;

                case Command::showSong:
                    if (getEdit() == nullptr || canChange())
                        te::AppFunctions::showEditScreen();
                    break;

                case Command::masterPlugins:
                    if (canChange())
                    {
                        auto& masterPlugins = getEdit()->getMasterPluginList();
                        int numEnabled = 0;

                        for (auto f : masterPlugins)
                            if (f->isEnabled())
                                ++numEnabled;

                        const bool enabled = numEnabled < masterPlugins.size();

                        for (auto f : masterPlugins)
                            engine::edits::setDeviceEnabled (*f, enabled);
                    }
                    break;

                case Command::bigInputMeters:
                    engine.getUIBehaviour().setBigInputMetersMode (! engine.getUIBehaviour().getBigInputMetersMode());
                    break;

                case Command::playInStop:
                    if (auto ed = getEdit())
                        ed->playInStopEnabled = ! ed->playInStopEnabled;
                    break;

                case Command::selectOther:
                {
                    using R = te::SelectableClass::Relationship;
                    const R ways[] = { R::moveUp, R::moveDown, R::moveLeft, R::moveRight };
                    selectOtherObject (ways[juce::jlimit (0, 3, ch)], a.flag);
                    break;
                }

                case Command::pluginPreset:
                    if (owner != nullptr)
                        owner->changePluginPreset (ch);
                    break;

                case Command::footswitch:
                {
                    // As keys the focused control can take: Mackie's own key codes
                    const juce::KeyPress key (ch == 1 ? 0x123001 : 0x123002);

                    if (auto focused = juce::Component::getCurrentlyFocusedComponent())
                        focused->keyPressed (key);
                    break;
                }
            }
        }

        JUCE_DECLARE_NON_COPYABLE (OwnSurface)
    };
}

//==============================================================================
struct EngineSurface::Impl final : private Mixer,
                                   private juce::AsyncUpdater
{
    Impl (te::Engine& e, const juce::String& n) : engine (e), name (n), desk (*this)
    {
        auto& storage = engine.getPropertyStorage();
        inputName = storage.getPropertyItem (te::SettingID::externControlIn, name).toString();
        outputName = storage.getPropertyItem (te::SettingID::externControlOut, name).toString();
        desk.surface().oneTouchRecord = storage.getProperty (te::SettingID::MCUoneTouchRecord, false);

        following.fire = [this] { follow(); };
        metering.fire = [this] { desk.showLevels(); };
        blinking.fire = [this] { desk.blink(); };
        restarting.fire = [this] { restart(); };

        for (int i = 0; i < 3; ++i)
            timers[(size_t) i].fire = [this, i] { desk.surface().timerFired ((Timer) i); };

        portsListener = DeviceLayer::addPortsListener ([this] { connect(); });
        connect();
    }

    ~Impl() override
    {
        DeviceLayer::removePortsListener (portsListener);
        input.reset();      // nothing more comes in

        engine.getPropertyStorage().setProperty (te::SettingID::MCUoneTouchRecord, desk.surface().oneTouchRecord);

        if (output != nullptr)
            desk.stop();

        for (auto* t : allTimers())
            t->stopTimer();

        cancelPendingUpdate();
        detach();
        output.reset();
    }

    //==============================================================================
    void setPorts (const juce::String& in, const juce::String& out)
    {
        auto& storage = engine.getPropertyStorage();

        if (in != inputName)
        {
            inputName = in;
            storage.setPropertyItem (te::SettingID::externControlIn, name, in);
        }

        if (out != outputName)
        {
            outputName = out;
            storage.setPropertyItem (te::SettingID::externControlOut, name, out);
        }

        connect();
    }

    /** Opens the ports chosen, as they come and go; the surface starts afresh soon after. */
    void connect()
    {
        const auto inputs = DeviceLayer::getMidiInputNames(), outputs = DeviceLayer::getMidiOutputNames();
        bool changed = false;

        if (input != nullptr && (openInput != inputName || ! inputs.contains (openInput)))
        {
            input.reset();
            openInput = {};
            changed = true;
        }

        if (input == nullptr && inputName.isNotEmpty() && inputs.contains (inputName))
        {
            input = DeviceLayer::openOwnMidiInput (inputName, [this] (const std::uint8_t* data, std::size_t size)
            {
                {
                    const std::lock_guard<std::mutex> sl (incomingLock);
                    incoming.emplace_back (data, data + size);
                }

                triggerAsyncUpdate();
            });

            if (input != nullptr)
            {
                openInput = inputName;
                changed = true;
            }
        }

        if (output != nullptr && (openOutput != outputName || ! outputs.contains (openOutput)))
        {
            output.reset();
            openOutput = {};
            changed = true;
        }

        if (output == nullptr && outputName.isNotEmpty() && outputs.contains (outputName))
        {
            output = DeviceLayer::openOwnMidiOutput (outputName);

            if (output != nullptr)
            {
                openOutput = outputName;
                changed = true;
            }
        }

        if (changed)
        {
            for (auto* t : { &following, &metering, &blinking })
                t->stopTimer();

            restarting.startTimer (100);
        }
    }

    void restart()
    {
        restarting.stopTimer();

        if (output != nullptr)
            desk.start();

        if (isOn())
        {
            following.startTimer (40);
            metering.startTimer (20);
            blinking.startTimer (750);
        }
    }

    bool isOn() const   { return input != nullptr; }

    //==============================================================================
    void attach (te::Edit& e, engine::EditSelection* s, std::function<bool (const te::Track&)> visible)
    {
        edit = &e;
        selection = s;
        isVisible = std::move (visible);
        shownPlugin = nullptr;
        desk.songChanged();
    }

    void detach()
    {
        if (edit == nullptr)
            return;

        for (auto& m : meters)
        {
            m.tap.reset();
            m.edit = nullptr;
            m.device = 0;
        }

        edit = nullptr;
        selection = nullptr;
        shownPlugin = nullptr;
        desk.songChanged();
    }

    void follow()
    {
        // The device shown is the one last picked on its own
        if (auto* sm = selection.get(); sm != nullptr && sm->getNumObjectsSelected() == 1)
            if (auto* p = dynamic_cast<te::Plugin*> (sm->getSelectedObjects()[0]); p != nullptr && p != shownPlugin.get())
                shownPlugin = p;

        desk.follow();
    }

    juce::Array<te::Track*> channelTracks() const
    {
        juce::Array<te::Track*> list;

        if (edit != nullptr && isVisible)
        {
            edit->visitAllTracksRecursive ([&] (te::Track& t)
            {
                if (isVisible (t))
                    list.add (&t);

                return true;
            });
        }

        return list;
    }

    te::Track* track (int index) const      { return channelTracks()[index]; }

    bool isWaiting() const
    {
        {
            const std::lock_guard<std::mutex> sl (const_cast<std::mutex&> (incomingLock));

            if (! incoming.empty())
                return true;
        }

        return isUpdatePending() || restarting.isTimerRunning()
                || timers[(size_t) Timer::assignment].isTimerRunning() || timers[(size_t) Timer::aux].isTimerRunning();
    }

    void receive (const std::uint8_t* data, std::size_t size)
    {
        desk.receive (data, size);
    }

    te::Engine& engine;
    const juce::String name;
    Desk desk;
    juce::String inputName, outputName;
    te::Edit* edit = nullptr;

private:
    struct Ticker final : juce::Timer
    {
        std::function<void()> fire;
        void timerCallback() override   { fire(); }
    };

    struct Meter
    {
        const te::Edit* edit = nullptr;             // the song, and its track's level meter, by id
        uint64_t device = 0;
        std::unique_ptr<engine::Meters::Tap> tap;
    };

    juce::WeakReference<engine::EditSelection> selection;
    std::function<bool (const te::Track&)> isVisible;
    te::Selectable::WeakRef shownPlugin;
    std::vector<SongControl> shownParameters;      // the shown device's controls, known by id

    const SongControl* shownParameter (int index) const
    {
        return juce::isPositiveAndBelow (index, (int) shownParameters.size()) ? &shownParameters[(size_t) index] : nullptr;
    }

    std::unique_ptr<DeviceLayer::OwnMidiInput> input;
    std::unique_ptr<DeviceLayer::OwnMidiOutput> output;
    juce::String openInput, openOutput;
    int portsListener = 0;

    std::mutex incomingLock;
    std::vector<std::vector<std::uint8_t>> incoming;
    std::atomic<bool> displaysPending { false };

    Ticker following, metering, blinking, restarting;
    std::array<Ticker, 3> timers;
    std::array<Meter, Desk::numFaders> meters;

    std::vector<juce::Timer*> allTimers()
    {
        return { &following, &metering, &blinking, &restarting, &timers[0], &timers[1], &timers[2] };
    }

    void handleAsyncUpdate() override
    {
        std::vector<std::vector<std::uint8_t>> messages;

        {
            const std::lock_guard<std::mutex> sl (incomingLock);
            messages.swap (incoming);
        }

        for (auto& m : messages)
            desk.receive (m.data(), m.size());

        if (displaysPending.exchange (false))
            desk.surface().showDisplays();
    }

    //==============================================================================
    // What the desk reads
    bool hasSong() override             { return edit != nullptr; }
    int numChannels() override          { return channelTracks().size(); }

    Channel channel (int index) override
    {
        Channel c;
        c.fader = zeroDbFaderPosition();

        auto* t = track (index);

        if (t == nullptr)
            return c;

        c.name = t->getName().toStdString();

        if (auto* at = dynamic_cast<te::AudioTrack*> (t))
        {
            if (auto vp = at->getVolumePlugin())
            {
                c.fader = vp->getSliderPos();
                c.pan = vp->getPan();
            }

            for (auto& in : edits::inputsGoingTo (*edit, at->itemID))
                c.recording = c.recording || in.armed;
        }
        else if (auto* ft = dynamic_cast<te::FolderTrack*> (t))
        {
            if (auto vca = ft->getVCAPlugin())
                c.fader = vca->getSliderPos();
        }

        const auto flags = t->getMuteAndSoloLightState();
        c.lights = { (flags & te::Track::soloLit) != 0, (flags & te::Track::soloFlashing) != 0,
                     (flags & te::Track::muteLit) != 0, (flags & te::Track::muteFlashing) != 0 };

        if (auto* sm = selection.get())
            c.selected = sm->isSelected (t);

        return c;
    }

    float masterFader() override
    {
        if (auto mv = edit->getMasterVolumePlugin())
            return mv->getSliderPos();

        return zeroDbFaderPosition();
    }

    bool anySoloed() override           { return edit->areAnyTracksSolo(); }

    Switches switches() override
    {
        auto& automation = edit->getAutomationRecordManager();
        Playback playback (*edit);
        Switches s;
        s.playing = playback.isPlaying();
        s.recording = playback.isRecording();
        s.readingAutomation = automation.isReadingAutomation();
        s.writingAutomation = AutomationWriting::isOn (*edit);
        s.snap = song::snapsOf (songOf (*edit));
        s.loop = loopBraceOf (*edit).looping;
        s.click = edit->clickTrackEnabled;
        s.punch = loopBraceOf (*edit).punching;
        s.sync = edit->isTimecodeSyncEnabled();
        s.playInStop = playsInStop();
        s.scrolling = isScrolling();
        s.bigInputMeters = showsBigInputMeters();
        return s;
    }

    Timecode timecode() override
    {
        juce::String parts[4];
        const auto format = edit->getTimecodeFormat();
        format.getPartStrings (te::TimecodeDuration::fromSecondsOnly (te::TimeDuration::fromSeconds (Playback (*edit).getPosition())),
                               edit->tempoSequence, false, parts);

        Timecode t;
        t.isBarsBeats = format.isBarsBeats();
        t.isFrames = format.isSMPTE();

        if (t.isBarsBeats)
        {
            t.barsOrHours = parts[2].getIntValue();
            t.beatsOrMinutes = parts[1].getIntValue();
            t.ticksOrSeconds = parts[0].getIntValue();
        }
        else
        {
            t.barsOrHours = parts[3].getIntValue();
            t.beatsOrMinutes = parts[2].getIntValue();
            t.ticksOrSeconds = parts[1].getIntValue();
            t.millisecs = parts[0].getIntValue();
        }

        return t;
    }

    std::vector<Marker> markers() override
    {
        std::vector<Marker> list;

        for (auto* m : edit->getMarkerManager().getMarkers())
            list.push_back ({ m->getMarkerID(), m->getName().toStdString() });

        return list;
    }

    te::Plugin* currentPlugin() const   { return dynamic_cast<te::Plugin*> (shownPlugin.get()); }

    ShownDevice shownDevice() override
    {
        shownParameters.clear();
        ShownDevice d;

        if (auto* p = currentPlugin())
        {
            // (the list in the order Tracktion shows them, each known by its device's id and its own)
            for (auto* param : p->getFlattenedParameterTree())
                if (const SongControl control (*param); control)
                    shownParameters.push_back (control);

            d.id = p->itemID.getRawID();
            d.name = p->getName().toStdString();
            d.numParameters = (int) shownParameters.size();

            if (auto* t = p->getOwnerTrack())
                d.trackName = t->getName().toStdString();
        }

        return d;
    }

    Parameter parameter (int index) override
    {
        Parameter result;

        if (auto* control = shownParameter (index))
        {
            // Its name (a hosted plug-in's cut to fit), where it's set, and how it reads now
            const auto name = control->name();
            result.shortName = (control->isHosted() ? name.substring (0, Desk::numLabelChars) : name).toStdString();
            result.value = juce::jlimit (0.0f, 1.0f, control->range().convertTo0to1 (control->value()));
            result.valueText = control->currentText().toStdString();
        }

        return result;
    }

    void levels (int index, std::vector<float>& out) override
    {
        const int slot = index - desk.firstChannel();

        if (slot < 0 || slot >= Desk::numFaders)
            return;

        // The track's level meter, found by the engine from the track's node
        te::Edit* edit = nullptr;
        uint64_t device = 0;

        if (auto* t = track (index))
        {
            edit = &t->edit;
            EditSongWriter w (t->edit);

            if (auto* n = w.nodeFor (t->state))
                if (auto* lm = song::levelMeterOf (w.root(), *n))
                    device = Values::getId (*lm, "id");
        }

        auto& m = meters[(size_t) slot];

        if (m.edit != edit || m.device != device)
        {
            m.tap.reset();
            m.edit = edit;
            m.device = device;

            if (edit != nullptr && device != 0)
                m.tap = std::make_unique<engine::Meters::Tap> (*edit, device);
        }

        if (m.tap == nullptr)
            return;

        for (int i = 0; i < m.tap->getNumChannels(); ++i)
            out.push_back (Fader::gainFromDecibels (m.tap->takeLevel (i)));
    }

    //==============================================================================
    // What the surface needs
    void send (int device, const std::uint8_t* data, std::size_t size) override
    {
        // No extenders: the main unit is the only device
        if (device == 0 && output != nullptr)
            output->send (data, size);
    }

    bool safeRecording() const          { return edit != nullptr && edit->getTransport().isSafeRecording(); }
    bool canChangeSong() override       { return edit != nullptr && ! safeRecording(); }
    bool playsInStop() override         { return edit != nullptr && edit->playInStopEnabled; }
    bool showsBigInputMeters() override { return engine.getUIBehaviour().getBigInputMetersMode(); }
    float zeroDbFaderPosition() override    { return Fader::positionFromDecibels (0.0f); }
    std::uint32_t nowMs() override      { return juce::Time::getMillisecondCounter(); }
    void pause (int ms) override        { juce::Thread::sleep (ms); }
    void startTimer (Timer t, int ms) override  { timers[(size_t) t].startTimer (ms); }
    void stopTimer (Timer t) override   { timers[(size_t) t].stopTimer(); }
    void displaysChanged() override     { displaysPending = true; triggerAsyncUpdate(); }

    bool isScrolling() override
    {
        auto& ecm = engine.getExternalControllerManager();
        return edit != nullptr && ecm.isScrollingEnabled ? ecm.isScrollingEnabled (*edit) : false;
    }

    int cpuPercent() override
    {
        return juce::roundToInt (DeviceLayer::getLoad (engine.getDeviceManager().deviceManager) * 100.0);
    }

    std::string describeAuxLevel (float position) override
    {
        return juce::Decibels::toString (Fader::decibelsFromPosition (position), 1, -96.0f).toStdString();
    }

    //==============================================================================
    // What the surface asks for
    te::Edit* editIfOnEditScreen() const
    {
        return engine.getUIBehaviour().getCurrentlyFocusedEdit() == edit ? edit : nullptr;
    }

    static void flipMonitoringIfNotAutomatic (te::InputDevice& in)
    {
        using M = inputs::Monitor;
        const auto now = inputSettingsOf (in).monitor;

        if (now == M::on)
            setInputMonitor (in, M::off);
        else if (now == M::off)
            setInputMonitor (in, M::on);
    }

    void setRecordEnabled (int index, bool monitoring)
    {
        auto* ed = editIfOnEditScreen();
        auto* t = ed != nullptr ? track (index) : nullptr;

        if (t == nullptr)
            return;

        // (the inputs going to the track as the song has them: no instance of Tracktion's needed)
        std::vector<te::InputDevice*> active, inactive;

        for (auto& in : edits::inputsGoingTo (*ed, t->itemID))
            (in.armed ? active : inactive).push_back (in.device);

        if (monitoring)
        {
            for (auto* in : active)     flipMonitoringIfNotAutomatic (*in);
            for (auto* in : inactive)   flipMonitoringIfNotAutomatic (*in);
            return;
        }

        // (each armed from its device, a track's own input too, as the song has it)
        auto arm = [ed, id = t->itemID] (te::InputDevice& d, bool armed)
        {
            [[maybe_unused]] auto r = edits::setRecordingEnabled (*ed, d, id, armed);
        };

        if (! active.empty())
            for (auto* in : active)
                arm (*in, false);
        else
            for (auto* in : inactive)
                arm (*in, true);

        if (! active.empty() || ! inactive.empty())
            ed->restartPlayback();
    }

    void perform (const Action& a) override
    {
        const int ch = a.channel;
        const float v = a.value;
        const bool ok = ! safeRecording();
        using AF = void (*)();

        const auto app = [ok] (AF f)
        {
            if (ok)
                f();
        };

        switch (a.command)
        {
            case Command::fader:
                if (! ok)
                    break;

                if (auto* at = dynamic_cast<te::AudioTrack*> (track (ch)))
                {
                    if (auto vp = at->getVolumePlugin())
                        elsewhere::SongControl (*vp->volParam).set (juce::jlimit (0.0f, 1.0f, v));
                    else if (ch - desk.firstChannel() < Desk::numFaders)
                        desk.surface().moveFader (ch - desk.firstChannel(), zeroDbFaderPosition());
                }
                else if (auto* ft = dynamic_cast<te::FolderTrack*> (track (ch)))
                {
                    if (auto vca = ft->getVCAPlugin())
                        vca->setSliderPos (v);
                    else if (auto vp = ft->getVolumePlugin())
                        elsewhere::SongControl (*vp->volParam).set (juce::jlimit (0.0f, 1.0f, v));
                    else if (ch - desk.firstChannel() < Desk::numFaders)
                        desk.surface().moveFader (ch - desk.firstChannel(), zeroDbFaderPosition());
                }
                break;

            case Command::masterFader:
                if (ok && edit != nullptr)
                    if (auto mv = edit->getMasterVolumePlugin())
                        elsewhere::SongControl (*mv->volParam).set (juce::jlimit (0.0f, 1.0f, v));
                break;

            case Command::pan:
                if (! ok)
                    break;

                if (auto* at = dynamic_cast<te::AudioTrack*> (track (ch)))
                {
                    if (auto vp = at->getVolumePlugin())
                        elsewhere::SongControl (*vp->panParam).set (Fader::panSnappedToCentre (v));
                }
                else if (auto* ft = dynamic_cast<te::FolderTrack*> (track (ch)))
                {
                    if (auto vp = ft->getVolumePlugin())
                        elsewhere::SongControl (*vp->panParam).set (Fader::panSnappedToCentre (v));
                }
                break;

            case Command::parameter:
                if (ok)
                    if (auto* control = shownParameter (ch))
                        control->setNormalised (v);
                break;

            case Command::pressParameter:
                // (a press steps a control through its states; none of the devices' do)
                break;

            case Command::aux:
                if (ok)
                    if (auto* at = dynamic_cast<te::AudioTrack*> (track (ch)))
                        if (auto* aux = at->getAuxSendPlugin (desk.sendBank(), te::AuxPosition::byBus))
                            elsewhere::SongControl (*aux->gain).set (v);   // (its level as a fader position)
                break;

            case Command::pressAux:
                if (ok)
                    if (auto* at = dynamic_cast<te::AudioTrack*> (track (ch)))
                        if (auto* aux = at->getAuxSendPlugin (desk.sendBank()))
                            aux->setMute (! aux->isMute());
                break;

            case Command::goToMarker:
                if (ok && edit != nullptr)
                    if (auto m = edit->getMarkerManager().getMarkers()[ch])
                        Playback (*edit).setPosition (m->getPosition().getStart().inSeconds());
                break;

            case Command::rewind:
                if (ok && edit != nullptr)
                    Playback (*edit).wind (false, a.flag);
                break;

            case Command::fastForward:
                if (ok && edit != nullptr)
                    Playback (*edit).wind (true, a.flag);
                break;

            case Command::jogWheel:
                if (ok && edit != nullptr)
                    Playback (*edit).jog (v);
                break;

            case Command::stop:
                if (ok && edit != nullptr)
                    Playback (*edit).stopOrReturnToZero();
                break;

            case Command::solo:
                if (ok)
                    if (auto* t = track (ch))
                        edits::setSoloed (*t, ! t->isSolo (false));
                break;

            case Command::soloIsolate:
                if (ok)
                    if (auto* t = track (ch))
                        edits::setSoloIsolated (*t, ! t->isSoloIsolate (false));
                break;

            case Command::mute:
                if (ok)
                {
                    if (auto* t = track (ch))
                    {
                        if (! a.flag)
                            edits::setMuted (*t, ! t->isMuted (false));
                        else if (auto* at = dynamic_cast<te::AudioTrack*> (t))
                            if (auto vp = at->getVolumePlugin())
                                vp->muteOrUnmute();
                    }
                }
                break;

            case Command::selectClip:
                if (ok)
                    if (auto* sm = selection.get())
                        if (auto* t = track (ch); t != nullptr && t->getNumTrackItems() > 0)
                            if (auto* item = t->getTrackItem (0))
                                sm->selectOnly (item);
                break;

            case Command::selectPlugin:
                if (ok)
                    if (auto* sm = selection.get())
                        if (auto* t = track (ch))
                            if (auto p = t->pluginList.getPlugins().getFirst())
                                sm->selectOnly (p.get());
                break;

            case Command::recordEnable:
                if (ok)
                    setRecordEnabled (ch, a.flag);
                break;

            case Command::mutePluginsInTrack:
                if (auto* p = currentPlugin())
                    if (auto* t = p->getOwnerTrack())
                        t->flipAllPluginsEnablement();
                break;

            case Command::masterPlugins:
                if (canChangeSong())
                {
                    auto& masterPlugins = edit->getMasterPluginList();
                    int numEnabled = 0;

                    for (auto f : masterPlugins)
                        if (f->isEnabled())
                            ++numEnabled;

                    const bool enabled = numEnabled < masterPlugins.size();

                    for (auto f : masterPlugins)
                        engine::edits::setDeviceEnabled (*f, enabled);
                }
                break;

            case Command::createMarker:
                if (ok)
                    if (auto* ed = editIfOnEditScreen())
                        if (auto marker = ed->getMarkerManager().createMarker (-1, te::TimePosition::fromSeconds (Playback (*ed).getPosition()), {}, nullptr))
                            if (auto* sm = selection.get())
                                sm->selectOnly (marker.get());
                break;

            case Command::automationRead:
                if (ok && edit != nullptr)
                    edit->getAutomationRecordManager().setReadingAutomation (! edit->getAutomationRecordManager().isReadingAutomation());
                break;

            case Command::automationWrite:
                if (ok && edit != nullptr)
                    AutomationWriting::setOn (*edit, ! AutomationWriting::isOn (*edit));
                break;

            case Command::selectOther:
                if (auto* sm = selection.get())
                {
                    using R = te::SelectableClass::Relationship;
                    const R ways[] = { R::moveUp, R::moveDown, R::moveLeft, R::moveRight };
                    auto* p = currentPlugin();

                    // (moving from it to what's beside it isn't offered: nothing says what's beside what)
                    juce::ignoreUnused (ways);

                    if (a.flag && p != nullptr && ! sm->isSelected (p))
                        sm->selectOnly (p);
                }
                break;

            case Command::pluginPreset:
                if (auto* ep = dynamic_cast<te::ExternalPlugin*> (currentPlugin()))
                    if (ep->getNumPrograms() > 1)
                        ep->setCurrentProgram (juce::jlimit (0, ep->getNumPrograms() - 1, ep->getCurrentProgram() + ch), true);
                break;

            case Command::zoomToSelection:
                if (canChangeSong())
                    te::AppFunctions::zoomToSelection();
                break;

            case Command::showProjects:
                if (edit == nullptr || canChangeSong())
                    te::AppFunctions::showProjectScreen();
                break;

            case Command::showSettings:
                if (edit == nullptr || canChangeSong())
                    te::AppFunctions::showSettingsScreen();
                break;

            case Command::showSong:
                if (edit == nullptr || canChangeSong())
                    te::AppFunctions::showEditScreen();
                break;

            case Command::bigInputMeters:
                engine.getUIBehaviour().setBigInputMetersMode (! engine.getUIBehaviour().getBigInputMetersMode());
                break;

            case Command::playInStop:
                if (edit != nullptr)
                    edit->playInStopEnabled = ! edit->playInStopEnabled;
                break;

            case Command::resetOverloads:
                te::AppFunctions::resetOverloads();
                break;

            case Command::footswitch:
            {
                // As keys the focused control can take: Mackie's own key codes
                const juce::KeyPress key (ch == 1 ? 0x123001 : 0x123002);

                if (auto focused = juce::Component::getCurrentlyFocusedComponent())
                    focused->keyPressed (key);
                break;
            }

            // The loop's ends set where the play head is, by the engine: the other end kept,
            // or moved to it where it's crossed over
            case Command::markIn:
            case Command::markOut:
                if (ok && edit != nullptr)
                {
                    Playback p (*edit);
                    const auto at = std::max (0.0, p.getPosition());
                    const auto r = p.getLoopRange();
                    p.setLoopRange (a.command == Command::markIn ? engine::TimeRange { at, std::max (r.end, at) }
                                                                 : engine::TimeRange { std::min (r.start, at), at });
                }
                break;
            case Command::nudgeLeft:            app (&te::AppFunctions::nudgeLeft); break;
            case Command::nudgeRight:           app (&te::AppFunctions::nudgeRight); break;
            case Command::markerLeft:           app (&te::AppFunctions::tabBack); break;
            case Command::markerRight:          app (&te::AppFunctions::tabForward); break;
            case Command::home:                 app (&te::AppFunctions::goToStart); break;
            // The same as the app's own buttons: recording runs up to a punch-in or from the loop's top
            case Command::record:               if (ok && edit != nullptr) Playback (*edit).toggleRecord(); break;
            case Command::play:                 if (ok && edit != nullptr) Playback (*edit).togglePlay(); break;
            case Command::armAll:               app (&te::AppFunctions::armOrDisarmAllInputs); break;
            case Command::beatsOrSeconds:       app (&te::AppFunctions::toggleTimecode); break;
            case Command::jumpToMarkIn:
            case Command::jumpToMarkOut:
                if (ok && edit != nullptr)
                {
                    Playback p (*edit);
                    const auto r = p.getLoopRange();
                    p.setPosition (a.command == Command::jumpToMarkIn ? r.start : r.end);
                }
                break;
            case Command::cut:                  app (&te::AppFunctions::cut); break;
            case Command::copy:                 app (&te::AppFunctions::copy); break;
            case Command::paste:                app (a.flag ? &te::AppFunctions::insertPaste : &te::AppFunctions::paste); break;
            case Command::deleteSelected:       app (a.flag ? &te::AppFunctions::deleteRegion : &te::AppFunctions::deleteSelected); break;
            case Command::zoomToFit:            app (&te::AppFunctions::zoomToFitHorizontally); break;
            case Command::zoomFitToTracks:      app (&te::AppFunctions::zoomToFitVertically); break;
            // To the song's marker before or after the play head (more than a millisecond away),
            // staying put with none
            case Command::previousMarker:
            case Command::nextMarker:
                if (ok && edit != nullptr)
                {
                    Playback p (*edit);
                    const auto& root = engine::songOf (*edit);
                    const auto now = p.getPosition();

                    if (auto* m = a.command == Command::nextMarker ? engine::song::markerAfter (root, now)
                                                                   : engine::song::markerBefore (root, now))
                        p.setPosition (engine::song::placeOf (*m).start);
                }
                break;
            case Command::insertTempo:          app (&te::AppFunctions::insertTempoChange); break;
            case Command::insertTimeSignature:  app (&te::AppFunctions::insertTimeSigChange); break;
            case Command::insertPitch:          app (&te::AppFunctions::insertPitchChange); break;
            case Command::save:                 app (&te::AppFunctions::saveEdit); break;
            case Command::saveAs:               app (&te::AppFunctions::saveEditAs); break;
            case Command::undo:                 app (&te::AppFunctions::undo); break;
            case Command::redo:                 app (&te::AppFunctions::redo); break;
            case Command::freeze:               app (&te::AppFunctions::toggleTrackFreeze); break;
            // Looping and punching in turned on and off by the engine, as the app's own buttons
            // do (a recording stopped first, before punching's changed)
            case Command::loop:
                if (ok && edit != nullptr)
                {
                    Playback p (*edit);
                    p.setLooping (! p.isLooping());
                }
                break;

            case Command::punch:
                if (ok && edit != nullptr)
                {
                    Playback p (*edit);

                    if (p.isRecording())
                        p.stop();

                    p.setPunching (! p.isPunching());
                }
                break;
            case Command::click:                app (&te::AppFunctions::toggleClick); break;
            case Command::snap:                 app (&te::AppFunctions::toggleSnap); break;
            case Command::scroll:               app (&te::AppFunctions::toggleScroll); break;
            case Command::videoWindow:          app (&te::AppFunctions::showHideVideo); break;
            case Command::sync:                 app (&te::AppFunctions::toggleMidiChase); break;
            case Command::zoomTracksIn:         app (&te::AppFunctions::zoomTracksIn); break;
            case Command::zoomTracksOut:        app (&te::AppFunctions::zoomTracksOut); break;
            case Command::zoomIn:               app (&te::AppFunctions::zoomIn); break;
            case Command::zoomOut:              app (&te::AppFunctions::zoomOut); break;
            case Command::scrollTracksUp:       app (&te::AppFunctions::scrollTracksUp); break;
            case Command::scrollTracksDown:     app (&te::AppFunctions::scrollTracksDown); break;
            case Command::scrollTracksLeft:     app (&te::AppFunctions::scrollTracksLeft); break;
            case Command::scrollTracksRight:    app (&te::AppFunctions::scrollTracksRight); break;

            // The desk's own
            case Command::faderBanks:
            case Command::parameterBank:
            case Command::markerBank:
            case Command::auxBank:
            case Command::updateDeviceState:
            case Command::redrawSelectedPlugin:
                break;
        }
    }

    JUCE_DECLARE_NON_COPYABLE (Impl)
};

//==============================================================================
EngineSurface::EngineSurface (te::Engine& e, const juce::String& n) : impl (std::make_unique<Impl> (e, n)) {}
EngineSurface::~EngineSurface() = default;

juce::String EngineSurface::getInputPort() const            { return impl->inputName; }
juce::String EngineSurface::getOutputPort() const           { return impl->outputName; }
void EngineSurface::setInputPort (const juce::String& s)    { impl->setPorts (s, impl->outputName); }
void EngineSurface::setOutputPort (const juce::String& s)   { impl->setPorts (impl->inputName, s); }
juce::StringArray EngineSurface::getInputPorts()            { return DeviceLayer::getMidiInputNames(); }
juce::StringArray EngineSurface::getOutputPorts()           { return DeviceLayer::getMidiOutputNames(); }
bool EngineSurface::isOn() const                            { return impl->isOn(); }
te::Edit* EngineSurface::getEdit() const                    { return impl->edit; }
te::Track* EngineSurface::getChannelTrack (int i) const     { return impl->track (i); }
int EngineSurface::getNumChannels() const                   { return impl->channelTracks().size(); }
void EngineSurface::receive (const std::uint8_t* d, std::size_t n)  { impl->receive (d, n); }
bool EngineSurface::isWaiting() const                       { return impl->isWaiting(); }
void EngineSurface::follow()                                { impl->follow(); }
void EngineSurface::detach()                                { impl->detach(); }

void EngineSurface::attach (te::Edit& e, engine::EditSelection* sm, std::function<bool (const te::Track&)> isVisible)
{
    impl->attach (e, sm, std::move (isVisible));
}

//==============================================================================
static std::unique_ptr<EngineSurface>& appSurface()
{
    static std::unique_ptr<EngineSurface> s;
    return s;
}

bool isOwn()
{
    return engine::isOwn() && DeviceLayer::isOwn();
}

void addSurface (te::Engine& engine)
{
    if (isOwn() && appSurface() == nullptr)
        appSurface() = std::make_unique<EngineSurface> (engine, surfaceName);
}

void removeSurface()
{
    appSurface().reset();
}

EngineSurface* getSurface()
{
    return appSurface().get();
}

te::ControlSurface* createSurface (te::ExternalControllerManager& ecm)
{
    return new OwnSurface (ecm);
}

bool isWaiting (te::ControlSurface& s)
{
    auto* own = dynamic_cast<OwnSurface*> (&s);
    return own != nullptr && own->isWaiting();
}

} // namespace elsewhere::engine::mackie
