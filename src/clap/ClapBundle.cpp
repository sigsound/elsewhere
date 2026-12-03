// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ClapBundle.h"
#include "ClapPlugin.h"

#include <algorithm>
#include <map>
#include <mutex>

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
    std::mutex registryLock;

    std::map<fs::path, std::shared_ptr<Bundle>>& registry()
    {
        static std::map<fs::path, std::shared_ptr<Bundle>> bundles;
        return bundles;
    }

    std::string str (const char* s)    { return s != nullptr ? std::string (s) : std::string(); }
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

   #if defined (_WIN32)
    auto libraryPath = host::windowsBundleLibrary (p);

    if (libraryPath.empty())
    {
        error = "no Windows library inside the bundle";
        return {};
    }
   #else
    auto libraryPath = p;
   #endif

    std::shared_ptr<Bundle> b (new Bundle());
    b->path = p;
    b->library = host::Library::open (libraryPath, error);

    if (b->library == nullptr)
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
    auto initPath = host::utf8 (p);
   #else
    auto initPath = host::utf8 (libraryPath);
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

const PluginInfo* Bundle::findPlugin (std::string_view id) const
{
    for (auto& p : plugins)
        if (p.id == id)
            return &p;

    return nullptr;
}

//==============================================================================
std::vector<fs::path> defaultSearchPaths()
{
    std::vector<fs::path> paths;

   #if defined (__APPLE__)
    paths.emplace_back ("/Library/Audio/Plug-Ins/CLAP");
    if (auto home = host::environment ("HOME"); ! home.empty())
        paths.push_back (host::pathFromUtf8 (home) / "Library/Audio/Plug-Ins/CLAP");
   #elif defined (_WIN32)
    if (auto common = host::programFilesCommon(); ! common.empty())
        paths.push_back (common / "CLAP");
    if (auto local = host::localAppData(); ! local.empty())
        paths.push_back (local / "Programs" / "Common" / "CLAP");
   #else
    if (auto home = host::environment ("HOME"); ! home.empty())
        paths.push_back (host::pathFromUtf8 (home) / ".clap");
    paths.emplace_back ("/usr/lib/clap");
   #endif

    // CLAP_PATH: extra folders, separated as PATH is
    for (auto& p : host::splitSearchPath (host::environment ("CLAP_PATH")))
        paths.push_back (p);

    return paths;
}

bool looksLikePlugin (const fs::path& p)
{
    return host::hasExtension (p, ".clap");
}

std::vector<fs::path> findPlugins (const std::vector<fs::path>& folders, bool recursive)
{
    return host::findWithExtension (folders, recursive, ".clap");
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
    std::string categoryFor (const PluginInfo& info)
    {
        return info.isInstrument() ? "Instrument" : info.isNoteEffect() ? "Note Effect" : "Effect";
    }

    class ClapFormat final : public host::Format
    {
    public:
        std::string getName() const override    { return "CLAP"; }

        std::vector<std::string> defaultSearchPaths() const override
        {
            std::vector<std::string> paths;

            for (auto& p : clap::defaultSearchPaths())
                paths.push_back (host::utf8 (p));

            return paths;
        }

        std::vector<std::string> findPlugins (const std::vector<std::string>& folders, bool recursive) const override
        {
            std::vector<fs::path> paths;

            for (auto& f : folders)
                paths.push_back (host::pathFromUtf8 (f));

            std::vector<std::string> found;

            for (auto& p : clap::findPlugins (paths, recursive))
                found.push_back (host::utf8 (p));

            return found;
        }

        bool mightBePlugin (const std::string& id) const override
        {
            auto p = host::pathFromUtf8 (id);
            std::error_code ec;
            return p.is_absolute() && looksLikePlugin (p) && fs::exists (p, ec);
        }

        bool exists (const std::string& id) const override
        {
            std::error_code ec;
            return fs::exists (host::pathFromUtf8 (id), ec);
        }

        std::string nameFromIdentifier (const std::string& id) const override
        {
            return host::utf8 (host::pathFromUtf8 (id).stem());
        }

        std::vector<host::Description> scan (const std::string& identifier, std::string& error) override
        {
            std::vector<host::Description> results;
            auto bundle = Bundle::open (host::pathFromUtf8 (identifier), error);

            if (bundle == nullptr)
                return results;

            for (auto& info : bundle->getPlugins())
            {
                host::Description d;
                d.format = getName();
                d.identifier = identifier;
                d.name = info.name;
                d.descriptiveName = info.description.empty() ? info.name : info.description;
                d.vendor = info.vendor;
                d.version = info.version;
                d.category = categoryFor (info);
                d.uniqueId = d.deprecatedUid = idHash (info.id);
                d.isInstrument = info.isInstrument();
                d.hasSharedContainer = bundle->getPlugins().size() > 1;

                // The channel counts come from the plug-in itself
                std::string createError;

                if (auto p = Plugin::create (bundle, info.id, createError))
                {
                    d.numInputs = (int) p->getMainInputChannels();
                    d.numOutputs = (int) p->getMainOutputChannels();
                }
                else
                {
                    d.numInputs = info.isInstrument() ? 0 : 2;
                    d.numOutputs = 2;
                }

                results.push_back (std::move (d));
            }

            return results;
        }

        std::unique_ptr<host::Plugin> create (const host::Description& desc, std::string& error) override
        {
            auto bundle = Bundle::open (host::pathFromUtf8 (desc.identifier), error);

            if (bundle == nullptr)
                return {};

            // Which plug-in in the file: by id, then by name (a file can hold many)
            const PluginInfo* match = nullptr;
            auto& plugins = bundle->getPlugins();

            for (auto& p : plugins)
                if (idHash (p.id) == desc.uniqueId)
                    match = &p;

            if (match == nullptr)
                for (auto& p : plugins)
                    if (p.name == desc.name)
                        match = &p;

            if (match == nullptr && plugins.size() == 1)
                match = &plugins.front();

            if (match == nullptr)
            {
                error = "it's no longer in " + host::utf8 (bundle->getPath().filename());
                return {};
            }

            return Plugin::create (bundle, match->id, error);
        }
    };
}

std::unique_ptr<host::Format> createFormat()
{
    return std::make_unique<ClapFormat>();
}

} // namespace elsewhere::clap
