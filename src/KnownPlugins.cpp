// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "KnownPlugins.h"
#include "HostedFormat.h"
#include "engine/TreeXml.h"

namespace elsewhere::KnownPlugins
{
namespace
{
    struct State
    {
        te::Engine* engine = nullptr;
        List list;
        juce::ChangeBroadcaster changes;
    };

    State& state()
    {
        static State s;
        return s;
    }

    const auto settingName = te::SettingID::knownPluginList64;

    std::unique_ptr<juce::XmlElement> toXml (const List& l)
    {
        return juce::parseXML (engine::Xml::write (*l.toSaved()));
    }

    /** Tracktion's own list made the same: it puts each one it's given first, so given in
        reverse it ends up in the list's order, and saves it as Elsewhere does. */
    void keepTracktionsTheSame (te::Engine& engine, const List& l)
    {
        auto& theirs = engine.getPluginManager().knownPluginList;
        juce::Array<juce::PluginDescription> types;

        for (auto& e : l.entries())
            types.add (toJuce (e));

        bool same = theirs.getNumTypes() == types.size() && theirs.getBlacklistedFiles().size() == (int) l.failed().size();

        if (same)
        {
            auto existing = theirs.getTypes();

            for (int i = 0; same && i < types.size(); ++i)
                same = existing[i].isDuplicateOf (types[i]) && existing[i].createXml()->isEquivalentTo (types[i].createXml().get(), false);

            for (int i = 0; same && i < (int) l.failed().size(); ++i)
                same = theirs.getBlacklistedFiles()[i] == juce::String::fromUTF8 (l.failed()[(size_t) i].c_str());
        }

        if (same)
            return;

        theirs.clear();
        theirs.clearBlacklistedFiles();

        for (int i = types.size(); --i >= 0;)
            theirs.addType (types[i]);

        for (auto& id : l.failed())
            theirs.addToBlacklist (juce::String::fromUTF8 (id.c_str()));
    }

    void save (te::Engine& engine, const List& l)
    {
        if (auto xml = toXml (l))
            engine.getPropertyStorage().setXmlProperty (settingName, *xml);
    }
}

//==============================================================================
void load (te::Engine& engine)
{
    auto& s = state();
    s.engine = &engine;
    s.list = {};

    if (auto xml = engine.getPropertyStorage().getXmlProperty (settingName))
        if (auto node = engine::Xml::read (xml->toString().toStdString()))
            s.list = List::fromSaved (*node);

    keepTracktionsTheSame (engine, s.list);
}

const List& get()
{
    return state().list;
}

void change (const std::function<void (List&)>& fn)
{
    auto& s = state();
    const auto before = s.list;
    fn (s.list);

    if (s.list == before)
        return;

    if (s.engine != nullptr)
    {
        save (*s.engine, s.list);
        keepTracktionsTheSame (*s.engine, s.list);
    }

    s.changes.sendChangeMessage();
}

void resync()
{
    auto& s = state();

    if (s.engine != nullptr)
    {
        save (*s.engine, s.list);
        keepTracktionsTheSame (*s.engine, s.list);
    }
}

juce::ChangeBroadcaster& changes()
{
    return state().changes;
}

void add (const juce::PluginDescription& d)
{
    change ([&] (List& l) { l.add (fromJuce (d)); });
}

//==============================================================================
juce::PluginDescription toJuce (const Entry& e)
{
    auto d = fromHostDescription (e.plugin, false);
    d.lastFileModTime = juce::Time (e.fileTime);
    d.lastInfoUpdateTime = juce::Time (e.scanTime);
    d.hasARAExtension = e.hasAra;
    return d;
}

Entry fromJuce (const juce::PluginDescription& d)
{
    Entry e;
    e.plugin = toHostDescription (d);
    e.fileTime = d.lastFileModTime.toMilliseconds();
    e.scanTime = d.lastInfoUpdateTime.toMilliseconds();
    e.hasAra = d.hasARAExtension;
    return e;
}

} // namespace elsewhere::KnownPlugins
