// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "WavFile.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#if defined (_WIN32)
 #include <windows.h>
#endif

namespace elsewhere::engine
{
namespace
{
    void le16 (std::vector<uint8_t>& out, uint32_t v)  { out.push_back ((uint8_t) v); out.push_back ((uint8_t) (v >> 8)); }
    void le32 (std::vector<uint8_t>& out, uint32_t v)  { le16 (out, v & 0xffff); le16 (out, v >> 16); }
    void le64 (std::vector<uint8_t>& out, uint64_t v)  { le32 (out, (uint32_t) v); le32 (out, (uint32_t) (v >> 32)); }
    void tag (std::vector<uint8_t>& out, const char* t) { out.insert (out.end(), t, t + 4); }

    /** Copies text into a fixed field, with room for its terminator to run into what follows
        (written after it), as the extension's always been filled in. */
    void putText (std::vector<uint8_t>& out, size_t at, const std::string& s, size_t room)
    {
        if (room == 0)
            return;

        const auto n = std::min (s.size(), room - 1);
        std::memcpy (out.data() + at, s.data(), n);
        out[at + n] = 0;
    }
}

std::vector<uint8_t> WavFile::infoChunk (const std::vector<std::pair<std::string, std::string>>& tags)
{
    static const std::pair<const char*, const char*> keys[] {
        { "title", "INAM" }, { "artist", "IART" }, { "album", "IPRD" }, { "genre", "IGNR" },
        { "date", "ICRD" }, { "comment", "ICMT" }, { "trackNumber", "ITRK" } };

    std::vector<uint8_t> out;

    for (auto& [key, fourCC] : keys)
        for (auto& [k, v] : tags)
            if (k == key && ! v.empty())
            {
                if (out.empty())
                    tag (out, "INFO");

                const auto size = (uint32_t) v.size() + 1;
                tag (out, fourCC);
                le32 (out, size);
                out.insert (out.end(), v.begin(), v.end());
                out.push_back (0);

                if (size & 1)
                    out.push_back (0);

                break;
            }

    return out;
}

std::vector<uint8_t> WavFile::broadcastChunk (const Broadcast& b)
{
    // description 256, originator 32, reference 32, date 10, time 8, time reference 8,
    // version 2, UMID 64, reserved 190, then the coding history
    constexpr size_t fixed = 256 + 32 + 32 + 10 + 8 + 8 + 2 + 64 + 190;
    const auto size = (fixed + 1 + b.codingHistory.size() + 3) & ~(size_t) 3;
    std::vector<uint8_t> out (size, 0);

    putText (out, 0, b.description, 257);
    putText (out, 256, b.originator, 33);
    putText (out, 288, b.originatorRef, 33);
    putText (out, 320, b.date, 11);
    putText (out, 330, b.time, 9);

    for (int i = 0; i < 8; ++i)
        out[338 + (size_t) i] = (uint8_t) ((uint64_t) b.timeReference >> (8 * i));

    putText (out, fixed, b.codingHistory, size - fixed);

    // Version 2 carries the loudness, in hundredths
    if (b.hasLoudness)
    {
        out[346] = 2;

        auto put16 = [&out] (size_t at, double v)
        {
            const auto h = (uint16_t) (int16_t) std::clamp (std::lround (v * 100.0), -32767L, 32766L);
            out[at] = (uint8_t) h;
            out[at + 1] = (uint8_t) (h >> 8);
        };

        put16 (412, b.loudness.integratedLufs);
        put16 (414, b.loudness.rangeLu);
        put16 (416, b.loudness.truePeakDb);
        put16 (418, b.loudness.maxMomentaryLufs);
        put16 (420, b.loudness.maxShortTermLufs);
    }

    const bool any = ! b.description.empty() || ! b.originator.empty() || ! b.date.empty() || ! b.time.empty()
                      || ! b.codingHistory.empty() || b.timeReference != 0 || b.hasLoudness;
    return any ? out : std::vector<uint8_t>();
}

namespace
{
    /** Opens a file by its UTF-8 path. */
    std::FILE* openPath (const std::string& path, const char* mode)
    {
       #if defined (_WIN32)
        // (paths are UTF-8: Windows wants them wide to open any that aren't plain ASCII)
        const auto wide = [] (const std::string& u)
        {
            std::wstring w ((size_t) MultiByteToWideChar (CP_UTF8, 0, u.data(), (int) u.size(), nullptr, 0), L'\0');
            MultiByteToWideChar (CP_UTF8, 0, u.data(), (int) u.size(), w.data(), (int) w.size());
            return w;
        };

        return _wfopen (wide (path).c_str(), wide (mode).c_str());
       #else
        return std::fopen (path.c_str(), mode);
       #endif
    }
}

bool WavFile::setTimeReference (const std::string& path, int64_t samples)
{
    auto* fp = openPath (path, "r+b");

    if (fp == nullptr)
        return false;

    bool done = false;
    uint8_t h[12];

    // Each chunk in turn, by its id and size, from just after the RIFF (or RF64) header
    if (std::fread (h, 1, 12, fp) == 12
         && (std::memcmp (h, "RIFF", 4) == 0 || std::memcmp (h, "RF64", 4) == 0)
         && std::memcmp (h + 8, "WAVE", 4) == 0)
    {
        for (int chunks = 0; chunks < 64; ++chunks)
        {
            uint8_t c[8];

            if (std::fread (c, 1, 8, fp) != 8)
                break;

            const auto size = (uint32_t) c[4] | ((uint32_t) c[5] << 8) | ((uint32_t) c[6] << 16) | ((uint32_t) c[7] << 24);

            if (std::memcmp (c, "bext", 4) == 0)
            {
                // Its time reference: after the description, originator, its reference, the
                // date and the time
                if (size >= 256 + 32 + 32 + 10 + 8 + 8 && std::fseek (fp, 256 + 32 + 32 + 10 + 8, SEEK_CUR) == 0)
                {
                    uint8_t t[8];

                    for (int i = 0; i < 8; ++i)
                        t[i] = (uint8_t) ((uint64_t) samples >> (8 * i));

                    done = std::fwrite (t, 1, 8, fp) == 8;
                }

                break;
            }

            if (std::memcmp (c, "data", 4) == 0 || std::fseek (fp, (long) size + (long) (size & 1), SEEK_CUR) != 0)
                break;
        }
    }

    return (std::fclose (fp) == 0) && done;
}

std::unique_ptr<WavFile> WavFile::create (const std::string& path, const Format& f)
{
    if (f.numChannels <= 0 || f.numChannels > 64 || ! (f.bitsPerSample == 8 || f.bitsPerSample == 16 || f.bitsPerSample == 24 || f.bitsPerSample == 32)
         || ! (f.sampleRate >= 1000.0 && f.sampleRate <= 1.0e6))
        return {};

   #if defined (_WIN32)
    // (paths are UTF-8: Windows wants them wide to open any that aren't plain ASCII)
    const auto wide = [] (const std::string& u)
    {
        std::wstring w ((size_t) MultiByteToWideChar (CP_UTF8, 0, u.data(), (int) u.size(), nullptr, 0), L'\0');
        MultiByteToWideChar (CP_UTF8, 0, u.data(), (int) u.size(), w.data(), (int) w.size());
        return w;
    } (path);

    _wremove (wide.c_str());
    auto* fp = _wfopen (wide.c_str(), L"w+b");
   #else
    std::remove (path.c_str());
    auto* fp = std::fopen (path.c_str(), "w+b");
   #endif

    if (fp == nullptr)
        return {};

    std::unique_ptr<WavFile> w (new WavFile (fp, f));

    if (! w->writeHeader())
        return {};

    return w;
}

WavFile::WavFile (std::FILE* fp, const Format& f) : file (fp), format (f)
{
    if (format.broadcast)
        bext = broadcastChunk (format.bext);

    info = infoChunk (format.tags);

    if (format.dither && format.bitsPerSample < 32)
        for (int c = 0; c < format.numChannels; ++c)
            dithers.emplace_back (c);
}

void WavFile::setLoudness (const Loudness& l)
{
    if (! format.broadcast)
        return;

    // The same size as before, so the header still fits ahead of the samples
    format.bext.hasLoudness = true;
    format.bext.loudness = l;
    bext = broadcastChunk (format.bext);
}

WavFile::~WavFile()
{
    close();
}

bool WavFile::put (const void* data, size_t n)
{
    return n == 0 || std::fwrite (data, 1, n, file) == n;
}

bool WavFile::write (const float* const* channels, int numChannels, int numSamples)
{
    if (file == nullptr || failed)
        return false;

    if (numSamples <= 0)
        return true;

    const auto bytesPerSample = (size_t) format.bitsPerSample / 8;
    const auto frame = bytesPerSample * (size_t) format.numChannels;
    scratch.resize (frame * (size_t) numSamples);
    auto* out = scratch.data();

    for (int s = 0; s < numSamples; ++s)
        for (int ch = 0; ch < format.numChannels; ++ch)
        {
            const float v = ch < numChannels && channels[ch] != nullptr ? channels[ch][s] : 0.0f;

            if (format.bitsPerSample == 32)
            {
                std::memcpy (out, &v, 4);
            }
            else
            {
                auto q = quantise (v, format.bitsPerSample, dithers.empty() ? nullptr : &dithers[(size_t) ch]);

                if (format.bitsPerSample == 8)
                    q += 128;       // 8-bit WAVs are unsigned

                for (size_t b = 0; b < bytesPerSample; ++b)
                    out[b] = (uint8_t) ((uint32_t) q >> (8 * b));
            }

            out += bytesPerSample;
        }

    if (! put (scratch.data(), scratch.size()))
    {
        // Out of room, most likely: a header now still leaves a file to play
        writeHeader();
        failed = true;
        return false;
    }

    bytesWritten += scratch.size();
    lengthInSamples += (uint64_t) numSamples;
    samplesUntilHeaderUpdate -= numSamples;

    if (samplesUntilHeaderUpdate <= 0)
    {
        samplesUntilHeaderUpdate = samplesPerHeaderUpdate;
        const auto at = std::ftell (file);
        writeHeader();
        std::fseek (file, at, SEEK_SET);
        std::fflush (file);
    }

    return true;
}

bool WavFile::writeHeader()
{
    // Padded to an even length
    if ((bytesWritten & 1) != 0)
        std::fputc (0, file);

    if (std::fseek (file, 0, SEEK_SET) != 0)
        return false;

    const auto bytesPerFrame = (uint64_t) format.numChannels * (uint64_t) format.bitsPerSample / 8;
    const auto dataSize = bytesPerFrame * lengthInSamples;
    const bool rf64 = bytesWritten >= 0x100000000ull;
    const bool extensible = rf64 || format.channelMask != 0;
    const bool floating = format.bitsPerSample == 32;
    const auto chunkSize = [] (const std::vector<uint8_t>& c) { return c.empty() ? (uint64_t) 0 : 8 + (uint64_t) c.size(); };

    auto riffSize = (int64_t) (4 + 8 + 40 + 8 + dataSize + (dataSize & 1) + chunkSize (bext) + chunkSize (info) + (8 + 28));
    riffSize += (riffSize & 1);

    std::vector<uint8_t> h;
    h.reserve (200 + bext.size() + info.size());

    if (rf64)
    {
        tag (h, "RF64"); le32 (h, 0xffffffffu);
        tag (h, "WAVE");
        tag (h, "ds64"); le32 (h, 28);
        le64 (h, (uint64_t) riffSize);
        le64 (h, dataSize);
        h.insert (h.end(), 12, 0);
    }
    else
    {
        tag (h, "RIFF"); le32 (h, (uint32_t) riffSize);
        tag (h, "WAVE");

        // Room kept so the header's the same size if it has to become RF64
        const uint32_t junk = 28 + (extensible ? 0 : 24);
        tag (h, "JUNK"); le32 (h, junk);
        h.insert (h.end(), junk, 0);
    }

    tag (h, "fmt ");
    le32 (h, extensible ? 40 : 16);
    le16 (h, extensible ? 0xfffe : (floating ? 3 : 1));
    le16 (h, (uint32_t) format.numChannels);
    le32 (h, (uint32_t) (int) format.sampleRate);
    le32 (h, (uint32_t) (int) ((double) bytesPerFrame * format.sampleRate));
    le16 (h, (uint32_t) bytesPerFrame);
    le16 (h, (uint32_t) format.bitsPerSample);

    if (extensible)
    {
        le16 (h, 22);
        le16 (h, (uint32_t) format.bitsPerSample);
        le32 (h, format.channelMask);
        le32 (h, floating ? 3 : 1);
        le16 (h, 0);
        le16 (h, 0x10);
        const uint8_t rest[] = { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 };
        h.insert (h.end(), rest, rest + 8);
    }

    if (! bext.empty())
    {
        tag (h, "bext"); le32 (h, (uint32_t) bext.size());
        h.insert (h.end(), bext.begin(), bext.end());
    }

    if (! info.empty())
    {
        tag (h, "LIST"); le32 (h, (uint32_t) info.size());
        h.insert (h.end(), info.begin(), info.end());
    }

    tag (h, "data"); le32 (h, rf64 ? 0xffffffffu : (uint32_t) (lengthInSamples * bytesPerFrame));
    return put (h.data(), h.size());
}

bool WavFile::close()
{
    if (file == nullptr)
        return ! failed;

    bool ok = writeHeader() && ! failed;
    ok = std::fclose (file) == 0 && ok;
    file = nullptr;
    return ok;
}
}
