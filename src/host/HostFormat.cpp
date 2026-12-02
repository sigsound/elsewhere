// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostFormat.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <map>
#include <mutex>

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

namespace elsewhere::host
{
//==============================================================================
std::string utf8 (const fs::path& p)
{
    auto u = p.u8string();
    return std::string (u.begin(), u.end());
}

fs::path pathFromUtf8 (std::string_view s)
{
    return fs::path (std::u8string (s.begin(), s.end()));
}

std::string environment (const char* name)
{
   #if defined (_WIN32)
    wchar_t buffer[32768];
    std::wstring wname (name, name + std::char_traits<char>::length (name));
    auto len = GetEnvironmentVariableW (wname.c_str(), buffer, (DWORD) std::size (buffer));

    if (len == 0 || len >= std::size (buffer))
        return {};

    return utf8 (fs::path (std::wstring (buffer, len)));
   #else
    auto* v = std::getenv (name);
    return v != nullptr ? std::string (v) : std::string();
   #endif
}

std::vector<fs::path> splitSearchPath (const std::string& list)
{
   #if defined (_WIN32)
    const char separator = ';';
   #else
    const char separator = ':';
   #endif

    std::vector<fs::path> paths;
    size_t start = 0;

    while (start <= list.size())
    {
        auto end = list.find (separator, start);

        if (end == std::string::npos)
            end = list.size();

        if (end > start)
            paths.push_back (pathFromUtf8 (std::string_view (list).substr (start, end - start)));

        start = end + 1;
    }

    return paths;
}

bool hasExtension (const fs::path& p, std::string_view lowerCaseExtension)
{
    auto ext = p.extension().string();
    std::transform (ext.begin(), ext.end(), ext.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
    return ext == lowerCaseExtension;
}

std::vector<fs::path> findWithExtension (const std::vector<fs::path>& folders, bool recursive, std::string_view extension)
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
                if (hasExtension (it->path(), extension))
                {
                    found.push_back (it->path());
                    it.disable_recursion_pending();   // don't look inside a bundle
                }
            }
        }
        else
        {
            for (auto it = fs::directory_iterator (folder, options, ec); ! ec && it != fs::directory_iterator(); it.increment (ec))
                if (hasExtension (it->path(), extension))
                    found.push_back (it->path());
        }
    }

    std::sort (found.begin(), found.end());
    found.erase (std::unique (found.begin(), found.end()), found.end());
    return found;
}

#if defined (_WIN32)
namespace
{
    fs::path knownFolder (REFKNOWNFOLDERID id)
    {
        PWSTR raw = nullptr;
        fs::path result;

        if (SUCCEEDED (SHGetKnownFolderPath (id, 0, nullptr, &raw)))
            result = raw;

        CoTaskMemFree (raw);
        return result;
    }
}

fs::path programFilesCommon()   { return knownFolder (FOLDERID_ProgramFilesCommon); }
fs::path localAppData()         { return knownFolder (FOLDERID_LocalAppData); }

fs::path windowsBundleLibrary (const fs::path& p)
{
    std::error_code ec;

    if (! fs::is_directory (p, ec))
        return p;

   #if defined (_M_ARM64) || defined (__aarch64__)
    const char* arches[] = { "arm64x-win", "arm64-win", "aarch64-win", "arm64" };
   #else
    const char* arches[] = { "x86_64-win", "arm64x-win", "x64-win", "x64", "x86_64" };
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

//==============================================================================
struct Library::Impl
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

    void* symbol (const char* name) const
    {
        auto cfName = CFStringCreateWithCString (kCFAllocatorDefault, name, kCFStringEncodingUTF8);
        auto result = CFBundleGetDataPointerForName (bundle, cfName);
        CFRelease (cfName);
        return result;
    }

    void* native() const    { return bundle; }

    // Stays loaded; only the reference is released
    ~Impl()                 { if (bundle != nullptr) CFRelease (bundle); }

   #elif defined (_WIN32)
    HMODULE module = nullptr;

    bool load (const fs::path& p, std::string& error)
    {
        module = LoadLibraryW (p.wstring().c_str());

        if (module == nullptr)
            return fail (error, "its code couldn't be loaded (error " + std::to_string (GetLastError()) + ")");

        return true;
    }

    void* symbol (const char* name) const   { return reinterpret_cast<void*> (GetProcAddress (module, name)); }
    void* native() const                    { return module; }

   #else
    void* handle = nullptr;

    bool load (const fs::path& p, std::string& error)
    {
        handle = dlopen (p.c_str(), RTLD_LOCAL | RTLD_NOW);

        if (handle == nullptr)
            return fail (error, std::string ("its code couldn't be loaded (") + dlerror() + ")");

        return true;
    }

    void* symbol (const char* name) const   { return dlsym (handle, name); }
    void* native() const                    { return handle; }
   #endif

    static bool fail (std::string& error, const std::string& why)
    {
        error = why;
        return false;
    }
};

namespace
{
    std::mutex libraryLock;

    std::map<fs::path, std::shared_ptr<Library>>& libraries()
    {
        static std::map<fs::path, std::shared_ptr<Library>> loaded;
        return loaded;
    }
}

std::shared_ptr<Library> Library::open (const fs::path& requested, std::string& error)
{
    std::error_code ec;
    auto p = fs::weakly_canonical (requested, ec);

    if (ec)
        p = requested;

    std::lock_guard<std::mutex> sl (libraryLock);

    if (auto found = libraries().find (p); found != libraries().end())
        return found->second;

    if (! fs::exists (p, ec))
    {
        error = "file not found";
        return {};
    }

    std::shared_ptr<Library> lib (new Library());
    lib->path = p;
    lib->impl = std::make_unique<Impl>();

    if (! lib->impl->load (p, error))
        return {};

    libraries()[p] = lib;
    return lib;
}

Library::~Library() = default;

void* Library::symbol (const char* name) const      { return impl->symbol (name); }
void* Library::native() const                       { return impl->native(); }

} // namespace elsewhere::host
