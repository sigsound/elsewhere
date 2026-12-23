// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/adapters/EditSongWriter.h"
#include "Hosted.h"
#include "PluginWindows.h"
#include "engine/adapters/SongControl.h"

namespace elsewhere
{
//==============================================================================
/** The window of a device with no panel of its own: a grid of knobs, one for each of its
    controls, worked on the song. */
struct GenericParameterEditor : public DeviceEditor
{
    explicit GenericParameterEditor (std::vector<SongControl> c) : controls (std::move (c))
    {
        for (auto& control : controls)
        {
            auto* s = sliders.add (new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow));
            const auto range = control.valueRange();
            s->setRange (range.getStart(), range.getEnd(), 0.0);
            s->setValue (control.shownValue(), juce::dontSendNotification);
            s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
            s->textFromValueFunction = [control] (double) { return control.currentTextWithLabel(); };
            s->onValueChange = [control, s] { control.set ((float) s->getValue()); };
            s->onDragStart = [control] { control.beginStep(); };      // (each drag its own step to undo)
            s->onDragEnd = [control] { control.end(); };
            addAndMakeVisible (s);

            auto* l = labels.add (new juce::Label ({}, control.name()));
            l->setJustificationType (juce::Justification::centred);
            l->setFont (juce::FontOptions (11.0f));
            addAndMakeVisible (l);
        }

        const int cols = juce::jmax (1, juce::jmin (6, sliders.size()));
        const int rows = (sliders.size() + cols - 1) / cols;
        setSize (cols * cellW, juce::jmax (1, rows) * cellH);
        refreshTimer.startTimerHz (15);
    }

    bool allowWindowResizing() override                         { return true; }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override { return nullptr; }

    void paint (juce::Graphics& g) override { g.fillAll (Colours::panel); }

    void resized() override
    {
        const int cols = juce::jmax (1, getWidth() / cellW);

        for (int i = 0; i < sliders.size(); ++i)
        {
            auto cell = juce::Rectangle<int> ((i % cols) * cellW, (i / cols) * cellH, cellW, cellH).reduced (4);
            labels[i]->setBounds (cell.removeFromTop (16));
            sliders[i]->setBounds (cell);
        }
    }

    static constexpr int cellW = 96, cellH = 110;
    const std::vector<SongControl> controls;
    juce::OwnedArray<juce::Slider> sliders;
    juce::OwnedArray<juce::Label> labels;

    elsewhere::LambdaTimer refreshTimer { [this]
    {
        // Keep knobs in sync with automation / other editors
        for (int i = 0; i < sliders.size(); ++i)
            if (! sliders[i]->isMouseButtonDown())
                sliders[i]->setValue (controls[(size_t) i].shownValue(), juce::dontSendNotification);
    } };
};

//==============================================================================
/** A device's window: kept by PluginWindows, which opens and closes them. */
class PluginWindow : public juce::DocumentWindow,
                     private te::SelectableListener,
                     private juce::ValueTree::Listener
{
public:
    /** nullptr for a hosted plug-in that isn't loaded, or a device with nothing to show. */
    static std::unique_ptr<PluginWindow> create (te::Plugin&, std::function<void (te::Plugin&)> closed);

    ~PluginWindow() override;

    te::Plugin& getPlugin() const noexcept      { return plugin; }
    void recreateEditor();
    void recreateEditorAsync();

private:
    PluginWindow (te::Plugin&, std::function<void (te::Plugin&)> closed);

    void setEditor (std::unique_ptr<DeviceEditor>);
    void moved() override;
    void savePosition();
    void closeButtonPressed() override          { if (onClosed) onClosed (plugin); }
    float getDesktopScaleFactor() const override    { return 1.0f; }
    void keepInFront();

    // te::SelectableListener: its device going closes it, before any of the device goes
    void selectableObjectChanged (te::Selectable*) override {}
    void selectableObjectAboutToBeDeleted (te::Selectable*) override;

    // Its device taken off its track (still kept, for undo, say): closed too
    void valueTreeParentChanged (juce::ValueTree&) override;
    juce::ValueTree watched;

    te::Plugin& plugin;
    const uint64_t deviceId;        // the same, in the song
    std::function<void (te::Plugin&)> onClosed;
    std::unique_ptr<DeviceEditor> editor;
    bool updateStoredBounds = false, pluginGoing = false;
    elsewhere::LambdaTimer floatTimer { [this] { keepInFront(); } };
    elsewhere::LambdaTimer savePositionSoon { [this] { savePosition(); } };
};

//==============================================================================
class ElsewhereUIBehaviour : public te::UIBehaviour
{
public:
    /** The edit currently open in the main window (set by MainComponent). */
    static te::Edit*& currentEdit()             { static te::Edit* e = nullptr; return e; }

    te::Edit* getCurrentlyFocusedEdit() override    { return currentEdit(); }
    te::Edit* getLastFocusedEdit() override         { return currentEdit(); }

    /** Used by the engine for exports, bounces and freezes: runs the render job on a
        background thread behind a progress window, blocking until it's done. */
    void runTaskWithProgressBar (te::ThreadPoolJobWithProgress& job) override
    {
        struct RenderWindow : public juce::ThreadWithProgressWindow
        {
            RenderWindow (te::ThreadPoolJobWithProgress& j)
                : juce::ThreadWithProgressWindow (j.getJobName(), true, j.canCancel()), job (j) {}

            void run() override
            {
                while (! threadShouldExit())
                {
                    if (job.runJob() != juce::ThreadPoolJob::jobNeedsRunningAgain)
                        break;

                    setProgress (job.getCurrentTaskProgress());
                }

                if (threadShouldExit())
                    job.signalJobShouldExit();
            }

            te::ThreadPoolJobWithProgress& job;
        };

        RenderWindow window (job);
        window.runThread();
    }

    /** Tracktion opening a device's window opens Elsewhere's (PluginWindows keeps it). */
    std::unique_ptr<juce::Component> createPluginWindow (te::PluginWindowState& pws) override
    {
        if (auto ws = dynamic_cast<te::Plugin::WindowState*> (&pws))
            PluginWindows::show (ws->plugin);

        return {};
    }

    void recreatePluginWindowContentAsync (te::Plugin& p) override
    {
        PluginWindows::recreateContentAsync (p);
    }

    /** Set for test runs: the engine's alerts written to the log rather than shown, so nothing
        waits on a click (a test run that hits one fails, rather than hanging). */
    static std::atomic<bool>& alertsLogged()    { static std::atomic<bool> b { false }; return b; }

    void showWarningAlert (const juce::String& title, const juce::String& message) override
    {
        if (alertsLogged().load())
        {
            std::fprintf (stderr, "ALERT (not shown, a test run): %s: %s\n", title.toRawUTF8(), message.toRawUTF8());
            return;
        }

        UIBehaviour::showWarningAlert (title, message);
    }

        /** The engine shows every warning as a two-second bubble wherever the mouse happens to be,
        which suits its passing remarks ("can't add that here"). The ones about a recording are
        things to act on, so those stay on screen until they're read. */
    void showWarningMessage (const juce::String& message) override
    {
        if (message.containsIgnoreCase ("disk space"))
            warn ("The disk is nearly full. Stop recording soon and free some space, or the take may be cut short.", "Recording");
        else if (message.containsIgnoreCase ("Couldn't add the new recording"))
            warn ("The take couldn't be added to the project. Its audio is in the project's Samples/Recorded folder: "
                  "drag it onto a track to bring it in.", "Recording");
        else
            UIBehaviour::showWarningMessage (message);
    }

    /** Shows a warning once: the same one isn't stacked up while it's still on screen or was
        just dismissed. Any thread. */
    static void warn (const juce::String& message, const juce::String& title = "Elsewhere")
    {
        // (Always from the message loop, never in the middle of whatever raised it)
        juce::MessageManager::callAsync ([message, title]
        {
            static juce::String lastMessage;
            static juce::uint32 lastTime = 0;
            auto now = juce::Time::getMillisecondCounter();

            if (message == lastMessage && now - lastTime < 30000)
                return;

            lastMessage = message;
            lastTime = now;
            juce::Logger::writeToLog ("Warning shown: " + message);
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, title, message);
        });
    }
};

//==============================================================================
/**
    Keeps a log file (for working out afterwards what went wrong on someone's machine), and tells
    the user about the two recording failures the engine only writes to its log: the disk not
    keeping up, and a write that failed.
*/
class AppLog : public juce::Logger
{
public:
    AppLog (const juce::String& folderName)
        : file (juce::FileLogger::createDefaultAppLogger (folderName, "Elsewhere.log",
                                                          juce::String ("Elsewhere ") + ELSEWHERE_VERSION + ", " + juce::SystemStats::getOperatingSystemName(),
                                                          512 * 1024))
    {
        juce::Logger::setCurrentLogger (this);
    }

    ~AppLog() override      { juce::Logger::setCurrentLogger (nullptr); }

    juce::File getFile() const      { return file != nullptr ? file->getLogFile() : juce::File(); }

private:
    std::unique_ptr<juce::FileLogger> file;

    void logMessage (const juce::String& message) override
    {
        if (file != nullptr)
            file->logMessage (message);

        juce::Logger::outputDebugString (message);

        if (message.contains ("Audio recording can't keep up"))
            ElsewhereUIBehaviour::warn ("The disk isn't keeping up with the recording. Nothing has been lost yet, but stop when you can: "
                                        "record to a faster or less busy disk, or record fewer tracks at once.", "Recording");
        else if (message.contains ("Audio recording failed to write to disk"))
            ElsewhereUIBehaviour::warn ("The recording couldn't be written to disk, so it has stopped. Check that the disk isn't full and "
                                        "that the project's folder can be written to. What was recorded up to now is kept.", "Recording");
    }
};

} // namespace elsewhere
