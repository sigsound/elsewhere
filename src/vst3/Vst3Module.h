// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../host/HostFormat.h"

#include <pluginterfaces/base/ipluginbase.h>

#include <array>

namespace elsewhere::vst3
{
using ClassId = std::array<Steinberg::int8, 16>;

/** One plug-in in a .vst3, as its factory describes it. */
struct ClassInfo
{
    ClassId cid {};
    std::string name, vendor, version, subCategories;

    bool isInstrument() const       { return subCategories.find ("Instrument") != std::string::npos; }
};

//==============================================================================
/**
    A loaded .vst3: its plug-in factory and the plug-ins it holds.

    Each module is loaded and started once per process and then stays loaded, shared by every
    instance made from it (see host::Library).
*/
class Module
{
public:
    /** Loads the .vst3 at the path, or returns the one already loaded. Main thread. */
    static std::shared_ptr<Module> open (const std::filesystem::path&, std::string& error);

    const std::filesystem::path& getPath() const        { return path; }
    Steinberg::IPluginFactory* getFactory() const       { return factory; }
    const std::vector<ClassInfo>& getPlugins() const    { return plugins; }
    const std::string& getVendor() const                { return vendor; }

private:
    Module() = default;

    std::filesystem::path path;
    std::shared_ptr<host::Library> library;
    Steinberg::IPluginFactory* factory = nullptr;       // one reference, kept for the life of the process
    std::vector<ClassInfo> plugins;
    std::string vendor;
};

//==============================================================================
std::vector<std::filesystem::path> defaultSearchPaths();
bool looksLikePlugin (const std::filesystem::path&);

/** The numbers projects and the plug-in list know a VST3 plug-in by: a hash of its class id's four
    32-bit words, and the older hash of its raw bytes. */
int32_t uniqueIdFor (const ClassId&);
int32_t deprecatedUidFor (const ClassId&);

} // namespace elsewhere::vst3
