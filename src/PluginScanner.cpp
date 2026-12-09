// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginScanner.h"
#include "HostedFormat.h"
#include "host/HostFormat.h"
#include "engine/TreeXml.h"

namespace elsewhere::PluginScanner
{
namespace
{
    std::string str (const juce::String& s)     { return s.toStdString(); }

    /** The formats as the app has them: Elsewhere's own hosts, or JUCE's (--juce-plugins). */
    juce::AudioPluginFormatManager& formatManager()
    {
        // The engine's, in the app; the helper has no engine, so its own
        if (auto* e = te::Engine::getEngines()[0])
            return e->getPluginManager().pluginFormatManager;

        static juce::AudioPluginFormatManager m;
        PluginFormats::addTo (m);
        return m;
    }

    juce::AudioPluginFormat* formatNamed (const juce::String& name)
    {
        for (auto* f : formatManager().getFormats())
            if (f->getName() == name)
                return f;

        return nullptr;
    }

    int64_t fileTimeOf (const juce::String& identifier)
    {
        return juce::File::isAbsolutePath (identifier) ? juce::File (identifier).getLastModificationTime().toMilliseconds() : 0;
    }

    juce::String settingFor (const juce::String& format)
    {
        // Where the plug-in manager has always kept them
        return "lastPluginScanPath_" + format;
    }

    juce::PropertiesFile* settings()
    {
        if (auto* e = te::Engine::getEngines()[0])
            return &e->getPropertyStorage().getPropertiesFile();

        return nullptr;
    }
}

//==============================================================================
int runChildScan (const juce::StringArray& args)
{
    auto index = args.indexOf (scanArg);

    if (index < 0 || args.size() < index + 4)
        return 1;

    auto formatName = args[index + 1];
    auto resultFile = juce::File (args[index + 2]);
    auto identifier = juce::File (args[index + 3]).loadFileAsString();
    auto* format = formatNamed (formatName);

    if (format == nullptr)
        return 3;

    KnownPlugins::List found;
    const auto now = juce::Time::currentTimeMillis();

    if (auto* own = dynamic_cast<HostedPluginFormat*> (format))
    {
        // Straight through Elsewhere's own host
        std::string error;

        for (auto& d : own->getHostFormat().scan (str (identifier), error))
            found.add ({ d, own->getHostFormat().isFileBased() ? fileTimeOf (identifier) : 0, now, false });

        if (found.entries().empty() && ! error.empty())
            std::cerr << "couldn't scan " << identifier << ": " << error << std::endl;
    }
    else
    {
        juce::OwnedArray<juce::PluginDescription> types;
        format->findAllTypesForFile (types, identifier);

        for (auto* d : types)
            found.add (KnownPlugins::fromJuce (*d));
    }

    resultFile.replaceWithText (juce::String::fromUTF8 (engine::Xml::write (*found.toSaved()).c_str()));
    return found.entries().empty() ? 2 : 0;
}

//==============================================================================
static std::optional<std::vector<KnownPlugins::Entry>> scanInHelper (const juce::String& format, const juce::String& identifier,
                                                                     bool& hung, const std::function<bool()>& shouldStop)
{
    auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    juce::TemporaryFile idFile (".txt"), resultFile (".xml");
    idFile.getFile().replaceWithText (identifier);

    juce::ChildProcess child;
    juce::StringArray cmd { exe.getFullPathName(), scanArg, format, resultFile.getFile().getFullPathName(), idFile.getFile().getFullPathName() };

    if (! child.start (cmd, 0))
        return {};

    // Waited for in steps, so the scan can be stopped. (Not asking isRunning() once it's
    // finished: asking again after the helper's gone resets its exit code to 0.)
    bool finished = false;

    for (int waited = 0; waited < timeoutMs && ! finished; waited += 100)
    {
        finished = child.waitForProcessToFinish (100);

        if (! finished && shouldStop && shouldStop())
        {
            child.kill();
            return std::vector<KnownPlugins::Entry> {};
        }
    }

    if (! finished)
    {
        child.kill();
        hung = true;
        return {};
    }

    std::vector<KnownPlugins::Entry> entries;

    if (auto node = engine::Xml::readFile (resultFile.getFile().getFullPathName().toStdString()))
        entries = KnownPlugins::List::fromSaved (*node).entries();

    // A helper that crashed: no results and an exit code that isn't 0
    if (child.getExitCode() != 0 && entries.empty())
        return {};

    return entries;
}

std::optional<std::vector<KnownPlugins::Entry>> scanOne (const juce::String& format, const juce::String& identifier,
                                                         bool& hung, const std::function<bool()>& shouldStop)
{
    hung = false;

    if (auto r = scanInHelper (format, identifier, hung, shouldStop); r && ! r->empty())
        return r;

    if (hung || (shouldStop && shouldStop()))
        return {};

    // One that failed quickly (it didn't hang) gets a second try: some fail only the first
    // time they're loaded on a computer
    juce::Logger::writeToLog ("Plug-in scan: trying " + identifier + " again");
    auto r = scanInHelper (format, identifier, hung, shouldStop);
    return r && ! r->empty() ? r : std::nullopt;
}

//==============================================================================
juce::StringArray formats()
{
    juce::StringArray names;

    for (auto* f : formatManager().getFormats())
        names.add (f->getName());

    return names;
}

bool isFileBased (const juce::String& format)
{
    if (auto* own = dynamic_cast<HostedPluginFormat*> (formatNamed (format)))
        return own->getHostFormat().isFileBased();

    return format != PluginFormats::audioUnit;
}

juce::StringArray defaultFolders (const juce::String& format)
{
    juce::StringArray folders;

    if (auto* f = formatNamed (format))
    {
        auto path = f->getDefaultLocationsToSearch();

        for (int i = 0; i < path.getNumPaths(); ++i)
            folders.add (path.getRawString (i));
    }

    return folders;
}

juce::StringArray foldersFor (const juce::String& format)
{
    if (auto* p = settings(); p != nullptr && p->getValue (settingFor (format)).trim().isNotEmpty())
    {
        juce::FileSearchPath path (p->getValue (settingFor (format)));
        juce::StringArray folders;

        for (int i = 0; i < path.getNumPaths(); ++i)
            folders.add (path.getRawString (i));

        return folders;
    }

    return defaultFolders (format);
}

void setFolders (const juce::String& format, const juce::StringArray& folders)
{
    if (auto* p = settings())
    {
        if (folders == defaultFolders (format))
            p->removeValue (settingFor (format));
        else
            p->setValue (settingFor (format), folders.joinIntoString (";"));

        p->saveIfNeeded();
    }
}

juce::StringArray findIn (const juce::String& format, const juce::StringArray& folders)
{
    auto* f = formatNamed (format);

    if (f == nullptr)
        return {};

    juce::FileSearchPath path;

    for (auto& folder : folders)
        path.add (juce::File (folder));

    return f->searchPathsForPlugins (path, true, false);
}

//==============================================================================
Scan::Scan (Options o, std::function<void (const Progress&)> cb)
    : juce::Thread ("Plug-in scan"), options (std::move (o)), onProgress (std::move (cb))
{
}

Scan::~Scan()
{
    alive->store (false);
    stopThread (timeoutMs + 5000);
}

void Scan::report (Progress p)
{
    juce::MessageManager::callAsync ([alive = alive, cb = onProgress, p]
    {
        if (alive->load() && cb)
            cb (p);
    });
}

void Scan::run()
{
    Progress progress;
    auto list = [this]
    {
        // A copy of the list, taken on the message thread
        KnownPlugins::List copy;
        juce::WaitableEvent got;
        juce::MessageManager::callAsync ([&] { copy = KnownPlugins::get(); got.signal(); });

        while (! got.wait (50))
            if (threadShouldExit())
                return copy;

        return copy;
    }();

    auto apply = [alive = alive] (std::function<void (KnownPlugins::List&)> fn)
    {
        juce::MessageManager::callAsync ([alive, fn = std::move (fn)] { juce::ignoreUnused (alive); KnownPlugins::change (fn); });
    };

    // What each format needs
    struct Job { juce::String format; engine::plugins::ScanPlan plan; };
    std::vector<Job> jobs;

    for (auto& format : formats())
    {
        if (threadShouldExit())
            break;

        if (! options.formats.isEmpty() && ! options.formats.contains (format))
            continue;

        progress.format = format;
        progress.current = TRANS("Looking for plug-ins");
        report (progress);

        std::vector<std::string> found;

        for (auto& id : findIn (format, isFileBased (format) ? foldersFor (format) : juce::StringArray()))
            found.push_back (str (id));

        std::function<int64_t (const std::string&)> times;

        if (isFileBased (format))
            times = [] (const std::string& id) { return fileTimeOf (juce::String::fromUTF8 (id.c_str())); };

        jobs.push_back ({ format, engine::plugins::planScan (list, str (format), found, times, options.plan) });
        progress.total += (int) jobs.back().plan.toScan.size();
    }

    for (auto& job : jobs)
    {
        // Gone: taken out
        if (options.removeGone && ! job.plan.gone.empty() && ! threadShouldExit())
        {
            progress.removed += (int) job.plan.gone.size();
            apply ([format = str (job.format), gone = job.plan.gone] (KnownPlugins::List& l)
                   {
                       for (auto& id : gone)
                           l.removeAllFrom (format, id);
                   });
        }

        for (auto& id : job.plan.toScan)
        {
            if (threadShouldExit())
                break;

            const auto identifier = juce::String::fromUTF8 (id.c_str());
            progress.format = job.format;
            progress.current = juce::File::isAbsolutePath (identifier) ? juce::File (identifier).getFileName() : identifier;
            report (progress);

            bool hung = false;
            auto found = scanOne (job.format, identifier, hung, [this] { return threadShouldExit(); });

            if (threadShouldExit())
                break;

            if (found)
            {
                for (auto& e : *found)
                    progress.added += list.inFile (e.plugin.format, e.plugin.identifier).empty() ? 1 : 0;

                apply ([format = str (job.format), id, entries = *found] (KnownPlugins::List& l)
                       {
                           // What it holds now, in place of what it held
                           l.setFailed (id, false);

                           std::vector<KnownPlugins::Entry> kept;

                           for (auto* e : l.inFile (format, id))
                               if (std::none_of (entries.begin(), entries.end(), [&] (auto& n) { return engine::plugins::samePlugin (n.plugin, e->plugin); }))
                                   kept.push_back (*e);

                           for (auto& e : kept)
                               l.remove (e.plugin);

                           for (auto& e : entries)
                               l.add (e);
                       });
            }
            else
            {
                ++progress.failed;
                apply ([format = str (job.format), id] (KnownPlugins::List& l)
                       {
                           l.removeAllFrom (format, id);
                           l.setFailed (id, true);
                       });
            }

            ++progress.done;
        }
    }

    progress.current = {};
    progress.finished = true;
    progress.cancelled = threadShouldExit();
    report (progress);
}

} // namespace elsewhere::PluginScanner
