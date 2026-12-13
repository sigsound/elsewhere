// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "engine/CountIn.h"
#include <JuceHeader.h>

namespace elsewhere
{
//==============================================================================
/** A timer that calls a function: started with startTimer, startTimerHz or callAfterDelay
    like any juce::Timer. The function can be set when it's made or later. */
class LambdaTimer : public juce::Timer
{
public:
    LambdaTimer() = default;
    explicit LambdaTimer (std::function<void()> f) : callback (std::move (f)) {}
    ~LambdaTimer() override     { stopTimer(); }

    void setCallback (std::function<void()> f)     { callback = std::move (f); }

    template <typename Rep, typename Period>
    void startTimer (std::chrono::duration<Rep, Period> interval)
    {
        juce::Timer::startTimer ((int) std::chrono::duration_cast<std::chrono::milliseconds> (interval).count());
    }

    using juce::Timer::startTimer;

    void timerCallback() override
    {
        if (callback)
            callback();
    }

    std::function<void()> callback;
};

//==============================================================================
/** The files Elsewhere opens as audio or MIDI, by extension (as in File::hasFileExtension). */
namespace FileTypes
{
    inline constexpr const char* audio = "wav;aiff;aif;ogg;mp3;flac;au;voc;caf;w64;rx2;rcy;rex;wfaf";
    inline constexpr const char* midi = "midi;mid";
    inline constexpr const char* audioAndMidi = "wav;aiff;aif;ogg;mp3;flac;au;voc;caf;w64;rx2;rcy;rex;wfaf;midi;mid";
}

//==============================================================================
/** The app's settings file. Until 15h it's the one Tracktion keeps its own settings in too, so
    the two stay in one file; the app reaches it here, not through Tracktion's engine. */
namespace Settings
{
    inline juce::PropertiesFile*& current() noexcept    { static juce::PropertiesFile* file = nullptr; return file; }

    /** The settings file (set as the app starts). Code run with no app around it, as some
        tests are, gets a scratch file in the temporary folder instead, never the user's. */
    inline juce::PropertiesFile& file()
    {
        if (current() != nullptr)
            return *current();

        static juce::PropertiesFile scratch (juce::File::getSpecialLocation (juce::File::tempDirectory)
                                               .getChildFile ("Elsewhere Scratch Settings.xml"),
                                             [] { juce::PropertiesFile::Options o; o.storageFormat = juce::PropertiesFile::storeAsXML;
                                                  o.millisecondsBeforeSaving = -1; return o; }());
        return scratch;
    }

    /** Where the app keeps what's its own beside the settings (recovery files, logs). */
    inline juce::File folder()      { return file().getFile().getParentDirectory(); }

    /** How long recording counts in (kept under the name Tracktion's transport reads it by,
        until 15h, so both count the same). */
    inline engine::CountIn countIn()                { return engine::countInFromSetting (file().getIntValue ("countInMode", 0)); }
    inline void setCountIn (engine::CountIn c)      { file().setValue ("countInMode", static_cast<int> (c)); }
}
} // namespace elsewhere
