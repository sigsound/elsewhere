// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The host side of the VST3 interfaces that aren't tied to one plug-in instance.

#include <pluginterfaces/base/funknown.h>
#include <pluginterfaces/base/ibstream.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace elsewhere::vst3
{
//==============================================================================
/** Reference counting for the host's own objects. Each starts with one reference, its creator's. */
#define ELSEWHERE_VST3_REFCOUNTED                                                                       \
    Steinberg::uint32 PLUGIN_API addRef() override  { return ++refCount; }                              \
    Steinberg::uint32 PLUGIN_API release() override { auto r = --refCount; if (r == 0) delete this; return r; } \
    std::atomic<Steinberg::uint32> refCount { 1 };

inline bool sameId (const Steinberg::TUID a, const Steinberg::TUID b)     { return std::memcmp (a, b, sizeof (Steinberg::TUID)) == 0; }

/** Asks an object for one of its interfaces: a new reference, or nullptr. */
template <typename Interface>
Interface* queryAs (Steinberg::FUnknown* object, const Steinberg::TUID iid)
{
    void* result = nullptr;

    if (object == nullptr || object->queryInterface (iid, &result) != Steinberg::kResultOk)
        return nullptr;

    return static_cast<Interface*> (result);
}

/** Releases and clears an interface pointer. */
template <typename Interface>
void releaseAndClear (Interface*& p)
{
    if (p != nullptr)
        p->release();

    p = nullptr;
}

//==============================================================================
std::string toUtf8 (const Steinberg::char16* s, size_t maxLength);
std::u16string toUtf16 (const std::string&);

/** A plain char array (as in the class infos) as a string. */
template <size_t n>
std::string fromChars (const char (&s)[n])     { return std::string (s, strnlen (s, n)); }

//==============================================================================
/** A stream in memory, for state. */
class MemoryStream final : public Steinberg::IBStream, public Steinberg::ISizeableStream
{
public:
    MemoryStream() = default;
    explicit MemoryStream (std::vector<uint8_t> initial) : data (std::move (initial)) {}

    std::vector<uint8_t> data;
    int64_t pos = 0;

    Steinberg::tresult PLUGIN_API queryInterface (const Steinberg::TUID iid, void** obj) override;
    ELSEWHERE_VST3_REFCOUNTED

    Steinberg::tresult PLUGIN_API read (void* buffer, Steinberg::int32 numBytes, Steinberg::int32* numBytesRead) override;
    Steinberg::tresult PLUGIN_API write (void* buffer, Steinberg::int32 numBytes, Steinberg::int32* numBytesWritten) override;
    Steinberg::tresult PLUGIN_API seek (Steinberg::int64 pos, Steinberg::int32 mode, Steinberg::int64* result) override;
    Steinberg::tresult PLUGIN_API tell (Steinberg::int64* pos) override;
    Steinberg::tresult PLUGIN_API getStreamSize (Steinberg::int64& size) override;
    Steinberg::tresult PLUGIN_API setStreamSize (Steinberg::int64 size) override;
};

//==============================================================================
/** The host itself, as plug-ins see it (IHostApplication): handed to every factory and plug-in.
    Lives for the whole process. */
Steinberg::FUnknown* hostContext();

} // namespace elsewhere::vst3
