// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    What a render is asked to make (one file), checked and planned against the song.

    An export's mix and each of its stems, a batch, mastering's renders: each is a Spec, checked
    with RenderPlan::check and planned with RenderPlan::plan into what's played (the tracks, the
    time, how far a tail may run, what's kept playing while muted) and how it's written. The
    song's part in that is a Scene: its tracks and clips as far as a render needs them.

    Plain data, no song tree, framework or file system: tracks and clips are their ids.
*/
namespace RenderPlan
{
    /** The kind of file written. The names are written as text (see nameOf), so stay as they
        are; the order's the one the export dialog lists them in. */
    enum class Format
    {
        wav,
        aiff,
        flac,
        ogg,
        mp3,
        midi    ///< notes rather than sound: every setting for sound is left alone
    };

    inline constexpr Format allFormats[] { Format::wav, Format::aiff, Format::flac, Format::ogg, Format::mp3, Format::midi };

    /** "wav", "aiff", "flac", "ogg", "mp3", "midi". */
    std::string_view nameOf (Format);
    std::optional<Format> formatNamed (std::string_view);

    /** How people know it: "WAV", "AIFF", "FLAC", "Ogg Vorbis", "MP3", "MIDI". */
    std::string_view displayNameOf (Format);

    /** The file's extension, with its dot: ".aif" for AIFF, as Elsewhere has always named them. */
    std::string_view extensionOf (Format);

    inline bool isMidi (Format f)       { return f == Format::midi; }

    /** Whether the bit depth's chosen (the rest choose a quality, or have none). */
    inline bool hasBitDepth (Format f)  { return f == Format::wav || f == Format::aiff || f == Format::flac; }

    /** Whether the file can carry tags (title, artist and so on): WAV, Ogg and MP3. */
    bool carriesTags (Format);

    /** How far past the end of its time a render with a tail may run, at most. */
    inline constexpr double tailAllowanceSeconds = 10.0;

    /** How far past the end a tail wrapped round to the start may run, at most (so feedback
        can't keep a render going). */
    inline constexpr double wrappedTailSeconds = 30.0;

    //==============================================================================
    struct Spec
    {
        /** The tracks mixed into it: none for the whole song. */
        std::vector<std::uint64_t> tracks;

        /** Tracks played along to feed those (a compressor's key, a return's sends), silent in
            the result. */
        std::vector<std::uint64_t> mutedTracks;

        /** Adds whatever else the tracks need to sound as they do (see stemSources). */
        bool includeSourceTracks = false;

        /** If any, only these clips play. */
        std::vector<std::uint64_t> clips;

        /** In seconds: the whole song if not given. */
        std::optional<std::pair<double, double>> time;

        /** What plays on past the end goes round to the start (for a loop). */
        bool wrapRemainder = false;

        /** Plays on past the end until it's gone quiet (see tailAllowanceSeconds). */
        bool includeTails = true;

        std::string destination;
        Format format = Format::wav;
        double sampleRate = 44100.0;
        int bitDepth = 16;
        int quality = 0;

        /** "", "mono", "stereo", "5.1" or "7.1": "" is as wide as the widest output the song
            plays through, and at least stereo. */
        std::string channelLayout;

        bool normalise = false;             ///< to a peak level
        bool normaliseByRMS = false;        ///< to an average level instead
        bool normaliseByLUFS = false;       ///< to a loudness instead
        float normaliseToLevelDb = 0.0f;    ///< dB, or LUFS
        bool limitTruePeak = true;          ///< to a loudness: held back so the true peak stays under the ceiling
        float truePeakCeilingDb = -1.0f;
        bool trimSilence = false;
        bool dither = false;
        bool realTime = false;
        bool usePlugins = true;             ///< the tracks' devices
        bool useMasterPlugins = true;       ///< the song's own chain and fader

        /** Tags, by their canonical names ("id3title", "id3artist" and so on), and anything
            else for the format's own chunks. */
        std::vector<std::pair<std::string, std::string>> metadata;
    };

    //==============================================================================
    /** The song, as far as planning a render needs it. */
    struct Scene
    {
        struct Track
        {
            std::uint64_t id = 0;
            std::string name;
            bool audio = false;                         ///< plays clips (rather than a folder and the like)
            bool partOfSubmix = false;                  ///< plays through a submix folder
            std::vector<std::uint64_t> subTracks;       ///< everything in it, however deep
            std::vector<std::uint64_t> sidechainSources;    ///< what keys its devices
            std::vector<int> sendBuses, returnBuses;    ///< the buses it sends to and returns
            std::vector<std::uint64_t> sharesRackWith;  ///< tracks with another instance of a rack it has
            std::vector<double> deviceTails;            ///< each of its devices' tails, in seconds (infinite for one that never stops)
            int outputChannels = 0;                     ///< the output it plays to directly, if any and switched on
        };

        struct Clip
        {
            std::uint64_t id = 0, track = 0;
            double start = 0.0, end = 0.0;
        };

        std::vector<Track> tracks;              ///< in the song's order, folders and all
        std::vector<Clip> clips;                ///< every clip, on every track
        std::vector<double> masterDeviceTails;  ///< the song's own chain
        double length = 0.0;                    ///< seconds

        const Track* findTrack (std::uint64_t) const;
        int indexOf (std::uint64_t) const;      ///< -1 if it isn't there
        const Clip* findClip (std::uint64_t) const;
    };

    /** What a format can do, as its writer says. */
    struct Abilities
    {
        bool available = true;                  ///< whether there's a writer for it at all
        std::vector<int> sampleRates;           ///< none: any
        std::vector<int> bitDepths;             ///< none or one: whatever's asked for
    };

    //==============================================================================
    /** Why the spec can't be rendered, or nothing. */
    std::string check (const Scene&, const Spec&, const Abilities&);

    /** What's played and how it's written. */
    struct Plan
    {
        std::string name;                       ///< the track's, for one track; else the file's
        double start = 0.0, end = 0.0;
        double endAllowance = 0.0;              ///< how far past the end it may play
        bool wrapRemainder = false, trimSilence = false;
        bool midi = false;

        bool mono = false;                      ///< mixed down to one channel
        int numChannels = 0;                    ///< otherwise: 2 for stereo, 6 for 5.1, 8 for 7.1

        std::vector<int> tracksToDo;            ///< indexes into the scene's tracks: none for all
        std::vector<std::uint64_t> tracksToMute;    ///< muted while it plays, but kept playing
        std::vector<std::uint64_t> clips;       ///< only these play, if any
    };

    /** Plans a spec that's passed check. */
    Plan plan (const Scene&, const Spec&);

    /** A render ready for the queue: what was asked for, and how it's planned. */
    struct Job
    {
        std::string name;                       ///< what it's called while it renders
        Spec spec;
        Plan plan;

        /** Tracks muted while it renders as they're silent when playing (one with no output),
            beyond those the plan mutes; unlike those, not kept playing for what they feed. */
        std::vector<std::uint64_t> alsoMuted;
    };

    //==============================================================================
    /** The tracks a set of tracks needs played to sound as they do, other than themselves
        and what's in them: what keys their devices, what sends to their returns, and what
        has another instance of one of their racks, and in turn what those need. */
    std::vector<std::uint64_t> stemSources (const Scene&, const std::vector<std::uint64_t>& tracks);

    /** How far past `end` a render with a tail may run: up to tailAllowanceSeconds, but not
        into the next clip of what's rendered, and not at all if a clip plays across the end
        (as what played on would be the next part of the song, not a tail). */
    double tailAllowance (const Scene&, const Spec&, double end);

    /** How far a tail wrapped round to the start runs: the longest tail of a device that's
        rendered (the tracks', what's in them, and the song's own chain if it's used), up to
        wrappedTailSeconds. */
    double wrappedTail (const Scene&, const Spec&);

    /** The widest output any track plays to directly (not through a submix), or 0. */
    int widestOutput (const Scene&);
}
}
