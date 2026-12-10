// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../AudioWriter.h"

namespace elsewhere::engine::FileWriting
{
//==============================================================================
/**
    Audio files written for the app, by the engine's writers (AudioWriter.h).

    WAV and AIFF are written by the engine itself. FLAC, Ogg Vorbis and MP3 are encoded by
    JUCE's codecs, but a FLAC's samples are rounded and dithered by the engine first, as a WAV's
    are, and Ogg and MP3 are given the float samples as they are (they don't need dither).

    A file's taken out of Tracktion's audio file cache while it's written, and the cache is
    told it's changed once it's closed, so a clip playing it reads it afresh.
*/
struct Request
{
    juce::AudioFormat* format = nullptr;    ///< the app's formats (see RenderPlanning::writerFor)
    juce::File file;
    int numChannels = 2;
    double sampleRate = 44100.0;
    int bitDepth = 24;
    int quality = 0;                        ///< for Ogg and MP3
    juce::AudioChannelSet layout;           ///< none for plain mono or stereo
    bool dither = false;

    /** As a render's parameters hold them: RIFF INFO keys and "bwav time reference". */
    juce::StringPairArray metadata;
};

/** Opens one, or returns nothing with why. */
std::unique_ptr<AudioWriter> open (te::Engine&, const Request&, juce::String& error);

/** A layout's WAV channel mask: 0 for none in particular, mono or stereo. */
uint32_t channelMaskOf (const juce::AudioChannelSet&);
}
