// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "FoldDown.h"

namespace elsewhere::engine
{
//==============================================================================
/**
    What a sample says of itself to play in time: how many beats it lasts, its time signature,
    its root note, whether it's a one-shot, and its tags (the key it's in, say). Read from what
    the file carries: a WAV's ACID and sampler chunks (or a loop info chunk saved by an earlier
    version of the app), an AIFF's loop chunk, or the tags of a file read by the system's own
    decoder.
*/
struct LoopInfo
{
    double numBeats = 0.0;
    int numerator = 0, denominator = 0;
    int rootNote = -1;                      ///< MIDI note, or -1 for none
    bool oneShot = false;
    double bpm = 0.0;                       ///< as the file says, or from its beats and length
    int64_t inMarker = 0, outMarker = -1;   ///< in samples; -1 is the end
    std::vector<std::string> tags;
    struct LoopPoint
    {
        int64_t at = 0;                     ///< in samples
        int type = 0;                       ///< 0 found in the sound, 1 placed by hand
        bool operator== (const LoopPoint&) const = default;
    };

    std::vector<LoopPoint> loopPoints;

    /** Whether it can be looped to the tempo: beats, a time signature, and not a one-shot. */
    bool isLoopable() const noexcept        { return ! oneShot && numBeats > 0.0 && denominator > 0 && numerator > 0; }

    /** Beats a second over its markers, given the file's rate and length; 2 (120 BPM) when it
        can't be told. */
    double beatsPerSecond (double sampleRate, int64_t lengthInSamples) const noexcept;

    bool operator== (const LoopInfo&) const = default;
};

/** The kind of file the metadata came from, which says which keys mean what. */
enum class FileKind { wav, aiff, flac, ogg, mp3, native, other };

/** A file's loop info from its metadata, as a reader of the file gives it. A loop that says
    nothing of its tempo takes it from a cue that names it, or from its file name (without its
    extension) if that makes it a whole number of bars. */
LoopInfo loopInfoFrom (FileKind, const std::map<std::string, std::string>& metadata, double sampleRate, int64_t lengthInSamples,
                       const std::string& fileName = {});

//==============================================================================
/** What's known of an audio file. */
struct AudioFileInfo
{
    bool valid = false;                     ///< it exists and could be read
    FileKind kind = FileKind::other;
    double sampleRate = 0.0;
    int64_t lengthInSamples = 0;
    int numChannels = 0;
    int bitsPerSample = 0;
    bool floatingPoint = false;
    std::map<std::string, std::string> metadata;
    LoopInfo loopInfo;

    /** The speaker each of its channels is for, in order, if the file says (a surround file,
        say); empty if it doesn't (its channels are just numbered). */
    std::vector<Speaker> speakers;

    // When it was read: the file as it was then
    int64_t fileSize = -1;
    int64_t modified = 0;                   ///< nanoseconds since the epoch

    double lengthInSeconds() const noexcept  { return sampleRate > 0.0 ? (double) lengthInSamples / sampleRate : 0.0; }
};

//==============================================================================
/**
    The audio files the app plays, records and shows: what's known of each, read once and kept
    until the file changes. A file that's been changed on disk (its size or time) is read
    afresh when it's next asked about; one the app's rewritten is forgotten at once when it says
    so (changed()), and whoever's listening hears which.

    Reading a file's header is left to a prober (the formats' readers); everything else here is
    the engine's. Safe to use from any thread; the listeners are called on the thread that said
    the file changed.
*/
class AudioFiles
{
public:
    /** What a prober reads of a file: nothing if it can't be read as audio. */
    struct Probe
    {
        FileKind kind = FileKind::other;
        double sampleRate = 0.0;
        int64_t lengthInSamples = 0;
        int numChannels = 0;
        int bitsPerSample = 0;
        bool floatingPoint = false;
        std::map<std::string, std::string> metadata;
        std::vector<Speaker> speakers;      ///< what each channel's for, if the file says
    };

    using Prober = std::function<std::optional<Probe> (const std::string& path)>;

    explicit AudioFiles (Prober);

    /** What's known of a file: kept, or read now if it's new or has changed on disk. */
    std::shared_ptr<const AudioFileInfo> get (const std::string& path);

    /** Forgets what's known of a file (it's been written, or is about to be), and tells the
        listeners. */
    void changed (const std::string& path);

    /** Forgets everything. */
    void clear();

    using Listener = std::function<void (const std::string& path)>;

    /** Adds a listener; returns its number, for removing it. */
    int addListener (Listener);
    void removeListener (int);

    /** How many times a file's been read (for tests). */
    int getNumReads() const noexcept;

    /** A file's size and when it was last changed, or a size of -1 if it isn't there. */
    static std::pair<int64_t, int64_t> stampOf (const std::string& path);

private:
    Prober prober;
    mutable std::mutex lock;
    std::map<std::string, std::shared_ptr<const AudioFileInfo>> known;
    std::map<int, Listener> listeners;
    int nextListener = 1, reads = 0;
};
}
