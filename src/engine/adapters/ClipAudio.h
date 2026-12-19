// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "OpenSong.h"

namespace elsewhere::engine
{
/**
    The file one of the song's audio clips plays, as its waveform maps it: a warped or looped
    clip plays a file made for it that already holds the warping and looping (speed 1); a
    plain one plays its own file through its speed. Tracktion makes the files for warped and
    looped clips until 15h.
*/
struct ClipAudio
{
    juce::File playing;     ///< what it plays (may not be made yet)
    juce::File original;    ///< its own file
    double speed = 1.0;     ///< how fast it plays through `playing`
};

/** The audio one of the song's clips plays, by id (nothing for one that plays none). */
inline std::optional<ClipAudio> clipAudioOf (OpenSong& song, uint64_t clip)
{
    if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
        return ClipAudio { c->getPlaybackFile().getFile(), c->getOriginalFile(),
                           (c->usesTimeStretchedProxy() || c->isLooping()) ? 1.0 : c->getSpeedRatio() };

    return {};
}

/** A reader for an audio file, as the song reads its files (null if it can't be read). */
inline std::unique_ptr<juce::AudioFormatReader> audioReaderFor (OpenSong& song, const juce::File& file)
{
    return std::unique_ptr<juce::AudioFormatReader> (te::AudioFileUtils::createReaderFor (song.tracktionEdit().engine, file));
}
}
