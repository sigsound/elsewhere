// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MackieSurface.h"
#include "OwnEngine.h"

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
        float zeroDbFaderPosition() override        { return te::decibelsToVolumeFaderPosition (0.0f); }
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
            return juce::roundToInt (engine.getDeviceManager().getCpuUsage() * 100.0f);
        }

        std::string describeAuxLevel (float position) override
        {
            return juce::Decibels::toString (te::volumeFaderPositionToDB (position), 1, -96.0f).toStdString();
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
                            f->setEnabled (enabled);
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

bool isOwn()
{
    return engine::isOwn();
}

void addSurface (te::Engine& engine)
{
    if (isOwn())
        engine.getExternalControllerManager().addController (new OwnSurface (engine.getExternalControllerManager()));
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
