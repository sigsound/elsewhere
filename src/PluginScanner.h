// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "KnownPlugins.h"

namespace elsewhere
{
//==============================================================================
/**
    Finding the plug-ins on this computer, safely.

    Each plug-in is scanned in a short-lived copy of Elsewhere
    (`Elsewhere --scan-plugin <format> <resultFile> <identifierFile>`; format is VST3, AudioUnit
    or CLAP), so one that crashes or hangs only takes that copy down: it's listed as failed,
    skipped by later scans until it's tried again, and Elsewhere carries on.

    A scan goes through each format's folders (or, for Audio Units, what the system lists),
    works out what to do from the list (engine/PluginList.h: new and changed ones scanned,
    the rest left, those no longer there taken out), and updates the list as it goes.
*/
namespace PluginScanner
{
    static constexpr const char* scanArg = "--scan-plugin";
    static constexpr int timeoutMs = 60000;

    /** Runs in the helper: scans one plug-in and writes what it holds to resultFile. */
    int runChildScan (const juce::StringArray& args);

    /** Scans one plug-in in a helper. Nothing when it failed; `hung` says if it didn't finish. */
    std::optional<std::vector<KnownPlugins::Entry>> scanOne (const juce::String& format, const juce::String& identifier,
                                                             bool& hung, const std::function<bool()>& shouldStop = {});

    /** The formats Elsewhere scans, in the order it scans them. */
    juce::StringArray formats();

    /** Whether a format's plug-ins are files in folders (Audio Units' aren't). */
    bool isFileBased (const juce::String& format);

    /** The folders a format's plug-ins are looked for in: as set, else the standard ones. */
    juce::StringArray foldersFor (const juce::String& format);
    void setFolders (const juce::String& format, const juce::StringArray&);
    juce::StringArray defaultFolders (const juce::String& format);

    /** What's there now: the files (or ids) a format's folders hold. */
    juce::StringArray findIn (const juce::String& format, const juce::StringArray& folders);

    //==============================================================================
    /** A scan, on its own thread, updating the list as it goes. */
    class Scan : private juce::Thread
    {
    public:
        struct Options
        {
            engine::plugins::ScanOptions plan;
            juce::StringArray formats;          // empty for all of them
            bool removeGone = true;             // take out ones no longer there
        };

        struct Progress
        {
            juce::String format, current;       // what's being scanned now
            int done = 0, total = 0;
            int added = 0, failed = 0, removed = 0;
            bool finished = false, cancelled = false;
        };

        /** `onProgress` is called on the message thread as it goes, and once when it's done. */
        Scan (Options, std::function<void (const Progress&)> onProgress);
        ~Scan() override;

        void start()        { startThread(); }
        void cancel()       { signalThreadShouldExit(); }
        bool isRunning() const      { return isThreadRunning(); }

    private:
        void run() override;
        void report (Progress);

        Options options;
        std::function<void (const Progress&)> onProgress;
        std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    };
}

} // namespace elsewhere
