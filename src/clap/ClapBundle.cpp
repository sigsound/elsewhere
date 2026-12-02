// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ClapBundle.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <map>
#include <mutex>
#include <iterator>
#include <string>
#include <thread>

#if defined (__APPLE__)
 #include <CoreFoundation/CoreFoundation.h>
#elif defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <shlobj.h>
 #pragma comment (lib, "shell32")
 #pragma comment (lib, "ole32")
#else
 #include <dlfcn.h>
#endif

namespace elsewhere::clap
{
namespace fs = std::filesystem;

//==============================================================================
bool PluginInfo::hasFeature (std::string_view feature) const
{
    return std::find (features.begin(), features.end(), feature) != features.end();
}

namespace
{
    std::string utf8 (const fs::path& p)
    {
        auto u = p.u8string();
        return std::string (u.begin(), u.end());
    }
}

//==============================================================================
// The platform's shared library, and the bundle's clap_entry symbol in it
struct Bundle::Library
{
   #if defined (__APPLE__)
    CFBundleRef bundle = nullptr;

    bool load (const fs::path& p, std::string& error)
    {
        auto s = utf8 (p);
        auto url = CFURLCreateFromFileSystemRepresentation (kCFAllocatorDefault, reinterpret_cast<const UInt8*> (s.data()),
                                                            (CFIndex) s.size(), true);
        if (url == nullptr)
            return fail (error, "not a valid path");

        bundle = CFBundleCreate (kCFAllocatorDefault, url);
        CFRelease (url);

        if (bundle == nullptr)
            return fail (error, "not a bundle");

        CFErrorRef cfError = nullptr;

        if (! CFBundleLoadExecutableAndReturnError (bundle, &cfError))
        {
            std::string why = "its code couldn't be loaded";

            if (cfError != nullptr)
            {
                if (auto desc = CFErrorCopyDescription (cfError))
                {
                    char buffer[1024] = {};
                    if (CFStringGetCString (desc, buffer, sizeof (buffer), kCFStringEncodingUTF8))
                        why += std::string (" (") + buffer + ")";
                    CFRelease (desc);
                }
                CFRelease (cfError);
            }

            return fail (error, why);
        }

        return true;
    }

    const void* symbol (const char* name) const
    {
        auto cfName = CFStringCreateWithCString (kCFAllocatorDefault, name, kCFStringEncodingUTF8);
        auto result = CFBundleGetDataPointerForName (bundle, cfName);
        CFRelease (cfName);
        return result;
    }

    // Stays loaded (see Bundle); only the reference is released
    ~Library()          { if (bundle != nullptr) CFRelease (bundle); }

   #elif defined (_WIN32)
    HMODULE module = nullptr;

    bool load (const fs::path& p, std::string& error)
    {
        module = LoadLibraryW (p.wstring().c_str());

        if (module == nullptr)
            return fail (error, "its code couldn't be loaded (error " + std::to_string (GetLastError()) + ")");

        return true;
    }

    const void* symbol (const char* name) const   { return reinterpret_cast<const void*> (GetProcAddress (module, name)); }

   #else
    void* handle = nullptr;

    bool load (const fs::path& p, std::string& error)
    {
        handle = dlopen (p.c_str(), RTLD_LOCAL | RTLD_NOW);

        if (handle == nullptr)
            return fail (error, std::string ("its code couldn't be loaded (") + dlerror() + ")");

        return true;
    }

    const void* symbol (const char* name) const   { return dlsym (handle, name); }
   #endif

    static bool fail (std::string& error, const std::string& why)
    {
        error = why;
        return false;
    }
};

//==============================================================================
namespace
{
    std::mutex registryLock;
    std::map<fs::path, std::shared_ptr<Bundle>>& registry()
    {
        static std::map<fs::path, std::shared_ptr<Bundle>> bundles;
        return bundles;
    }

    std::string str (const char* s)    { return s != nullptr ? std::string (s) : std::string(); }


   #if defined (_WIN32)
    /** The library inside a Windows bundle folder (Foo.clap/Contents/<arch>/Foo.clap), or the
        file itself for a plain single-file .clap. */
    fs::path windowsLibraryFor (const fs::path& p)
    {
        std::error_code ec;

        if (! fs::is_directory (p, ec))
            return p;

       #if defined (_M_ARM64) || defined (__aarch64__)
        const char* arches[] = { "aarch64-win", "arm64-win", "arm64" };
       #else
        const char* arches[] = { "x86_64-win", "x64-win", "x64", "x86_64" };
       #endif

        for (auto* arch : arches)
        {
            auto candidate = p / "Contents" / arch / p.filename();

            if (fs::is_regular_file (candidate, ec))
                return candidate;
        }

        return {};
    }
   #endif
}

std::shared_ptr<Bundle> Bundle::open (const fs::path& requestedPath, std::string& error)
{
    std::error_code ec;
    auto p = fs::weakly_canonical (requestedPath, ec);
    if (ec)
        p = requestedPath;

    std::lock_guard<std::mutex> sl (registryLock);

    if (auto found = registry().find (p); found != registry().end())
        return found->second;

    if (! fs::exists (p, ec))
    {
        error = "file not found";
        return {};
    }

    std::shared_ptr<Bundle> b (new Bundle());
    b->path = p;
    b->library = std::make_unique<Library>();

   #if defined (_WIN32)
    auto libraryPath = windowsLibraryFor (p);
    if (libraryPath.empty())
    {
        error = "no Windows library inside the bundle";
        return {};
    }
   #else
    auto libraryPath = p;
   #endif

    if (! b->library->load (libraryPath, error))
        return {};

    b->entry = static_cast<const clap_plugin_entry_t*> (b->library->symbol ("clap_entry"));

    if (b->entry == nullptr)
    {
        error = "not a CLAP plug-in (no clap_entry)";
        return {};
    }

    if (! clap_version_is_compatible (b->entry->clap_version))
    {
        error = "made for an incompatible CLAP version (" + std::to_string (b->entry->clap_version.major) + "."
                  + std::to_string (b->entry->clap_version.minor) + ")";
        return {};
    }

    // The path handed to init: the bundle on a Mac, the library itself elsewhere
   #if defined (__APPLE__)
    auto initPath = utf8 (p);
   #else
    auto initPath = utf8 (libraryPath);
   #endif

    if (b->entry->init == nullptr || ! b->entry->init (initPath.c_str()))
    {
        error = "the plug-in failed to start";
        return {};
    }

    b->factory = b->entry->get_factory != nullptr
                    ? static_cast<const clap_plugin_factory_t*> (b->entry->get_factory (CLAP_PLUGIN_FACTORY_ID))
                    : nullptr;

    if (b->factory == nullptr || b->factory->get_plugin_count == nullptr || b->factory->get_plugin_descriptor == nullptr)
    {
        error = "the bundle has no plug-in factory";
        b->entry->deinit();
        return {};
    }

    auto count = b->factory->get_plugin_count (b->factory);

    for (uint32_t i = 0; i < count; ++i)
    {
        auto* d = b->factory->get_plugin_descriptor (b->factory, i);

        if (d == nullptr || d->id == nullptr || ! clap_version_is_compatible (d->clap_version))
            continue;

        PluginInfo info;
        info.id = d->id;
        info.name = str (d->name);
        info.vendor = str (d->vendor);
        info.version = str (d->version);
        info.description = str (d->description);
        info.url = str (d->url);

        if (d->features != nullptr)
            for (auto f = d->features; *f != nullptr; ++f)
                info.features.emplace_back (*f);

        if (info.name.empty())
            info.name = info.id;

        b->plugins.push_back (std::move (info));
    }

    registry()[p] = b;
    return b;
}

Bundle::~Bundle()
{
    // Only reached for bundles that never finished loading, or at process exit. The library stays
    // mapped: see the class comment.
}

const PluginInfo* Bundle::findPlugin (std::string_view id) const
{
    for (auto& p : plugins)
        if (p.id == id)
            return &p;

    return nullptr;
}

//==============================================================================
namespace
{
    std::string environment (const char* name)
    {
       #if defined (_WIN32)
        wchar_t buffer[32768];
        std::wstring wname (name, name + std::char_traits<char>::length (name));
        auto len = GetEnvironmentVariableW (wname.c_str(), buffer, (DWORD) std::size (buffer));
        if (len == 0 || len >= std::size (buffer))
            return {};
        return fs::path (std::wstring (buffer, len)).string();
       #else
        auto* v = std::getenv (name);
        return v != nullptr ? std::string (v) : std::string();
       #endif
    }

   #if defined (_WIN32)
    fs::path knownFolder (REFKNOWNFOLDERID id)
    {
        PWSTR raw = nullptr;
        fs::path result;

        if (SUCCEEDED (SHGetKnownFolderPath (id, 0, nullptr, &raw)))
            result = raw;

        CoTaskMemFree (raw);
        return result;
    }
   #endif
}

std::vector<fs::path> defaultSearchPaths()
{
    std::vector<fs::path> paths;

   #if defined (__APPLE__)
    paths.emplace_back ("/Library/Audio/Plug-Ins/CLAP");
    if (auto home = environment ("HOME"); ! home.empty())
        paths.push_back (fs::path (home) / "Library/Audio/Plug-Ins/CLAP");
   #elif defined (_WIN32)
    if (auto common = knownFolder (FOLDERID_ProgramFilesCommon); ! common.empty())
        paths.push_back (common / "CLAP");
    if (auto local = knownFolder (FOLDERID_LocalAppData); ! local.empty())
        paths.push_back (local / "Programs" / "Common" / "CLAP");
   #else
    if (auto home = environment ("HOME"); ! home.empty())
        paths.push_back (fs::path (home) / ".clap");
    paths.emplace_back ("/usr/lib/clap");
   #endif

    // CLAP_PATH: extra folders, separated as PATH is
   #if defined (_WIN32)
    const char separator = ';';
   #else
    const char separator = ':';
   #endif

    auto extra = environment ("CLAP_PATH");
    size_t start = 0;

    while (start <= extra.size())
    {
        auto end = extra.find (separator, start);
        if (end == std::string::npos)
            end = extra.size();

        if (end > start)
            paths.emplace_back (extra.substr (start, end - start));

        start = end + 1;
    }

    return paths;
}

bool looksLikePlugin (const fs::path& p)
{
    auto ext = p.extension().string();
    std::transform (ext.begin(), ext.end(), ext.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
    return ext == ".clap";
}

std::vector<fs::path> findPlugins (const std::vector<fs::path>& folders, bool recursive)
{
    std::vector<fs::path> found;
    const auto options = fs::directory_options::skip_permission_denied | fs::directory_options::follow_directory_symlink;

    for (auto& folder : folders)
    {
        std::error_code ec;

        if (! fs::is_directory (folder, ec))
            continue;

        if (recursive)
        {
            for (auto it = fs::recursive_directory_iterator (folder, options, ec); ! ec && it != fs::recursive_directory_iterator(); it.increment (ec))
            {
                if (looksLikePlugin (it->path()))
                {
                    found.push_back (it->path());
                    it.disable_recursion_pending();   // don't look inside a bundle
                }
            }
        }
        else
        {
            for (auto it = fs::directory_iterator (folder, options, ec); ! ec && it != fs::directory_iterator(); it.increment (ec))
                if (looksLikePlugin (it->path()))
                    found.push_back (it->path());
        }
    }

    std::sort (found.begin(), found.end());
    found.erase (std::unique (found.begin(), found.end()), found.end());
    return found;
}

int32_t idHash (std::string_view id)
{
    uint32_t h = 2166136261u;   // FNV-1a

    for (char c : id)
    {
        h ^= (uint8_t) c;
        h *= 16777619u;
    }

    return h == 0 ? 1 : (int32_t) h;
}

//==============================================================================
namespace
{
    std::atomic<std::thread::id> mainThreadId {};
}

void markMainThread()       { mainThreadId = std::this_thread::get_id(); }
bool isMainThread()         { return std::this_thread::get_id() == mainThreadId.load(); }

} // namespace elsewhere::clap
