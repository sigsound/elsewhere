// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Elsewhere's CLAP host core. Plain C++20 on the CLAP SDK: no JUCE or Tracktion types here, so it
// keeps working whatever audio engine sits above it (see src/clap/README.md).

#include <clap/clap.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace elsewhere::clap
{
//==============================================================================
/** What a bundle's factory says about one of its plug-ins (no instance needed). */
struct PluginInfo
{
    std::string id, name, vendor, version, description, url;
    std::vector<std::string> features;

    bool hasFeature (std::string_view feature) const;
    bool isInstrument() const   { return hasFeature (CLAP_PLUGIN_FEATURE_INSTRUMENT); }
    bool isNoteEffect() const   { return hasFeature (CLAP_PLUGIN_FEATURE_NOTE_EFFECT); }
};

//==============================================================================
/**
    A loaded .clap file: its entry point, plug-in factory and the plug-ins it holds.

    Each bundle is loaded and initialised once per process and then stays loaded, shared by every
    instance made from it. (Unloading a plug-in library while any of its threads or objects might
    still be alive is a common cause of crashes at quit, and loading is the slow part.)
*/
class Bundle
{
public:
    /** Loads the bundle at the given path, or returns the one already loaded. On failure returns
        nullptr and says why in `error`. Call on the main thread. */
    static std::shared_ptr<Bundle> open (const std::filesystem::path&, std::string& error);

    ~Bundle();

    const std::filesystem::path& getPath() const            { return path; }
    const std::vector<PluginInfo>& getPlugins() const       { return plugins; }
    const PluginInfo* findPlugin (std::string_view id) const;
    const clap_plugin_factory_t* getFactory() const         { return factory; }

private:
    struct Library;
    Bundle() = default;

    std::filesystem::path path;
    std::unique_ptr<Library> library;
    const clap_plugin_entry_t* entry = nullptr;
    const clap_plugin_factory_t* factory = nullptr;
    std::vector<PluginInfo> plugins;
};

//==============================================================================
/** The standard places CLAP plug-ins are installed on this platform, plus any in CLAP_PATH. */
std::vector<std::filesystem::path> defaultSearchPaths();

/** True if the path names something that could be a CLAP plug-in (a .clap file or bundle). */
bool looksLikePlugin (const std::filesystem::path&);

/** Every .clap in the given folders (a bundle's insides aren't searched). */
std::vector<std::filesystem::path> findPlugins (const std::vector<std::filesystem::path>& folders, bool recursive);

/** A stable 32-bit number for a plug-in id (hosts that index plug-ins by number use it). Never 0. */
int32_t idHash (std::string_view pluginId);

//==============================================================================
/** Which thread is the main (UI) thread. The host calls markMainThread() once, on that thread,
    before loading any plug-in. */
void markMainThread();
bool isMainThread();

} // namespace elsewhere::clap
