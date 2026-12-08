// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Clips.h"
#include "Session.h"
#include "Graph.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    A song as the engine plays it: its tracks, what plays on each, and where each one's sound
    goes. Made on the main thread from wherever the song is kept, and turned into a Graph by
    SongGraph.
*/
struct Song
{
    /** One of the things in a track's chain (or the song's output's), in order. */
    struct Device
    {
        enum class Kind
        {
            processor,  ///< a device: the sound goes through it
            send,       ///< an aux send: a copy goes to its bus, the sound carries on
            receive     ///< an aux return: what's sent to its bus joins the sound here
        };

        Kind kind = Kind::processor;
        std::shared_ptr<Processor> processor;   ///< for a device
        bool matchLevel = false;                ///< see Graph::Node
        std::atomic<float>* matchLevelDb = nullptr;
        bool finelyTimed = false;               ///< see Graph::Node (for automation)

        int bus = 0;                            ///< for a send or return
        std::function<float()> level;           ///< a send's level (see SendLevel)
        std::function<void (const ProcessContext&, double)> moveTo;    ///< what moves a send's level along with the song (see Graph::Connection)

        /** For a device keyed by a track (a compressor ducking under it): that track's sound and
            MIDI as they leave its devices, before it's muted, join what comes in, the sound in
            keyChannels more channels after the device's own (its sidechain). 0 for none. */
        int keyFrom = 0;
        int keyChannels = 2;
    };

    struct Track
    {
        int id = 0;                 ///< any number but 0, unique in the song

        /** A track that plays clips, or a folder of tracks. A folder with devices of its own
            is a submix: its tracks play through them. Without, it only groups them. */
        enum class Kind { audio, folder };
        Kind kind = Kind::audio;
        bool submix = false;

        int folder = 0;             ///< the folder it's directly in; 0 for none

        /** Where its sound goes: another track (one that plays clips), or 0 for the song's
            output. A folder that isn't a submix has no sound of its own to send anywhere. */
        int output = 0;

        /** With output 0: another of the song's outputs (numbered from 1) that its sound goes
            to, summed with the other tracks going there and nothing else, kept out of the
            song's output and its chain; 0 for the song's output. */
        int otherOutput = 0;

        bool plays = true;          ///< false for a track switched out of playing altogether
        bool heard = true;          ///< false while it's muted, or another track is soloed

        /** For a track that isn't heard: whether it still plays everything up to its own
            output, so what it sends (to a return, say) is still sent. A render of one track
            keeps the tracks feeding it playing like this. */
        bool keepsPlaying = false;

        /** What starts its chain: its clips, or null for none. */
        std::shared_ptr<Clips> clips;

        /** If it has Session clips: what plays them and its clips, switching between them
            (see Session.h), in place of its clips. */
        std::shared_ptr<Session::Switch> session;

        /** What its clips play through on their own, before anything joins them (whatever
            silences them while one of its inputs records over them), or null for nothing. */
        std::shared_ptr<Processor> clipsGate;

        /** What's played live into it as the song plays (an instrument played on it, an input
            it monitors): each makes its own sound, in as many channels as it says (0 for MIDI
            alone), and MIDI, given silence. They join its clips in this order, as the tracks
            sent to it do. They play even while the track isn't heard.

            Or another track played into it (fromTrack): that track's sound and MIDI as they
            leave it, after its devices and its muting, wherever else they go; silent, in as
            many channels, while it isn't monitored. */
        struct LiveInput
        {
            std::shared_ptr<Processor> processor;
            int channels = 0;
            int fromTrack = 0;          ///< the track played into it; 0 for the processor
            bool monitored = true;      ///< with fromTrack: whether it's heard on this track
        };

        std::vector<LiveInput> liveInputs;

        std::vector<Device> devices;
    };

    std::vector<Track> tracks;      ///< in the song's order, each folder before what's in it
    std::vector<Device> output;     ///< the song's output's chain, ending with its fader

    /** Called before every block (or the part of one a render plays) with where in the song
        it starts and how many samples it holds, before anything in it plays: for whatever
        moves along with the song outside its devices (modulation that keeps its own time,
        say). Empty for nothing. */
    std::function<void (double seconds, int numSamples)> beforeEachBlock;

    /** Called by the song's graph for each block it plays, live or rendered, before anything
        in it plays (see Graph::beforeEachBlock): the engine's modulators move on. Empty for
        nothing. */
    std::function<void (const ProcessContext&)> moveModulators;
};

//==============================================================================
/**
    Turns a Song into a Graph, wired as songs have always been played:

    - each track's clips (their MIDI, and their sound in as many channels as they have),
      then what's played live into it, then (for a track other tracks send their sound to)
      those tracks summed in after them, then its devices in order, its fader among them;
    - a submix folder sums the tracks in it (folders first) and plays the result through
      its own devices;
    - every aux return gets what's sent to its bus, the latest send first;
    - the song's output sums every track that isn't sent anywhere else, then plays its
      own chain;
    - and each of the other outputs sums the tracks sent to it, in the song's order: a tap of
      the graph, numbered as the output is.

    A device that takes two channels gets a mono sound in both. A track that isn't heard
    plays silence, and its devices are passed by; its sends send nothing (unless it keeps playing,
    when only its own output is silent). Anything that sounds late is lined up, and the sums are taken in the very order
    they always have been, so a song comes out the same to the bit.
*/
namespace SongGraph
{
    /** The graph for a song, or nothing with the reason in `error`. Its processors are
        prepared for the spec first (how late each one is can depend on it), and noted in
        `prepared`; pass the Player's (Player::getPrepared()) so it doesn't do it again. */
    std::unique_ptr<Graph> build (const Song&, const ProcessSpec&, Plan::Prepared&, std::string& error);
}

//==============================================================================
/** Delays its sound and MIDI by a whole number of samples, as the graph lines up what's late
    (MIDI that's due by the end of a block comes out in it, latest first; whether what went in
    asked for all notes off isn't passed on). */
class Delay : public Processor
{
public:
    explicit Delay (int samples);

    void prepare (const ProcessSpec&) override;
    void process (ProcessContext&) override;
    void reset() override;
    int getLatencySamples() const override      { return delay; }

private:
    int delay = 0;
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> rings;
    int writePos = 0;
    MidiBuffer pending, spare;
};

} // namespace elsewhere::engine
