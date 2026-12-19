// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/TempoMap.h"
#include "engine/AudioFiles.h"
#include "engine/SongEdits.h"

namespace elsewhere::engine { class OpenSong; }

namespace elsewhere
{
//==============================================================================
/**
    Opening songs made in other DAWs: Pro Tools sessions, Ableton Live Sets, Cubase projects, AAF (Pro Tools, Logic,
    Media Composer, Premiere, Resolve) and DAWproject (Bitwig, Studio One, Cubase). Each format has its own
    Importer; File > Import Session goes through this interface.
*/
namespace SessionImport
{
    inline constexpr const char* wildcard = "*.als;*.cpr;*.npr;*.dawproject;*.aaf;*.ptx;*.ptf;*.pts";

    struct Summary
    {
        juce::String applicationName;           // the program that wrote the file, if it says
        int tracks = 0, audioClips = 0, midiClips = 0;
        juce::StringArray missingFiles;         // audio the project refers to that couldn't be found
        int skippedReturnTracks = 0;
        double firstSampleRate = 0.0;
        bool mixedSampleRates = false;
        juce::StringArray notes;                // what doesn't come across, etc.
        double headroomDb = 0.0;                // how far the master was turned down so it doesn't clip

        juce::String describe() const;
    };

    //==============================================================================
    /**
        What an importer makes a song with: its tempo, tracks and clips, each known by its id.
        SongBuilder makes them in the song, by id; the checks have one that makes them as
        Tracktion's edit did, to compare (SessionImportTracktionTests.h).
    */
    struct Builder
    {
        virtual ~Builder() = default;

        // The tempo and time signature: the first of each set, others added on a beat
        virtual void setFirstBpm (double bpm) = 0;
        virtual void setFirstTempo (double bpm, float curve) = 0;
        virtual void insertTempo (double beat, double bpm, float curve) = 0;
        virtual void setFirstTimeSignature (int numerator, int denominator) = 0;
        virtual void insertTimeSignature (double beat, int numerator, int denominator) = 0;

        // The tempo as it is now
        virtual double toSeconds (double beats) const = 0;
        virtual double toBeats (double seconds) const = 0;
        virtual double bpmAt (double seconds) const = 0;
        virtual std::vector<engine::TempoChange> tempos() const = 0;

        /** New projects start with a placeholder track or two: tracks with no clips go. */
        virtual void removePlaceholderTracks() = 0;

        /** A new track or group (a submix), in a group (0 for none), after a track (0 for first);
            returns its id, or 0. */
        virtual uint64_t insertTrack (uint64_t folder, uint64_t preceding) = 0;
        virtual uint64_t insertGroup (uint64_t folder, uint64_t preceding) = 0;

        virtual void setName (uint64_t track, const juce::String&) = 0;
        virtual void setColour (uint64_t track, juce::Colour) = 0;
        /** A track's name as it's shown. */
        virtual juce::String nameOf (uint64_t track) const = 0;
        /** Where a track is among all the song's tracks, or among the tracks that play clips. */
        virtual int indexAmongAllTracks (uint64_t track) const = 0;
        virtual int indexAmongAudioTracks (uint64_t track) const = 0;

        /** A track's fader (0 for the song's output). */
        virtual void setVolumeDb (uint64_t track, float db) = 0;
        virtual void setPan (uint64_t track, float pan) = 0;
        virtual void setMuted (uint64_t track, bool) = 0;
        virtual void setSoloed (uint64_t track, bool) = 0;

        /** A MIDI clip from start to end (seconds), and its notes (from its start, in beats). */
        virtual uint64_t insertMidiClip (uint64_t track, const juce::String& name, double start, double end) = 0;
        virtual void replaceNotes (uint64_t clip, const std::vector<engine::song::NewNote>&) = 0;

        /** A plain (not tempo-following) audio clip. sourceStart is in the file's seconds, and speed is
            source seconds per timeline second. */
        virtual uint64_t addAudioClip (uint64_t track, const juce::String& name, const juce::File&,
                                       double start, double end, double sourceStart, double speed = 1.0, bool stretch = true) = 0;

        /** One clip whose speed changes along the way (a song warped to the grid, say): points map
            timeline seconds to seconds in the file, in order. Uses Elsewhere's warp markers, so it plays
            from a warped copy rendered in the background. */
        virtual uint64_t addWarpedAudioClip (uint64_t track, const juce::String& name, const juce::File&,
                                             const std::vector<std::pair<double, double>>& timelineToSource) = 0;

        virtual void setClipMuted (uint64_t clip, bool) = 0;
        virtual void setClipGain (uint64_t clip, float db) = 0;
        virtual void setFadeIn (uint64_t clip, double seconds) = 0;
        virtual void setFadeOut (uint64_t clip, double seconds) = 0;
        virtual void setPitchChange (uint64_t clip, float semitones) = 0;

        /** What an audio file is (its length, rate and so on). */
        virtual std::shared_ptr<const engine::AudioFileInfo> infoOf (const juce::File&) const = 0;

        /** Gives MIDI-only tracks a synth, adds clip slots and sends, and notes the sample rates used. */
        virtual void finish (const std::set<uint64_t>& midiTracks, const juce::Array<juce::File>& audioFiles, Summary&) = 0;
    };

    /** Makes an imported song in the song, by id. */
    class SongBuilder  : public Builder
    {
    public:
        explicit SongBuilder (engine::OpenSong& s) : song (s) {}

        void setFirstBpm (double bpm) override;
        void setFirstTempo (double bpm, float curve) override;
        void insertTempo (double beat, double bpm, float curve) override;
        void setFirstTimeSignature (int numerator, int denominator) override;
        void insertTimeSignature (double beat, int numerator, int denominator) override;
        double toSeconds (double beats) const override;
        double toBeats (double seconds) const override;
        double bpmAt (double seconds) const override;
        std::vector<engine::TempoChange> tempos() const override;
        void removePlaceholderTracks() override;
        uint64_t insertTrack (uint64_t folder, uint64_t preceding) override;
        uint64_t insertGroup (uint64_t folder, uint64_t preceding) override;
        void setName (uint64_t track, const juce::String&) override;
        void setColour (uint64_t track, juce::Colour) override;
        juce::String nameOf (uint64_t track) const override;
        int indexAmongAllTracks (uint64_t track) const override;
        int indexAmongAudioTracks (uint64_t track) const override;
        void setVolumeDb (uint64_t track, float db) override;
        void setPan (uint64_t track, float pan) override;
        void setMuted (uint64_t track, bool) override;
        void setSoloed (uint64_t track, bool) override;
        uint64_t insertMidiClip (uint64_t track, const juce::String& name, double start, double end) override;
        void replaceNotes (uint64_t clip, const std::vector<engine::song::NewNote>&) override;
        uint64_t addAudioClip (uint64_t track, const juce::String& name, const juce::File&,
                               double start, double end, double sourceStart, double speed = 1.0, bool stretch = true) override;
        uint64_t addWarpedAudioClip (uint64_t track, const juce::String& name, const juce::File&,
                                     const std::vector<std::pair<double, double>>& timelineToSource) override;
        void setClipMuted (uint64_t clip, bool) override;
        void setClipGain (uint64_t clip, float db) override;
        void setFadeIn (uint64_t clip, double seconds) override;
        void setFadeOut (uint64_t clip, double seconds) override;
        void setPitchChange (uint64_t clip, float semitones) override;
        void finish (const std::set<uint64_t>& midiTracks, const juce::Array<juce::File>& audioFiles, Summary&) override;
        std::shared_ptr<const engine::AudioFileInfo> infoOf (const juce::File&) const override;

    private:
        engine::OpenSong& song;
        const engine::Node* tempoSequence() const;
        uint64_t trackOrMaster (uint64_t track) const;
    };

    //==============================================================================
    /** Reads a session in three steps, so the slow audio copying can run in the background. */
    class Importer
    {
    public:
        virtual ~Importer() = default;

        /** Set if the file couldn't be opened. */
        virtual juce::String getError() const = 0;

        /** Copies every audio file the session uses into destDir. Safe to call from a background
            thread. The callback gets 0..1 and returns false to cancel. */
        virtual bool extractAudio (const juce::File& destDir, std::function<bool (double)> progress = {}) = 0;

        /** Builds the arrangement (into a new, empty song: tracks without clips are removed
            first). Call on the message thread after extractAudio(). */
        virtual Summary build (Builder&) = 0;

        /** The same into a song, by id. */
        Summary build (engine::OpenSong& song)      { SongBuilder b (song); return build (static_cast<Builder&> (b)); }
    };

    bool canImport (const juce::File&);

    /** The right importer for the file's type, already opened. */
    std::unique_ptr<Importer> open (const juce::File&);

    //==============================================================================
    // Shared by the importers

    /** Finds a file by name (any case) in a folder or its subfolders: for audio a session refers
        to by a path on another computer. The index is filled on first use, so reuse it. */
    juce::File findFileNear (const juce::File& folder, const juce::String& fileName, std::map<juce::String, juce::File>& index);

    /** -1 or 1 for one side of a stereo pair split into mono files ("Gtr.L", "Gtr_R_03.wav"...). */
    std::optional<double> stereoSideFromName (const juce::String& fileName);

    /** Plays the arrangement through once (offline) and, if it would clip, turns the master down
        so it peaks at -1 dB. Tracks keep their balance. Returns how far it was turned down (dB).
        Imports without the original faders (Pro Tools, Cubase) come in with every track at 0 dB,
        which on a big session goes well over. */
    double addHeadroom (te::Edit&);
}

} // namespace elsewhere
