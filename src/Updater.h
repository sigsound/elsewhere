// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <JuceHeader.h>
#include <optional>

#if JUCE_MAC
 #include <unistd.h>
#endif

namespace elsewhere
{
//==============================================================================
/**
    Updating Elsewhere from inside it. Elsewhere looks for a newer release (on launch, at most once
    a day, and from Check for Updates…), and if there is one, offers to install it: it downloads
    that release's installer, checks it, installs it and starts the new version.

    Checks before anything is installed:
      - the download's SHA-256 matches the one GitHub lists for the release's file;
      - Mac: the new Elsewhere.app is signed by the same developer as the running one, and
        Gatekeeper accepts it (signed and notarised);
      - Windows: the installer's code signature is valid, once Elsewhere itself is signed (until
        Windows releases are code-signed, the checksum is the check).

    Mac: the new app is put beside the running one, and swapped in once Elsewhere quits (you're
    asked to save first; if you cancel, it's swapped in whenever you do quit). Windows: the
    installer runs silently after Elsewhere quits, in the place it was installed before, then
    starts Elsewhere again.

    Where it can't install itself (a build that isn't signed, a folder you can't write to, the
    portable Windows zip), it opens the release's page to download instead.
*/
namespace Updater
{
    inline constexpr const char* repository = "sigsound/elsewhere";

    struct Release
    {
        juce::String version, pageUrl, notes;
        juce::String assetName, assetUrl, sha256;
        juce::int64 assetSize = 0;
    };

    /** <0, 0 or >0 as a is older than, the same as, or newer than b ("0.25.1" vs "0.26.0"). */
    inline int compareVersions (const juce::String& a, const juce::String& b)
    {
        auto pa = juce::StringArray::fromTokens (a.trimCharactersAtStart ("vV"), ".", {});
        auto pb = juce::StringArray::fromTokens (b.trimCharactersAtStart ("vV"), ".", {});

        for (int i = 0; i < juce::jmax (pa.size(), pb.size()); ++i)
        {
            auto x = pa[i].getIntValue(), y = pb[i].getIntValue();

            if (x != y)
                return x < y ? -1 : 1;
        }

        return 0;
    }

    /** The file this computer installs from, out of a release's files. */
    inline bool isInstallerFor (const juce::String& name, const juce::String& version)
    {
       #if JUCE_MAC
        return name == "Elsewhere-" + version + ".dmg";
       #elif JUCE_WINDOWS
        return name == "Elsewhere-" + version + "-Windows-Setup.exe";
       #else
        juce::ignoreUnused (name, version);
        return false;
       #endif
    }

    /** Reads a release from GitHub's description of it (the releases API). */
    inline std::optional<Release> parseRelease (const juce::var& json)
    {
        Release r;
        r.version = json["tag_name"].toString().trimCharactersAtStart ("vV");
        r.pageUrl = json["html_url"].toString();
        r.notes = json["body"].toString();

        if (r.version.isEmpty() || (bool) json["draft"] || (bool) json["prerelease"])
            return {};

        if (auto* assets = json["assets"].getArray())
        {
            for (auto& a : *assets)
            {
                if (! isInstallerFor (a["name"].toString(), r.version))
                    continue;

                r.assetName = a["name"].toString();
                r.assetUrl = a["browser_download_url"].toString();
                r.assetSize = (juce::int64) a["size"];

                if (auto digest = a["digest"].toString(); digest.startsWith ("sha256:"))
                    r.sha256 = digest.fromFirstOccurrenceOf ("sha256:", false, false).toLowerCase();
            }
        }

        return r;
    }

    inline juce::URL::InputStreamOptions requestOptions (int* status)
    {
        return juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                .withExtraHeaders ("User-Agent: Elsewhere\r\nAccept: application/vnd.github+json")
                .withConnectionTimeoutMs (20000)
                .withNumRedirectsToFollow (5)
                .withStatusCode (status);
    }

    /** The latest release (blocking: call it off the message thread). */
    inline std::optional<Release> fetchLatest (juce::String& error)
    {
        int status = 0;
        auto url = juce::URL ("https://api.github.com/repos/" + juce::String (repository) + "/releases/latest");
        auto in = url.createInputStream (requestOptions (&status));

        if (in == nullptr || status != 200)
        {
            error = "Couldn't reach the Elsewhere releases (check your internet connection).";
            return {};
        }

        auto release = parseRelease (juce::JSON::parse (in->readEntireStreamAsString()));

        if (! release)
            error = "Couldn't read the latest Elsewhere release.";

        return release;
    }

    //==============================================================================
    /** Runs a command, giving back what it printed. */
    inline int run (const juce::StringArray& args, juce::String* output = nullptr, int timeoutMs = 120000)
    {
        juce::ChildProcess p;

        if (! p.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
            return -1;

        auto text = p.readAllProcessOutput();

        if (! p.waitForProcessToFinish (timeoutMs))
        {
            p.kill();
            return -1;
        }

        if (output != nullptr)
            *output = text;

        return (int) p.getExitCode();
    }

   #if JUCE_MAC
    /** The running Elsewhere.app. */
    inline juce::File runningApp()      { return juce::File::getSpecialLocation (juce::File::currentApplicationFile); }

    /** The developer an app is signed by (its Team ID), or empty if it isn't signed by one. */
    inline juce::String teamOf (const juce::File& app)
    {
        juce::String out;

        if (run ({ "/usr/bin/codesign", "-dv", "--verbose=2", app.getFullPathName() }, &out) != 0)
            return {};

        auto team = out.fromFirstOccurrenceOf ("TeamIdentifier=", false, false).upToFirstOccurrenceOf ("\n", false, false).trim();
        return team == "not set" ? juce::String() : team;
    }
   #elif JUCE_WINDOWS
    /** True if Elsewhere was installed by its installer (not run from the portable zip). */
    inline bool wasInstalled()
    {
        return juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("unins000.exe").existsAsFile();
    }

    bool hasValidSignature (const juce::File&);     // (Updater.cpp)
   #endif

    /** Why this copy of Elsewhere can't update itself, or empty if it can. */
    inline juce::String whyCantInstall()
    {
       #if JUCE_MAC
        auto app = runningApp();

        if (! app.hasFileExtension ("app"))
            return "This copy of Elsewhere isn't an app bundle.";
        if (teamOf (app).isEmpty())
            return "This copy of Elsewhere isn't signed by its developer (a build of your own, say), so it can't check that an update is genuine.";
        if (! app.getParentDirectory().hasWriteAccess())
            return "Elsewhere can't write to the folder it's in (" + app.getParentDirectory().getFullPathName() + ").";
        return {};
       #elif JUCE_WINDOWS
        return wasInstalled() ? juce::String() : juce::String ("This copy of Elsewhere wasn't installed by its installer (it's the portable version).");
       #else
        return "Updating isn't available on this system.";
       #endif
    }

    //==============================================================================
    /** Where downloads wait to be installed. */
    inline juce::File getDownloadsFolder()
    {
        return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Elsewhere Updates");
    }

    /** Downloads a release's installer and checks it (see the top). On a Mac, also puts the new
        app beside the running one (or in `stageIn`, for the self-test), ready to swap in.
        Calls `progress` with 0..1 as it goes; stops if `shouldStop` says so. Gives back the
        file to install from, or sets `error`. Blocking: run it on a thread of its own. */
    inline juce::File download (const Release& r, juce::String& error, std::function<void (double, const juce::String&)> progress,
                                std::function<bool()> shouldStop, juce::File stageIn = {})
    {
        if (r.assetUrl.isEmpty())  { error = "This release has no installer for this computer."; return {}; }
        if (r.sha256.isEmpty())    { error = "This release doesn't list a checksum for its installer, so it can't be checked."; return {}; }

        auto folder = getDownloadsFolder();
        folder.createDirectory();
        auto file = folder.getChildFile (r.assetName);
        file.deleteFile();

        {
            int status = 0;
            auto in = juce::URL (r.assetUrl).createInputStream (requestOptions (&status).withConnectionTimeoutMs (30000));
            juce::FileOutputStream out (file);

            if (in == nullptr || status != 200 || ! out.openedOk())
            {
                error = "Couldn't download " + r.assetName + ".";
                return {};
            }

            auto total = r.assetSize > 0 ? r.assetSize : in->getTotalLength();
            juce::HeapBlock<char> buffer (1 << 16);
            juce::int64 got = 0;

            for (;;)
            {
                if (shouldStop && shouldStop())
                {
                    out.flush();
                    file.deleteFile();
                    error = "Cancelled.";
                    return {};
                }

                auto n = in->read (buffer.get(), 1 << 16);

                if (n <= 0)
                    break;

                out.write (buffer.get(), (size_t) n);
                got += n;

                if (progress && total > 0)
                    progress (0.9 * (double) got / (double) total, "Downloading Elsewhere " + r.version
                                + juce::String::formatted (" (%.0f of %.0f MB)", (double) got / 1.0e6, (double) total / 1.0e6));
            }

            out.flush();

            if (r.assetSize > 0 && got != r.assetSize)
            {
                error = "The download of " + r.assetName + " didn't finish.";
                return {};
            }
        }

        if (progress)
            progress (0.92, "Checking the download");

        if (juce::SHA256 (file).toHexString().toLowerCase() != r.sha256)
        {
            file.deleteFile();
            error = "The download doesn't match the release (its checksum is different), so it wasn't installed.";
            return {};
        }

       #if JUCE_MAC
        // Out of the disk image, beside the running app (the same disk, so it can be swapped in)
        auto mount = folder.getChildFile ("mount");
        run ({ "/usr/bin/hdiutil", "detach", mount.getFullPathName(), "-force", "-quiet" });
        mount.createDirectory();

        if (run ({ "/usr/bin/hdiutil", "attach", file.getFullPathName(), "-nobrowse", "-readonly", "-noautoopen", "-mountpoint", mount.getFullPathName() }) != 0)
        {
            error = "Couldn't open " + r.assetName + ".";
            return {};
        }

        auto staged = (stageIn != juce::File() ? stageIn : runningApp().getParentDirectory()).getChildFile (".Elsewhere update.app");
        run ({ "/bin/rm", "-rf", staged.getFullPathName() });

        if (progress)
            progress (0.95, "Copying Elsewhere " + r.version);

        auto copied = run ({ "/usr/bin/ditto", mount.getChildFile ("Elsewhere.app").getFullPathName(), staged.getFullPathName() }) == 0;
        run ({ "/usr/bin/hdiutil", "detach", mount.getFullPathName(), "-quiet" });
        file.deleteFile();

        if (! copied)
        {
            error = "Couldn't copy the new Elsewhere out of " + r.assetName + ".";
            return {};
        }

        if (progress)
            progress (0.98, "Checking the new Elsewhere");

        juce::String why;
        auto ours = teamOf (runningApp());
        auto theirs = teamOf (staged);

        if (run ({ "/usr/bin/codesign", "--verify", "--deep", "--strict", staged.getFullPathName() }, &why) != 0)
            error = "The new Elsewhere's signature isn't valid, so it wasn't installed.";
        else if (theirs.isEmpty() || (ours.isNotEmpty() && theirs != ours))
            error = "The new Elsewhere isn't signed by the same developer, so it wasn't installed.";
        else if (run ({ "/usr/sbin/spctl", "--assess", "--type", "execute", staged.getFullPathName() }, &why) != 0)
            error = "macOS doesn't accept the new Elsewhere (it isn't notarised), so it wasn't installed.";

        if (error.isNotEmpty())
        {
            run ({ "/bin/rm", "-rf", staged.getFullPathName() });
            return {};
        }

        return staged;
       #elif JUCE_WINDOWS
        // A signed Elsewhere only installs a signed update. (Windows releases aren't code-signed yet:
        // until they are, the checksum from GitHub is the check.)
        if (hasValidSignature (juce::File::getSpecialLocation (juce::File::currentExecutableFile)) && ! hasValidSignature (file))
        {
            file.deleteFile();
            error = "The installer's signature isn't valid, so it wasn't run.";
            return {};
        }

        return file;
       #else
        juce::ignoreUnused (stageIn);
        error = "Updating isn't available on this system.";
        return {};
       #endif
    }

    /** Installs what download() gave back once Elsewhere has quit, then starts the new version.
        Call it, then quit. (The self-test swaps a stand-in app instead, once another process ends.) */
    inline bool installAfterQuitting (const juce::File& downloaded, juce::File app = {}, int waitForProcess = 0, bool startIt = true)
    {
       #if JUCE_MAC
        if (app == juce::File())
            app = runningApp();

        auto script = getDownloadsFolder().getChildFile ("install.sh");
        auto q = [] (const juce::File& f) { return f.getFullPathName().replace ("'", "'\\''").quoted ('\''); };

        script.replaceWithText ("#!/bin/sh\n"
                                "# Swaps in the new Elsewhere once this one has quit, then starts it\n"
                                "while kill -0 " + juce::String (waitForProcess > 0 ? waitForProcess : (int) getpid()) + " 2>/dev/null; do sleep 0.3; done\n"
                                "OLD=" + q (app.getSiblingFile (".Elsewhere old.app")) + "\n"
                                "rm -rf \"$OLD\"\n"
                                "mv " + q (app) + " \"$OLD\" && mv " + q (downloaded) + " " + q (app) + " && rm -rf \"$OLD\"\n"
                                "[ -d " + q (app) + " ] || mv \"$OLD\" " + q (app) + "\n"
                                + (startIt ? "open " + q (app) + "\n" : juce::String()),
                                false, false, "\n");      // (a shell script: no \r)

        juce::ChildProcess launcher;
        return launcher.start (juce::StringArray { "/bin/sh", "-c", "nohup /bin/sh " + q (script) + " >/dev/null 2>&1 &" })
                && launcher.waitForProcessToFinish (5000);
       #elif JUCE_WINDOWS
        juce::ignoreUnused (app, waitForProcess, startIt);
        // The installer waits for Elsewhere to close (it's told to close it if it hasn't), installs
        // where Elsewhere was installed before, then starts it again (scripts/windows/Elsewhere.iss)
        return downloaded.startAsProcess ("/SILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS");
       #else
        juce::ignoreUnused (downloaded, app, waitForProcess, startIt);
        return false;
       #endif
    }
}

} // namespace elsewhere
