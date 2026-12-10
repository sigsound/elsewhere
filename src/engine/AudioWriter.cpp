// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AudioWriter.h"
#include "WavFile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace elsewhere::engine
{
//==============================================================================
Dither::Dither (int channel) noexcept
    : state (0x9e3779b97f4a7c15ull * (uint64_t) (channel + 1) ^ 0xd1b54a32d192ed03ull)
{
    if (state == 0)
        state = 1;
}

double Dither::uniform() noexcept
{
    // xorshift64*: fast, and the same sequence every time
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return (double) ((state * 0x2545f4914f6cdd1dull) >> 11) * (1.0 / 9007199254740992.0);
}

double Dither::next() noexcept
{
    return uniform() - uniform();
}

int32_t quantise (float sample, int bits, Dither* dither) noexcept
{
    const auto scale = std::ldexp (1.0, bits - 1);
    auto x = (double) sample * scale;

    if (dither != nullptr && sample != 0.0f)
        x += dither->next();

    if (! (x == x))     // not a number: silence
        return 0;

    return (int32_t) std::clamp (std::nearbyint (x), -scale, scale - 1.0);     // halves to even
}

//==============================================================================
namespace
{
    /** A file written in place: the header's written, then the samples, then the header's
        sizes put right when it's closed. */
    class FileOut
    {
    public:
        explicit FileOut (const std::string& path) : file (std::fopen (path.c_str(), "wb")) {}
        ~FileOut()                                  { if (file != nullptr) std::fclose (file); }

        bool ok() const noexcept                    { return file != nullptr && ! failed; }

        void bytes (const void* data, size_t n)     { if (file != nullptr && ! failed && std::fwrite (data, 1, n, file) != n) failed = true; }
        void zeros (size_t n)                       { static const char z[256] {}; while (n > 0) { auto k = std::min (n, sizeof (z)); bytes (z, k); n -= k; } }
        void tag (const char* fourCC)               { bytes (fourCC, 4); }

        void le16 (uint32_t v)                      { uint8_t b[2] { (uint8_t) v, (uint8_t) (v >> 8) }; bytes (b, 2); }
        void le32 (uint32_t v)                      { uint8_t b[4] { (uint8_t) v, (uint8_t) (v >> 8), (uint8_t) (v >> 16), (uint8_t) (v >> 24) }; bytes (b, 4); }
        void le64 (uint64_t v)                      { le32 ((uint32_t) v); le32 ((uint32_t) (v >> 32)); }
        void be16 (uint32_t v)                      { uint8_t b[2] { (uint8_t) (v >> 8), (uint8_t) v }; bytes (b, 2); }
        void be32 (uint32_t v)                      { uint8_t b[4] { (uint8_t) (v >> 24), (uint8_t) (v >> 16), (uint8_t) (v >> 8), (uint8_t) v }; bytes (b, 4); }

        int64_t position()                          { return file != nullptr ? (int64_t) ftello (file) : 0; }
        void seek (int64_t pos)                     { if (file != nullptr && fseeko (file, (off_t) pos, SEEK_SET) != 0) failed = true; }

        bool finish()
        {
            if (file == nullptr)
                return false;

            const bool closedOk = std::fclose (file) == 0;
            file = nullptr;
            return closedOk && ! failed;
        }

    private:
        std::FILE* file;
        bool failed = false;
    };

    /** The samples of a block as the file holds them, interleaved, in bytes. */
    class Packer
    {
    public:
        Packer (const AudioWriters::Options& o, bool bigEndian, bool unsigned8)
            : bits (o.bitDepth), numChannels (o.numChannels), big (bigEndian), offset8 (unsigned8)
        {
            if (o.dither && bits < 32)
                for (int c = 0; c < numChannels; ++c)
                    dithers.emplace_back (c);
        }

        int bytesPerSample() const noexcept         { return bits / 8; }

        const std::vector<uint8_t>& pack (const float* const* channels, int numSamples)
        {
            out.resize ((size_t) numSamples * (size_t) numChannels * (size_t) bytesPerSample());
            auto* p = out.data();

            for (int i = 0; i < numSamples; ++i)
                for (int c = 0; c < numChannels; ++c)
                {
                    const auto s = channels[c][i];

                    if (bits == 32)
                    {
                        uint32_t v;
                        std::memcpy (&v, &s, 4);
                        put (p, v, 4);
                    }
                    else
                    {
                        auto q = quantise (s, bits, dithers.empty() ? nullptr : &dithers[(size_t) c]);

                        if (bits == 8 && offset8)
                            q += 128;

                        put (p, (uint32_t) q, bits / 8);
                    }

                    p += bytesPerSample();
                }

            return out;
        }

    private:
        int bits, numChannels;
        bool big, offset8;
        std::vector<Dither> dithers;
        std::vector<uint8_t> out;

        void put (uint8_t* p, uint32_t v, int n) const noexcept
        {
            for (int b = 0; b < n; ++b)
                p[big ? n - 1 - b : b] = (uint8_t) (v >> (8 * b));
        }
    };

    std::string tagValue (const AudioWriters::Options& o, const char* key)
    {
        for (auto& [k, v] : o.tags)
            if (k == key)
                return v;

        return {};
    }

    bool validOptions (const AudioWriters::Options& o, const std::vector<int>& depths, std::string& error)
    {
        if (o.numChannels < 1 || o.numChannels > 64)
            error = "It can't have " + std::to_string (o.numChannels) + " channels";
        else if (std::find (depths.begin(), depths.end(), o.bitDepth) == depths.end())
            error = "It can't be " + std::to_string (o.bitDepth) + "-bit";
        else if (! (o.sampleRate >= 1000.0 && o.sampleRate <= 1.0e6))
            error = "It can't be at that sample rate";

        return error.empty();
    }

    //==============================================================================
    class AiffWriter final : public AudioWriter
    {
    public:
        AiffWriter (const std::string& path, const AudioWriters::Options& o)
            : options (o), out (path), packer (o, true, false)
        {
            writeHeader();
        }

        ~AiffWriter() override      { close(); }

        bool ok()                   { return out.ok(); }

        bool write (const float* const* channels, int numSamples) override
        {
            if (closed || numSamples <= 0)
                return ! closed && out.ok();

            auto& bytes = packer.pack (channels, numSamples);

            if (dataBytes + bytes.size() > 0xffffff00ull)
                return false;       // an AIFF can't hold more

            out.bytes (bytes.data(), bytes.size());
            dataBytes += bytes.size();
            return out.ok();
        }

        bool close() override
        {
            if (closed)
                return result;

            closed = true;

            if (dataBytes & 1)
                out.zeros (1);

            const auto end = (uint64_t) out.position();
            const auto frames = dataBytes / (uint64_t) std::max (1, packer.bytesPerSample() * options.numChannels);

            out.seek (4);
            out.be32 ((uint32_t) (end - 8));
            out.seek (framesAt);
            out.be32 ((uint32_t) frames);
            out.seek (ssndAt + 4);
            out.be32 ((uint32_t) (dataBytes + 8));
            result = out.finish();
            return result;
        }

    private:
        AudioWriters::Options options;
        FileOut out;
        Packer packer;
        int64_t framesAt = 0, ssndAt = 0;
        uint64_t dataBytes = 0;
        bool closed = false, result = false;

        void extended (double rate)
        {
            // The 80-bit float AIFF keeps its rate in
            uint8_t b[10] {};
            int exponent = 0;
            const auto mantissa = std::frexp (rate, &exponent);
            const auto m = (uint64_t) std::ldexp (mantissa, 64);
            const auto e = (uint32_t) (exponent - 1 + 16383);
            b[0] = (uint8_t) (e >> 8);
            b[1] = (uint8_t) e;
            for (int i = 0; i < 8; ++i)
                b[2 + i] = (uint8_t) (m >> (56 - 8 * i));
            out.bytes (b, 10);
        }

        void text (const char* fourCC, const std::string& s)
        {
            out.tag (fourCC);
            out.be32 ((uint32_t) s.size());
            out.bytes (s.data(), s.size());
            if (s.size() & 1)
                out.zeros (1);
        }

        void writeHeader()
        {
            const bool isFloat = options.bitDepth == 32;

            out.tag ("FORM");
            out.be32 (0);
            out.tag (isFloat ? "AIFC" : "AIFF");

            if (isFloat)
            {
                out.tag ("FVER");
                out.be32 (4);
                out.be32 (0xa2805140);
            }

            out.tag ("COMM");
            out.be32 (isFloat ? 18 + 4 + 16 : 18);
            out.be16 ((uint32_t) options.numChannels);
            framesAt = out.position();
            out.be32 (0);
            out.be16 ((uint32_t) options.bitDepth);
            extended (options.sampleRate);

            if (isFloat)
            {
                out.tag ("fl32");
                const std::string name = "32-bit floating";
                const uint8_t length = (uint8_t) name.size();
                out.bytes (&length, 1);
                out.bytes (name.data(), name.size());
            }

            if (auto v = tagValue (options, "title"); ! v.empty())      text ("NAME", v);
            if (auto v = tagValue (options, "artist"); ! v.empty())     text ("AUTH", v);
            if (auto v = tagValue (options, "comment"); ! v.empty())    text ("ANNO", v);

            ssndAt = out.position();
            out.tag ("SSND");
            out.be32 (0);
            out.be32 (0);
            out.be32 (0);
        }
    };
}

//==============================================================================
std::unique_ptr<AudioWriter> AudioWriters::wav (const std::string& path, const Options& o, std::string& error)
{
    if (! validOptions (o, wavBitDepths(), error))
        return {};

    WavFile::Format f;
    f.sampleRate = o.sampleRate;
    f.numChannels = o.numChannels;
    f.bitsPerSample = o.bitDepth;
    f.channelMask = o.channelMask;
    f.dither = o.dither;
    f.tags = o.tags;
    f.broadcast = o.hasTimeReference || ! o.originator.empty();
    f.bext.originator = o.originator;
    f.bext.date = o.originationDate;
    f.bext.time = o.originationTime;
    f.bext.timeReference = o.timeReference;

    auto w = WavFile::create (path, f);

    if (w == nullptr)
    {
        error = "Couldn't write to the file";
        return {};
    }

    return w;
}

std::unique_ptr<AudioWriter> AudioWriters::aiff (const std::string& path, const Options& o, std::string& error)
{
    if (! validOptions (o, aiffBitDepths(), error))
        return {};

    auto w = std::make_unique<AiffWriter> (path, o);

    if (! w->ok())
    {
        error = "Couldn't write to the file";
        return {};
    }

    return w;
}
}
