// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Render.h"

#include <thread>

#include <algorithm>
#include <memory>
#include <cmath>
#include <vector>

namespace elsewhere::engine
{
namespace
{
    /** Where the tempo next changes after the section a time is in (or where that section
        starts, if it's the last). */
    double nextChange (const TempoMap& tempo, double t)
    {
        auto& sections = tempo.sections();

        if (sections.empty())
            return t;

        size_t index = 0;

        while (index + 1 < sections.size() && sections[index + 1].startSeconds <= t)
            ++index;

        for (auto i = index + 1; i < sections.size(); ++i)
            if (sections[i].startSeconds > sections[index].startSeconds)
                return sections[i].startSeconds;

        return sections[index].startSeconds;
    }

    float magnitude (const std::vector<float*>& channels, int start, int num)
    {
        float m = 0.0f;

        for (auto* c : channels)
            for (int i = start; i < start + num; ++i)
                m = std::max (m, std::abs (c[i]));

        return m;
    }
}

struct Render::Session::Impl
{
    Song song;
    TempoMap tempo;
    Options options;
    std::unique_ptr<Player> player;
    std::unique_ptr<Graph> graph;
    int latency = 0;
};

Render::Session::Session() : impl (std::make_unique<Impl>()) {}
Render::Session::~Session() = default;

bool Render::Session::prepare (const Song& song, const TempoMap& tempo, const Options& o, std::string& error)
{
    impl->song = song;
    impl->tempo = tempo;
    impl->options = o;

    // Every thread the machine has, unless asked otherwise (a render has no deadline: its
    // workers aren't real-time), of which it uses however many play the song fastest
    if (impl->player == nullptr)
    {
        const auto threads = (int) std::max (1u, std::thread::hardware_concurrency());
        Player::Workers workers;
        workers.count = o.workers >= 0 ? o.workers : threads - 1;
        workers.tune = o.workers < 0;
        impl->player = std::make_unique<Player> (std::move (workers));
    }

    const ProcessSpec spec { o.sampleRate, std::max (1, o.blockSize), o.startSeconds };
    impl->graph = SongGraph::build (impl->song, spec, impl->player->getPrepared(), error);

    if (impl->graph == nullptr || ! impl->player->setGraph (*impl->graph, spec, error))
    {
        impl->graph.reset();
        return false;
    }

    impl->latency = impl->player->getLatestPlan()->getLatencySamples();
    return true;
}

int Render::Session::getLatencySamples() const noexcept
{
    return impl->latency;
}

bool Render::render (const Song& song, const TempoMap& tempo, const Options& o, const Writer& write, std::string& error)
{
    Session session;
    return session.prepare (song, tempo, o, error) && session.run (write, error);
}

bool Render::Session::run (const Writer& write, std::string& error)
{
    if (impl->graph == nullptr)
    {
        error = "not prepared";
        return false;
    }

    const auto& o = impl->options;
    const auto& tempo = impl->tempo;
    auto& player = *impl->player;
    const auto rate = o.sampleRate;
    const auto blockSize = std::max (1, o.blockSize);
    const auto latency = impl->latency;

    // Played on past the end by however late the output is, and that much cut from the start
    const auto start = o.startSeconds;
    const auto end = o.endSeconds + (double) latency / rate;
    const auto blockLength = (double) blockSize / rate;
    const int numPreRenderBlocks = (int) ((rate / 2) / blockSize + 1);
    int precount = numPreRenderBlocks;
    auto streamTime = start - blockLength * precount;

    auto samplesToWrite = toSamples ((end - start) + o.tailSeconds, rate);
    const auto rangeLengthInSamples = toSamples (end - start, rate);
    int64_t samplesPastRangeStart = 0;
    int latencyToDrop = latency;
    const float quiet = std::pow (10.0f, -70.0f * (1.0f / 20.0f));

    const auto numChannels = std::max (1, o.numChannels);
    std::vector<std::vector<float>> storage ((size_t) numChannels, std::vector<float> ((size_t) blockSize + 256));
    std::vector<float*> channels, piece ((size_t) numChannels);

    for (auto& s : storage)
        channels.push_back (s.data());

    auto playBlock = [&] (int64_t position, bool playing, bool jumped)
    {
        for (auto* c : channels)
            std::fill (c, c + blockSize, 0.0f);

        auto playRange = [&] (int64_t from, int64_t to, int offset, bool jump)
        {
            for (size_t c = 0; c < channels.size(); ++c)
                piece[c] = channels[c] + offset;

            ProcessContext ctx;
            ctx.audio = { piece.data(), numChannels, (int) (to - from) };
            ctx.numSamples = (int) (to - from);
            ctx.startSample = from;
            ctx.startSeconds = (double) from / rate;
            ctx.endSeconds = playing ? (double) to / rate : ctx.startSeconds;
            ctx.playing = playing;
            ctx.rendering = true;
            ctx.jumped = jump;
            ctx.tempo = &tempo;
            ctx.transport = impl->options.transport;
            ctx.movedOn = true;
            player.process (ctx);
        };

        if (! playing)
        {
            // Stopped: the song stays where it is for the whole block
            for (size_t c = 0; c < channels.size(); ++c)
                piece[c] = channels[c];

            ProcessContext ctx;
            ctx.audio = { piece.data(), numChannels, blockSize };
            ctx.numSamples = blockSize;
            ctx.startSample = position;
            ctx.startSeconds = ctx.endSeconds = (double) position / rate;
            ctx.rendering = true;
            ctx.jumped = jumped;
            ctx.tempo = &tempo;
            ctx.transport = impl->options.transport;
            ctx.movedOn = true;
            player.process (ctx);
            return;
        }

        // Cut where the tempo changes, if that's at least 128 samples in
        const auto s = (double) position / rate, e = (double) (position + blockSize) / rate;
        const auto change = nextChange (tempo, e);
        double split = 1.0;

        if (change != s && s <= change && change < e)
            if (const auto proportion = (change - s) / (e - s); std::llround (blockSize * proportion) >= 128)
                split = proportion;

        bool jump = jumped;

        for (auto [p0, p1] : { std::pair { 0.0, split }, std::pair { split, 1.0 } })
        {
            if (p1 <= p0)
                continue;

            const auto from = position + (int64_t) std::llround (p0 * blockSize);
            const auto to = position + (int64_t) std::llround (p1 * blockSize);
            const auto offset = (int) std::llround (p0 * blockSize);

            if ((int) std::llround (p1 * blockSize) - offset == 0)
                continue;

            playRange (from, to, offset, jump);
            jump = false;
        }
    };

    for (;;)
    {
        auto blockEnd = streamTime + blockLength;

        if (precount > 0)
            blockEnd = std::min (start, blockEnd);

        // Stopped for the first half of the run-up (each block a move), then playing from the
        // second half's start (a jump); the start itself carries straight on
        bool playing = precount <= numPreRenderBlocks / 2;
        bool jumped = precount >= numPreRenderBlocks / 2 && precount != 0;

        if (precount == 0)
        {
            streamTime = start;
            blockEnd = streamTime + blockLength;
            playing = true;
            jumped = false;
        }

        // Whatever keeps its own time moves on first, once for the whole block
        if (impl->song.beforeEachBlock)
            impl->song.beforeEachBlock (streamTime, blockSize);

        if (impl->song.moveModulators)
        {
            ProcessContext block;
            block.startSeconds = block.endSeconds = streamTime;
            block.numSamples = blockSize;
            block.tempo = &tempo;
            block.rendering = true;
            impl->song.moveModulators (block);
        }

        playBlock (toSamples (streamTime, rate), playing, jumped);

        if (precount <= 0)
        {
            auto done = (int) std::min (samplesToWrite, (int64_t) blockSize);
            samplesToWrite -= done;
            auto size = done;
            int offset = 0;

            if (latencyToDrop > 0)
            {
                const auto drop = std::min (latencyToDrop, done);
                latencyToDrop -= drop;
                done -= drop;
                size = done;
                offset = blockSize - size;
            }

            // What's written always starts at the block's start, even where the lateness was cut
            // from its front, so the block's last few samples are the ones lost: exports have always
            // done this, and it stays until exports have moved over and both can change together
            for (size_t c = 0; c < channels.size(); ++c)
                piece[c] = channels[c];

            if (size > 0 && o.tailSeconds > 0.0)
            {
                // Into the tail, a quiet stretch means it's over: stop at the end, or at the
                // end of the last block with anything in it
                const auto inRange = (int) std::clamp (rangeLengthInSamples - samplesPastRangeStart, (int64_t) 0, (int64_t) size);

                if (inRange < size && magnitude (channels, offset + inRange, size - inRange) <= quiet)
                {
                    if (inRange > 0 && ! write (piece.data(), numChannels, inRange))
                    {
                        error = "stopped";
                        return false;
                    }

                    return true;
                }

                samplesPastRangeStart += size;
            }

            if (size > 0 && ! write (piece.data(), numChannels, size))
            {
                error = "stopped";
                return false;
            }
        }

        if (streamTime > end + o.tailSeconds)
            return true;

        if (streamTime > end && magnitude (channels, 0, blockSize) <= quiet)
            return true;

        --precount;
        streamTime = blockEnd;
    }
}

//==============================================================================
void Render::playClipsMidi (const Song& song, const Options& o, const MidiTaker& take)
{
    const auto blockSize = std::max (1, o.blockSize);
    const auto startSample = toSamples (o.startSeconds, o.sampleRate);
    const auto endSample = toSamples (o.endSeconds, o.sampleRate);

    for (auto& track : song.tracks)
    {
        if (track.clips == nullptr || ! track.plays || ! track.heard)
            continue;

        auto& clips = *track.clips;
        clips.prepare ({ o.sampleRate, blockSize, o.startSeconds });

        const auto numChannels = std::max (0, clips.getNumChannels());
        std::vector<std::vector<float>> audio ((size_t) numChannels, std::vector<float> ((size_t) blockSize));
        std::vector<float*> channels;

        for (auto& c : audio)
            channels.push_back (c.data());

        MidiBuffer midi;
        midi.reserve (1024, 16384);

        for (auto pos = startSample; pos < endSample; pos += blockSize)
        {
            const auto num = (int) std::min ((int64_t) blockSize, endSample - pos);

            ProcessContext ctx;
            ctx.audio = { numChannels > 0 ? channels.data() : nullptr, numChannels, num };
            ctx.midi = &midi;
            ctx.numSamples = num;
            ctx.startSample = pos;
            ctx.startSeconds = (double) pos / o.sampleRate;
            ctx.endSeconds = (double) (pos + num) / o.sampleRate;
            ctx.playing = true;
            ctx.rendering = true;
            ctx.jumped = pos == startSample;

            midi.clear();
            clips.process (ctx);

            for (auto m : midi)
                take (track.id, ctx.startSeconds + m.time, m.data, m.size);
        }
    }
}

} // namespace elsewhere::engine
