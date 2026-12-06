// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Vst3Module.h"
#include "Vst3Host.h"

#include <pluginterfaces/vst/ivstaudioprocessor.h>

#include <map>
#include <mutex>

#if defined (__APPLE__)
 #include <CoreFoundation/CoreFoundation.h>
#endif

namespace elsewhere::vst3
{
using namespace Steinberg;
namespace fs = std::filesystem;

namespace
{
    std::mutex registryLock;

    std::map<fs::path, std::shared_ptr<Module>>& registry()
    {
        static std::map<fs::path, std::shared_ptr<Module>> modules;
        return modules;
    }

   #if ! defined (__APPLE__) && ! defined (_WIN32)
    /** The library inside a Linux .vst3 bundle. */
    fs::path linuxBundleLibrary (const fs::path& p)
    {
        std::error_code ec;

        if (! fs::is_directory (p, ec))
            return p;

       #if defined (__aarch64__)
        auto arch = "aarch64-linux";
       #else
        auto arch = "x86_64-linux";
       #endif

        auto candidate = p / "Contents" / arch / (p.stem().string() + ".so");
        return fs::is_regular_file (candidate, ec) ? candidate : fs::path();
    }
   #endif

    std::string trimmed (std::string s)
    {
        while (! s.empty() && (s.back() == ' ' || s.back() == '\t'))
            s.pop_back();

        auto start = s.find_first_not_of (" \t");
        return start == std::string::npos ? std::string() : s.substr (start);
    }
}

std::shared_ptr<Module> Module::open (const fs::path& requestedPath, std::string& error)
{
    std::error_code ec;
    auto p = fs::weakly_canonical (requestedPath, ec);

    if (ec)
        p = requestedPath;

   #if defined (_WIN32)
    // A bundle and the library inside it are the same module (plug-ins are named by either)
    if (auto library = host::windowsBundleLibrary (p); ! library.empty())
        p = library;
   #endif

    std::lock_guard<std::mutex> sl (registryLock);

    if (auto found = registry().find (p); found != registry().end())
        return found->second;

    if (! fs::exists (p, ec))
    {
        error = "file not found";
        return {};
    }

   #if defined (_WIN32)
    auto libraryPath = host::windowsBundleLibrary (p);
   #elif defined (__APPLE__)
    auto libraryPath = p;
   #else
    auto libraryPath = linuxBundleLibrary (p);
   #endif

    if (libraryPath.empty())
    {
        error = "no library for this computer inside the bundle";
        return {};
    }

    std::shared_ptr<Module> m (new Module());
    m->path = p;
    m->library = host::Library::open (libraryPath, error);

    if (m->library == nullptr)
        return {};

    // The module's own start-up, where it has one
   #if defined (__APPLE__)
    using BundleEntry = bool (*) (CFBundleRef);

    if (auto entry = reinterpret_cast<BundleEntry> (m->library->symbol ("bundleEntry")))
    {
        if (! entry (static_cast<CFBundleRef> (m->library->native())))
        {
            error = "the plug-in failed to start";
            return {};
        }
    }
   #elif defined (_WIN32)
    using InitDll = bool (PLUGIN_API*)();

    if (auto init = reinterpret_cast<InitDll> (m->library->symbol ("InitDll")))
    {
        if (! init())
        {
            error = "the plug-in failed to start";
            return {};
        }
    }
   #else
    using ModuleEntry = bool (*) (void*);

    if (auto entry = reinterpret_cast<ModuleEntry> (m->library->symbol ("ModuleEntry")))
    {
        if (! entry (m->library->native()))
        {
            error = "the plug-in failed to start";
            return {};
        }
    }
   #endif

    using GetFactory = IPluginFactory* (PLUGIN_API*)();
    auto getFactory = reinterpret_cast<GetFactory> (m->library->symbol ("GetPluginFactory"));

    if (getFactory == nullptr)
    {
        error = "not a VST3 plug-in (no GetPluginFactory)";
        return {};
    }

    m->factory = getFactory();

    if (m->factory == nullptr)
    {
        error = "the plug-in has no factory";
        return {};
    }

    PFactoryInfo factoryInfo;

    if (m->factory->getFactoryInfo (&factoryInfo) == kResultOk)
        m->vendor = trimmed (fromChars (factoryInfo.vendor));

    auto* factory2 = queryAs<IPluginFactory2> (m->factory, IPluginFactory2_iid);
    auto* factory3 = queryAs<IPluginFactory3> (m->factory, IPluginFactory3_iid);

    if (factory3 != nullptr)
        factory3->setHostContext (hostContext());

    auto count = m->factory->countClasses();

    for (int32 i = 0; i < count; ++i)
    {
        PClassInfo info;

        if (m->factory->getClassInfo (i, &info) != kResultOk || fromChars (info.category) != kVstAudioEffectClass)
            continue;

        ClassInfo c;
        std::copy (std::begin (info.cid), std::end (info.cid), c.cid.begin());
        c.name = trimmed (fromChars (info.name));

        PClassInfoW infoW;
        PClassInfo2 info2;

        if (factory3 != nullptr && factory3->getClassInfoUnicode (i, &infoW) == kResultOk)
        {
            c.name = trimmed (toUtf8 (infoW.name, PClassInfo::kNameSize));
            c.vendor = trimmed (toUtf8 (infoW.vendor, PClassInfo2::kVendorSize));
            c.version = trimmed (toUtf8 (infoW.version, PClassInfo2::kVersionSize));
            c.subCategories = trimmed (fromChars (infoW.subCategories));
        }
        else if (factory2 != nullptr && factory2->getClassInfo2 (i, &info2) == kResultOk)
        {
            c.name = trimmed (fromChars (info2.name));
            c.vendor = trimmed (fromChars (info2.vendor));
            c.version = trimmed (fromChars (info2.version));
            c.subCategories = trimmed (fromChars (info2.subCategories));
        }

        if (c.subCategories.empty())
            c.subCategories = trimmed (fromChars (info.category));

        m->plugins.push_back (std::move (c));
    }

    releaseAndClear (factory2);
    releaseAndClear (factory3);

    registry()[p] = m;
    return m;
}

//==============================================================================
std::vector<fs::path> defaultSearchPaths()
{
    std::vector<fs::path> paths;

   #if defined (__APPLE__)
    paths.emplace_back ("/Library/Audio/Plug-Ins/VST3");
    if (auto home = host::environment ("HOME"); ! home.empty())
        paths.push_back (host::pathFromUtf8 (home) / "Library/Audio/Plug-Ins/VST3");
   #elif defined (_WIN32)
    if (auto common = host::programFilesCommon(); ! common.empty())
        paths.push_back (common / "VST3");
    if (auto local = host::localAppData(); ! local.empty())
        paths.push_back (local / "Programs" / "Common" / "VST3");
   #else
    if (auto home = host::environment ("HOME"); ! home.empty())
        paths.push_back (host::pathFromUtf8 (home) / ".vst3");
    paths.emplace_back ("/usr/lib/vst3");
    paths.emplace_back ("/usr/local/lib/vst3");
   #endif

    return paths;
}

bool looksLikePlugin (const fs::path& p)
{
    return host::hasExtension (p, ".vst3");
}

int32_t uniqueIdFor (const ClassId& cid)
{
    // The class id's four words as its declaration writes them (on Windows the first eight bytes
    // are stored in COM order)
    auto byte = [&cid] (int i) { return (uint32_t) (uint8_t) cid[(size_t) i]; };
    auto word = [&byte] (int a, int b, int c, int d) { return (byte (a) << 24) | (byte (b) << 16) | (byte (c) << 8) | byte (d); };

   #if COM_COMPATIBLE
    uint32_t words[] = { word (3, 2, 1, 0), word (5, 4, 7, 6), word (8, 9, 10, 11), word (12, 13, 14, 15) };
   #else
    uint32_t words[] = { word (0, 1, 2, 3), word (4, 5, 6, 7), word (8, 9, 10, 11), word (12, 13, 14, 15) };
   #endif

    uint32_t h = 0;

    for (auto w : words)
        h = h * 31 + w;

    return (int32_t) h;
}

int32_t deprecatedUidFor (const ClassId& cid)
{
    uint32_t h = 0;

    for (auto b : cid)
        h = h * 31 + (uint32_t) b;      // each byte sign-extended, as it always has been

    return (int32_t) h;
}

} // namespace elsewhere::vst3
