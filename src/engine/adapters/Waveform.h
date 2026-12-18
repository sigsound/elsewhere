// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Summary.h"

namespace elsewhere::engine
{
    class OpenSong;
    class Waveform;

    /** An audio clip's waveform, by its id: the file it plays (a stretched copy, say), or
        null for a clip with no file. */
    std::unique_ptr<Waveform> waveformOf (OpenSong&, uint64_t clip, juce::Component& toRepaint);

    /** A file's waveform, as the song's clips show theirs (a take's, say). */
    std::unique_ptr<Waveform> waveformOfFile (OpenSong&, const juce::File&, juce::Component& toRepaint);

    /** Whether the file an audio clip's waveform shows is laid out as the song plays it (a
        stretched copy, or one it loops), rather than at the file's own speed. */
    bool showsClipAtSongSpeed (OpenSong&, uint64_t clip);

    /** Points a clip's waveform at the file it plays now (after it's been stretched again,
        say); nothing if that's the file it shows. */
    void followClipFile (Waveform&, OpenSong&, uint64_t clip);

    /** An audio clip's own file, by its id: what was recorded or brought in, not the copy the
        engine stretches or renders from it (none for a clip with no file). Its waveform, its
        length in seconds, and its sample rate (0 if it can't be read). */
    juce::File originalFileOf (OpenSong&, uint64_t clip);
    std::unique_ptr<Waveform> originalWaveformOf (OpenSong&, uint64_t clip, juce::Component& toRepaint);
    double originalFileSeconds (OpenSong&, uint64_t clip);
    double originalFileSampleRate (OpenSong&, uint64_t clip);

    /** The engine's maker of files' summaries, for the whole app. */
    Summaries& fileSummaries();

    /** A file's summary as it is now (made in the background the first time it's asked
        about), or none if it can't be read. */
    std::shared_ptr<const Summary> summaryOf (te::Engine&, const juce::File&);

    //==============================================================================
    /**
        An audio file's waveform, for a view to draw: from the engine's summary of it while
        the engine's on, from Tracktion's thumbnail otherwise. It's drawn as waveforms always
        have been, a column of pixels at a time.

        It keeps the component it's for repainted as it's made, while a clip's stretched file
        is being made (see isGeneratingProxy), and when its file changes.

        Threads: message thread.
    */
    class Waveform  : private juce::Timer
    {
    public:
        Waveform (te::Engine&, const te::AudioFile&, juce::Component& toRepaint, te::Edit*);
        ~Waveform() override;

        /** Shows another file. */
        void setNewFile (const te::AudioFile&);

        /** Whether its file is a clip's stretched file that's being made, and how far it's got. */
        bool isGeneratingProxy() const noexcept;
        float getProxyProgress() const noexcept;

        /** One channel, or all of them one above another, over a stretch of the file's time,
            in the current colour. */
        void drawChannel (juce::Graphics&, juce::Rectangle<int>, te::TimeRange, int channel, float verticalZoom);
        void drawChannel (juce::Graphics&, juce::Rectangle<int>, double fromSeconds, double toSeconds, int channel, float verticalZoom);
        void drawChannels (juce::Graphics&, juce::Rectangle<int>, te::TimeRange, float verticalZoom);
        void drawChannels (juce::Graphics&, juce::Rectangle<int>, double fromSeconds, double toSeconds, float verticalZoom);

        int getNumChannels() const noexcept;
        double getTotalLength() const noexcept;
        bool isFullyLoaded() const noexcept;
        double getProportionComplete() const noexcept;

        /** A channel's range between two times in seconds (-1 to 1, roughly). */
        void getApproximateMinMax (double startSeconds, double endSeconds, int channel, float& lowest, float& highest) const noexcept;
        float getApproximatePeak() const noexcept;

    private:
        te::Engine& engine;
        juce::Component& component;
        te::AudioFile file;

        // With the engine off
        std::unique_ptr<te::SmartThumbnail> tracktion;

        // With it on
        std::shared_ptr<const Summary> summary;
        std::string key;
        Summary::Columns columns;
        std::shared_ptr<AudioReader> reader;
        juce::uint32 readerLastUsed = 0;
        bool generatingProxy = false;
        double lastProgress = -1.0;

        void refresh();
        AudioReader* readerFor (int width, te::TimeRange);
        void timerCallback() override;
    };
}
