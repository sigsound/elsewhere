// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

/**
    Mackie Control: the protocol most fader surfaces speak. A `Surface` reads what the surface
    sends (faders, V-Pots, buttons, the jog wheel) as actions for the app, and shows the app's
    state on it: motor faders, V-Pot rings, button lights, the displays, the timecode and the
    meters.

    A main unit is device 0; extenders, each eight more channels, follow it. Whoever holds the
    surface (a `Host`) sends the bytes to the right port, runs its timers, and does what it asks.
*/
namespace elsewhere::engine::mackie
{
/** What the surface asks of the app. */
enum class Command
{
    jogWheel,               ///< value: how far (+-0.5 a click)
    fader,                  ///< channel, value 0-1
    masterFader,            ///< value 0-1
    pan,                    ///< channel, value -1-1
    parameter,              ///< channel, value 0-1
    aux,                    ///< channel, value 0-1 (the first send)
    pressParameter,         ///< channel
    pressAux,               ///< channel
    goToMarker,             ///< channel
    rewind,                 ///< flag: held down
    fastForward,            ///< flag: held down
    nudgeLeft, nudgeRight,
    markerLeft, markerRight,
    home,
    record, play, stop, armAll,
    solo,                   ///< channel
    soloIsolate,            ///< channel
    mute,                   ///< channel, flag: the volume rather than the track
    selectClip,             ///< channel
    selectPlugin,           ///< channel
    recordEnable,           ///< channel, flag: and monitor
    faderBanks,             ///< channel: how many channels to move
    beatsOrSeconds,
    mutePluginsInTrack,
    masterPlugins,          ///< turn the master's devices all on, or all off
    markIn, markOut, jumpToMarkIn, jumpToMarkOut,
    cut, copy,
    paste,                  ///< flag: insert
    deleteSelected,         ///< flag: what's marked
    zoomToFit, zoomFitToTracks, zoomToSelection,
    previousMarker, nextMarker, createMarker,
    insertTempo, insertTimeSignature, insertPitch,
    showProjects, showSettings, showSong,
    bigInputMeters,
    save, saveAs, undo, redo,
    automationRead, automationWrite,
    resetOverloads,
    freeze, loop, punch, click, snap,
    playInStop,
    scroll,
    videoWindow,
    sync,
    zoomTracksIn, zoomTracksOut, zoomIn, zoomOut,
    selectOther,            ///< channel: 0 up, 1 down, 2 left, 3 right; flag: from the device shown
    scrollTracksUp, scrollTracksDown, scrollTracksLeft, scrollTracksRight,
    pluginPreset,           ///< channel: +-1
    parameterBank,          ///< channel: how many to move
    markerBank,             ///< channel: how many to move
    auxBank,                ///< channel: how many to move
    footswitch,             ///< channel: 1 or 2
    updateDeviceState,      ///< show everything again
    redrawSelectedPlugin
};

struct Action
{
    Command command;
    int channel = 0;
    float value = 0.0f;
    bool flag = false;

    bool operator== (const Action&) const = default;
};

/** The surface's timers. */
enum class Timer { assignment, cpu, aux };

/** What a track's solo and mute lights show. */
struct Lights
{
    bool soloLit = false, soloFlashing = false, muteLit = false, muteFlashing = false;

    bool flashes() const noexcept                   { return soloFlashing || muteFlashing; }
    bool operator== (const Lights&) const = default;
};

class Host
{
public:
    virtual ~Host() = default;

    /** Sends a message to a device (0 the main unit). */
    virtual void send (int device, const std::uint8_t* data, std::size_t size) = 0;

    /** Does what the surface asks. */
    virtual void perform (const Action&) = 0;

    /** Whether there's a song and it isn't recording safely (when the surface leaves it be). */
    virtual bool canChangeSong() = 0;

    virtual bool playsInStop() = 0;
    virtual bool isScrolling() = 0;
    virtual bool showsBigInputMeters() = 0;
    virtual int cpuPercent() = 0;

    /** The first parameter shown, of the device shown. */
    virtual int firstParameter() = 0;

    /** Where 0 dB is on a fader, 0-1. */
    virtual float zeroDbFaderPosition() = 0;

    /** A send's level, as the display shows it. */
    virtual std::string describeAuxLevel (float faderPosition) = 0;

    /** Milliseconds, from anywhere. */
    virtual std::uint32_t nowMs() = 0;

    /** Waits, between messages that need time between them. */
    virtual void pause (int ms) = 0;

    /** Calls the surface's timerFired after this long (again and again for the CPU meter),
        starting over if it's running. */
    virtual void startTimer (Timer, int ms) = 0;
    virtual void stopTimer (Timer) = 0;

    /** Calls the surface's showDisplays soon, once, however many times it's asked. */
    virtual void displaysChanged() = 0;
};

class Surface
{
public:
    enum AssignmentMode { panMode = 0, pluginMode, auxMode, markerMode };

    static constexpr int maxDevices = 4, maxChannels = maxDevices * 8, maxDisplayChars = 128;

    explicit Surface (Host&);

    /** Extenders beside the main unit (0 to 3). */
    void setNumExtenders (int);
    int numDevices() const noexcept             { return numExtenders + 1; }

    bool oneTouchRecord = false;

    //==============================================================================
    /** The surface came on, or said it's ready: starts it afresh. An extender's own start. */
    void initialise();
    void initialiseExtender (int device);
    void shutDown();
    void shutDownExtender (int device);

    /** A message from a device. */
    void receive (int device, const std::uint8_t* data, std::size_t size);

    void flip();
    void setAssignmentMode (AssignmentMode);
    AssignmentMode getAssignmentMode() const noexcept  { return assignmentMode; }

    bool showingPluginParams() const noexcept   { return assignmentMode == pluginMode; }
    bool showingMarkers() const noexcept        { return assignmentMode == markerMode; }

    void timerFired (Timer);
    void showDisplays();

    //==============================================================================
    // The app's state, shown on the surface
    void updateMiscFeatures();
    void moveFader (int channel, float position);
    void moveMasterFader (float position);
    void movePan (int channel, float pan);
    void moveAux (int channel, int auxNum, const std::string& bus, float position);
    void clearAux (int channel, int auxNum);
    void updateSoloAndMute (int channel, Lights, bool isBright);
    void soloCountChanged (bool anySoloed);
    void trackSelectionChanged (int channel, bool selected);
    void playStateChanged (bool playing);
    void recordStateChanged (bool recording);
    void loopChanged (bool on);
    void punchChanged (bool on);
    void clickChanged (bool on);
    void snapChanged (bool on);
    void syncChanged (bool on);
    void undoStatusChanged (bool canUndo, bool canRedo);
    void automationReadChanged (bool on);
    void automationWriteChanged (bool on);
    void parameterChanged (int number, const std::string& label, const std::string& valueText, float value);
    void clearParameter (int number);
    void faderBankChanged (int firstChannel, const std::vector<std::string>& trackNames);
    void channelLevelChanged (int channel, std::span<const float> levels);
    void timecodeChanged (int barsOrHours, int beatsOrMinutes, int ticksOrSeconds, int millisecs, bool isBarsBeats, bool isFrames);
    void trackRecordEnabled (int channel, bool enabled);
    void markerChanged (int number, int markerNumber, const std::string& label);
    void clearMarker (int number);
    void auxBankChanged (int bank);

    /** Lights a button (or its LED) on a device. */
    void lightUpButton (int device, int button, bool on);

private:
    Host& host;
    int numExtenders = 0;

    AssignmentMode assignmentMode = panMode;
    float panPos[maxChannels] {};
    char timecodeDigits[9] {};
    bool lastSmpteBeatsSetting = false, isZooming = false, marker = false, nudge = false;
    std::uint8_t lastChannelLevels[maxChannels] {};
    bool recLight[maxChannels] {};
    bool isRecButtonDown = false, flipped = false, editFlip = false, cpuVisible = false;
    int shiftKeysDown = 0;
    char currentDisplayChars[maxDevices][maxDisplayChars] {};
    char newDisplayChars[maxDevices][maxDisplayChars] {};
    std::uint32_t lastRewindPress = 0;
    std::uint32_t lastFaderPos[maxDevices][9] {};
    float auxLevels[maxChannels] {};
    std::string auxBusNames[maxChannels];
    int lastStartChan = 0, auxBank = 0;
    std::vector<int> userMovedAuxes;

    void ask (Command, int channel = 0, float value = 0.0f, bool flag = false);
    void indicesChanged();
    void send (int device, std::uint8_t a, std::uint8_t b, std::uint8_t c);
    void setSignalMeters (int device, bool on);
    void setSignalMeters (bool on);
    void setAssignmentText (const std::u32string&);
    void moveFaderInt (int device, int channel, float position);
    void movePanInt (int device, int channel, float pan);
    void clearAllDisplays();
    void setDisplay (int device, const char* top, const char* bottom);
    void setDisplay (int device, const std::u32string&, int pos);
    void clearDisplaySegment (int device, int column, int row);
    void setDisplaySegment (int device, int column, int row, const std::u32string&);
    void centreDisplaySegment (int device, int column, int row, const std::u32string&);
    void updateTimecodeDisplay (const char* digits);
    void showAssignment();
    void auxTimerFired();
    std::u32string auxText (int channel);
};

/** UTF-8 as the characters it spells. */
std::u32string decode (const std::string&);

/** What the two-letter assignment display shows for a character. */
std::uint8_t displayCode (char32_t) noexcept;

} // namespace elsewhere::engine::mackie
