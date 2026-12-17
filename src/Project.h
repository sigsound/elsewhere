// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "LegacyNames.h"
#include "OldEffects.h"
#include "ImportedFeatures.h"
#include "History.h"
#include "HiddenFiles.h"
#include "engine/adapters/AutomationWriting.h"
#include "engine/adapters/EditHistory.h"
#include "engine/adapters/EditItemIds.h"
#include "engine/adapters/SongFile.h"
#include "engine/adapters/SongState.h"
#include "engine/adapters/MackieSurface.h"
#include "engine/adapters/OwnEngine.h"
#include "io/adapters/DeviceLayer.h"
#include "HostedFormat.h"

namespace elsewhere
{
//==============================================================================
/**
    An Elsewhere project is a self-contained folder, so it can live in Dropbox / iCloud Drive
    and be shared as-is:

        My Song Project/
            My Song.elsewhere          <- the arrangement (Tracktion Edit XML)
            Samples/Imported/       <- audio dragged in is copied here
            Samples/Recorded/       <- new recordings land here
            .My Song.history        <- every saved version, compressed (Version History)
            .elsewhere-locks/       <- who currently has the project open (a file per computer)
            Collab/                 <- a shared project's change logs and snapshots

    Everything but the project file and Samples is hidden: it's bookkeeping. Each computer only
    ever writes files of its own (or, for the project file and its history in a shared project,
    one person at a time), so a sync service never has two versions of one file to keep.

    All audio references inside the .elsewhere file are relative, so the folder can be
    moved between machines without breaking.
*/
class Project
{
public:
    static constexpr const char* fileExtension = ".elsewhere";
    static constexpr const char* lockFileName  = ".elsewhere-lock";      // versions before 0.25.2: one file for everyone
    static constexpr const char* lockFolderName = ".elsewhere-locks";
    static constexpr int lockStaleMinutes = 3;

    //==============================================================================
    static juce::File getDefaultProjectsFolder()
    {
        auto music = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
        return Legacy::preferExisting (music.getChildFile ("Elsewhere Projects"), music.getChildFile ("Tandem Projects"));
    }

    /** Creates the folder layout for a new project and returns the edit file inside it. */
    static juce::File createProjectFolder (juce::File parentDir, const juce::String& name)
    {
        auto folder = parentDir.getNonexistentChildFile (name + " Project", {}, false);
        folder.createDirectory();
        auto editFile = folder.getChildFile (juce::File::createLegalFileName (name) + fileExtension);
        createSubfolders (folder);
        return editFile;
    }

    static void createSubfolders (const juce::File& folder)
    {
        folder.getChildFile ("Samples/Imported").createDirectory();
        folder.getChildFile ("Samples/Recorded").createDirectory();
        folder.getChildFile ("Samples/Somewhere").createDirectory();   // samples sent from Somewhere (iPhone)
    }

    //==============================================================================
    /** With recover, opens the unsaved changes kept from a session that didn't close properly
        (see hasRecovery) in place of the saved file. */
    Project (te::Engine& e, const juce::File& file, bool recover = false) : engine (e), editFile (file)
    {
        createSubfolders (getFolder());
        History::importBackups (editFile);     // projects from before the history file

        // Shared projects may have fresher (or intact) per-user snapshots than the main file
        auto source = chooseFileToLoad (editFile);
        auto recovery = getRecoveryFile (engine, editFile);

        if (recover && isReadable (recovery))
        {
            source = recovery;
            openedFromRecovery = true;
        }
        else
        {
            // Left by a session that didn't close properly: kept until the question is answered
            recoveryPending = recovery.existsAsFile();
        }

        if (source.existsAsFile())
            edit = loadEdit (engine, source, &quietTracks, &importedNotes);

        if (edit == nullptr)
        {
            // A file is there but can't be read (damaged, or half synced). Showing an empty
            // project is all that's left, and it must never be saved over what's on disk
            unreadable = editFile.existsAsFile();
            edit = te::createEmptyEdit (engine, editFile);
        }

        // The song as the engine holds it, held as long as the project is open (made as the
        // edit's devices were, or now)
        song = engine::songMirrorOf (*edit);

        usePathsBeside (*edit, editFile);
        edit->playInStopEnabled = true;

        // Master bus gets a meter so the UI can show output levels
        edit->ensureMasterTrack();
        bool hasMasterMeter = false;

        for (auto p : edit->getMasterPluginList())
            hasMasterMeter = hasMasterMeter || dynamic_cast<te::LevelMeterPlugin*> (p) != nullptr;

        if (! hasMasterMeter)
            if (auto meter = edit->getPluginCache().createNewPlugin (te::LevelMeterPlugin::xmlTypeName, {}))
                engine::edits::insertDevice (edit->getMasterPluginList(), meter, -1, nullptr);

        // Automation arm starts off: nothing records until you ask it to
        edit->getAutomationRecordManager().setWritingAutomation (false);

        edit->getUndoManager().clearUndoHistory();

        // Undo and redo kept by the engine while it's on, and new items' ids handed out by it
        if (engine::isOwn())
        {
            history = std::make_unique<engine::EditHistory> (*edit);
            itemIds = std::make_unique<engine::EditItemIds> (*edit, history->tree());
            automationWriter = std::make_unique<engine::AutomationWriter> (*edit);
        }

        acquireLock();

        if (openedFromRecovery)
            edit->markAsChanged();   // not on disk until it's saved

        changes = std::make_unique<ChangeWatcher> (edit->state);

        // Write new projects to disk straight away so audio paths are always stored
        // the same way ("Samples/...", relative to the project folder)
        if (! editFile.existsAsFile())
            engine::SongFile::save (*edit, editFile, true);
    }

    ~Project()
    {
        // Closed properly: whatever wasn't saved was left unsaved on purpose
        if (! recoveryPending)
            getRecoveryFile (engine, editFile).deleteFile();

        releaseLock();
    }

    //==============================================================================
    // Recovery: while a project has unsaved changes a copy of it is kept outside the project
    // folder (so it's this computer's alone, and nothing extra syncs), written every so often
    // and deleted when the project is saved or closed. One that's still there on opening
    // means Elsewhere didn't close properly.

    static juce::File getRecoveryFile (te::Engine& engine, const juce::File& editFile)
    {
        auto id = juce::String::toHexString (editFile.getFullPathName().hashCode64());
        // In the app's settings folder; a test's own engine (made with no app around it) keeps
        // them in its own
        const auto folder = Settings::current() != nullptr ? Settings::folder()
                                                           : engine.getPropertyStorage().getAppPrefsFolder();
        return folder.getChildFile ("Recovery")
                 .getChildFile (editFile.getFileNameWithoutExtension() + " " + id + fileExtension);
    }

    /** True if the file holds a project (and isn't cut short or half synced). */
    static bool isReadable (const juce::File& f)
    {
        return engine::SongFile::isSong (f);
    }

    /** True if the project file is there but nothing in it (or its shared snapshots) can be read. */
    static bool isDamaged (const juce::File& editFile)
    {
        return editFile.existsAsFile() && ! chooseFileToLoad (editFile).existsAsFile();
    }

    /** When unsaved changes from a session that didn't close properly are waiting, the time
        they were last written. */
    static std::optional<juce::Time> getRecoveryTime (te::Engine& engine, const juce::File& editFile)
    {
        auto f = getRecoveryFile (engine, editFile);

        if (! isReadable (f))
            return std::nullopt;

        return f.getLastModificationTime();
    }

    /** True while an earlier session's unsaved changes are waiting for an answer. */
    bool hasRecoveryPending() const     { return recoveryPending; }

    /** Opened as an empty project because the file couldn't be read: it won't save. */
    bool isUnreadable() const           { return unreadable; }

    /** Tracks that played through a Sampler, which was removed as the project opened. */
    const juce::StringArray& getQuietTracks() const     { return quietTracks; }
    const juce::StringArray& getImportedNotes() const   { return importedNotes; }

    /** The answer was "open the last saved one": the unsaved changes go into the history, where
        Version History finds them, and this session keeps its own recovery copy from now on. */
    void setRecoveryAside()
    {
        if (! recoveryPending)
            return;

        auto f = getRecoveryFile (engine, editFile);
        History::addFile (editFile, f, History::Kind::unsaved, f.getLastModificationTime());
        f.deleteFile();

        recoveryPending = false;
    }

    /** Call regularly: writes the recovery copy when there are unsaved changes it doesn't have yet.
        Returns true if it wrote one. */
    bool updateRecovery()
    {
        if (recoveryPending || unreadable || changes == nullptr || ! changes->changed
             || ! edit->hasChangedSinceSaved() || edit->isSaveInhibited())
            return false;

        // (devices and plug-ins put their settings into the project first)
        if (! engine::SongFile::write (*edit, getRecoveryFile (engine, editFile)))
            return false;

        changes->changed = false;
        return true;
    }

    /** For a damaged project file: puts the newest saved version that can be read in its place,
        keeping the damaged file in the history. Returns when that version was saved. */
    static std::optional<juce::Time> restoreLatestBackup (const juce::File& editFile)
    {
        auto list = History::read (editFile);

        for (int i = list.size(); --i >= 0;)
        {
            // Saved versions only: changes that were set aside unsaved stay in Version History
            auto& c = list.getReference (i);

            if (c.kind != History::Kind::saved)
                continue;

            auto content = History::load (c);

            if (! engine::SongFile::read (content).isValid())
                continue;

            if (editFile.existsAsFile() && ! History::addFile (editFile, editFile, History::Kind::damaged))
                return std::nullopt;

            juce::TemporaryFile temp (editFile);

            if (! temp.getFile().replaceWithData (content.getData(), content.getSize()) || ! temp.overwriteTargetFileWithTemporary())
                return std::nullopt;

            return c.time;
        }

        return std::nullopt;
    }

    te::Edit& getEdit()                 { return *edit; }

    bool nameImportsByContent = false;

    /** Short fingerprint of a file's contents (64-bit FNV-1a), used in shared-project file names. */
    static juce::String hashFileContents (const juce::File& f)
    {
        juce::FileInputStream in (f);
        juce::uint64 h = 14695981039346656037ull;
        juce::HeapBlock<char> buffer (65536);

        while (in.openedOk() && ! in.isExhausted())
        {
            auto n = in.read (buffer, 65536);

            for (int i = 0; i < n; ++i)
                h = (h ^ (juce::uint8) buffer[i]) * 1099511628211ull;
        }

        return juce::String::toHexString ((juce::int64) h).paddedLeft ('0', 16).substring (0, 10);
    }

    /** Quick check of a project file's collaboration flag, without loading it. */
    static bool isSharedProjectFile (const juce::File& f)
    {
        juce::FileInputStream in (f);
        auto head = in.openedOk() ? in.readString().substring (0, 2000) : juce::String();
        return head.contains ("elsewhereCollab=\"1\"") || head.contains ("tandemCollab=\"1\"");
    }
    juce::File getEditFile() const      { return editFile; }
    juce::File getFolder() const        { return editFile.getParentDirectory(); }
    juce::String getName() const        { return editFile.getFileNameWithoutExtension(); }

    bool hasChangedSinceSaved() const   { return edit->hasChangedSinceSaved(); }

    //==============================================================================
    /** Called just before saving (the collaboration session flushes its changes here). */
    std::function<void()> beforeSave;

    /** Called after saving (the collaboration session writes its own snapshot here). */
    std::function<void()> afterSave;

    /**
        Picks what to load for a project. Normally the main file, but in a shared project each
        collaborator also keeps a snapshot in Collab/snapshots/, since two people saving the main
        file at once can leave a conflicted or damaged copy. The intact file that has the most
        collaboration changes applied wins; the rest are replayed from the change logs.
    */
    static juce::File chooseFileToLoad (const juce::File& editFile)
    {
        juce::Array<juce::File> candidates { editFile };
        candidates.addArray (editFile.getParentDirectory().getChildFile ("Collab/snapshots")
                               .findChildFiles (juce::File::findFiles, false, "*" + editFile.getFileExtension()));

        juce::File best;
        juce::int64 bestScore = -1;

        for (auto f : candidates)
        {
            if (! f.existsAsFile())
                continue;

            auto xml = juce::XmlDocument::parse (f);

            if (xml == nullptr || ! xml->hasTagName ("EDIT"))
                continue;   // damaged or half-synced

            juce::int64 score = 0;

            if (auto* clock = juce::JSON::parse (Legacy::getAttribute (*xml, "elsewhereCollabClock")).getDynamicObject())
                for (auto& p : clock->getProperties())
                    score += (juce::int64) p.value;

            // Prefer the main file when it's just as up to date
            if (score > bestScore || (score == bestScore && f == editFile))
            {
                best = f;
                bestScore = score;
            }
        }

        return best;
    }

    /** Audio someone sent straight over the connection (Live asks for what clips are waiting
        for), kept here, outside the project folder, until the sync service brings the project's
        own copy. In the project folder it could meet that copy halfway down and leave the sync
        service two versions of one file. Only this computer reads it. */
    static juce::File getArrivedFolder (const juce::File& editFile)
    {
        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
       #if JUCE_MAC
        base = base.getChildFile ("Application Support/Elsewhere/Arrived");
       #else
        base = base.getChildFile ("Elsewhere/Arrived");
       #endif
        return base.getChildFile (juce::String::toHexString (editFile.getParentDirectory().getFullPathName().hashCode64()));
    }

    /** Points the edit's relative audio paths at the project folder `file` is in. */
    static void usePathsBeside (te::Edit& edit, const juce::File& file)
    {
        edit.alwaysUseRelativePaths = true;
        edit.editFileRetriever = [f = file] { return f; };
        edit.filePathResolver = [f = file, arrivedFolder = getArrivedFolder (file)] (const juce::String& path) -> juce::File
        {
            if (juce::File::isAbsolutePath (path))
                return juce::File (path);

            // The engine writes paths relative to the edit file via File::getRelativePathFrom,
            // which gives "Samples/x.wav" if the edit file exists on disk but "../Samples/x.wav"
            // if it doesn't yet. Accept both forms.
            auto fromFolder = f.getParentDirectory().getChildFile (path);
            auto fromFile = f.getChildFile (path);
            auto inProject = fromFolder.exists() || ! fromFile.exists() ? fromFolder : fromFile;

            // A copy that came over the connection, while the project's own is missing or
            // still arriving
            auto relative = path.replaceCharacter ('\\', '/');
            while (relative.startsWith ("../"))
                relative = relative.substring (3);

            auto arrived = arrivedFolder.getChildFile (relative);

            if (arrived.existsAsFile() && (! inProject.existsAsFile() || inProject.getSize() != arrived.getSize()))
                return arrived;

            return inProject;
        };
    }

    /** Opens a project's saved arrangement on its own, to render it: no lock, no backups,
        nothing written. Null if it can't be read. */
    static std::unique_ptr<te::Edit> openForRendering (te::Engine& engine, const juce::File& file)
    {
        auto source = chooseFileToLoad (file);

        if (! isReadable (source))
            return {};

        auto edit = loadEdit (engine, source);

        if (edit != nullptr)
        {
            usePathsBeside (*edit, file);
            edit->ensureMasterTrack();
        }

        return edit;
    }

    /** Loads an edit file, translating names saved before the rename (as it's read) and
        effects from before Elsewhere had its own (see OldEffects.h), and what another app could
        make that Elsewhere can't (see ImportedFeatures.h). Tracks that went quiet because their
        Sampler was removed are added to quietTracks, and what plays differently now to
        importedNotes, if given. */
    static std::unique_ptr<te::Edit> loadEdit (te::Engine& engine, const juce::File& file, juce::StringArray* quietTracks = nullptr,
                                               juce::StringArray* importedNotes = nullptr)
    {
        auto state = engine::SongFile::read (file);

        if (! state.isValid())
            return {};

        auto report = OldEffects::upgrade (state);

        if (quietTracks != nullptr)
            quietTracks->addArray (report.quietTracks);

        ImportedFeatures::Report imported;
        ImportedFeatures::upgrade (state, imported);
        ImportedFeatures::fixKeyFollowingClips (state);

        auto edit = te::Edit::createEdit ({ engine, state, te::ProjectItemID::createNewID (te::ProjectID{}),
                                            te::Edit::forEditing, nullptr, te::Edit::getDefaultNumUndoLevels(),
                                            [file] { return file; }, {} });

        if (importedNotes != nullptr)
            importedNotes->addArray (imported.notes);

        return edit;
    }

    /** Who saved, recorded in the file for Version History. */
    juce::String savedByName;

    /** Returns whether the project was written. warnOfFailure shows the engine's own message
        when it wasn't; pass false to show your own. */
    /** In a shared project, whether we're the one who writes the project file and its history
        right now (see MainComponent). Everyone else's saves go to their own snapshot. */
    std::function<bool()> mayWriteMainFile;

    bool save (bool warnOfFailure = true)
    {
        if (unreadable)
            return false;   // what's on disk may be the only copy of the real project

        if (beforeSave)
            beforeSave();

        if (mayWriteMainFile && ! mayWriteMainFile())
        {
            // Our snapshot (afterSave) and the change logs hold everything: someone else keeps
            // the project file, so the sync service never sees two versions of it
            if (afterSave)
                afterSave();

            edit->resetChangedStatus();

            if (changes != nullptr)
                changes->changed = false;

            if (! recoveryPending)
                getRecoveryFile (engine, editFile).deleteFile();

            lastSaveTime = juce::Time::getCurrentTime();
            return true;
        }

        if (savedByName.isNotEmpty())
            engine::edits::setProperty (*edit, edit->state, "elsewhereSavedBy", savedByName, false);

        // Someone else's save (a synced folder), or one from before the history held the latest
        // save: keep it before it's replaced
        if (editFile.getLastModificationTime() != backedUpModTime && ! isInHistory())
            addToHistory();

        auto ok = engine::SongFile::save (*edit, editFile, warnOfFailure);

        if (afterSave)
            afterSave();

        if (ok)
        {
            // The history always holds what was last saved, so a project file that gets damaged
            // loses nothing
            addToHistory();

            if (! recoveryPending)
                getRecoveryFile (engine, editFile).deleteFile();

            if (changes != nullptr)
                changes->changed = false;
        }

        hideBookkeeping();      // a new history file, or the Collab folder of a newly shared project
        lastSaveTime = juce::Time::getCurrentTime();
        return ok;
    }

    /** Copies the whole project folder (with all its audio) to a new location. Audio from outside
        the folder should be collected into it first (ProjectAudio::collectExternal), or its paths
        break in the copy. */
    std::optional<juce::File> saveCopyAs (juce::File newParentDir, const juce::String& newName)
    {
        save();

        // Saving "Song" from inside "Song Project/" would nest a new "Song Project/" inside it
        if (newParentDir.getFileName() == newName + " Project")
            newParentDir = newParentDir.getParentDirectory();

        auto newEditFile = createProjectFolder (newParentDir, newName);
        auto newFolder = newEditFile.getParentDirectory();

        // All the audio: recordings, imports, Somewhere takes, bounces...
        getFolder().getChildFile ("Samples").copyDirectoryTo (newFolder.getChildFile ("Samples"));

        if (! editFile.copyFileTo (newEditFile))
            return std::nullopt;

        return newEditFile;
    }

    //==============================================================================
    /** Copies an external audio file into the project so the project stays self-contained. */
    juce::File importAudioFile (const juce::File& source, const juce::String& subfolder = {})
    {
        if (source.isAChildOf (getFolder()))
            return source;

        auto importDir = getFolder().getChildFile ("Samples/Imported");
        if (subfolder.isNotEmpty())
            importDir = importDir.getChildFile (juce::File::createLegalFileName (subfolder));
        importDir.createDirectory();
        auto dest = importDir.getChildFile (source.getFileName());

        // Shared projects: name files by content, so two people importing different files
        // with the same name at the same time can't overwrite each other (and identical
        // files are only stored once)
        if (nameImportsByContent)
        {
            auto hash = hashFileContents (source);
            dest = importDir.getChildFile (source.getFileNameWithoutExtension() + "-" + hash + source.getFileExtension());

            if (! dest.existsAsFile())
                source.copyFileTo (dest);

            return dest;
        }

        // Same name but different content -> keep both
        if (dest.existsAsFile() && dest.getSize() != source.getSize())
            dest = importDir.getNonexistentChildFile (source.getFileNameWithoutExtension(), source.getFileExtension(), false);

        if (! dest.existsAsFile())
            source.copyFileTo (dest);

        return dest;
    }

    //==============================================================================
    // Collaboration lock: tells a friend sharing the Dropbox folder that someone has it open.
    struct LockInfo
    {
        juce::String user, machine;
        juce::Time heartbeat;
        bool isOurs = false;
    };

    std::optional<LockInfo> getForeignLock() const    { return readForeignLock (getFolder()); }

    /** Clears up after a sync service. When two computers wrote the same file at once, it kept
        both, the second under a new name ("New Song-Nick's iMac-2.elsewhere", "X (Someone's
        conflicted copy).elsewhere"). Copies of the project file go into Version History, so
        nothing in them is lost, and copies of the old lock file are deleted. Then the
        bookkeeping is hidden. Returns how many project file copies went into the history. */
    int tidyAfterSync()
    {
        auto folder = getFolder();
        auto stem = editFile.getFileNameWithoutExtension();
        int filed = 0;

        for (auto& f : folder.findChildFiles (juce::File::findFiles, false, "*", juce::File::FollowSymlinks::no))
        {
            auto name = f.getFileName();

            // The lock file's copies ("-DESKTOP-2.elsewhere-lock") and, once nobody's
            // using it, the old shared lock itself
            if (name.endsWith (".elsewhere-lock") && (name != lockFileName || readLegacyLockIsStale (folder)))
            {
                f.deleteFile();
                continue;
            }

            if (f == editFile || ! f.hasFileExtension (fileExtension))
                continue;

            auto base = f.getFileNameWithoutExtension();
            bool isCopy = base.startsWith (stem + "-") || base.startsWith (stem + " (") || base.containsIgnoreCase ("conflict");

            if (! isCopy)
                continue;

            juce::MemoryBlock content;
            auto xml = juce::XmlDocument::parse (f);

            if (xml == nullptr || ! xml->hasTagName ("EDIT") || ! f.loadFileAsData (content))
                continue;   // not a project file, or still arriving: leave it

            if (History::add (editFile, content, History::Kind::saved, f.getLastModificationTime(), "Copy kept by the sync service"))
            {
                f.deleteFile();
                ++filed;
            }
        }

        // Audio that came over the connection, once the project's own copy is here (or after a
        // month: it's only ever a stand-in)
        auto arrived = getArrivedFolder (editFile);

        for (auto& f : arrived.findChildFiles (juce::File::findFiles, true, "*", juce::File::FollowSymlinks::no))
        {
            auto own = folder.getChildFile (f.getRelativePathFrom (arrived));

            if ((own.existsAsFile() && own.getSize() == f.getSize())
                 || juce::Time::getCurrentTime() - f.getLastModificationTime() > juce::RelativeTime::days (30))
                f.deleteFile();
        }

        hideBookkeeping();
        return filed;
    }

    /** Hides what isn't the project file or its audio (see HiddenFiles). */
    void hideBookkeeping()
    {
        auto folder = getFolder();

        for (auto name : { "Collab", lockFolderName })
            HiddenFiles::hide (folder.getChildFile (name));

        for (auto& f : folder.findChildFiles (juce::File::findFiles | juce::File::findDirectories, false, ".*", juce::File::FollowSymlinks::no))
            HiddenFiles::hide (f);
    }

    /** Returns details of someone else's recent lock on a project folder, if there is one. */
    static std::optional<LockInfo> readForeignLock (const juce::File& folder)
    {
        auto others = readForeignLocks (folder);
        return others.empty() ? std::nullopt : std::optional<LockInfo> (others.front());
    }

    /** Everyone else who has the project open. The lock file names whoever wrote it last and,
        under "others", everyone that writer could see, so two machines taking turns to write it
        don't hide each other (versions before this only wrote, and only read, the first). */
    static std::vector<LockInfo> readForeignLocks (const juce::File& folder)
    {
        std::vector<LockInfo> result;
        auto f = folder.getChildFile (lockFileName);
        auto json = f.existsAsFile() ? juce::JSON::parse (f.loadFileAsString()) : juce::var();

        auto add = [&result] (const juce::var& entry)
        {
            LockInfo info;
            info.user = entry["user"].toString();
            info.machine = entry["machine"].toString();
            info.heartbeat = juce::Time ((juce::int64) entry["heartbeat"]);
            info.isOurs = info.machine == juce::SystemStats::getComputerName()
                            && info.user == juce::SystemStats::getFullUserName();

            if (info.isOurs || info.machine.isEmpty()
                 || juce::Time::getCurrentTime() - info.heartbeat > juce::RelativeTime::minutes (lockStaleMinutes))
                return;

            for (auto& existing : result)
                if (existing.machine == info.machine && existing.user == info.user)
                    return;

            result.push_back (info);
        };

        if (json.isObject())
            add (json);

        if (auto* others = json["others"].getArray())
            for (auto& o : *others)
                add (o);

        // A file per computer (0.25.2 and later)
        for (auto& each : folder.getChildFile (lockFolderName).findChildFiles (juce::File::findFiles, false, "*.json", juce::File::FollowSymlinks::no))
            if (auto entry = juce::JSON::parse (each.loadFileAsString()); entry.isObject())
                add (entry);

        return result;
    }

    /** True if nobody has written the old shared lock file for a while (versions before 0.25.2). */
    static bool readLegacyLockIsStale (const juce::File& folder)
    {
        auto json = juce::JSON::parse (folder.getChildFile (lockFileName).loadFileAsString());
        return juce::Time::getCurrentTime() - juce::Time ((juce::int64) json["heartbeat"]) > juce::RelativeTime::minutes (lockStaleMinutes);
    }

    void refreshLock()          { writeLock(); }

private:
    te::Engine& engine;
    juce::File editFile;
    std::unique_ptr<te::Edit> edit;
    std::shared_ptr<engine::ValueTreeMirror> song;  // the song's tree, for as long as it's open (songMirrorOf)
    std::unique_ptr<engine::EditHistory> history;   // (goes before the edit)
    std::unique_ptr<engine::EditItemIds> itemIds;   // (goes before the history)
    std::unique_ptr<engine::AutomationWriter> automationWriter;    // (goes before the edit, writing to it)
    juce::Time lastSaveTime;
    bool recoveryPending = false, openedFromRecovery = false, unreadable = false;
    juce::StringArray quietTracks, importedNotes;
    juce::Time backedUpModTime;     // the project file as it was when it last went into the history

    /** Notes that something in the project changed, so the recovery copy is only rewritten
        when there's something new to keep. */
    struct ChangeWatcher : private juce::ValueTree::Listener
    {
        explicit ChangeWatcher (const juce::ValueTree& v) : state (v)     { state.addListener (this); }
        ~ChangeWatcher() override                                         { state.removeListener (this); }

        bool changed = false;

    private:
        juce::ValueTree state;

        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override   { changed = true; }
        void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override               { changed = true; }
        void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override        { changed = true; }
        void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override                { changed = true; }
    };

    std::unique_ptr<ChangeWatcher> changes;

    /** True if the history already holds exactly what's in the project file (as it does when
        the last session's final save is being opened again). */
    bool isInHistory() const
    {
        juce::MemoryBlock content;
        return editFile.loadFileAsData (content) && History::contains (editFile, History::hashOf (content.getData(), content.getSize()));
    }

    /** Adds what's in the project file to the history, as a saved version. */
    void addToHistory()
    {
        juce::MemoryBlock content;

        if (! editFile.loadFileAsData (content))
            return;

        // Saving with nothing changed adds nothing
        if (! History::isLatest (editFile, content))
            History::add (editFile, content, History::Kind::saved);

        backedUpModTime = editFile.getLastModificationTime();
    }

    void writeLock()
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("user", juce::SystemStats::getFullUserName());
        o->setProperty ("machine", juce::SystemStats::getComputerName());
        o->setProperty ("heartbeat", juce::Time::getCurrentTime().toMilliseconds());
        o->setProperty ("app", juce::String ("Elsewhere ") + ELSEWHERE_VERSION);

        // Our own file: nobody else ever writes it, so a sync service has nothing to reconcile
        auto lockFolder = getFolder().getChildFile (lockFolderName);
        lockFolder.createDirectory();
        HiddenFiles::hide (lockFolder);
        ownLockFile().replaceWithText (juce::JSON::toString (juce::var (o.get())));
    }

    juce::File ownLockFile() const
    {
        auto who = juce::SystemStats::getComputerName() + "/" + juce::SystemStats::getFullUserName();
        return getFolder().getChildFile (lockFolderName).getChildFile (juce::String::toHexString (who.hashCode64()) + ".json");
    }

    void acquireLock()      { writeLock(); }

    void releaseLock()      { ownLockFile().deleteFile(); }
};

//==============================================================================
/** Engine-wide behaviour tweaks: where recordings go, etc. */
class ElsewhereEngineBehaviour : public te::EngineBehaviour
{
public:
    /** Launching with --no-audio skips opening the audio device (for testing, or when CoreAudio is misbehaving). */
    explicit ElsewhereEngineBehaviour (bool openAudioDevice = true) : openAudio (openAudioDevice) {}

    bool autoInitialiseDeviceManager() override     { return openAudio; }

    /** Audio and MIDI come from Elsewhere's own device layer (src/io), unless this is a build
        or launch that asks for JUCE's (see DeviceLayer::isOwn). */
    bool addSystemAudioIODeviceTypes() override     { return ! DeviceLayer::isOwn(); }

    void createAudioIODeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types) override
    {
        if (DeviceLayer::isOwn())
            DeviceLayer::addAudioDeviceTypes (types);
    }

    MidiPortProvider* getMidiPortProvider() override    { return DeviceLayer::isOwn() ? &DeviceLayer::midiPorts() : nullptr; }

    /** VST3 and Audio Units through Elsewhere's own hosts (unless PluginFormats::ownHosts() says
        otherwise), and CLAP. */
    void addPluginFormats (juce::AudioPluginFormatManager& m) override     { PluginFormats::addTo (m); }

    /** Added to recording file names so collaborators' takes never clash. */
    static juce::String& recordingTag()     { static juce::String tag; return tag; }

    juce::String getDefaultAudioRecordingFilePattern() override
    {
        auto tag = recordingTag();
        return "%projectdir%/Samples/Recorded/%track%_Take_%take%" + (tag.isNotEmpty() ? "_" + tag : juce::String());
    }

    bool autoAddClipEdgeFades() override    { return true; }

    /** Mackie Control, the protocol most fader surfaces speak (set up in Sync & Control Surfaces):
        the engine's own surface (engine/adapters/MackieSurface.h), or Tracktion's with its engine
        or JUCE's devices. */
    ControlSurfaces getDesiredControlSurfaces() override
    {
        ControlSurfaces c;
        c.mackieMCU = ! engine::mackie::isOwn();
        c.mackieC4 = c.iconProG2 = c.tranzport = c.alphaTrack = c.remoteSL = c.remoteSLCompact = c.automap = false;
        return c;
    }

    /** Elsewhere's own plugins: its devices, the live-session tap, and the engine's volume and pan
        in place of Tracktion's (engine::isOwn()). In devices/Devices.cpp. */
    te::Plugin::Ptr createCustomPlugin (te::PluginCreationInfo) override;

    /** The song's output fader and clips' volume effects, played by the engine (engine::isOwn()). */
    te::Plugin::Ptr createVolumeAndPanPlugin (te::Edit&, const juce::ValueTree&, bool isMasterVolume) override;

    /** With no saved setup, open output only: combining the Mac's separate built-in mic and
        speakers into one device can deadlock CoreAudio at startup. Once an interface is chosen
        in Audio Settings its saved setup (with inputs) is restored instead. */
    bool shouldOpenAudioInputByDefault() override   { return false; }

    /** Exposes every interface input as a mono input (plus stereo pairs), which is what you
        want on a multi-input interface like a Scarlett 18i20: "1 Mic", "2 Guitar", "1/2" ... */
    bool isDescriptionOfWaveDevicesSupported() override     { return true; }

    void describeWaveDevices (std::vector<te::WaveDeviceDescription>& devices, juce::AudioIODevice& device, bool isInput) override
    {
        devices.clear();
        auto names = isInput ? device.getInputChannelNames() : device.getOutputChannelNames();
        auto label = [&names] (int i)
        {
            auto n = names[i].trim();
            return juce::String (i + 1) + (n.isNotEmpty() && n != juce::String (i + 1) ? " " + n : juce::String());
        };

        if (isInput)
        {
            for (int i = 0; i < names.size(); ++i)
                devices.push_back (te::WaveDeviceDescription::withNumChannels ("In " + label (i), (uint32_t) i, 1, true));

            for (int i = 0; i + 1 < names.size(); i += 2)
                devices.push_back (te::WaveDeviceDescription::withNumChannels ("In " + juce::String (i + 1) + "/" + juce::String (i + 2),
                                                                               (uint32_t) i, 2, true));
        }
        else
        {
            for (int i = 0; i + 1 < names.size(); i += 2)
                devices.push_back (te::WaveDeviceDescription::withNumChannels ("Out " + juce::String (i + 1) + "/" + juce::String (i + 2),
                                                                               (uint32_t) i, 2, true));

            if (names.size() % 2 == 1)
                devices.push_back (te::WaveDeviceDescription::withNumChannels ("Out " + label (names.size() - 1),
                                                                               (uint32_t) names.size() - 1, 1, true));
        }
    }

private:
    bool openAudio = true;
};

} // namespace elsewhere
