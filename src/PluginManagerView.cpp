// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginManagerView.h"
#include "Theme.h"

namespace elsewhere
{
namespace
{
    enum Column { name = 1, kind, format, maker, version };

    juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }

    juce::String textFor (const KnownPlugins::Entry& e, int column)
    {
        switch (column)
        {
            case name:      return str (e.plugin.name);
            case kind:      return e.plugin.isInstrument ? TRANS("Instrument") : TRANS("Effect");
            case format:    return str (e.plugin.format);
            case maker:     return str (e.plugin.vendor);
            case version:   return str (e.plugin.version);
            default:        return {};
        }
    }

    /** The folders a format's plug-ins are looked for in, one to a line. */
    struct FoldersView : public juce::Component
    {
        FoldersView()
        {
            for (auto& f : PluginScanner::formats())
            {
                if (! PluginScanner::isFileBased (f))
                    continue;

                auto* l = labels.add (new juce::Label ({}, f));
                l->setFont (juce::FontOptions (13.0f, juce::Font::bold));
                addAndMakeVisible (l);

                auto* t = editors.add (new juce::TextEditor (f));
                t->setMultiLine (true, false);
                t->setReturnKeyStartsNewLine (true);
                t->setText (PluginScanner::foldersFor (f).joinIntoString ("\n"), false);
                t->onFocusLost = [t, f] { save (*t, f); };
                t->setTitle (f + " " + TRANS("folders"));
                addAndMakeVisible (t);

                auto* r = resets.add (new juce::TextButton (TRANS("Standard Folders")));
                r->onClick = [t, f]
                {
                    t->setText (PluginScanner::defaultFolders (f).joinIntoString ("\n"), false);
                    save (*t, f);
                };
                addAndMakeVisible (r);

                auto* a = adds.add (new juce::TextButton (TRANS("Add Folder...")));
                a->onClick = [this, t, f]
                {
                    chooser = std::make_unique<juce::FileChooser> (TRANS("Add a folder for") + " " + f);
                    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                          [t, f] (const juce::FileChooser& fc)
                                          {
                                              if (fc.getResult() == juce::File())
                                                  return;

                                              auto lines = juce::StringArray::fromLines (t->getText());
                                              lines.removeEmptyStrings();
                                              lines.addIfNotAlreadyThere (fc.getResult().getFullPathName());
                                              t->setText (lines.joinIntoString ("\n"), false);
                                              save (*t, f);
                                          });
                };
                addAndMakeVisible (a);
            }

            setSize (520, 30 + editors.size() * 130);
        }

        static void save (juce::TextEditor& t, const juce::String& format)
        {
            auto lines = juce::StringArray::fromLines (t.getText());
            lines.trim();
            lines.removeEmptyStrings();
            lines.removeDuplicates (false);
            PluginScanner::setFolders (format, lines);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (10);

            for (int i = 0; i < editors.size(); ++i)
            {
                auto row = r.removeFromTop (24);
                adds[i]->setBounds (row.removeFromRight (110));
                row.removeFromRight (6);
                resets[i]->setBounds (row.removeFromRight (130));
                labels[i]->setBounds (row);
                editors[i]->setBounds (r.removeFromTop (96));
                r.removeFromTop (10);
            }
        }

        juce::OwnedArray<juce::Label> labels;
        juce::OwnedArray<juce::TextEditor> editors;
        juce::OwnedArray<juce::TextButton> resets, adds;
        std::unique_ptr<juce::FileChooser> chooser;
    };
}

//==============================================================================
PluginManagerView::PluginManagerView()
{
    search.setTextToShowWhenEmpty (TRANS("Search"), Colours::textDim);
    search.setTitle (TRANS("Search plug-ins"));
    search.onTextChange = [this] { refresh(); };
    addAndMakeVisible (search);

    auto& header = table.getHeader();
    header.addColumn (TRANS("Name"), name, 240, 80);
    header.addColumn (TRANS("Kind"), kind, 90, 60);
    header.addColumn (TRANS("Format"), format, 80, 60);
    header.addColumn (TRANS("Maker"), maker, 170, 60);
    header.addColumn (TRANS("Version"), version, 80, 50);
    header.setSortColumnId (name, true);
    table.setMultipleSelectionEnabled (true);
    table.setTitle (TRANS("Plug-ins"));
    table.setColour (juce::ListBox::backgroundColourId, Colours::panelDark);
    addAndMakeVisible (table);

    scanNew.onClick = [this] { startScan ({}); };
    scanAll.onClick = [this] { PluginScanner::Scan::Options o; o.plan.rescanAll = true; startScan (o); };
    remove.onClick = [this] { removeSelected(); };
    folders.onClick = [this] { showFolders(); };
    failed.onClick = [this] { showFailed(); };
    cancel.onClick = [this] { if (scan != nullptr) scan->cancel(); };

    for (auto* b : { &scanNew, &scanAll, &remove, &folders, &failed, &cancel })
        addAndMakeVisible (b);

    status.setColour (juce::Label::textColourId, Colours::textDim);
    addAndMakeVisible (status);

    KnownPlugins::changes().addChangeListener (this);
    refresh();
    setSize (820, 560);
}

PluginManagerView::~PluginManagerView()
{
    KnownPlugins::changes().removeChangeListener (this);
    scan.reset();
}

void PluginManagerView::paint (juce::Graphics& g)
{
    g.fillAll (Colours::panel);
}

void PluginManagerView::resized()
{
    auto r = getLocalBounds().reduced (10);
    search.setBounds (r.removeFromTop (26));
    r.removeFromTop (8);

    auto buttons = r.removeFromBottom (28);
    r.removeFromBottom (6);
    auto statusRow = r.removeFromBottom (22);
    r.removeFromBottom (4);
    table.setBounds (r);

    scanNew.setBounds (buttons.removeFromLeft (180));
    buttons.removeFromLeft (6);
    scanAll.setBounds (buttons.removeFromLeft (130));
    buttons.removeFromLeft (6);
    folders.setBounds (buttons.removeFromLeft (90));
    remove.setBounds (buttons.removeFromRight (90));
    buttons.removeFromRight (6);
    failed.setBounds (buttons.removeFromRight (110));

    cancel.setBounds (statusRow.removeFromRight (70));
    status.setBounds (statusRow);
}

//==============================================================================
void PluginManagerView::refresh()
{
    rows.clear();
    const auto filter = search.getText().trim();

    for (auto& e : KnownPlugins::get().entries())
    {
        bool shown = filter.isEmpty();

        for (int c = name; ! shown && c <= version; ++c)
            shown = textFor (e, c).containsIgnoreCase (filter);

        if (shown)
            rows.push_back (e);
    }

    const auto column = sortColumn;
    const auto forwards = sortForwards;
    std::stable_sort (rows.begin(), rows.end(), [column, forwards] (const KnownPlugins::Entry& a, const KnownPlugins::Entry& b)
    {
        auto c = engine::plugins::compareNatural (textFor (a, column).toStdString(), textFor (b, column).toStdString());

        if (c == 0 && column != name)
            c = engine::plugins::compareNatural (a.plugin.name, b.plugin.name);

        return forwards ? c < 0 : c > 0;
    });

    table.updateContent();
    table.repaint();

    const auto numFailed = (int) KnownPlugins::get().failed().size();
    failed.setButtonText (TRANS("Failed") + " (" + juce::String (numFailed) + ")");
    failed.setEnabled (numFailed > 0);
    updateStatus();
}

void PluginManagerView::updateStatus()
{
    const bool scanning = isScanning();
    cancel.setVisible (scanning);

    for (auto* b : { &scanNew, &scanAll, &remove, &folders })
        b->setEnabled (! scanning);

    if (scanning)
    {
        status.setText (progressText, juce::dontSendNotification);
        return;
    }

    const auto& list = KnownPlugins::get();
    auto text = juce::String ((int) list.entries().size()) + " " + TRANS("plug-ins");

    if (! list.failed().empty())
        text << ", " << (int) list.failed().size() << " " << TRANS("failed to scan");

    if (progressText.isNotEmpty())
        text << ". " << progressText;

    status.setText (text, juce::dontSendNotification);
}

void PluginManagerView::paintRowBackground (juce::Graphics& g, int row, int, int, bool selected)
{
    if (selected)
        g.fillAll (Colours::accent.withAlpha (0.35f));
    else if (row % 2 != 0)
        g.fillAll (Colours::panel.withAlpha (0.4f));
}

void PluginManagerView::paintCell (juce::Graphics& g, int row, int column, int w, int h, bool)
{
    if (row < 0 || row >= (int) rows.size())
        return;

    g.setColour (column == name ? Colours::text : Colours::textDim);
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (textFor (rows[(size_t) row], column), 6, 0, w - 8, h, juce::Justification::centredLeft, true);
}

void PluginManagerView::sortOrderChanged (int column, bool forwards)
{
    sortColumn = column;
    sortForwards = forwards;
    refresh();
}

void PluginManagerView::removeSelected()
{
    std::vector<host::Description> gone;

    for (int i = 0; i < table.getNumSelectedRows(); ++i)
        if (auto row = table.getSelectedRow (i); row >= 0 && row < (int) rows.size())
            gone.push_back (rows[(size_t) row].plugin);

    if (gone.empty())
        return;

    KnownPlugins::change ([&] (KnownPlugins::List& l)
    {
        for (auto& d : gone)
            l.remove (d);
    });

    table.deselectAllRows();
}

void PluginManagerView::showFailed()
{
    juce::PopupMenu m;
    m.addSectionHeader (TRANS("Couldn't be scanned"));

    for (auto& id : KnownPlugins::get().failed())
        m.addItem (str (id), false, false, [] {});

    m.addSeparator();
    m.addItem (TRANS("Try Them Again"), [this]
    {
        PluginScanner::Scan::Options o;
        o.plan.retryFailed = true;
        startScan (o);
    });
    m.addItem (TRANS("Forget Them"), []
    {
        KnownPlugins::change ([] (KnownPlugins::List& l)
        {
            for (auto id : l.failed())
                l.setFailed (id, false);
        });
    });

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&failed));
}

void PluginManagerView::showFolders()
{
    juce::CallOutBox::launchAsynchronously (std::make_unique<FoldersView>(), folders.getScreenBounds(), nullptr);
}

void PluginManagerView::startScan (PluginScanner::Scan::Options options)
{
    if (isScanning())
        return;

    progressText = TRANS("Looking for plug-ins");
    scan = std::make_unique<PluginScanner::Scan> (std::move (options), [sp = SafePointer<PluginManagerView> (this)] (const PluginScanner::Scan::Progress& p)
    {
        if (sp == nullptr)
            return;

        if (p.finished)
        {
            sp->scanFinished (p);
            return;
        }

        sp->progressText = TRANS("Scanning") + " " + p.format + ": " + p.current
                             + (p.total > 0 ? " (" + juce::String (p.done + 1) + " " + TRANS("of") + " " + juce::String (p.total) + ")" : juce::String());
        sp->updateStatus();
    });
    scan->start();
    updateStatus();
}

void PluginManagerView::scanFinished (const PluginScanner::Scan::Progress& p)
{
    juce::StringArray what;

    if (p.cancelled)        what.add (TRANS("Scan stopped"));
    else                    what.add (TRANS("Scan finished"));

    if (p.added > 0)        what.add (juce::String (p.added) + " " + TRANS("new"));
    if (p.removed > 0)      what.add (juce::String (p.removed) + " " + TRANS("no longer there"));
    if (p.failed > 0)       what.add (juce::String (p.failed) + " " + TRANS("failed"));

    progressText = what.joinIntoString (", ");

    // The thread's let go of once it's finished
    juce::MessageManager::callAsync ([sp = SafePointer<PluginManagerView> (this), p]
    {
        if (sp == nullptr)
            return;

        sp->scan.reset();
        sp->refresh();

        if (sp->onScanFinished)
            sp->onScanFinished (p);
    });
}

} // namespace elsewhere
