// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"
#include "../host/HostFormat.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace elsewhere::engine::plugins
{
//==============================================================================
/**
    The plug-ins Elsewhere has found on this computer, in plain C++: what each is (from its
    scan), the ones whose scan failed, and what a scan needs to do.

    It's kept in the app's settings in the form it has always had there (a KNOWNPLUGINS element
    of PLUGIN entries, then BLACKLISTED ones for the failed), so the plug-ins already found are
    still there, and the order is kept as it's saved: when a project's plug-in could be more
    than one in the list, it's always the same one.
*/
struct Entry
{
    host::Description plugin;
    int64_t fileTime = 0;           // the plug-in's file's time when it was scanned (ms; 0 if it has no file)
    int64_t scanTime = 0;           // when it was scanned (ms)
    bool hasAra = false;

    bool operator== (const Entry&) const;
};

/** Whether two descriptions are the same plug-in: the same file (or id) and the same ids. */
bool samePlugin (const host::Description&, const host::Description&);

class List
{
public:
    const std::vector<Entry>& entries() const noexcept          { return list; }
    const std::vector<std::string>& failed() const noexcept     { return failedIds; }
    bool empty() const noexcept                                 { return list.empty() && failedIds.empty(); }

    /** Adds one, or updates it in place if it's there already; true if it's new. */
    bool add (Entry);

    /** Takes one out; false if it wasn't there. */
    bool remove (const host::Description&);

    /** Takes out every plug-in a file (or id) holds, in a format. */
    int removeAllFrom (const std::string& format, const std::string& identifier);

    /** A file (or id) whose scan failed, skipped by scans until it's tried again. */
    void setFailed (const std::string& identifier, bool failed);
    bool hasFailed (const std::string& identifier) const;

    /** Just the descriptions, in the list's order. */
    std::vector<host::Description> descriptions() const;

    /** The plug-ins in a file (or id), in a format. */
    std::vector<const Entry*> inFile (const std::string& format, const std::string& identifier) const;

    bool operator== (const List&) const = default;

    //==============================================================================
    /** Read from the form it's saved in; anything that isn't a plug-in is skipped. */
    static List fromSaved (const Node&);

    /** And written back. */
    std::unique_ptr<Node> toSaved() const;

    /** One entry as a PLUGIN element, and back (nothing if it isn't one). */
    static std::unique_ptr<Node> toSaved (const Entry&);
    static std::optional<Entry> entryFromSaved (const Node&);

private:
    std::vector<Entry> list;
    std::vector<std::string> failedIds;
};

//==============================================================================
/** What a scan of one format does, given the files (or ids) its folders hold now. */
struct ScanPlan
{
    std::vector<std::string> toScan;        // new, changed since they were scanned, or all if asked
    std::vector<std::string> upToDate;      // in the list as they are
    std::vector<std::string> skipped;       // failed before, and not being tried again
    std::vector<std::string> gone;          // in the list, but no longer there
};

struct ScanOptions
{
    bool rescanAll = false;         // scan every one again, not just new or changed ones
    bool retryFailed = false;       // try the ones that failed before
};

/** `fileTime` gives a file's time now (ms), for formats whose plug-ins are files; null for
    one whose plug-ins the system lists (Audio Units), which are scanned only when new. */
ScanPlan planScan (const List&, const std::string& format, const std::vector<std::string>& found,
                   const std::function<int64_t (const std::string&)>& fileTime, ScanOptions = {});

//==============================================================================
/** Instruments or effects for the add-device menu: grouped by maker (without one, "Unknown"),
    makers and names in the order people read them (case aside, numbers by value). */
struct MenuGroup
{
    std::string vendor;
    std::vector<const Entry*> plugins;
};

std::vector<MenuGroup> forMenu (const List&, bool instruments);

/** Text compared as people read it: case aside, and runs of digits by their value. */
int compareNatural (std::string_view, std::string_view);

} // namespace elsewhere::engine::plugins
