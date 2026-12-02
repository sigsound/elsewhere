// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Vst3Host.h"
#include "../host/HostPlugin.h"

#include <pluginterfaces/vst/ivstattributes.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivsthostapplication.h>
#include <pluginterfaces/vst/ivstmessage.h>
#include <pluginterfaces/vst/ivstpluginterfacesupport.h>
#include <pluginterfaces/vst/ivstunits.h>
#include <pluginterfaces/gui/iplugview.h>
#include <pluginterfaces/gui/iplugviewcontentscalesupport.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <variant>

namespace elsewhere::vst3
{
using namespace Steinberg;

//==============================================================================
std::string toUtf8 (const char16* s, size_t maxLength)
{
    std::string out;

    for (size_t i = 0; i < maxLength && s[i] != 0; ++i)
    {
        uint32_t c = (uint16_t) s[i];

        if (c >= 0xd800 && c < 0xdc00 && i + 1 < maxLength && (uint16_t) s[i + 1] >= 0xdc00 && (uint16_t) s[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + ((uint16_t) s[++i] - 0xdc00);

        if (c < 0x80)           out += (char) c;
        else if (c < 0x800)     { out += (char) (0xc0 | (c >> 6)); out += (char) (0x80 | (c & 0x3f)); }
        else if (c < 0x10000)   { out += (char) (0xe0 | (c >> 12)); out += (char) (0x80 | ((c >> 6) & 0x3f)); out += (char) (0x80 | (c & 0x3f)); }
        else                    { out += (char) (0xf0 | (c >> 18)); out += (char) (0x80 | ((c >> 12) & 0x3f)); out += (char) (0x80 | ((c >> 6) & 0x3f)); out += (char) (0x80 | (c & 0x3f)); }
    }

    return out;
}

std::u16string toUtf16 (const std::string& s)
{
    std::u16string out;

    for (size_t i = 0; i < s.size();)
    {
        auto b = (uint8_t) s[i];
        uint32_t c = b;
        size_t extra = b >= 0xf0 ? 3 : b >= 0xe0 ? 2 : b >= 0xc0 ? 1 : 0;

        if (extra > 0)
            c = b & (0x3f >> extra);

        for (size_t k = 1; k <= extra && i + k < s.size(); ++k)
            c = (c << 6) | ((uint8_t) s[i + k] & 0x3f);

        i += extra + 1;

        if (c >= 0x10000)
        {
            c -= 0x10000;
            out += (char16_t) (0xd800 + (c >> 10));
            out += (char16_t) (0xdc00 + (c & 0x3ff));
        }
        else
        {
            out += (char16_t) c;
        }
    }

    return out;
}

//==============================================================================
tresult PLUGIN_API MemoryStream::queryInterface (const TUID iid, void** obj)
{
    if (sameId (iid, FUnknown_iid) || sameId (iid, IBStream_iid))
    {
        *obj = static_cast<IBStream*> (this);
        addRef();
        return kResultOk;
    }

    if (sameId (iid, ISizeableStream_iid))
    {
        *obj = static_cast<ISizeableStream*> (this);
        addRef();
        return kResultOk;
    }

    *obj = nullptr;
    return kNoInterface;
}

tresult PLUGIN_API MemoryStream::read (void* buffer, int32 numBytes, int32* numBytesRead)
{
    auto available = std::max<int64_t> (0, (int64_t) data.size() - pos);
    auto n = (int32) std::clamp<int64_t> (numBytes, 0, available);

    if (n > 0)
        std::memcpy (buffer, data.data() + pos, (size_t) n);

    pos += n;

    if (numBytesRead != nullptr)
        *numBytesRead = n;

    return kResultOk;
}

tresult PLUGIN_API MemoryStream::write (void* buffer, int32 numBytes, int32* numBytesWritten)
{
    if (numBytes < 0 || (numBytes > 0 && buffer == nullptr))
        return kInvalidArgument;

    if ((size_t) (pos + numBytes) > data.size())
        data.resize ((size_t) (pos + numBytes));

    if (numBytes > 0)
        std::memcpy (data.data() + pos, buffer, (size_t) numBytes);

    pos += numBytes;

    if (numBytesWritten != nullptr)
        *numBytesWritten = numBytes;

    return kResultOk;
}

tresult PLUGIN_API MemoryStream::seek (int64 newPos, int32 mode, int64* result)
{
    auto base = mode == kIBSeekCur ? pos : mode == kIBSeekEnd ? (int64_t) data.size() : 0;
    auto target = base + newPos;

    if (target < 0)
        return kInvalidArgument;

    pos = target;

    if (result != nullptr)
        *result = pos;

    return kResultOk;
}

tresult PLUGIN_API MemoryStream::tell (int64* p)
{
    if (p == nullptr)
        return kInvalidArgument;

    *p = pos;
    return kResultOk;
}

tresult PLUGIN_API MemoryStream::getStreamSize (int64& size)
{
    size = (int64) data.size();
    return kResultOk;
}

tresult PLUGIN_API MemoryStream::setStreamSize (int64 size)
{
    if (size < 0)
        return kInvalidArgument;

    data.resize ((size_t) size);
    return kResultOk;
}

//==============================================================================
namespace
{
    /** Attributes for messages between a plug-in's processor and its controller. */
    class AttributeList final : public Vst::IAttributeList
    {
    public:
        tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
        {
            if (sameId (iid, FUnknown_iid) || sameId (iid, Vst::IAttributeList_iid))
            {
                *obj = static_cast<Vst::IAttributeList*> (this);
                addRef();
                return kResultOk;
            }

            *obj = nullptr;
            return kNoInterface;
        }

        ELSEWHERE_VST3_REFCOUNTED

        tresult PLUGIN_API setInt (AttrID id, int64 value) override             { return set (id, value); }
        tresult PLUGIN_API setFloat (AttrID id, double value) override          { return set (id, value); }

        tresult PLUGIN_API setString (AttrID id, const Vst::TChar* s) override
        {
            std::u16string str;

            if (s != nullptr)
                for (; *s != 0; ++s)
                    str += *s;

            return set (id, std::move (str));
        }

        tresult PLUGIN_API setBinary (AttrID id, const void* data, uint32 size) override
        {
            auto* bytes = static_cast<const uint8_t*> (data);
            return set (id, std::vector<uint8_t> (bytes, bytes + (data != nullptr ? size : 0)));
        }

        tresult PLUGIN_API getInt (AttrID id, int64& value) override            { return get (id, value); }
        tresult PLUGIN_API getFloat (AttrID id, double& value) override         { return get (id, value); }

        tresult PLUGIN_API getString (AttrID id, Vst::TChar* out, uint32 sizeInBytes) override
        {
            std::lock_guard<std::mutex> sl (lock);
            auto* s = find<std::u16string> (id);

            if (s == nullptr || out == nullptr || sizeInBytes < sizeof (Vst::TChar))
                return kResultFalse;

            auto n = std::min<size_t> (s->size(), sizeInBytes / sizeof (Vst::TChar) - 1);
            std::copy (s->begin(), s->begin() + (ptrdiff_t) n, out);
            out[n] = 0;
            return kResultOk;
        }

        tresult PLUGIN_API getBinary (AttrID id, const void*& data, uint32& size) override
        {
            std::lock_guard<std::mutex> sl (lock);
            auto* b = find<std::vector<uint8_t>> (id);

            if (b == nullptr)
                return kResultFalse;

            data = b->data();
            size = (uint32) b->size();
            return kResultOk;
        }

    private:
        using Value = std::variant<int64, double, std::u16string, std::vector<uint8_t>>;

        template <typename T>
        tresult set (AttrID id, T value)
        {
            if (id == nullptr)
                return kInvalidArgument;

            std::lock_guard<std::mutex> sl (lock);
            values[id] = std::move (value);
            return kResultOk;
        }

        template <typename T>
        tresult get (AttrID id, T& out)
        {
            std::lock_guard<std::mutex> sl (lock);

            if (auto* v = find<T> (id))
            {
                out = *v;
                return kResultOk;
            }

            return kResultFalse;
        }

        template <typename T>
        T* find (AttrID id)
        {
            if (id == nullptr)
                return nullptr;

            auto it = values.find (id);
            return it != values.end() ? std::get_if<T> (&it->second) : nullptr;
        }

        std::mutex lock;
        std::map<std::string, Value> values;
    };

    class Message final : public Vst::IMessage
    {
    public:
        tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
        {
            if (sameId (iid, FUnknown_iid) || sameId (iid, Vst::IMessage_iid))
            {
                *obj = static_cast<Vst::IMessage*> (this);
                addRef();
                return kResultOk;
            }

            *obj = nullptr;
            return kNoInterface;
        }

        ELSEWHERE_VST3_REFCOUNTED

        FIDString PLUGIN_API getMessageID() override            { return id.c_str(); }
        void PLUGIN_API setMessageID (FIDString newId) override { id = newId != nullptr ? newId : ""; }
        Vst::IAttributeList* PLUGIN_API getAttributes() override  { return attributes; }

        ~Message()  { attributes->release(); }

    private:
        std::string id;
        AttributeList* attributes = new AttributeList();
    };

    //==============================================================================
    class HostApplication final : public Vst::IHostApplication, public Vst::IPlugInterfaceSupport
    {
    public:
        tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
        {
            if (sameId (iid, FUnknown_iid) || sameId (iid, Vst::IHostApplication_iid))
            {
                *obj = static_cast<Vst::IHostApplication*> (this);
                return kResultOk;
            }

            if (sameId (iid, Vst::IPlugInterfaceSupport_iid))
            {
                *obj = static_cast<Vst::IPlugInterfaceSupport*> (this);
                return kResultOk;
            }

            *obj = nullptr;
            return kNoInterface;
        }

        // Lives for the whole process
        uint32 PLUGIN_API addRef() override     { return 1; }
        uint32 PLUGIN_API release() override    { return 1; }

        tresult PLUGIN_API getName (Vst::String128 name) override
        {
            auto s = toUtf16 (host::hostDetails().name);
            auto n = std::min<size_t> (s.size(), 127);
            std::copy (s.begin(), s.begin() + (ptrdiff_t) n, name);
            name[n] = 0;
            return kResultOk;
        }

        tresult PLUGIN_API createInstance (TUID cid, TUID iid, void** obj) override
        {
            if (obj == nullptr)
                return kInvalidArgument;

            if (sameId (cid, Vst::IMessage_iid) && sameId (iid, Vst::IMessage_iid))
            {
                *obj = static_cast<Vst::IMessage*> (new Message());
                return kResultOk;
            }

            if (sameId (cid, Vst::IAttributeList_iid) && sameId (iid, Vst::IAttributeList_iid))
            {
                *obj = static_cast<Vst::IAttributeList*> (new AttributeList());
                return kResultOk;
            }

            *obj = nullptr;
            return kNotImplemented;
        }

        tresult PLUGIN_API isPlugInterfaceSupported (const TUID iid) override
        {
            for (auto* supported : { Vst::IComponent_iid, Vst::IAudioProcessor_iid, Vst::IEditController_iid,
                                     Vst::IConnectionPoint_iid, Vst::IMidiMapping_iid, Vst::IEditController2_iid,
                                     Vst::IUnitInfo_iid, IPlugView_iid, IPlugViewContentScaleSupport_iid })
                if (sameId (iid, supported))
                    return kResultTrue;

            return kResultFalse;
        }
    };
}

FUnknown* hostContext()
{
    static HostApplication app;
    return static_cast<Vst::IHostApplication*> (&app);
}

} // namespace elsewhere::vst3
