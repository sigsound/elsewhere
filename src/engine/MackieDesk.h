// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Mackie.h"

#include <cstdint>
#include <string>
#include <vector>

/**
    A Mackie Control surface following a song: its eight faders on a bank of the song's
    channels (the tracks the mixer shows, in order), the master fader, the transport's lights,
    the timecode, the markers, and the parameters of the device last picked on their V-Pots.

    The desk reads what's there from a `Mixer` (the app's side) whenever it's told to follow,
    and shows the surface only what changed; banking is the desk's own. What the surface asks
    for comes to the Mixer with its channel as one of the song's (not the bank's), a parameter
    as one of the device's and a marker as one of the song's.
*/
namespace elsewhere::engine::mackie
{
/** One of the song's channels, as the desk shows it. */
struct Channel
{
    std::string name;
    float fader = 0.0f;         ///< 0-1
    float pan = 0.0f;           ///< -1-1
    Lights lights;
    bool selected = false;
    bool recording = false;     ///< an input records into it

    bool operator== (const Channel&) const = default;
};

/** The transport's lights, and the rest of the switches the surface shows. */
struct Switches
{
    bool playing = false, recording = false, readingAutomation = false, writingAutomation = false;
    bool snap = false, loop = false, click = false, punch = false, sync = false;
    bool playInStop = false, scrolling = false, bigInputMeters = false;

    bool operator== (const Switches&) const = default;
};

/** The play position as the timecode display shows it (see Surface::timecodeChanged). */
struct Timecode
{
    int barsOrHours = 0, beatsOrMinutes = 0, ticksOrSeconds = 0, millisecs = 0;
    bool isBarsBeats = true, isFrames = false;

    bool operator== (const Timecode&) const = default;
};

struct Marker
{
    int number = 0;
    std::string name;

    bool operator== (const Marker&) const = default;
};

/** The device whose parameters the V-Pots show (none when `id` is 0). */
struct ShownDevice
{
    std::uint64_t id = 0;
    std::string name, trackName;
    int numParameters = 0;

    bool operator== (const ShownDevice&) const = default;
};

/** One of a device's parameters: its name as it shortens it to six characters, its value
    as text, and its value 0-1. */
struct Parameter
{
    std::string shortName, valueText;
    float value = 0.0f;
};

/** What the desk reads, and asks of, the app. */
class Mixer : public Host
{
public:
    /** Whether there's a song to follow. */
    virtual bool hasSong() = 0;

    virtual int numChannels() = 0;
    virtual Channel channel (int index) = 0;
    virtual float masterFader() = 0;
    virtual bool anySoloed() = 0;
    virtual Switches switches() = 0;
    virtual Timecode timecode() = 0;
    virtual std::vector<Marker> markers() = 0;
    virtual ShownDevice shownDevice() = 0;
    virtual Parameter parameter (int index) = 0;

    /** A channel's levels since it was last asked (gains, one a channel), or none. */
    virtual void levels (int channel, std::vector<float>&) = 0;

    /** The desk keeps the parameter bank itself. */
    int firstParameter() final                  { return 0; }
};

class Desk final : private Host
{
public:
    static constexpr int numFaders = 8, numParameterControls = 8, numMarkers = 8;
    static constexpr int numTrackNameChars = 6, numLabelChars = 6;

    explicit Desk (Mixer&);

    Surface& surface() noexcept                 { return theSurface; }

    /** A message from the surface. */
    void receive (const std::uint8_t* data, std::size_t size);

    /** The surface came on (its ports opened): starts it and shows it everything. */
    void start();

    /** The surface is going away. */
    void stop();

    /** Shows the surface what's changed. Often (every 40 ms, say). */
    void follow();

    /** Shows the channels' levels. Often (50 times a second, say). */
    void showLevels();

    /** Flashes the flashing lights. Every 750 ms. */
    void blink();

    /** The song came or went: shows what there is now. */
    void songChanged();

    /** Shows the surface everything again (as it asks when it changes what it shows). */
    void showEverything (bool andParameters = true);

    /** Where the banks start: the song's channel on the first fader, the first of the
        shown device's parameters on the first V-Pot (counting the two before them that show
        its track's and its own name), and the song's marker shown first. */
    int firstChannel() const noexcept           { return channelStart; }
    int firstShownParameter() const noexcept    { return parameterStart; }
    int firstMarker() const noexcept            { return markerStart; }

    /** Which send the V-Pots show in send mode (-1 the first by position, or a bus number). */
    int sendBank() const noexcept               { return auxBankNumber; }

    //==============================================================================
    /** A name made to fit: "Track" made "Trk", then vowels after its first consonant (in
        each word) dropped, until it does. */
    static std::string shortenName (const std::string&, int maxLength);

    /** A track's name as a channel's display shows it: a long "Track 12" shown as its number. */
    static std::string channelName (const std::string& trackName, int maxChars);

    /** The whole characters of some text that fit a buffer of this many bytes, with its end. */
    static std::string fitBytes (const std::string&, int bufferBytes);

private:
    Mixer& mixer;
    Surface theSurface;

    int channelStart = 0, parameterStart = 0, markerStart = 0, auxBankNumber = 0;
    bool bright = false;

    // What the surface was last shown
    struct Shown
    {
        bool valid = false;
        Channel channels[numFaders];
        std::vector<std::string> names;
        bool anySoloed = false;
        float master = 0.0f;
        Switches switches;
        Timecode timecode;
        bool hasTimecode = false;
        std::vector<Marker> markers;
        std::uint64_t device = 0;
        bool parametersShown = false;
        std::string parameters[numParameterControls];
    } shown;

    std::vector<float> levelBuffer;

    Channel channelOrEmpty (int bankIndex, int numChannels);
    std::vector<std::string> bankNames (int numChannels);
    void showChannels (bool everything);
    void showSwitches (const Switches&, bool everything);
    void showParameters (bool everything);
    void showMarkers (bool everything);
    void changeFaderBank (int delta);
    bool safeRecording();

    //==============================================================================
    void send (int device, const std::uint8_t* data, std::size_t size) override  { mixer.send (device, data, size); }
    void perform (const Action&) override;
    bool canChangeSong() override                           { return mixer.canChangeSong(); }
    bool playsInStop() override                             { return mixer.playsInStop(); }
    bool isScrolling() override                             { return mixer.isScrolling(); }
    bool showsBigInputMeters() override                     { return mixer.showsBigInputMeters(); }
    int cpuPercent() override                               { return mixer.cpuPercent(); }
    int firstParameter() override                           { return parameterStart; }
    float zeroDbFaderPosition() override                    { return mixer.zeroDbFaderPosition(); }
    std::string describeAuxLevel (float position) override  { return mixer.describeAuxLevel (position); }
    std::uint32_t nowMs() override                          { return mixer.nowMs(); }
    void pause (int ms) override                            { mixer.pause (ms); }
    void startTimer (Timer t, int ms) override              { mixer.startTimer (t, ms); }
    void stopTimer (Timer t) override                       { mixer.stopTimer (t); }
    void displaysChanged() override                         { mixer.displaysChanged(); }
};

} // namespace elsewhere::engine::mackie
