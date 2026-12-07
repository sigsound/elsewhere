// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MackieDesk.h"

#include <algorithm>
#include <cwctype>

namespace elsewhere::engine::mackie
{
namespace
{
    std::string encode (const std::u32string& s)
    {
        std::string out;

        for (auto c : s)
        {
            if (c < 0x80)
            {
                out += (char) c;
            }
            else if (c < 0x800)
            {
                out += (char) (0xc0 | (c >> 6));
                out += (char) (0x80 | (c & 0x3f));
            }
            else if (c < 0x10000)
            {
                out += (char) (0xe0 | (c >> 12));
                out += (char) (0x80 | ((c >> 6) & 0x3f));
                out += (char) (0x80 | (c & 0x3f));
            }
            else
            {
                out += (char) (0xf0 | (c >> 18));
                out += (char) (0x80 | ((c >> 12) & 0x3f));
                out += (char) (0x80 | ((c >> 6) & 0x3f));
                out += (char) (0x80 | (c & 0x3f));
            }
        }

        return out;
    }

    char32_t lower (char32_t c) noexcept     { return (char32_t) std::towlower ((wint_t) c); }

    bool sameIgnoringCase (const std::u32string& s, size_t at, const std::u32string& what)
    {
        if (at + what.size() > s.size())
            return false;

        for (size_t i = 0; i < what.size(); ++i)
            if (lower (s[at + i]) != lower (what[i]))
                return false;

        return true;
    }

    std::u32string replaceAll (const std::u32string& s, const std::u32string& what, const std::u32string& with, bool ignoringCase)
    {
        std::u32string out;

        for (size_t i = 0; i < s.size();)
        {
            if (ignoringCase ? sameIgnoringCase (s, i, what) : s.compare (i, what.size(), what) == 0)
            {
                out += with;
                i += what.size();
            }
            else
            {
                out += s[i++];
            }
        }

        return out;
    }

    /** The number a name ends in, as the app has always read it ("Track 12" is 12). */
    int trailingNumber (const std::u32string& s)
    {
        int n = 0, scale = 1;

        for (auto i = s.size(); i-- > 0;)
        {
            const auto c = s[i];

            if (c < '0' || c > '9')
            {
                if (c == '-')
                    n = -n;

                break;
            }

            n += scale * (int) (c - '0');
            scale *= 10;
        }

        return n;
    }

    std::u32string shorten (std::u32string s, int maxLength)
    {
        if ((int) s.size() < maxLength)
            return s;

        s = replaceAll (s, U"Track", U"Trk", false);

        if ((int) s.size() < maxLength)
            return s;

        bool seenConsonant = false;
        std::u32string result;

        for (auto c : s)
        {
            const bool isVowel = c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
            seenConsonant = (seenConsonant || ! isVowel) && std::iswspace ((wint_t) c) == 0;

            if (! (seenConsonant && isVowel))
                result += c;
        }

        return result.substr (0, (size_t) std::max (0, maxLength));
    }

    /** Text for a parameter's value, as the surface shows it: shortened if it's long,
        roughly centred if it's short. */
    std::u32string valueText (std::u32string s)
    {
        constexpr int chars = Desk::numLabelChars;

        if ((int) s.size() > chars)
            s = shorten (s, 7);

        if ((int) s.size() < chars)
            s = std::u32string ((size_t) (7 - (int) s.size()) / 2, U' ') + s;

        return s;
    }
}

//==============================================================================
std::string Desk::shortenName (const std::string& s, int maxLength)
{
    return encode (shorten (decode (s), maxLength));
}

std::string Desk::channelName (const std::string& trackName, int maxChars)
{
    auto name = decode (trackName);

    if (sameIgnoringCase (name, 0, U"Track ") && (int) name.size() > maxChars)
        name = decode (std::to_string (trailingNumber (name)));
    else if ((int) name.size() > maxChars)
        name = shorten (name, maxChars);

    return encode (name.substr (0, (size_t) std::max (0, maxChars)));
}

std::string Desk::fitBytes (const std::string& s, int bufferBytes)
{
    std::string out;

    for (auto c : decode (s))
    {
        const auto bytes = encode (std::u32string (1, c));

        if ((int) (out.size() + bytes.size()) > bufferBytes - 1)
            break;

        out += bytes;
    }

    return out;
}

//==============================================================================
Desk::Desk (Mixer& m) : mixer (m), theSurface (*this)
{
}

void Desk::receive (const std::uint8_t* data, std::size_t size)
{
    theSurface.receive (0, data, size);
}

void Desk::start()
{
    theSurface.initialise();
    shown = {};
    showEverything();
}

void Desk::stop()
{
    theSurface.shutDown();
    shown = {};
}

bool Desk::safeRecording()
{
    return mixer.hasSong() && ! mixer.canChangeSong();
}

Channel Desk::channelOrEmpty (int bankIndex, int numChannels)
{
    const int index = channelStart + bankIndex;

    if (index < numChannels)
        return mixer.channel (index);

    Channel none;
    none.fader = mixer.zeroDbFaderPosition();
    return none;
}

void Desk::showChannels (bool everything)
{
    const int n = mixer.numChannels();
    std::vector<std::string> names;

    for (int i = 0; i < numFaders; ++i)
    {
        const bool exists = channelStart + i < n;
        const auto c = channelOrEmpty (i, n);
        auto& was = shown.channels[i];

        if (everything)
        {
            theSurface.moveFader (i, c.fader);
            theSurface.movePan (i, c.pan);
            theSurface.updateSoloAndMute (i, c.lights, exists);
            theSurface.channelLevelChanged (i, {});
            theSurface.trackSelectionChanged (i, c.selected);
            theSurface.trackRecordEnabled (i, c.recording);
        }
        else
        {
            if (c.fader != was.fader)           theSurface.moveFader (i, c.fader);
            if (c.pan != was.pan)               theSurface.movePan (i, c.pan);
            if (! (c.lights == was.lights))     theSurface.updateSoloAndMute (i, c.lights, bright);
            if (c.selected != was.selected)     theSurface.trackSelectionChanged (i, c.selected);
            if (c.recording != was.recording)   theSurface.trackRecordEnabled (i, c.recording);
        }

        names.push_back (exists ? channelName (c.name, numTrackNameChars) : std::string());
        was = c;
    }

    const bool anySoloed = mixer.anySoloed();

    if (everything)
        theSurface.soloCountChanged (anySoloed);
    else if (anySoloed != shown.anySoloed)
        theSurface.soloCountChanged (bright && anySoloed);

    shown.anySoloed = anySoloed;

    const float master = mixer.masterFader();

    if (everything || master != shown.master)
        theSurface.moveMasterFader (master);

    shown.master = master;

    if (everything || names != shown.names)
        theSurface.faderBankChanged (channelStart, names);

    shown.names = names;
}

void Desk::showSwitches (const Switches& s, bool everything)
{
    auto& was = shown.switches;

    if (everything || s.playing != was.playing)                         theSurface.playStateChanged (s.playing);
    if (everything || s.recording != was.recording)                     theSurface.recordStateChanged (s.recording);
    if (everything || s.readingAutomation != was.readingAutomation)     theSurface.automationReadChanged (s.readingAutomation);
    if (everything || s.writingAutomation != was.writingAutomation)     theSurface.automationWriteChanged (s.writingAutomation);
    if (everything || s.snap != was.snap)                               theSurface.snapChanged (s.snap);
    if (everything || s.loop != was.loop)                               theSurface.loopChanged (s.loop);
    if (everything || s.click != was.click)                             theSurface.clickChanged (s.click);
    if (everything || s.punch != was.punch)                             theSurface.punchChanged (s.punch);
    if (everything || s.sync != was.sync)                               theSurface.syncChanged (s.sync);

    if (everything)
        theSurface.auxBankChanged (auxBankNumber);

    if (everything || s.playInStop != was.playInStop || s.scrolling != was.scrolling || s.bigInputMeters != was.bigInputMeters)
        theSurface.updateMiscFeatures();

    was = s;
}

void Desk::showParameters (bool everything)
{
    const auto device = mixer.shownDevice();
    everything = everything || device.id != shown.device;
    shown.device = device.id;

    int available = 0;

    if (device.id == 0)
    {
        parameterStart = 0;
    }
    else
    {
        // The two before the device's own show its track's name and its name
        available = 2 + std::max (0, device.numParameters);
        parameterStart = std::clamp (parameterStart, 0, std::max (0, available - numParameterControls));
        available = std::min (numParameterControls, available - parameterStart);
    }

    for (int i = 0; i < numParameterControls; ++i)
    {
        std::string label, text;
        float value = 0.0f;
        const int index = parameterStart + i;

        if (i < available)
        {
            if (index == 0)
            {
                label = fitBytes (shortenName (device.trackName, 7), numLabelChars);
            }
            else if (index == 1)
            {
                label = fitBytes (shortenName (device.name, 7), numLabelChars);
            }
            else
            {
                const auto p = mixer.parameter (index - 2);
                auto name = decode (p.shortName);

                if ((int) name.size() > numLabelChars)
                    name = shorten (name, 7);

                label = fitBytes (encode (name), numLabelChars);
                text = fitBytes (encode (valueText (decode (p.valueText))), numLabelChars);
                value = std::clamp (p.value, 0.0f, 1.0f);
            }
        }

        // What's shown, to tell when it changes
        auto key = i < available ? label + '\0' + text + '\0' + std::to_string (value) : std::string ("\1");

        if (everything || key != shown.parameters[i])
        {
            if (i < available)
                theSurface.parameterChanged (i, label, text, value);
            else
                theSurface.clearParameter (i);
        }

        shown.parameters[i] = std::move (key);
    }

    shown.parametersShown = true;
}

void Desk::showMarkers (bool everything)
{
    auto markers = mixer.markers();

    if (! everything && markers == shown.markers)
        return;

    int used = 0;

    if (! markers.empty())
    {
        markerStart = std::clamp (markerStart, 0, std::max (0, (int) markers.size() - numMarkers));

        for (int i = 0; i < numMarkers && i + markerStart < (int) markers.size(); ++i)
        {
            const auto& m = markers[(size_t) (i + markerStart)];
            auto label = replaceAll (decode (m.name), U"marker", U"mk", true);

            if (label.empty())
                label = decode (std::to_string (m.number));
            else if ((int) label.size() > numLabelChars)
                label = shorten (label, 7);

            theSurface.markerChanged (i, m.number, fitBytes (encode (label), numLabelChars));
            used = i + 1;
        }
    }

    for (int i = used; i < numMarkers; ++i)
        theSurface.clearMarker (i);

    shown.markers = std::move (markers);
}

void Desk::showEverything (bool andParameters)
{
    if (! mixer.hasSong())
    {
        for (int i = 0; i < numFaders; ++i)
        {
            theSurface.trackSelectionChanged (i, false);
            theSurface.trackRecordEnabled (i, false);
        }

        shown.valid = false;

        if (andParameters)
            showParameters (true);

        return;
    }

    showChannels (true);

    if (theSurface.showingMarkers())
        showMarkers (true);

    showSwitches (mixer.switches(), true);
    shown.valid = true;

    if (andParameters)
        showParameters (true);
}

void Desk::songChanged()
{
    shown.valid = false;
    shown.hasTimecode = false;
    showEverything();
}

void Desk::follow()
{
    if (! mixer.hasSong())
        return;

    if (! shown.valid)
    {
        showEverything();
        return;
    }

    showChannels (false);
    showSwitches (mixer.switches(), false);

    const auto time = mixer.timecode();

    if (! shown.hasTimecode || ! (time == shown.timecode))
        theSurface.timecodeChanged (time.barsOrHours, time.beatsOrMinutes, time.ticksOrSeconds, time.millisecs,
                                    time.isBarsBeats, time.isFrames);

    shown.timecode = time;
    shown.hasTimecode = true;

    showMarkers (false);
    showParameters (! shown.parametersShown);
}

void Desk::showLevels()
{
    if (! mixer.hasSong())
        return;

    const int n = mixer.numChannels();

    for (int i = 0; i < numFaders && channelStart + i < n; ++i)
    {
        levelBuffer.clear();
        mixer.levels (channelStart + i, levelBuffer);

        if (! levelBuffer.empty())
            theSurface.channelLevelChanged (i, levelBuffer);
    }
}

void Desk::blink()
{
    bright = ! bright;

    if (! mixer.hasSong() || ! shown.valid)
        return;

    for (int i = 0; i < numFaders; ++i)
        if (shown.channels[i].lights.flashes())
            theSurface.updateSoloAndMute (i, shown.channels[i].lights, bright);

    theSurface.soloCountChanged (bright && shown.anySoloed);
}

void Desk::changeFaderBank (int delta)
{
    if (! mixer.hasSong())
        return;

    channelStart = std::min (std::clamp (channelStart + delta, 0, 127),
                             std::max (0, mixer.numChannels() - numFaders));
    showEverything (false);
}

//==============================================================================
void Desk::perform (const Action& a)
{
    auto action = a;

    switch (a.command)
    {
        case Command::fader:
        case Command::pan:
        case Command::aux:
        case Command::pressAux:
        case Command::solo:
        case Command::soloIsolate:
        case Command::mute:
        case Command::selectClip:
        case Command::selectPlugin:
        case Command::recordEnable:
            action.channel += channelStart;
            mixer.perform (action);
            break;

        case Command::parameter:
        case Command::pressParameter:
        {
            // The V-Pots before the device's own parameters only show names
            const auto device = mixer.shownDevice();
            const int index = parameterStart + a.channel - 2;

            if (device.id != 0 && a.channel >= 0 && a.channel < numParameterControls && index >= 0 && index < device.numParameters)
            {
                action.channel = index;
                mixer.perform (action);
            }

            break;
        }

        case Command::goToMarker:
            action.channel += markerStart;
            mixer.perform (action);
            break;

        case Command::faderBanks:
            if (! safeRecording())
                changeFaderBank (a.channel);
            break;

        case Command::parameterBank:
            if (! safeRecording())
            {
                parameterStart += a.channel;
                showParameters (true);
            }
            break;

        case Command::markerBank:
            if (! safeRecording())
            {
                markerStart += a.channel;
                showMarkers (true);
            }
            break;

        case Command::auxBank:
            if (! safeRecording())
            {
                auxBankNumber = std::clamp (auxBankNumber + a.channel, -1, 31);
                theSurface.auxBankChanged (auxBankNumber);
            }
            break;

        case Command::updateDeviceState:
            showEverything();
            break;

        case Command::redrawSelectedPlugin:
            break;

        default:
            mixer.perform (a);
            break;
    }
}

} // namespace elsewhere::engine::mackie
