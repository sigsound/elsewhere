// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "HostPlugin.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace elsewhere::host
{
//==============================================================================
/** One plug-in a format found: what the plug-in list keeps about it. Identifiers, ids and
    categories are in the form Elsewhere's plug-in list and projects have always kept them, so a
    list or project made earlier finds the same plug-ins. */
struct Description
{
    std::string format;          // "CLAP", "VST3", "AudioUnit"
    std::string identifier;      // the plug-in's file (UTF-8), or an Audio Unit's "AudioUnit:..." id
    std::string name, descriptiveName, vendor, version, category;
    int32_t uniqueId = 0, deprecatedUid = 0;
    int numInputs = 0, numOutputs = 0;
    bool isInstrument = false, hasSharedContainer = false;
};

//==============================================================================
/** A plug-in format: where its plug-ins live, how to list what a file holds, and how to make one. */
class Format
{
public:
    virtual ~Format() = default;

    /** The name projects and the plug-in list use for the format. */
    virtual std::string getName() const = 0;

    /** False for formats whose plug-ins the system lists rather than folders (Audio Units). */
    virtual bool isFileBased() const                                            { return true; }

    /** The standard folders (UTF-8 paths) for this platform. */
    virtual std::vector<std::string> defaultSearchPaths() const = 0;

    /** Every plug-in identifier in the folders (or, for a format that isn't file based, the system's). */
    virtual std::vector<std::string> findPlugins (const std::vector<std::string>& folders, bool recursive) const = 0;

    virtual bool mightBePlugin (const std::string& identifier) const = 0;
    virtual bool exists (const std::string& identifier) const = 0;
    virtual std::string nameFromIdentifier (const std::string& identifier) const = 0;

    /** Loads the file (or component) and describes each plug-in in it. Main thread. Run it in a
        helper process: a plug-in that crashes while being scanned takes the process with it. */
    virtual std::vector<Description> scan (const std::string& identifier, std::string& error) = 0;

    /** Makes the plug-in the description names (matched by id, then by name). Main thread. */
    virtual std::unique_ptr<Plugin> create (const Description&, std::string& error) = 0;
};

//==============================================================================
// Paths and libraries, shared by the formats

namespace fs = std::filesystem;

std::string utf8 (const fs::path&);
fs::path pathFromUtf8 (std::string_view);

/** An environment variable (UTF-8), or empty. */
std::string environment (const char* name);

/** The folders in a PATH-style list (';' on Windows, ':' elsewhere). */
std::vector<fs::path> splitSearchPath (const std::string&);

bool hasExtension (const fs::path&, std::string_view lowerCaseExtension);

/** Everything with the extension in the folders. Bundles (folders with the extension) count as
    one plug-in and aren't searched inside. */
std::vector<fs::path> findWithExtension (const std::vector<fs::path>& folders, bool recursive, std::string_view lowerCaseExtension);

#if defined (_WIN32)
fs::path programFilesCommon();
fs::path localAppData();

/** The library inside a Windows plug-in bundle folder (Foo.ext/Contents/<arch>/Foo.ext), or the
    path itself for a single-file plug-in. Empty if a bundle has no library for this machine. */
fs::path windowsBundleLibrary (const fs::path&);
#endif

//==============================================================================
/** A plug-in's code, loaded. Each library is loaded once per process and stays loaded: unloading
    one while any of its threads or objects might still be alive is a common cause of crashes at
    quit, and loading is the slow part. */
class Library
{
public:
    /** Loads the library (a bundle on a Mac), or returns the one already loaded. Main thread. */
    static std::shared_ptr<Library> open (const fs::path&, std::string& error);
    ~Library();

    const fs::path& getPath() const         { return path; }
    void* symbol (const char* name) const;

    /** The CFBundleRef on a Mac, the HMODULE on Windows, the dlopen handle elsewhere. */
    void* native() const;

private:
    struct Impl;
    Library() = default;
    fs::path path;
    std::unique_ptr<Impl> impl;
};

} // namespace elsewhere::host
