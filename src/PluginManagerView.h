// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "PluginScanner.h"

namespace elsewhere
{
//==============================================================================
/**
    The plug-in manager: the plug-ins Elsewhere has found, scanning for new and changed ones
    (or all of them again), the folders each format's are looked for in, taking one out, and
    the ones whose scan failed, to try again.
*/
class PluginManagerView : public juce::Component,
                          private juce::TableListBoxModel,
                          private juce::ChangeListener
{
public:
    PluginManagerView();
    ~PluginManagerView() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** For tests: a scan, as its buttons start one; and what the window shows. */
    void startScan (PluginScanner::Scan::Options);
    bool isScanning() const                 { return scan != nullptr && scan->isRunning(); }
    std::function<void (const PluginScanner::Scan::Progress&)> onScanFinished;
    int getNumRowsShown() const             { return (int) rows.size(); }
    juce::String getStatusText() const      { return status.getText(); }
    void setFilter (const juce::String& text)    { search.setText (text, juce::dontSendNotification); refresh(); }

private:
    // juce::TableListBoxModel
    int getNumRows() override               { return (int) rows.size(); }
    void paintRowBackground (juce::Graphics&, int row, int w, int h, bool selected) override;
    void paintCell (juce::Graphics&, int row, int column, int w, int h, bool selected) override;
    void sortOrderChanged (int column, bool forwards) override;
    void deleteKeyPressed (int) override    { removeSelected(); }

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }

    void refresh();
    void updateStatus();
    void removeSelected();
    void showFailed();
    void showFolders();
    void scanFinished (const PluginScanner::Scan::Progress&);

    juce::TextEditor search;
    juce::TableListBox table { {}, this };
    juce::TextButton scanNew { TRANS("Scan for New or Changed") }, scanAll { TRANS("Scan All Again") },
                     remove { TRANS("Remove") }, folders { TRANS("Folders...") }, failed, cancel { TRANS("Stop") };
    juce::Label status;

    std::vector<KnownPlugins::Entry> rows;
    int sortColumn = 1;
    bool sortForwards = true;
    std::unique_ptr<PluginScanner::Scan> scan;
    juce::String progressText;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginManagerView)
};

} // namespace elsewhere
