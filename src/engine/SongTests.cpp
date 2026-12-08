// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "CoreTests.h"
#include "AudioReader.h"
#include "Clips.h"
#include "Render.h"
#include "SongGraph.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <vector>

namespace elsewhere::engine::SongTests
{
namespace
{
    struct Checks
    {
        std::ostream& log;
        int failures = 0;

        void check (const std::string& what, bool ok, const std::string& detail = {})
        {
            log << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << (detail.empty() ? "" : "  (" + detail + ")") << std::endl;
            if (! ok) ++failures;
        }
    };

    /** Plays a level on every channel while the song plays, and a click at one sample in the song. */
    struct Source : Processor
    {
        Source (float l, int64_t at = -1, int64_t until = INT64_MAX) : level (l), clickAt (at), stopAt (until) {}

        void process (ProcessContext& ctx) override
        {
            for (int ch = 0; ch < ctx.audio.numChannels; ++ch)
                for (int i = 0; i < ctx.numSamples; ++i)
                {
                    const auto here = ctx.startSample + i;
                    ctx.audio.channel (ch)[i] = ! ctx.playing || here >= stopAt ? 0.0f : (here == clickAt ? 1.0f : (clickAt >= 0 ? 0.0f : level));
                }
        }

        float level;
        int64_t clickAt, stopAt;
    };

    /** Multiplies what goes through it. */
    struct Times : Processor
    {
        explicit Times (float g) : gain (g) {}

        void process (ProcessContext& ctx) override
        {
            for (int ch = 0; ch < ctx.audio.numChannels; ++ch)
                for (int i = 0; i < ctx.numSamples; ++i)
                    ctx.audio.channel (ch)[i] *= gain;
        }

        float gain;
    };

    /** Adds ten times its key (its third channel) to its first; says how many channels it got. */
    struct Keyed : Processor
    {
        void process (ProcessContext& ctx) override
        {
            channels = ctx.audio.numChannels;

            if (ctx.audio.numChannels >= 4)
                for (int i = 0; i < ctx.numSamples; ++i)
                    ctx.audio.channel (0)[i] += 10.0f * ctx.audio.channel (2)[i];
        }

        int channels = 0;
    };

    Song::Device device (std::shared_ptr<Processor> p)
    {
        Song::Device d;
        d.processor = std::move (p);
        return d;
    }

    Song::Track track (int id, std::vector<Song::Device> devices)
    {
        Song::Track t;
        t.id = id;
        t.devices = std::move (devices);
        return t;
    }

    /** A song rendered at 1 kHz, its left channel. */
    std::vector<float> render (const Song& song, double seconds, double tail = 0.0, int blockSize = 64, double start = 0.0)
    {
        Render::Options o;
        o.sampleRate = 1000.0;
        o.blockSize = blockSize;
        o.startSeconds = start;
        o.endSeconds = seconds;
        o.tailSeconds = tail;
        std::vector<float> out;
        std::string error;

        Render::render (song, TempoMap(), o, [&] (const float* const* ch, int, int n)
        {
            out.insert (out.end(), ch[0], ch[0] + n);
            return true;
        }, error);

        return out;
    }

    //==============================================================================
    void midiClipChecks (Checks& c)
    {
        Clips::Midi clip;
        clip.startSeconds = 1.0;
        clip.endSeconds = 3.0;
        clip.gain = 0.5f;
        clip.add ({ 0xb0, 7, 90 }, 0.0);
        clip.add ({ 0x90, 60, 101 }, 0.25);
        clip.add ({ 0x80, 60, 0 }, 1.0);

        Clips clips { TempoMap() };
        clips.add (clip);
        clips.prepare ({ 1000.0, 100, 0.0 });

        auto play = [&] (int64_t from, int blocks, bool jumpFirst)
        {
            std::vector<std::pair<double, std::vector<uint8_t>>> heard;
            MidiBuffer midi;

            for (int b = 0; b < blocks; ++b)
            {
                midi.clear();
                ProcessContext ctx;
                ctx.midi = &midi;
                ctx.numSamples = 100;
                ctx.startSample = from + b * 100;
                ctx.startSeconds = (double) ctx.startSample / 1000.0;
                ctx.endSeconds = ctx.startSeconds + 0.1;
                ctx.playing = true;
                ctx.jumped = jumpFirst && b == 0;
                clips.process (ctx);

                for (auto m : midi)
                    heard.push_back ({ ctx.startSeconds + m.time, std::vector<uint8_t> (m.data, m.data + m.size) });
            }

            return heard;
        };

        auto heard = play (0, 40, true);
        // At the clip's start its scene is set as well, just after: the controller again
        bool inOrder = heard.size() == 4
                        && heard[0].second == std::vector<uint8_t> { 0xb0, 7, 90 } && std::abs (heard[0].first - 1.0) < 1.0e-6
                        && heard[1].second == std::vector<uint8_t> { 0xb0, 7, 90 } && std::abs (heard[1].first - 1.0001) < 1.0e-6
                        && heard[2].second == std::vector<uint8_t> { 0x90, 60, 50 } && std::abs (heard[2].first - 1.25) < 1.0e-6
                        && heard[3].second[0] == 0x80 && heard[3].second[1] == 60 && std::abs (heard[3].first - 2.0) < 1.0e-6;
        std::string list;

        for (auto& [t, m] : heard)
        {
            list += std::to_string (t) + ":";
            for (auto b : m) list += " " + std::to_string (b);
            list += "; ";
        }

        c.check ("midi clips: a clip's messages at their times, velocities at its level", inOrder, inOrder ? "" : list);

        heard = play (1500, 2, true);
        bool scene = heard.size() >= 2 && heard[0].second == std::vector<uint8_t> { 0xb0, 7, 90 }
                       && heard[1].second == std::vector<uint8_t> { 0x90, 60, 50 } && heard[1].first > 1.5 && heard[1].first < 1.501;
        c.check ("midi clips: jumping into a held note sets the scene: the controller, then the note, just after the jump", scene,
                 std::to_string (heard.size()) + " messages");

        clip.mute = true;
        Clips muted { TempoMap() };
        muted.add (clip);
        muted.prepare ({ 1000.0, 100, 0.0 });
        MidiBuffer midi;
        ProcessContext ctx;
        ctx.midi = &midi;
        ctx.numSamples = 100;
        ctx.startSample = 1200;
        ctx.startSeconds = 1.2;
        ctx.endSeconds = 1.3;
        ctx.playing = true;
        muted.process (ctx);
        c.check ("midi clips: a muted clip plays nothing", midi.empty());
    }

    //==============================================================================
    /** A file whose every channel holds a ramp, sample i at `step` * i (or one level throughout). */
    struct FakeFile : AudioReader
    {
        FakeFile (int ch, double rate, int64_t len, float s, float l = 0.0f) : numChannels (ch), sampleRate (rate), length (len), step (s), level (l) {}

        int getNumChannels() const override         { return numChannels; }
        double getSampleRate() const override       { return sampleRate; }
        int64_t getLengthInSamples() const override { return length; }

        bool read (const int*, float* const* dest, int num, int64_t start, int numSamples) override
        {
            for (int c = 0; c < num; ++c)
                for (int i = 0; i < numSamples; ++i)
                {
                    const auto at = start + i;
                    dest[c][i] = at < 0 || at >= length ? 0.0f : (step != 0.0f ? step * (float) at : level);
                }

            return true;
        }

        int numChannels;
        double sampleRate;
        int64_t length;
        float step, level;
    };

    Clips::Audio audio (std::shared_ptr<AudioReader> file, double start, double end, float gain = 1.0f)
    {
        Clips::Audio a;
        a.startSeconds = start;
        a.endSeconds = end;
        a.channels.resize ((size_t) file->getNumChannels());
        for (size_t c = 0; c < a.channels.size(); ++c) a.channels[c] = (int) c;
        a.reader = std::move (file);
        a.level = [gain] { return Clips::Audio::Level { gain, 0.0f }; };
        return a;
    }

    std::vector<float> renderClips (std::vector<Clips::Audio> list, double seconds)
    {
        auto clips = std::make_shared<Clips> (TempoMap());
        for (auto& a : list) clips->add (std::move (a));
        Song song;
        auto t = track (1, {});
        t.clips = clips;
        song.tracks.push_back (t);
        return render (song, seconds);
    }

    void audioClipChecks (Checks& c)
    {
        {
            auto out = renderClips ({ audio (std::make_shared<FakeFile> (1, 1000.0, 5000, 0.0f, 0.5f), 0.2, 0.6, 0.5f) }, 1.0);
            c.check ("audio clips: a clip plays its file at its gain, only while it's on", out.size() == 1000 && out[100] == 0.0f
                       && out[300] == 0.25f && out[599] == 0.25f && out[600] == 0.0f && out[800] == 0.0f);
        }
        {
            // Played twice as fast, from a file at twice the song's rate: four of the file's samples a song sample.
            // It runs a few file samples ahead, as clips always have
            auto a = audio (std::make_shared<FakeFile> (1, 2000.0, 100000, 0.001f), 0.0, 1.0);
            a.speed = 2.0;
            auto out = renderClips ({ a }, 1.0);
            c.check ("audio clips: a clip at another speed, from a file at another rate, is resampled through it",
                     out.size() == 1000 && std::abs (out[500] - 2.0f) < 5.0e-3f, out.empty() ? "" : std::to_string (out[500]));
        }
        {
            // A loop of its first tenth of a second, from 0.05 s in
            auto a = audio (std::make_shared<FakeFile> (1, 1000.0, 100000, 0.001f), 0.0, 1.0);
            a.loopEndSeconds = 0.1;
            a.offsetSeconds = 0.05;
            auto out = renderClips ({ a }, 1.0);
            c.check ("audio clips: a looped clip goes round its loop", out.size() == 1000 && std::abs (out[20] - 0.07f) < 1.0e-5f
                       && std::abs (out[270] - 0.02f) < 1.0e-5f, out.empty() ? "" : std::to_string (out[20]) + " " + std::to_string (out[270]));
        }
        {
            auto a = audio (std::make_shared<FakeFile> (1, 1000.0, 5000, 0.0f, 1.0f), 0.0, 1.0);
            a.fadeInStart = 0.0;
            a.fadeInEnd = 0.2;
            a.fadeOutStart = 0.8;
            a.fadeOutEnd = 1.0;
            auto out = renderClips ({ a }, 1.0);
            c.check ("audio clips: a clip fades in and out", out.size() == 1000 && std::abs (out[100] - 0.5f) < 0.02f && out[500] == 1.0f
                       && std::abs (out[900] - 0.5f) < 0.02f && out[999] < 0.02f, out.empty() ? "" : std::to_string (out[100]) + " " + std::to_string (out[900]));
        }
        {
            // A mono clip beside a stereo one comes out at twice its level on both sides, as songs always have
            auto clips = std::make_shared<Clips> (TempoMap());
            clips->add (audio (std::make_shared<FakeFile> (1, 1000.0, 5000, 0.0f, 0.25f), 0.0, 0.5));
            clips->add (audio (std::make_shared<FakeFile> (2, 1000.0, 5000, 0.0f, 0.125f), 0.5, 1.0));
            c.check ("audio clips: a track takes the most channels any of its clips has", clips->getNumChannels() == 2);
            Song song;
            auto t = track (1, {});
            t.clips = clips;
            song.tracks.push_back (t);
            auto out = render (song, 1.0);
            c.check ("audio clips: a mono clip beside a stereo one plays at twice its level", out.size() == 1000 && out[200] == 0.5f && out[700] == 0.125f,
                     out.empty() ? "" : std::to_string (out[200]));
        }
    }

    void delayChecks (Checks& c)
    {
        Delay delay (37);
        delay.prepare ({ 1000.0, 64, 0.0 });
        std::vector<float> out;
        MidiBuffer midi;
        double noteAt = -1.0;

        for (int b = 0; b < 4; ++b)
        {
            float buffer[64] = {};
            float* chans[] = { buffer };

            if (b == 0)
            {
                buffer[10] = 1.0f;
                const uint8_t on[] = { 0x90, 60, 100 };
                midi.add (on, 3, 0.010);
            }

            ProcessContext ctx;
            ctx.audio = { chans, 1, 64 };
            ctx.midi = &midi;
            ctx.numSamples = 64;
            delay.process (ctx);
            out.insert (out.end(), buffer, buffer + 64);

            for (auto m : midi)
                noteAt = b * 0.064 + m.time;

            midi.clear();
        }

        c.check ("delay: sound and MIDI come out the set number of samples later", delay.getLatencySamples() == 37 && out[47] == 1.0f
                   && std::count (out.begin(), out.end(), 0.0f) == (long) out.size() - 1 && std::abs (noteAt - 0.047) < 1.0e-9);
    }

    void songChecks (Checks& c)
    {
        {
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.25f)) }));
            song.tracks.push_back (track (2, { device (std::make_shared<Source> (0.125f)) }));
            auto out = render (song, 1.0);
            c.check ("song: tracks are summed into the song's output, which is as long as the song",
                     out.size() == 1000 && out[0] == 0.375f && out[999] == 0.375f, std::to_string (out.size()));
        }
        {
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.25f)) }));
            song.tracks.push_back (track (2, { device (std::make_shared<Source> (0.125f)) }));
            song.tracks[1].heard = false;
            song.output.push_back (device (std::make_shared<Times> (2.0f)));
            auto out = render (song, 0.5);
            c.check ("song: a track that isn't heard is silent; the song's own chain plays on the sum", out.size() == 500 && out[100] == 0.5f);
        }
        {
            // A submix folder with two tracks, one of them sent to another track instead
            Song song;
            auto folder = track (1, { device (std::make_shared<Times> (4.0f)) });
            folder.kind = Song::Track::Kind::folder;
            folder.submix = true;
            song.tracks.push_back (folder);
            auto a = track (2, { device (std::make_shared<Source> (0.25f)) });
            a.folder = 1;
            song.tracks.push_back (a);
            auto b = track (3, { device (std::make_shared<Source> (0.0625f)) });
            b.folder = 1;
            b.output = 4;
            song.tracks.push_back (b);
            song.tracks.push_back (track (4, { device (std::make_shared<Times> (2.0f)) }));
            auto out = render (song, 0.5);
            c.check ("song: a submix folder plays what's in it through its devices, even a track set to go to another",
                     out.size() == 500 && out[200] == (0.25f + 0.0625f) * 4.0f, out.empty() ? "" : std::to_string (out[200]));
        }
        {
            Song song;
            auto a = track (1, { device (std::make_shared<Source> (0.25f)) });
            Song::Device send;
            send.kind = Song::Device::Kind::send;
            send.bus = 3;
            send.level = [] { return 0.5f; };
            a.devices.push_back (send);
            song.tracks.push_back (a);

            Song::Device receive;
            receive.kind = Song::Device::Kind::receive;
            receive.bus = 3;
            song.tracks.push_back (track (2, { receive, device (std::make_shared<Times> (2.0f)) }));
            auto out = render (song, 0.5);
            c.check ("song: a send's share reaches the return on its bus, and plays through what follows it",
                     out.size() == 500 && out[200] == 0.25f + 0.25f * 0.5f * 2.0f, out.empty() ? "" : std::to_string (out[200]));
        }
        {
            // A device keyed by another track: the key in its sidechain, not in the sound; and
            // a muted track still keys it as it leaves its devices, before it's muted
            auto keyed = [] (bool keyHeard, int& channels)
            {
                Song song;
                auto a = track (1, { device (std::make_shared<Source> (0.25f)) });
                a.heard = false;
                a.keepsPlaying = true;
                a.heard = keyHeard;
                song.tracks.push_back (a);
                auto k = std::make_shared<Keyed>();
                auto d = device (k);
                d.keyFrom = 1;
                song.tracks.push_back (track (2, { device (std::make_shared<Source> (0.0625f)), d }));
                auto out = render (song, 0.5);
                channels = k->channels;
                return out;
            };

            int channels = 0, mutedChannels = 0;
            auto out = keyed (true, channels);
            auto muted = keyed (false, mutedChannels);
            c.check ("song: a device keyed by a track hears the key after its own channels, and the key isn't in the sound",
                     channels == 4 && out.size() == 500 && out[200] == 0.25f + 0.0625f + 10.0f * 0.25f,
                     std::to_string (channels) + " channels, " + (out.empty() ? "" : std::to_string (out[200])));
            c.check ("song: a track that keeps playing keys a device even while it isn't heard",
                     mutedChannels == 4 && muted.size() == 500 && muted[200] == 0.0625f + 10.0f * 0.25f,
                     muted.empty() ? "" : std::to_string (muted[200]));
        }
        {
            // A late key is lined up with the device's own input
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.0f, 300)) }));
            auto d = device (std::make_shared<Keyed>());
            d.keyFrom = 1;
            song.tracks.push_back (track (2, { device (std::make_shared<Source> (0.0f, 300)), device (std::make_shared<Delay> (20)), d }));
            auto out = render (song, 1.0);
            c.check ("song: a key earlier than the device's own input is lined up with it",
                     out.size() == 1000 && out[300] == 1.0f + 1.0f + 10.0f,
                     out.size() > 300 ? std::to_string (out[300]) : "");
        }
        {
            // A key later than the device's own input: the input waits for it
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.0f, 300)), device (std::make_shared<Delay> (20)) }));
            auto d = device (std::make_shared<Keyed>());
            d.keyFrom = 1;
            song.tracks.push_back (track (2, { device (std::make_shared<Source> (0.0f, 300)), d }));
            auto out = render (song, 1.0);
            c.check ("song: a key later than the device's own input is lined up with it",
                     out.size() == 1000 && out[300] == 1.0f + 1.0f + 10.0f && std::count (out.begin(), out.end(), 0.0f) == 999,
                     out.size() > 300 ? std::to_string (out[300]) : "");
        }
        {
            // Late sends into a return inside a submix folder, beside a track with nothing late
            Song song;
            auto folder = track (1, { device (std::make_shared<Times> (4.0f)) });
            folder.kind = Song::Track::Kind::folder;
            folder.submix = true;
            song.tracks.push_back (folder);

            Song::Device send;
            send.kind = Song::Device::Kind::send;
            send.bus = 3;
            send.level = [] { return 0.5f; };
            song.tracks.push_back (track (2, { device (std::make_shared<Source> (0.0f, 300)), device (std::make_shared<Delay> (20)), send }));
            song.tracks.push_back (track (5, { device (std::make_shared<Source> (0.0f, 300)), device (std::make_shared<Delay> (7)), send }));

            Song::Device receive;
            receive.kind = Song::Device::Kind::receive;
            receive.bus = 3;
            auto r = track (4, { receive, device (std::make_shared<Times> (2.0f)) });
            r.folder = 1;
            song.tracks.push_back (r);
            auto dry = track (6, { device (std::make_shared<Source> (0.0f, 300)) });
            dry.folder = 1;
            song.tracks.push_back (dry);

            auto out = render (song, 1.0);
            c.check ("song: late sends into a return, wherever the return is, line up with everything else",
                     out.size() == 1000 && out[300] == 1.0f + 1.0f + (0.5f + 0.5f) * 2.0f * 4.0f + 4.0f
                       && std::count (out.begin(), out.end(), 0.0f) == 999,
                     out.size() > 300 ? std::to_string (out[300]) + ", " + std::to_string (1000 - std::count (out.begin(), out.end(), 0.0f)) + " not silent" : "");
        }
        {
            // A send whose level moves with the song: moved each block to where its sound
            // belongs (earlier by however late it is) just before its level is read
            Song song;
            auto a = track (1, { device (std::make_shared<Source> (0.25f)), device (std::make_shared<Delay> (10)) });
            auto level = std::make_shared<float> (0.0f);
            auto times = std::make_shared<std::vector<double>>();
            Song::Device send;
            send.kind = Song::Device::Kind::send;
            send.bus = 3;
            send.level = [level] { return *level; };
            send.moveTo = [level, times] (const ProcessContext&, double seconds)
            {
                times->push_back (seconds);
                *level = seconds >= 0.2 ? 0.5f : 0.0f;
            };
            a.devices.push_back (send);
            song.tracks.push_back (a);

            Song::Device receive;
            receive.kind = Song::Device::Kind::receive;
            receive.bus = 3;
            song.tracks.push_back (track (2, { receive }));
            auto out = render (song, 0.5);

            // Blocks of 64 at 1000 a second (with the render's run-up before the start): each
            // moved to its start less the 10 late, so the block from 0.192 is at 0.182
            bool movedEachBlock = times->size() >= 2;

            for (size_t i = 1; i < times->size(); ++i)
                movedEachBlock = movedEachBlock && std::abs ((*times)[i] - (*times)[i - 1] - 0.064) < 1e-9;

            movedEachBlock = movedEachBlock && std::any_of (times->begin(), times->end(), [] (double t) { return std::abs (t - 0.182) < 1e-9; });
            c.check ("song: a send moved with the song is moved each block to where its sound belongs",
                     movedEachBlock, times->empty() ? "never moved" : std::to_string ((*times)[0]) + ", " + std::to_string (times->size()) + " times");
            c.check ("song: what it moves to is the level read for that block",
                     out.size() == 500 && out[100] == 0.25f && out[300] == 0.25f + 0.25f * 0.5f,
                     out.empty() ? "" : std::to_string (out[100]) + " " + std::to_string (out[300]));
        }
        {
            // A click on two tracks, one of them late: they line up, and the render lines up with the song
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.0f, 300)) }));
            song.tracks.push_back (track (2, { device (std::make_shared<Source> (0.0f, 300)), device (std::make_shared<Delay> (37)) }));
            auto out = render (song, 1.0);
            c.check ("song: what's late is lined up, and cut from the front of the render",
                     out.size() == 1000 && out[300] == 2.0f && std::count (out.begin(), out.end(), 0.0f) == 999);
        }
        {
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.25f, -1, 1000)) }));
            auto out = render (song, 1.0, 2.0, 64, 0.5);
            c.check ("song: rendering from partway in, a tail stops as soon as it's quiet", out.size() == 500 && out[0] == 0.25f && out[499] == 0.25f,
                     std::to_string (out.size()));
        }
        {
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.25f)) }));
            song.tracks.push_back (track (0, {}));
            std::string error;
            Plan::Prepared prepared;
            c.check ("song: a track without an id is refused", SongGraph::build (song, {}, prepared, error) == nullptr && ! error.empty(), error);
        }
        {
            // Tracks sent to another output: on their own, past the song's chain
            Song song;
            song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.0f, 300)), device (std::make_shared<Delay> (20)) }));
            auto b = track (2, { device (std::make_shared<Source> (0.0f, 300)) });
            b.otherOutput = 2;
            song.tracks.push_back (b);
            auto d = track (3, { device (std::make_shared<Source> (0.0f, 300)) });
            d.otherOutput = 2;
            song.tracks.push_back (d);
            song.output.push_back (device (std::make_shared<Times> (4.0f)));

            // A tap of its own, numbered as the output is, late as its own tracks are
            std::string error;
            Plan::Prepared prepared;
            const ProcessSpec spec { 1000.0, 64, 0.0 };
            auto graph = SongGraph::build (song, spec, prepared, error);
            Player player;
            const bool built = graph != nullptr && player.setGraph (*graph, spec, error);
            c.check ("song: another output is a tap of the graph, numbered as the output is",
                     built && graph->getTaps().size() == 1 && graph->getTaps()[0].first == 2, error);

            if (built)
            {
                c.check ("song: the song's output and the tap each as late as what's on them",
                         player.getLatestPlan()->getLatencySamples() == 20 && player.getLatestPlan()->getTapLatencySamples (2) == 0
                           && player.getLatestPlan()->getTapLatencySamples (1) == -1);

                std::vector<float> main[2], other[2], none[2];
                std::vector<float> mainBlock[2], otherBlock[2], noneBlock[2];

                for (auto* b2 : { mainBlock, otherBlock, noneBlock })
                    for (int ch = 0; ch < 2; ++ch)
                        b2[ch].assign (64, 9.0f);

                float* mainPointers[] = { mainBlock[0].data(), mainBlock[1].data() };
                float* otherPointers[] = { otherBlock[0].data(), otherBlock[1].data() };
                float* nonePointers[] = { noneBlock[0].data(), noneBlock[1].data() };
                MidiBuffer otherMidi;

                for (int block = 0; block < 10; ++block)
                {
                    ProcessContext ctx;
                    ctx.audio = { mainPointers, 2, 64 };
                    ctx.numSamples = 64;
                    ctx.playing = true;
                    ctx.startSample = block * 64;
                    ctx.startSeconds = block * 0.064;
                    ctx.endSeconds = ctx.startSeconds + 0.064;
                    Player::Tap taps[2];
                    taps[0].key = 2;
                    taps[0].audio = { otherPointers, 2, 64 };
                    taps[0].midi = &otherMidi;
                    taps[1].key = 7;
                    taps[1].audio = { nonePointers, 2, 64 };
                    player.process (ctx, taps, 2);

                    main[0].insert (main[0].end(), mainBlock[0].begin(), mainBlock[0].end());
                    other[0].insert (other[0].end(), otherBlock[0].begin(), otherBlock[0].end());
                    none[0].insert (none[0].end(), noneBlock[0].begin(), noneBlock[0].end());
                }

                const auto clicks = [] (const std::vector<float>& v) { return std::count_if (v.begin(), v.end(), [] (float x) { return x != 0.0f; }); };
                c.check ("song: the song's output has only its own tracks through its chain, the tap only what's sent there",
                         main[0].size() == 640 && main[0][320] == 4.0f && clicks (main[0]) == 1
                           && other[0][300] == 2.0f && clicks (other[0]) == 1);
                c.check ("song: a tap the graph doesn't have is silent", clicks (none[0]) == 0);
            }
        }
        {
            // A track played into another: as it leaves it, wherever else it goes; heard there
            // only while monitored, and silent there while it's muted
            auto played = [] (bool monitored, bool heard)
            {
                Song song;
                auto a = track (1, { device (std::make_shared<Source> (0.25f)) });
                a.heard = heard;
                song.tracks.push_back (a);
                auto b = track (2, { device (std::make_shared<Times> (2.0f)) });
                Song::Track::LiveInput in;
                in.fromTrack = 1;
                in.monitored = monitored;
                b.liveInputs.push_back (in);
                song.tracks.push_back (b);
                return render (song, 0.5);
            };

            auto monitored = played (true, true), unmonitored = played (false, true), muted = played (true, false);
            c.check ("song: a track played into another goes on to its own output too, and through the other's devices",
                     monitored.size() == 500 && monitored[200] == 0.25f + 0.25f * 2.0f, monitored.empty() ? "" : std::to_string (monitored[200]));
            c.check ("song: a track played into another that isn't monitored isn't heard there",
                     unmonitored.size() == 500 && unmonitored[200] == 0.25f, unmonitored.empty() ? "" : std::to_string (unmonitored[200]));
            c.check ("song: a muted track played into another is silent there too",
                     muted.size() == 500 && muted[200] == 0.0f, muted.empty() ? "" : std::to_string (muted[200]));

            // Late after it, on the track it's played into: everything still lines up
            {
                Song song;
                song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.0f, 300)) }));
                auto b = track (2, { device (std::make_shared<Times> (2.0f)), device (std::make_shared<Delay> (64)) });
                Song::Track::LiveInput in;
                in.fromTrack = 1;
                b.liveInputs.push_back (in);
                in.monitored = false;
                b.liveInputs.push_back (in);
                song.tracks.push_back (b);
                std::string error;
                Plan::Prepared prepared;
                auto graph = SongGraph::build (song, { 1000.0, 64, 0.0 }, prepared, error);
                c.check ("song: a track played into a late one lines up", graph != nullptr, error);
            }

            // Late itself, before the devices of the track it's played into: lined up there and
            // in the song's sum alike
            {
                Song song;
                song.tracks.push_back (track (1, { device (std::make_shared<Source> (0.0f, 300)), device (std::make_shared<Delay> (20)) }));
                auto b = track (2, { device (std::make_shared<Times> (2.0f)) });
                Song::Track::LiveInput in;
                in.fromTrack = 1;
                b.liveInputs.push_back (in);
                song.tracks.push_back (b);
                auto out = render (song, 1.0);
                c.check ("song: a late track played into another lines up, through the other's devices and in the song",
                         out.size() == 1000 && out[300] == 1.0f + 2.0f && std::count (out.begin(), out.end(), 0.0f) == 999,
                         out.size() > 300 ? std::to_string (out[300]) : std::to_string (out.size()));
            }
        }
    }
}

int run (std::ostream& log)
{
    Checks c { log };
    midiClipChecks (c);
    audioClipChecks (c);
    delayChecks (c);
    songChecks (c);
    return c.failures;
}

} // namespace elsewhere::engine::SongTests
