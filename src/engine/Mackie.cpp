// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Mackie.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace elsewhere::engine::mackie
{
namespace
{
    // Rounded to the nearest whole number, halves to the even one, as surfaces always were
    int roundToInt (float v) noexcept     { return (int) std::lrint ((double) v); }

    template <typename T>
    T limit (T lo, T hi, T v) noexcept      { return v < lo ? lo : (hi < v ? hi : v); }

    std::u32string text (const char* s)
    {
        std::u32string t;
        for (; *s != 0; ++s)
            t += (char32_t) (unsigned char) *s;
        return t;
    }

    std::u32string number (int n)
    {
        return text (std::to_string (n).c_str());
    }
}

std::u32string decode (const std::string& s)
{
    std::u32string out;

    for (size_t i = 0; i < s.size();)
    {
        auto c = (unsigned char) s[i];
        int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        char32_t v = extra == 0 ? c : (char32_t) (c & (0x3f >> extra));
        ++i;

        for (int k = 0; k < extra && i < s.size() && ((unsigned char) s[i] & 0xc0) == 0x80; ++k, ++i)
            v = (v << 6) | ((unsigned char) s[i] & 0x3f);

        out += v;
    }

    return out;
}

std::uint8_t displayCode (char32_t c) noexcept
{
    if (c >= 'a' && c <= 'z')   return (std::uint8_t) ((c - 'a') + 1);
    if (c >= 'A' && c <= 'Z')   return (std::uint8_t) ((c - 'A') + 1);
    if (c >= '0' && c <= '9')   return (std::uint8_t) ((c - '0') + 0x30);

    return 0x20;
}

//==============================================================================
Surface::Surface (Host& h) : host (h)
{
    indicesChanged();
}

void Surface::setNumExtenders (int n)
{
    numExtenders = limit (0, maxDevices - 1, n);
}

void Surface::ask (Command c, int channel, float value, bool flag)
{
    host.perform ({ c, channel, value, flag });
}

void Surface::send (int device, std::uint8_t a, std::uint8_t b, std::uint8_t c)
{
    const std::uint8_t bytes[] = { a, b, c };
    host.send (device, bytes, 3);
}

void Surface::indicesChanged()
{
    for (auto& d : lastFaderPos)
        for (auto& p : d)
            p = 0x7fffffff;

    std::memset (panPos, 0, sizeof (panPos));
    std::memset (timecodeDigits, 0, sizeof (timecodeDigits));
    std::memset (lastChannelLevels, 0, sizeof (lastChannelLevels));
    std::memset (recLight, 0, sizeof (recLight));
    std::memset (currentDisplayChars, 0, sizeof (currentDisplayChars));
    std::memset (newDisplayChars, 0, sizeof (newDisplayChars));
}

//==============================================================================
void Surface::setDisplay (int device, const std::u32string& t, int pos)
{
    auto len = std::min (56 * 2 - pos, (int) t.size());

    for (int i = 0; i < len; ++i)
        newDisplayChars[device][pos + i] = (char) t[(size_t) i];

    host.displaysChanged();
}

void Surface::setDisplay (int device, const char* top, const char* bottom)
{
    std::memset (newDisplayChars[device], 0, maxDisplayChars);
    std::strncpy (newDisplayChars[device], top, 56);
    std::strncpy (newDisplayChars[device] + 56, bottom, 56);

    host.displaysChanged();
}

void Surface::clearDisplaySegment (int device, int column, int row)
{
    setDisplaySegment (device, column, row, U"      ");
}

void Surface::setDisplaySegment (int device, int column, int row, const std::u32string& t)
{
    auto six = t.substr (0, 6);
    six.resize (6, U' ');
    setDisplay (device, six, column * 7 + row * 56);
}

void Surface::centreDisplaySegment (int device, int column, int row, const std::u32string& t)
{
    const int pad = (6 - (int) t.size()) / 2;
    setDisplaySegment (device, column, row, std::u32string ((size_t) std::max (0, pad), U' ') + t);
}

void Surface::showDisplays()
{
    for (int i = 0; i < numDevices(); ++i)
    {
        char newChars[maxDisplayChars];
        std::memcpy (newChars, newDisplayChars[i], maxDisplayChars);
        char* const currentChars = currentDisplayChars[i];

        for (auto& c : newChars)
            if (c == 0)
                c = ' ';

        if (i == 0 && assignmentMode == pluginMode && host.firstParameter() < 2)
        {
            newChars[13] = '|';
            newChars[56 + 13] = '|';
        }

        int end = 56 + 55;

        while (end > 0)
        {
            if (newChars[end] != currentChars[end])
            {
                ++end;
                break;
            }

            --end;
        }

        int start = 0;

        while (start < end)
        {
            if (newChars[start] != currentChars[start])
                break;

            ++start;
        }

        if (end > start)
        {
            std::uint8_t d[256] = { 0 };
            d[0] = 0xf0;
            d[3] = 0x66;
            d[4] = (std::uint8_t) (i == 0 ? 0x14 : 0x15);
            d[5] = 0x12;
            d[6] = (std::uint8_t) start;
            d[7 + end - start] = 0xf7;
            std::memcpy (d + 7, newChars + start, (size_t) (end - start));

            host.send (i, d, (size_t) (8 + end - start));

            std::memcpy (currentChars, newChars, maxDisplayChars);
        }
    }
}

void Surface::setSignalMeters (int device, bool on)
{
    for (int j = 0; j < 8; ++j)
    {
        std::uint8_t d[10] = { 0xf0, 0x00, 0x00, 0x66, (std::uint8_t) (device == 0 ? 0x14 : 0x15), 0x20, (std::uint8_t) j,
                               (std::uint8_t) (on ? 3 : 0), 0xf7 };
        host.send (device, d, 9);

        if (on)
        {
            d[5] = 0x21;
            d[6] = 0x00;
            d[7] = 0xf7;
            host.send (device, d, 8);

            d[0] = 0xd0;
            d[1] = (std::uint8_t) ((j << 4) | 0x0f);
            host.send (device, d, 2);
        }
    }
}

void Surface::setSignalMeters (bool on)
{
    for (int i = 0; i < numDevices(); ++i)
        setSignalMeters (i, on);
}

//==============================================================================
void Surface::initialise()
{
    lastSmpteBeatsSetting = false;
    isRecButtonDown = marker = nudge = isZooming = false;
    lastStartChan = 0;

    indicesChanged();

    std::memset (auxLevels, 0, sizeof (auxLevels));

    for (auto& b : auxBusNames)
        b.clear();

    lightUpButton (0, 0x54, marker);
    lightUpButton (0, 0x55, nudge);
    lightUpButton (0, 0x64, isZooming);
    lightUpButton (0, 0x33, editFlip);

    for (int i = 0; i < 0x20; ++i)
        lightUpButton (0, i, false);

    std::memset (currentDisplayChars, 255, sizeof (currentDisplayChars));
    std::memset (newDisplayChars, 0, sizeof (newDisplayChars));

    setDisplay (0, "             - Mackie Control Universal - ", "");

    cpuVisible = false;
    host.stopTimer (Timer::cpu);

    host.pause (100);
    setSignalMeters (0, true);

    assignmentMode = pluginMode;
    setAssignmentMode (panMode);

    flipped = true;
    flip();

    updateMiscFeatures();
}

void Surface::initialiseExtender (int device)
{
    for (int i = 0; i < 0x20; ++i)
        lightUpButton (device, i, false);

    setDisplay (device, "            - Mackie Control Universal XT - ", "");
    setSignalMeters (device, true);
}

void Surface::shutDown()
{
    host.stopTimer (Timer::cpu);

    const std::uint8_t d[8] = { 0xf0, 0x00, 0x00, 0x66, 0x14, 0x08, 0x00, 0xf7 };
    host.send (0, d, 8);
}

void Surface::shutDownExtender (int device)
{
    const std::uint8_t d[8] = { 0xf0, 0x00, 0x00, 0x66, 0x15, 0x08, 0x00, 0xf7 };
    host.send (device, d, 8);
}

void Surface::updateMiscFeatures()
{
    lightUpButton (0, 0x58, host.playsInStop());
    lightUpButton (0, 0x59, host.isScrolling());
    lightUpButton (0, 0x4a, host.showsBigInputMeters());
}

void Surface::timerFired (Timer t)
{
    switch (t)
    {
        case Timer::assignment:
            host.stopTimer (Timer::assignment);
            showAssignment();
            break;

        case Timer::cpu:
            if (cpuVisible)
            {
                auto two = std::to_string (limit (0, 99, host.cpuPercent()));
                if (two.size() < 2) two = "0" + two;
                setAssignmentText (text (two.c_str()));
            }
            break;

        case Timer::aux:
            auxTimerFired();
            break;
    }
}

void Surface::auxTimerFired()
{
    host.stopTimer (Timer::aux);

    std::vector<int> moved;
    moved.swap (userMovedAuxes);

    for (int i = (int) moved.size(); --i >= 0;)
    {
        const int chan = moved[(size_t) i];
        const float level = auxLevels[chan];
        auxLevels[chan] = -1000.0f;
        moveAux (chan, 0, auxBusNames[chan], level);
    }
}

//==============================================================================
void Surface::receive (int device, const std::uint8_t* d, std::size_t size)
{
    if (size == 0 || device < 0 || device >= numDevices())
        return;

    if (d[0] == 0xf0)
    {
        // A device saying it's ready
        if (size >= 6 && d[1] == 0 && d[2] == 0 && d[3] == 0x66 && d[4] == 0x14 && d[5] == 0x01)
        {
            if (device == 0)
            {
                initialise();
                ask (Command::updateDeviceState);
            }
            else
            {
                initialiseExtender (device);
            }
        }

        return;
    }

    if (size < 3)
        return;

    const std::uint8_t d1 = d[1];
    const bool down = d[2] != 0;

    if (d[0] == 0xb0)
    {
        if (d1 == 0x3c)
        {
            ask (Command::jogWheel, 0, (d[2] & 0x40) == 0 ? 0.5f : -0.5f);
        }
        else if (d1 >= 0x10 && d1 <= 0x17)
        {
            // A V-Pot turned
            const int chan = (d1 & 0x0f) + 8 * device;
            float diff = 0.02f * (float) (d[2] & 0x0f);

            if ((d[2] & 0x40) != 0)
                diff = -diff;

            panPos[chan] = limit (-1.0f, 1.0f, panPos[chan] + diff);

            if (flipped)
            {
                ask (Command::fader, chan, (panPos[chan] + 1.0f) * 0.5f);
            }
            else if (assignmentMode == pluginMode)
            {
                ask (Command::parameter, chan, (panPos[chan] + 1.0f) * 0.5f);
            }
            else if (assignmentMode == auxMode)
            {
                ask (Command::aux, chan, (panPos[chan] + 1.0f) * 0.5f);

                if (std::find (userMovedAuxes.begin(), userMovedAuxes.end(), chan) == userMovedAuxes.end())
                    userMovedAuxes.push_back (chan);

                host.startTimer (Timer::aux, 2000);
            }
            else if (assignmentMode == panMode)
            {
                ask (Command::pan, chan, panPos[chan]);
            }
        }
    }
    else if (d[0] >= 0xe0 && d[0] <= 0xe8)
    {
        // A fader, sent straight back so its motor holds it there
        const float pos = limit (0.0f, 1.0f, (float) (((int) d[2] << 7) + d[1]) * (1.0f / 0x3f70));
        host.send (device, d, 3);

        const int chan = (d[0] & 0x0f) + device * 8;

        if (d[0] == 0xe8)
        {
            ask (Command::masterFader, 0, pos);
        }
        else if (flipped)
        {
            if (assignmentMode == pluginMode)
            {
                ask (Command::parameter, chan, pos);
            }
            else if (assignmentMode == auxMode)
            {
                ask (Command::aux, chan, pos);

                if (std::find (userMovedAuxes.begin(), userMovedAuxes.end(), chan) == userMovedAuxes.end())
                    userMovedAuxes.push_back (chan);

                host.startTimer (Timer::aux, 2000);
            }
            else if (assignmentMode == panMode)
            {
                ask (Command::pan, chan, pos * 2.0f - 1.0f);
            }
        }
        else
        {
            ask (Command::fader, chan, pos);
        }
    }
    else if (d[0] == 0x90)
    {
        if (d1 == 0x5b)
        {
            if (nudge)
            {
                if (! down)
                {
                    ask (Command::rewind, 0, 0.0f, false);
                    ask (Command::nudgeLeft);
                }
            }
            else if (marker)
            {
                if (! down)
                {
                    ask (Command::rewind, 0, 0.0f, false);
                    ask (Command::markerLeft);
                }
            }
            else
            {
                if (down)
                {
                    // Twice quickly: back to the start
                    auto now = host.nowMs();

                    if (now < lastRewindPress + 300)
                    {
                        ask (Command::home);
                        return;
                    }

                    lastRewindPress = now;
                }

                ask (Command::rewind, 0, 0.0f, down);
            }

            lightUpButton (device, 0x5b, down);
        }
        else if (d1 == 0x5c)
        {
            if (nudge)
            {
                if (! down)
                {
                    ask (Command::fastForward, 0, 0.0f, false);
                    ask (Command::nudgeRight);
                }
            }
            else if (marker)
            {
                if (! down)
                {
                    ask (Command::fastForward, 0, 0.0f, false);
                    ask (Command::markerRight);
                }
            }
            else
            {
                ask (Command::fastForward, 0, 0.0f, down);
            }

            lightUpButton (device, 0x5c, down);
        }
        else if (d1 == 0x5f)
        {
            isRecButtonDown = down;

            if (oneTouchRecord)
            {
                if (isRecButtonDown)
                    ask (shiftKeysDown != 0 ? Command::armAll : Command::record);
            }
            else if (isRecButtonDown && shiftKeysDown != 0)
            {
                ask (Command::armAll);
            }
        }
        else if (d1 == 0x46)
        {
            shiftKeysDown = down ? 1 : 0;
        }
        else if (d1 == 0x34)
        {
            cpuVisible = down;

            if (cpuVisible)
            {
                host.startTimer (Timer::cpu, 497);
                timerFired (Timer::cpu);
            }
            else
            {
                host.stopTimer (Timer::cpu);
                timerFired (Timer::assignment);
            }
        }
        else if (down)
        {
            const bool shift = shiftKeysDown != 0;

            if (d1 >= 0x08 && d1 <= 0x0f)
            {
                ask (shift ? Command::soloIsolate : Command::solo, (d1 - 0x08) + 8 * device);
            }
            else if (d1 >= 0x10 && d1 <= 0x17)
            {
                ask (Command::mute, (d1 - 0x10) + 8 * device, 0.0f, shift);
            }
            else if (d1 >= 0x20 && d1 <= 0x27)
            {
                // A V-Pot pressed
                const int chan = (d1 & 0x0f) + 8 * device;
                panPos[chan] = 0.0f;

                if (flipped)                            ask (Command::fader, chan, host.zeroDbFaderPosition());
                else if (assignmentMode == pluginMode)  ask (Command::pressParameter, chan);
                else if (assignmentMode == auxMode)     ask (Command::pressAux, chan);
                else if (assignmentMode == markerMode)  ask (Command::goToMarker, chan);
                else if (assignmentMode == panMode)     ask (Command::pan, chan, 0.0f);
            }
            else if (d1 >= 0x18 && d1 <= 0x1f)
            {
                ask (shift ? Command::selectClip : Command::selectPlugin, (d1 - 0x18) + 8 * device);
            }
            else if (d1 <= 0x07)
            {
                ask (Command::recordEnable, d1 + 8 * device, 0.0f, shift);
            }
            else if (d1 == 0x5d)    ask (Command::stop);
            else if (d1 == 0x5e)    ask (! oneTouchRecord && isRecButtonDown ? Command::record : Command::play);
            else if (d1 == 0x2e)    ask (Command::faderBanks, -numDevices() * 8);
            else if (d1 == 0x2f)    ask (Command::faderBanks, numDevices() * 8);
            else if (d1 == 0x30)    ask (Command::faderBanks, -1);
            else if (d1 == 0x31)    ask (Command::faderBanks, 1);
            else if (d1 == 0x35)    ask (Command::beatsOrSeconds);
            else if (d1 == 0x36)    ask (Command::mutePluginsInTrack);
            else if (d1 == 0x37)    ask (Command::masterPlugins);
            else if (d1 == 0x38)    ask (shift ? Command::jumpToMarkIn : Command::markIn);
            else if (d1 == 0x39)    ask (shift ? Command::jumpToMarkOut : Command::markOut);
            else if (d1 == 0x3a)    ask (Command::cut);
            else if (d1 == 0x3b)    ask (Command::copy);
            else if (d1 == 0x3c)    ask (Command::paste, 0, 0.0f, shift);
            else if (d1 == 0x3d)    ask (Command::deleteSelected, 0, 0.0f, shift);
            else if (d1 == 0x3e)
            {
                if (shift)
                    ask (Command::zoomToFit);

                ask (Command::zoomFitToTracks);
            }
            else if (d1 == 0x3f)    ask (Command::zoomToFit);
            else if (d1 == 0x40)    ask (Command::previousMarker);
            else if (d1 == 0x41)    ask (Command::nextMarker);
            else if (d1 == 0x42)    ask (shift ? Command::insertTimeSignature : Command::insertTempo);
            else if (d1 == 0x43)    ask (Command::showProjects);
            else if (d1 == 0x44)    ask (Command::showSettings);
            else if (d1 == 0x45)    ask (Command::showSong);
            else if (d1 == 0x47)    ask (shift ? Command::insertPitch : Command::createMarker);
            else if (d1 == 0x48)    ask (Command::nudgeLeft);
            else if (d1 == 0x49)    ask (Command::nudgeRight);
            else if (d1 == 0x4a)
            {
                ask (Command::bigInputMeters);
                updateMiscFeatures();
            }
            else if (d1 == 0x4d)    ask (shift ? Command::saveAs : Command::save);
            else if (d1 == 0x4e)    ask (Command::undo);
            else if (d1 == 0x4f)    ask (Command::redo);
            else if (d1 == 0x51)    ask (Command::automationRead);
            else if (d1 == 0x50)    ask (Command::automationWrite);
            else if (d1 == 0x52)    ask (Command::resetOverloads);
            else if (d1 == 0x53)    ask (Command::freeze);
            else if (d1 == 0x54)    ask (Command::loop);
            else if (d1 == 0x55)    ask (Command::punch);
            else if (d1 == 0x56)    ask (Command::click);
            else if (d1 == 0x57)    ask (Command::snap);
            else if (d1 == 0x58)    ask (Command::playInStop);
            else if (d1 == 0x59)    ask (Command::scroll);
            else if (d1 == 0x5a)    ask (shift ? Command::videoWindow : Command::sync);
            else if (d1 == 0x64)
            {
                isZooming = ! isZooming;
                lightUpButton (device, 0x64, isZooming);

                editFlip = false;
                lightUpButton (device, 0x33, editFlip);
            }
            else if (d1 >= 0x60 && d1 <= 0x63)
            {
                // The cursor keys: up, down, left, right
                const int key = d1 - 0x60;

                if (isZooming)
                {
                    if (key == 0)       ask (Command::zoomTracksIn);
                    else if (key == 1)  { if (shift) ask (Command::zoomToSelection); else ask (Command::zoomTracksOut); }
                    else if (key == 2)  ask (Command::zoomOut);
                    else                ask (Command::zoomIn);
                }
                else if (editFlip)
                {
                    ask (Command::selectOther, key, 0.0f, assignmentMode == pluginMode);
                }
                else
                {
                    const Command scroll[] = { Command::scrollTracksDown, Command::scrollTracksUp, Command::scrollTracksLeft, Command::scrollTracksRight };
                    ask (scroll[key]);
                }
            }
            else if (d1 == 0x28)    setAssignmentMode (panMode);
            else if (d1 == 0x29)    setAssignmentMode (auxMode);
            else if (d1 == 0x2a)    setAssignmentMode (pluginMode);
            else if (d1 == 0x2b)    setAssignmentMode (markerMode);
            else if (d1 == 0x2c || d1 == 0x2d)
            {
                // Bank left, bank right
                const int way = d1 == 0x2c ? -1 : 1;

                if (shift)                              ask (Command::pluginPreset, way);
                else if (assignmentMode == pluginMode)  ask (Command::parameterBank, way * numDevices() * 8);
                else if (assignmentMode == markerMode)  ask (Command::markerBank, way * numDevices() * 8);
                else if (assignmentMode == auxMode)
                {
                    ask (Command::auxBank, way);
                    ask (Command::faderBanks, 0);
                }
            }
            else if (d1 == 0x32)
            {
                flip();
            }
            else if (d1 == 0x33)
            {
                editFlip = ! editFlip;
                lightUpButton (device, 0x33, editFlip);

                isZooming = false;
                lightUpButton (device, 0x64, isZooming);
            }
            else if (d1 == 0x66 || d1 == 0x67)
            {
                ask (Command::footswitch, d1 == 0x66 ? 1 : 2);
            }
        }
    }
}

void Surface::flip()
{
    flipped = ! flipped;
    lightUpButton (0, 0x32, flipped);
    ask (Command::updateDeviceState);
}

void Surface::setAssignmentText (const std::u32string& t)
{
    send (0, 0xb0, 0x4b, displayCode (t.size() > 0 ? t[0] : 0));
    send (0, 0xb0, 0x4a, displayCode (t.size() > 1 ? t[1] : 0));
}

void Surface::setAssignmentMode (AssignmentMode newMode)
{
    if (assignmentMode == newMode)
        return;

    std::memset (currentDisplayChars, 0, sizeof (currentDisplayChars));

    host.stopTimer (Timer::aux);

    for (auto& b : auxBusNames)
        b.clear();

    userMovedAuxes.clear();

    assignmentMode = newMode;
    ask (Command::redrawSelectedPlugin);
    host.startTimer (Timer::assignment, 10);

    lightUpButton (0, 0x28, assignmentMode == panMode);
    lightUpButton (0, 0x29, assignmentMode == auxMode);
    lightUpButton (0, 0x2a, assignmentMode == pluginMode);
    lightUpButton (0, 0x2b, assignmentMode == markerMode);

    if (newMode == pluginMode)
    {
        setSignalMeters (false);
        clearAllDisplays();
        ask (Command::parameterBank, 0);
    }
    else if (newMode == panMode)
    {
        setSignalMeters (true);
        ask (Command::faderBanks, 0);
    }
    else if (newMode == auxMode)
    {
        setSignalMeters (false);
        clearAllDisplays();
        ask (Command::auxBank, -auxBank - 1);
        ask (Command::faderBanks, 0);
    }
    else if (newMode == markerMode)
    {
        setSignalMeters (false);
        clearAllDisplays();
        ask (Command::markerBank, 0);
    }

    timerFired (Timer::assignment);
}

void Surface::showAssignment()
{
    if (assignmentMode == panMode)          setAssignmentText (U"pn");
    else if (assignmentMode == pluginMode)  setAssignmentText (U"pl");
    else if (assignmentMode == auxMode)     setAssignmentText (auxBank == -1 ? U"Au" : U"a" + number (auxBank + 1));
    else if (assignmentMode == markerMode)  setAssignmentText (U"mm");
}

//==============================================================================
void Surface::moveFaderInt (int device, int channel, float position)
{
    const int faderPos = limit (0, 0x3fff, (int) (position * 0x3fff));

    if (std::abs ((int) lastFaderPos[device][channel] - faderPos) > 2)
    {
        lastFaderPos[device][channel] = (std::uint32_t) faderPos;
        send (device, (std::uint8_t) (0xe0 + channel), (std::uint8_t) (faderPos & 0x7f), (std::uint8_t) (faderPos >> 7));
    }
}

void Surface::moveFader (int channel, float position)
{
    const int chan = channel % 8, device = channel / 8;

    if (device >= maxDevices)
        return;

    if (flipped)
        movePanInt (device, chan, position * 2.0f - 1.0f);
    else
        moveFaderInt (device, chan, position);
}

void Surface::moveMasterFader (float position)
{
    moveFaderInt (0, 8, position);
}

void Surface::movePanInt (int device, int channel, float pan)
{
    panPos[device * 8 + channel] = pan;
    send (device, 0xb0, (std::uint8_t) (0x30 + channel), (std::uint8_t) limit (0x01, 0x0b, 6 + roundToInt (5 * pan)));
}

void Surface::movePan (int channel, float pan)
{
    const int chan = channel % 8, device = channel / 8;

    if (device >= maxDevices)
        return;

    if (flipped)
        moveFaderInt (device, chan, (pan + 1.0f) * 0.5f);
    else if (assignmentMode == panMode)
        movePanInt (device, chan, pan);
}

std::u32string Surface::auxText (int channel)
{
    return decode (host.describeAuxLevel (auxLevels[channel]));
}

void Surface::moveAux (int channel, int auxNum, const std::string& bus, float position)
{
    if (auxNum != 0 || channel < 0 || channel >= maxChannels)
        return;

    const int chan = channel % 8, device = channel / 8;

    if (auxLevels[channel] != position || bus != auxBusNames[channel])
    {
        auxLevels[channel] = position;
        auxBusNames[channel] = bus;

        if (assignmentMode == auxMode)
        {
            if (flipped)
                moveFaderInt (device, chan, position);
            else
                movePanInt (device, chan, position * 2.0f - 1.0f);

            if (std::find (userMovedAuxes.begin(), userMovedAuxes.end(), channel) != userMovedAuxes.end())
                setDisplaySegment (device, chan, 1, auxText (channel));
            else
                setDisplaySegment (device, chan, 1, decode (bus));
        }
    }
}

void Surface::clearAux (int channel, int auxNum)
{
    if (auxNum != 0 || channel < 0 || channel >= maxChannels)
        return;

    const int chan = channel % 8, device = channel / 8;

    if (assignmentMode == auxMode)
    {
        clearDisplaySegment (device, chan, 1);

        if (flipped)
            moveFaderInt (device, chan, 0);
        else
            movePanInt (device, chan, 0);
    }
}

void Surface::lightUpButton (int device, int button, bool on)
{
    send (device, 0x90, (std::uint8_t) button, on ? (std::uint8_t) 0x7f : (std::uint8_t) 0);
}

void Surface::updateSoloAndMute (int channel, Lights l, bool isBright)
{
    lightUpButton (channel / 8, 0x08 + channel % 8, l.soloLit || (isBright && l.soloFlashing));
    lightUpButton (channel / 8, 0x10 + channel % 8, l.muteLit || (isBright && l.muteFlashing));
}

void Surface::soloCountChanged (bool anySoloed)         { lightUpButton (0, 0x73, anySoloed); }
void Surface::trackSelectionChanged (int c, bool on)    { lightUpButton (c / 8, 0x18 + c % 8, on); }
void Surface::loopChanged (bool on)                     { lightUpButton (0, 0x54, on); }
void Surface::punchChanged (bool on)                    { lightUpButton (0, 0x55, on); }
void Surface::clickChanged (bool on)                    { lightUpButton (0, 0x56, on); }
void Surface::snapChanged (bool on)                     { lightUpButton (0, 0x57, on); }
void Surface::syncChanged (bool on)                     { lightUpButton (0, 0x5a, on); }
void Surface::automationReadChanged (bool on)           { lightUpButton (0, 0x51, on); }
void Surface::automationWriteChanged (bool on)          { lightUpButton (0, 0x50, on); }

void Surface::playStateChanged (bool playing)
{
    lightUpButton (0, 0x5e, playing);
    lightUpButton (0, 0x5d, ! playing);
}

void Surface::recordStateChanged (bool recording)
{
    lightUpButton (0, 0x5f, recording);

    if (recording)
        lightUpButton (0, 0x5d, false);
}

void Surface::undoStatusChanged (bool canUndo, bool canRedo)
{
    lightUpButton (0, 0x4e, canUndo);
    lightUpButton (0, 0x4f, canRedo);
}

void Surface::parameterChanged (int number, const std::string& label, const std::string& valueText, float value)
{
    const int param = number % 8, device = number / 8;

    if (assignmentMode == pluginMode && device < maxDevices)
    {
        centreDisplaySegment (device, param, 0, decode (label));
        centreDisplaySegment (device, param, 1, decode (valueText));

        if (flipped)
            moveFaderInt (device, param, value);
        else
            movePanInt (device, param, value * 2.0f - 1.0f);
    }
}

void Surface::clearParameter (int number)
{
    const int param = number % 8, device = number / 8;

    if (assignmentMode == pluginMode && device < maxDevices)
    {
        clearDisplaySegment (device, param, 0);
        clearDisplaySegment (device, param, 1);

        if (flipped)
            moveFaderInt (device, param, 0);
        else
            movePanInt (device, param, 0);
    }
}

void Surface::clearAllDisplays()
{
    for (int i = 0; i < numDevices(); ++i)
        setDisplay (i, "", "");
}

void Surface::faderBankChanged (int firstChannel, const std::vector<std::string>& trackNames)
{
    if (assignmentMode != panMode && assignmentMode != auxMode)
        return;

    if (firstChannel != lastStartChan)
    {
        lastStartChan = firstChannel;
        const int shown = firstChannel + 1;

        send (0, 0xb0, 0x4a, (std::uint8_t) (0x30 + shown % 10));
        send (0, 0xb0, 0x4b, (std::uint8_t) (0x30 + shown / 10));
    }

    clearAllDisplays();

    for (int i = 0; i < numDevices(); ++i)
    {
        for (int j = 0; j < 8; ++j)
        {
            const auto n = (size_t) (j + i * 8);
            centreDisplaySegment (i, j, 0, n < trackNames.size() ? decode (trackNames[n]) : std::u32string());
        }

        if (assignmentMode != panMode)
            for (int j = 0; j < 8; ++j)
                setDisplaySegment (i, j, 1, auxText (j + i * 8));
    }

    host.startTimer (Timer::assignment, 1500);
}

void Surface::channelLevelChanged (int channel, std::span<const float> levels)
{
    if (assignmentMode != panMode || channel < 0 || channel >= maxChannels)
        return;

    float peak = 0.0f;

    for (auto v : levels)
        peak = std::max (peak, v);

    const auto value = (std::uint8_t) limit (0, 13, roundToInt (13.0f * peak));

    if (lastChannelLevels[channel] != value)
    {
        lastChannelLevels[channel] = value;
        const std::uint8_t d[2] = { 0xd0, (std::uint8_t) (((channel % 8) << 4) | value) };
        host.send (channel / 8, d, 2);
    }
}

void Surface::updateTimecodeDisplay (const char* digits)
{
    for (int i = 0; i < (int) sizeof (timecodeDigits); ++i)
    {
        const char c = digits[i];

        if (timecodeDigits[i] != c)
        {
            timecodeDigits[i] = c;
            send (0, 0xb0, (std::uint8_t) (0x49 - i), displayCode ((char32_t) (unsigned char) c));
        }
    }
}

void Surface::timecodeChanged (int barsOrHours, int beatsOrMinutes, int ticksOrSeconds, int millisecs, bool isBarsBeats, bool isFrames)
{
    char d[16] = {};

    if (isBarsBeats)
        std::snprintf (d, sizeof (d), "%3d%02d  %03d", barsOrHours, beatsOrMinutes, ticksOrSeconds);
    else if (isFrames)
        std::snprintf (d, sizeof (d), " %02d%02d%02d %02d", barsOrHours, beatsOrMinutes, ticksOrSeconds, millisecs);
    else
        std::snprintf (d, sizeof (d), " %02d%02d%02d%03d", barsOrHours, beatsOrMinutes, ticksOrSeconds, millisecs);

    updateTimecodeDisplay (d);

    if (lastSmpteBeatsSetting != isBarsBeats)
    {
        lastSmpteBeatsSetting = isBarsBeats;
        lightUpButton (0, 0x71, ! isBarsBeats);
        lightUpButton (0, 0x72, isBarsBeats);
    }
}

void Surface::trackRecordEnabled (int channel, bool enabled)
{
    if (channel < 0 || channel >= maxChannels)
        return;

    if (recLight[channel] != enabled)
    {
        recLight[channel] = enabled;
        lightUpButton (channel / 8, channel % 8, enabled);
    }
}

void Surface::markerChanged (int number, int markerNumber, const std::string& label)
{
    const int param = number % 8, device = number / 8;

    if (assignmentMode == markerMode && device < maxDevices)
    {
        setDisplaySegment (device, param, 0, mackie::decode (std::to_string (markerNumber)));
        setDisplaySegment (device, param, 1, decode (label));

        if (flipped)
            moveFaderInt (device, param, 0);
        else
            movePanInt (device, param, 0);
    }
}

void Surface::clearMarker (int number)
{
    const int param = number % 8, device = number / 8;

    if (assignmentMode == markerMode && device < maxDevices)
    {
        clearDisplaySegment (device, param, 0);
        clearDisplaySegment (device, param, 1);

        if (flipped)
            moveFaderInt (device, param, 0);
        else
            movePanInt (device, param, 0);
    }
}

void Surface::auxBankChanged (int bank)
{
    for (auto& l : auxLevels)
        l = -1000.0f;

    host.stopTimer (Timer::aux);

    for (auto& b : auxBusNames)
        b.clear();

    userMovedAuxes.clear();

    auxBank = bank;
    host.startTimer (Timer::assignment, 10);
}

} // namespace elsewhere::engine::mackie
