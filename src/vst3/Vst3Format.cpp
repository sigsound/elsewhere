// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Vst3Format.h"
#include "Vst3Plugin.h"

namespace elsewhere::vst3
{
namespace fs = std::filesystem;

namespace
{
    class Vst3Format final : public host::Format
    {
    public:
        std::string getName() const override    { return "VST3"; }

        std::vector<std::string> defaultSearchPaths() const override
        {
            std::vector<std::string> paths;

            for (auto& p : vst3::defaultSearchPaths())
                paths.push_back (host::utf8 (p));

            return paths;
        }

        std::vector<std::string> findPlugins (const std::vector<std::string>& folders, bool recursive) const override
        {
            std::vector<fs::path> paths;

            for (auto& f : folders)
                paths.push_back (host::pathFromUtf8 (f));

            std::vector<std::string> found;

            for (auto& p : host::findWithExtension (paths, recursive, ".vst3"))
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
            auto module = Module::open (host::pathFromUtf8 (identifier), error);

            if (module == nullptr)
                return results;

            // On Windows, JUCE's host names a bundled plug-in by the library inside the bundle
            // (Foo.vst3\Contents\x86_64-win\Foo.vst3): do the same, so plug-in lists and projects
            // saved with it find the same plug-ins here
            auto id = identifier;
           #if defined (_WIN32)
            if (auto library = host::windowsBundleLibrary (host::pathFromUtf8 (identifier)); ! library.empty())
                id = host::utf8 (library);
           #endif

            for (auto& info : module->getPlugins())
            {
                host::Description d;
                d.format = getName();
                d.identifier = id;
                d.name = d.descriptiveName = info.name;
                d.vendor = module->getVendor().empty() ? info.vendor : module->getVendor();
                d.version = info.version;
                d.category = info.subCategories;
                d.uniqueId = uniqueIdFor (info.cid);
                d.deprecatedUid = deprecatedUidFor (info.cid);
                d.isInstrument = info.isInstrument();

                // The channel counts come from the plug-in itself
                std::string createError;

                if (auto p = Plugin::create (module, info, createError))
                {
                    d.numInputs = (int) p->getMainInputChannels();
                    d.numOutputs = (int) p->getMainOutputChannels();
                }
                else
                {
                    if (module->getPlugins().size() == 1)
                    {
                        error = createError;
                        return {};
                    }

                    continue;
                }

                results.push_back (std::move (d));
            }

            if (results.empty() && error.empty())
                error = "it has no plug-ins in it";

            return results;
        }

        std::unique_ptr<host::Plugin> create (const host::Description& desc, std::string& error) override
        {
            auto module = Module::open (host::pathFromUtf8 (desc.identifier), error);

            if (module == nullptr)
                return {};

            // Which plug-in in the file: by id, then by name (a file can hold many)
            const ClassInfo* match = nullptr;
            auto& plugins = module->getPlugins();

            for (auto& p : plugins)
                if (match == nullptr && (uniqueIdFor (p.cid) == desc.uniqueId || deprecatedUidFor (p.cid) == desc.deprecatedUid))
                    match = &p;

            if (match == nullptr)
                for (auto& p : plugins)
                    if (match == nullptr && p.name == desc.name)
                        match = &p;

            if (match == nullptr && plugins.size() == 1)
                match = &plugins.front();

            if (match == nullptr)
            {
                error = "it's no longer in " + host::utf8 (module->getPath().filename());
                return {};
            }

            return Plugin::create (module, *match, error);
        }
    };
}

std::unique_ptr<host::Format> createFormat()
{
    return std::make_unique<Vst3Format>();
}

} // namespace elsewhere::vst3
