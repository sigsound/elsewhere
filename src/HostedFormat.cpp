// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostedFormat.h"
#include "clap/ClapBundle.h"
#include "vst3/Vst3Format.h"

#if JUCE_MAC
 #include "au/AuFormat.h"
 #include "platform/PluginEditorView.h"
#elif JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace elsewhere
{
    //==============================================================================
    /** The native view itself, inside a HostedEditorView. */
    class HostedEditorView::Native final : public juce::Component
    {
    public:
        explicit Native (host::Plugin& p) : plugin (p)
        {
           #if JUCE_WINDOWS
            // Windows editors work in physical pixels
            if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
                scale = display->scale;
           #endif

            if (! plugin.editorCreate (scale))
                return;

            uint32_t w = 600, h = 400;
            plugin.editorGetSize (w, h);
            auto size = toLogical (w, h);

            {
                const juce::ScopedValueSetter<bool> svs (resizingFromPlugin, true);
                setSize (size.x, size.y);
            }

            void* native = nullptr;

           #if JUCE_MAC
            native = createPluginEditorView (size.x, size.y);
            view.setView (native);
            releasePluginEditorView (native);   // the view component holds it now
           #elif JUCE_WINDOWS
            native = createContainerWindow ((int) w, (int) h);
            view.setHWND (native);
           #endif

            addAndMakeVisible (view);
            view.setBounds (getLocalBounds());

            attached = native != nullptr && plugin.editorAttach (native);

            if (! attached)
                plugin.editorDestroy();
        }

        ~Native() override
        {
            if (! attached)
                return;

            // The plug-in's view goes before the view it lives in
            plugin.editorDestroy();

           #if JUCE_MAC
            view.setView (nullptr);
           #elif JUCE_WINDOWS
            view.setHWND (nullptr);
           #endif
        }

        bool resizeFromPlugin (uint32_t width, uint32_t height)
        {
            const juce::ScopedValueSetter<bool> svs (resizingFromPlugin, true);
            auto size = toLogical (width, height);
            setSize (size.x, size.y);
            return true;
        }

        void resized() override
        {
            view.setBounds (getLocalBounds());

            if (resizingFromPlugin || ! attached || ! plugin.editorCanResize())
                return;

            // The window was resized: offer the plug-in the new size, and take the one it can do
            auto wanted = toPhysical (getWidth(), getHeight());
            auto w = (uint32_t) wanted.x, h = (uint32_t) wanted.y;

            if (plugin.editorSetSize (w, h))
            {
                auto size = toLogical (w, h);

                if (size != juce::Point<int> (getWidth(), getHeight()))
                {
                    const juce::ScopedValueSetter<bool> svs (resizingFromPlugin, true);
                    setSize (size.x, size.y);
                }
            }
        }

        bool attached = false;

    private:
        juce::Point<int> toLogical (uint32_t w, uint32_t h) const     { return { juce::roundToInt (w / scale), juce::roundToInt (h / scale) }; }
        juce::Point<int> toPhysical (int w, int h) const              { return { juce::roundToInt (w * scale), juce::roundToInt (h * scale) }; }

       #if JUCE_WINDOWS
        static void* createContainerWindow (int w, int h)
        {
            static const wchar_t* className = L"ElsewherePluginEditor";
            auto instance = (HINSTANCE) juce::Process::getCurrentModuleInstanceHandle();
            static bool registered = [instance]
            {
                WNDCLASSEXW wc {};
                wc.cbSize = sizeof (wc);
                wc.lpfnWndProc = DefWindowProcW;
                wc.hInstance = instance;
                wc.lpszClassName = className;
                wc.hCursor = LoadCursor (nullptr, IDC_ARROW);
                return RegisterClassExW (&wc) != 0;
            }();
            juce::ignoreUnused (registered);

            // A hidden popup: the view component makes it a child of the plug-in window
            return CreateWindowExW (0, className, L"", WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                    0, 0, w, h, nullptr, nullptr, instance, nullptr);
        }

        juce::HWNDComponent view;
       #elif JUCE_MAC
        juce::NSViewComponent view;
       #else
        juce::Component view;
       #endif

        host::Plugin& plugin;
        double scale = 1.0;
        bool resizingFromPlugin = false;
    };

    //==============================================================================
    std::unique_ptr<HostedEditorView> HostedEditorView::create (host::Plugin& plugin)
    {
        std::unique_ptr<HostedEditorView> v (new HostedEditorView (plugin));
        return v->native->attached ? std::move (v) : nullptr;
    }

    HostedEditorView::HostedEditorView (host::Plugin& p) : plugin (p)
    {
        native = std::make_unique<Native> (p);
        setSize (native->getWidth(), native->getHeight());
        addAndMakeVisible (*native);
    }

    HostedEditorView::~HostedEditorView()
    {
        native.reset();
    }

    bool HostedEditorView::canResize() const                                { return plugin.editorCanResize(); }
    bool HostedEditorView::resizeFromPlugin (uint32_t width, uint32_t height) { return native->resizeFromPlugin (width, height); }
    void HostedEditorView::resized()                                         { native->setBounds (getLocalBounds()); }

    void HostedEditorView::childBoundsChanged (juce::Component* c)
    {
        // The plug-in took another size: so does the view, and whatever holds it
        if (c == native.get() && native->getBounds() != getLocalBounds())
            setSize (native->getWidth(), native->getHeight());
    }

//==============================================================================
namespace HostedTransport
{
    namespace
    {
        thread_local const host::Transport* given = nullptr;
        std::atomic<bool> checking { false };
        std::atomic<juce::int64> numChecked { 0 }, numDiffering { 0 };
        std::atomic<bool> noted { false };
        juce::String firstDifference;
        juce::SpinLock differenceLock;

        const host::Transport* current() noexcept   { return given; }
        bool isChecking() noexcept                  { return checking.load (std::memory_order_relaxed); }

        /** Counts a block where what was given differs from the play head's (tests only). */
        void check (const host::Transport& a, const host::Transport& b)
        {
            numChecked.fetch_add (1);
            juce::String why;

            auto field = [&why] (const char* name, auto x, auto y)
            {
                if (why.isEmpty() && ! juce::exactlyEqual ((double) x, (double) y))
                    why << name << " " << juce::String ((double) x, 9) << " against " << juce::String ((double) y, 9);
            };

            field ("valid", a.valid, b.valid);
            field ("playing", a.playing, b.playing);
            field ("recording", a.recording, b.recording);
            field ("looping", a.looping, b.looping);
            field ("bpm", a.bpm, b.bpm);
            field ("beats", a.beats, b.beats);
            field ("seconds", a.seconds, b.seconds);
            field ("bar start", a.barStartBeats, b.barStartBeats);
            field ("loop start", a.loopStartBeats, b.loopStartBeats);
            field ("loop end", a.loopEndBeats, b.loopEndBeats);
            field ("samples", a.samples, b.samples);
            field ("bar", a.barNumber, b.barNumber);
            field ("numerator", a.timeSigNumerator, b.timeSigNumerator);
            field ("denominator", a.timeSigDenominator, b.timeSigDenominator);

            if (why.isNotEmpty())
            {
                numDiffering.fetch_add (1);

                if (! noted.exchange (true))
                {
                    const juce::SpinLock::ScopedLockType sl (differenceLock);
                    firstDifference = why + " (at " + juce::String (b.seconds, 6) + " s)";
                }
            }
        }

    }

    Scoped::Scoped (const host::Transport& t) noexcept : previous (given)   { given = &t; }
    Scoped::~Scoped() noexcept                                              { given = previous; }

    void setChecking (bool b)
    {
        checking = b;
        numChecked = 0;
        numDiffering = 0;
        noted = false;
        const juce::SpinLock::ScopedLockType sl (differenceLock);
        firstDifference = {};
    }

    juce::int64 getNumChecked() noexcept        { return numChecked.load(); }
    juce::int64 getNumDiffering() noexcept      { return numDiffering.load(); }

    juce::String getFirstDifference()
    {
        const juce::SpinLock::ScopedLockType sl (differenceLock);
        return firstDifference;
    }
}

namespace
{
    juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }
    std::string str (const juce::String& s)     { return s.toStdString(); }

    juce::AudioChannelSet channelSetFor (uint32_t channels)
    {
        return channels == 1 ? juce::AudioChannelSet::mono()
             : channels == 2 ? juce::AudioChannelSet::stereo()
                             : juce::AudioChannelSet::discreteChannels ((int) channels);
    }

    host::Description toHost (const juce::PluginDescription& d)
    {
        host::Description h;
        h.format = str (d.pluginFormatName);
        h.identifier = str (d.fileOrIdentifier);
        h.name = str (d.name);
        h.descriptiveName = str (d.descriptiveName);
        h.vendor = str (d.manufacturerName);
        h.version = str (d.version);
        h.category = str (d.category);
        h.uniqueId = d.uniqueId;
        h.deprecatedUid = d.deprecatedUid;
        h.numInputs = d.numInputChannels;
        h.numOutputs = d.numOutputChannels;
        h.isInstrument = d.isInstrument;
        h.hasSharedContainer = d.hasSharedContainer;
        return h;
    }

    juce::PluginDescription fromHost (const host::Description& h, bool fileBased)
    {
        juce::PluginDescription d;
        d.name = str (h.name);
        d.descriptiveName = h.descriptiveName.empty() ? d.name : str (h.descriptiveName);
        d.pluginFormatName = str (h.format);
        d.category = str (h.category);
        d.manufacturerName = str (h.vendor);
        d.version = str (h.version);
        d.fileOrIdentifier = str (h.identifier);
        d.lastFileModTime = fileBased ? juce::File (d.fileOrIdentifier).getLastModificationTime() : juce::Time();
        d.lastInfoUpdateTime = juce::Time::getCurrentTime();
        d.uniqueId = h.uniqueId;
        d.deprecatedUid = h.deprecatedUid;
        d.isInstrument = h.isInstrument;
        d.hasSharedContainer = h.hasSharedContainer;
        d.numInputChannels = h.numInputs;
        d.numOutputChannels = h.numOutputs;
        return d;
    }

    //==============================================================================
    class HostedInstance;

    /** One of the plug-in's parameters, as the engine sees it (0..1). */
    class PluginParameter final : public juce::HostedAudioProcessorParameter
    {
    public:
        PluginParameter (host::Plugin& p, size_t i) : plugin (p), index (i) {}

        const host::Param& info() const     { return plugin.getParam (index); }

        float getValue() const override             { return (float) info().toNormalised (plugin.getParamValue (index)); }
        void setValue (float v) override            { plugin.setParamValue (index, info().fromNormalised (v)); }
        float getDefaultValue() const override      { return (float) info().toNormalised (info().defaultValue); }
        juce::String getName (int maxLength) const override     { return juce::String::fromUTF8 (info().name.c_str()).substring (0, maxLength); }
        juce::String getLabel() const override      { return str (info().units); }
        juce::String getParameterID() const override            { return juce::String ((unsigned int) info().id); }
        bool isAutomatable() const override         { return info().isAutomatable(); }
        bool isDiscrete() const override            { return info().isStepped(); }
        bool isBoolean() const override             { return info().steps == 2; }

        int getNumSteps() const override
        {
            return info().isStepped() ? (int) info().steps : juce::AudioProcessor::getDefaultNumParameterSteps();
        }

        juce::String getText (float normalised, int maxLength) const override
        {
            return juce::String::fromUTF8 (plugin.paramValueToText (index, info().fromNormalised (normalised)).c_str()).substring (0, maxLength);
        }

        float getValueForText (const juce::String& text) const override
        {
            if (auto v = plugin.paramTextToValue (index, text.toStdString()))
                return (float) info().toNormalised (*v);

            return getValue();
        }

    private:
        host::Plugin& plugin;
        const size_t index;
    };

    //==============================================================================
    /** The plug-in's own editor, in a native view, as JUCE's plug-in wrapper shows it. */
    class HostedEditor final : public juce::AudioProcessorEditor
    {
    public:
        static std::unique_ptr<HostedEditor> create (juce::AudioProcessor& owner, host::Plugin& plugin)
        {
            auto v = HostedEditorView::create (plugin);
            return v != nullptr ? std::unique_ptr<HostedEditor> (new HostedEditor (owner, std::move (v))) : nullptr;
        }

        std::function<void()> onDelete;

        ~HostedEditor() override
        {
            if (onDelete)
                onDelete();
        }

        bool resizeFromPlugin (uint32_t width, uint32_t height)     { return view->resizeFromPlugin (width, height); }

        void resized() override                                     { view->setBounds (getLocalBounds()); }
        void childBoundsChanged (juce::Component*) override         { setSize (view->getWidth(), view->getHeight()); }

    private:
        HostedEditor (juce::AudioProcessor& owner, std::unique_ptr<HostedEditorView> v) : juce::AudioProcessorEditor (owner), view (std::move (v))
        {
            setSize (view->getWidth(), view->getHeight());
            addAndMakeVisible (*view);
            setResizable (view->canResize(), false);
        }

        std::unique_ptr<HostedEditorView> view;
    };

    //==============================================================================
    class HostedInstance final : public juce::AudioPluginInstance,
                               private host::Plugin::Listener,
                               private juce::Timer
    {
    public:
        HostedInstance (std::unique_ptr<host::Plugin> p, const juce::PluginDescription& d)
            : juce::AudioPluginInstance (busesFor (*p)), plugin (std::move (p)), description (d)
        {
            for (size_t i = 0; i < plugin->getNumParams(); ++i)
                addHostedParameter (std::make_unique<PluginParameter> (*plugin, i));

            plugin->setListener (this);
            midiIn.reserve (4096);
            midiOut.reserve (4096);
            startTimer (10);
        }

        ~HostedInstance() override
        {
            stopTimer();
            plugin->setListener (nullptr);
            plugin.reset();
        }

        static BusesProperties busesFor (const host::Plugin& p)
        {
            BusesProperties buses;

            if (auto n = p.getMainInputChannels())
                buses = buses.withInput ("Input", channelSetFor (n), true);

            if (auto n = p.getMainOutputChannels())
                buses = buses.withOutput ("Output", channelSetFor (n), true);

            return buses;
        }

        //==============================================================================
        const juce::String getName() const override     { return description.name; }
        void fillInPluginDescription (juce::PluginDescription& d) const override    { d = description; }

        bool acceptsMidi() const override               { return plugin->acceptsMidi(); }
        bool producesMidi() const override              { return plugin->producesMidi(); }
        bool isMidiEffect() const override              { return plugin->isMidiEffect(); }

        double getTailLengthSeconds() const override
        {
            auto tail = plugin->getTail();
            auto sr = getSampleRate() > 0.0 ? getSampleRate() : 44100.0;
            return tail == std::numeric_limits<uint32_t>::max() ? 3600.0 : tail / sr;
        }

        bool isBusesLayoutSupported (const BusesLayout& layout) const override     { return layout == getBusesLayout(); }

        //==============================================================================
        void prepareToPlay (double sampleRate, int blockSize) override
        {
            plugin->activate (sampleRate, (uint32_t) juce::jmax (blockSize, 32));
            setLatencySamples ((int) plugin->getLatency());
        }

        void releaseResources() override                { plugin->deactivate(); }
        void reset() override                           { plugin->reset(); }

        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
        {
            juce::ScopedNoDenormals noDenormals;

            midiIn.clear();
            for (auto m : midi)
            {
                if (m.numBytes < 1 || m.numBytes > 3 || midiIn.size() >= midiIn.capacity())
                    continue;

                host::MidiMessage msg;
                msg.time = (uint32_t) juce::jmax (0, m.samplePosition);
                msg.size = (uint8_t) m.numBytes;
                std::copy (m.data, m.data + m.numBytes, msg.bytes);
                midiIn.push_back (msg);
            }

            midiOut.clear();

            auto numIn = juce::jmin (getTotalNumInputChannels(), buffer.getNumChannels());
            auto numOut = juce::jmin (getTotalNumOutputChannels(), buffer.getNumChannels());

            plugin->process (buffer.getArrayOfReadPointers(), (uint32_t) numIn, buffer.getArrayOfWritePointers(), (uint32_t) numOut,
                             (uint32_t) buffer.getNumSamples(), midiIn.data(), midiIn.size(), midiOut, transport());

            for (int c = numOut; c < buffer.getNumChannels(); ++c)
                buffer.clear (c, 0, buffer.getNumSamples());

            midi.clear();
            for (auto& m : midiOut)
                midi.addEvent (m.bytes, m.size, (int) m.time);
        }

        //==============================================================================
        void getStateInformation (juce::MemoryBlock& dest) override
        {
            std::vector<uint8_t> state;

            if (plugin->saveState (state))
                dest.replaceAll (state.data(), state.size());
            else
                dest.reset();
        }

        void setStateInformation (const void* data, int size) override
        {
            if (data != nullptr && size > 0)
                plugin->loadState (data, (size_t) size);
        }

        int getNumPrograms() override                               { return 1; }
        int getCurrentProgram() override                            { return 0; }
        void setCurrentProgram (int) override                       {}
        const juce::String getProgramName (int) override            { return {}; }
        void changeProgramName (int, const juce::String&) override  {}

        //==============================================================================
        bool hasEditor() const override                 { return plugin->hasEditor(); }

        juce::AudioProcessorEditor* createEditor() override
        {
            auto e = HostedEditor::create (*this, *plugin);

            if (e != nullptr)
            {
                editor = e.get();
                e->onDelete = [this, ed = e.get()] { if (editor == ed) editor = nullptr; };
            }

            return e.release();
        }

        host::Plugin& getHostedPlugin() noexcept        { return *plugin; }
        host::Transport playHeadTransport()             { return fromPlayHead(); }

    private:
        juce::HostedAudioProcessorParameter* parameter (size_t index) const
        {
            return index < (size_t) getParameters().size() ? getHostedParameter ((int) index) : nullptr;
        }

        host::Transport transport()
        {
            if (auto* given = HostedTransport::current())
            {
                if (HostedTransport::isChecking())
                    HostedTransport::check (*given, fromPlayHead());

                return *given;
            }

            return fromPlayHead();
        }

        host::Transport fromPlayHead()
        {
            host::Transport t;

            if (auto* head = getPlayHead())
            {
                if (auto pos = head->getPosition())
                {
                    t.valid = true;
                    t.playing = pos->getIsPlaying();
                    t.recording = pos->getIsRecording();
                    t.looping = pos->getIsLooping();
                    t.bpm = pos->getBpm().orFallback (120.0);
                    t.beats = pos->getPpqPosition().orFallback (0.0);
                    t.seconds = pos->getTimeInSeconds().orFallback (t.beats * 60.0 / t.bpm);
                    t.barStartBeats = pos->getPpqPositionOfLastBarStart().orFallback (0.0);
                    t.barNumber = (int32_t) pos->getBarCount().orFallback (0);
                    t.samples = pos->getTimeInSamples().orFallback ((int64_t) std::llround (t.seconds * getSampleRate()));

                    if (auto sig = pos->getTimeSignature())
                    {
                        t.timeSigNumerator = (uint16_t) juce::jmax (1, sig->numerator);
                        t.timeSigDenominator = (uint16_t) juce::jmax (1, sig->denominator);
                    }

                    if (auto loop = pos->getLoopPoints())
                    {
                        t.loopStartBeats = loop->ppqStart;
                        t.loopEndBeats = loop->ppqEnd;
                    }
                }
            }

            return t;
        }

        // host::Plugin::Listener (message thread)
        void paramChangedByPlugin (size_t index, double value) override
        {
            if (auto* p = parameter (index))
                p->sendValueChangedMessageToListeners ((float) plugin->getParam (index).toNormalised (value));
        }

        void paramGestureBegan (size_t index) override  { if (auto* p = parameter (index)) p->beginChangeGesture(); }
        void paramGestureEnded (size_t index) override  { if (auto* p = parameter (index)) p->endChangeGesture(); }
        void paramInfoChanged() override                { updateHostDisplay (ChangeDetails().withParameterInfoChanged (true)); }
        void latencyChanged (uint32_t samples) override { setLatencySamples ((int) samples); }
        void stateChanged() override                    { updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); }

        bool editorResizeRequested (uint32_t width, uint32_t height) override
        {
            return editor != nullptr && editor->resizeFromPlugin (width, height);
        }

        void timerCallback() override                   { plugin->idle(); }

        std::unique_ptr<host::Plugin> plugin;
        juce::PluginDescription description;
        HostedEditor* editor = nullptr;
        std::vector<host::MidiMessage> midiIn, midiOut;
    };
}


//==============================================================================
host::Description toHostDescription (const juce::PluginDescription& d)                 { return toHost (d); }
juce::PluginDescription fromHostDescription (const host::Description& d, bool fileBased) { return fromHost (d, fileBased); }
juce::AudioChannelSet channelSetForHosted (uint32_t channels)                           { return channelSetFor (channels); }

host::Plugin* hostedPluginOf (juce::AudioPluginInstance* instance) noexcept
{
    if (auto* hosted = dynamic_cast<HostedInstance*> (instance))
        return &hosted->getHostedPlugin();

    return nullptr;
}

void checkAgainstPlayHead (juce::AudioPluginInstance* instance, const host::Transport& given)
{
    if (auto* hosted = dynamic_cast<HostedInstance*> (instance); hosted != nullptr && HostedTransport::isChecking())
        HostedTransport::check (given, hosted->playHeadTransport());
}

//==============================================================================
HostedPluginFormat::HostedPluginFormat (std::unique_ptr<host::Format> f)
    : format (std::move (f)), name (str (format->getName()))
{
}

HostedPluginFormat::~HostedPluginFormat() = default;

juce::String HostedPluginFormat::getName() const     { return name; }

void HostedPluginFormat::findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results, const juce::String& fileOrIdentifier)
{
    if (! fileMightContainThisPluginType (fileOrIdentifier))
        return;

    std::string error;
    auto found = format->scan (str (fileOrIdentifier), error);

    if (found.empty() && ! error.empty())
        juce::Logger::writeToLog (name + ": couldn't load " + fileOrIdentifier + ": " + str (error));

    for (auto& d : found)
        results.add (new juce::PluginDescription (fromHost (d, format->isFileBased())));
}

bool HostedPluginFormat::fileMightContainThisPluginType (const juce::String& fileOrIdentifier)
{
    return format->mightBePlugin (str (fileOrIdentifier));
}

juce::String HostedPluginFormat::getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier)
{
    return str (format->nameFromIdentifier (str (fileOrIdentifier)));
}

bool HostedPluginFormat::pluginNeedsRescanning (const juce::PluginDescription& d)
{
    return format->isFileBased() && juce::File (d.fileOrIdentifier).getLastModificationTime() != d.lastFileModTime;
}

bool HostedPluginFormat::doesPluginStillExist (const juce::PluginDescription& d)
{
    return format->exists (str (d.fileOrIdentifier));
}

juce::StringArray HostedPluginFormat::searchPathsForPlugins (const juce::FileSearchPath& directories, bool recursive, bool)
{
    std::vector<std::string> folders;

    for (int i = 0; i < directories.getNumPaths(); ++i)
        folders.push_back (str (directories.getRawString (i)));

    juce::StringArray found;

    for (auto& p : format->findPlugins (folders, recursive))
        found.add (str (p));

    return found;
}

juce::FileSearchPath HostedPluginFormat::getDefaultLocationsToSearch()
{
    juce::FileSearchPath paths;

    for (auto& p : format->defaultSearchPaths())
        paths.add (juce::File (str (p)));

    return paths;
}

void HostedPluginFormat::createPluginInstance (const juce::PluginDescription& desc, double, int, PluginCreationCallback callback)
{
    std::string error;
    auto plugin = format->create (toHost (desc), error);

    if (plugin == nullptr)
    {
        callback (nullptr, "Couldn't load " + desc.name + " (" + name + "): " + str (error));
        return;
    }

    auto d = desc;
    d.numInputChannels = (int) plugin->getMainInputChannels();
    d.numOutputChannels = (int) plugin->getMainOutputChannels();
    callback (std::make_unique<HostedInstance> (std::move (plugin), d), {});
}

//==============================================================================
namespace PluginFormats
{
    bool ownHosts()
    {
       #if ELSEWHERE_OWN_PLUGIN_HOSTS
        static const bool own = ! juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--juce-plugins")
                                 && juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_JUCE_PLUGINS", {}).isEmpty();
        return own;
       #else
        return false;
       #endif
    }

    namespace
    {
        void setUpHost()
        {
            static bool done = false;

            if (std::exchange (done, true))
                return;

            host::markMainThread();
            host::hostDetails() = { "Elsewhere", "Fuzz LLC", ELSEWHERE_SOURCE_URL, ELSEWHERE_VERSION };
        }
    }

    std::unique_ptr<juce::AudioPluginFormat> createOwn (const juce::String& formatName)
    {
        setUpHost();

        if (formatName == clap)         return std::make_unique<HostedPluginFormat> (elsewhere::clap::createFormat());
        if (formatName == vst3)         return std::make_unique<HostedPluginFormat> (elsewhere::vst3::createFormat());
       #if JUCE_MAC
        if (formatName == audioUnit)    return std::make_unique<HostedPluginFormat> (elsewhere::au::createFormat());
       #endif
        return {};
    }

    void addTo (juce::AudioPluginFormatManager& manager)
    {
        if (manager.getNumFormats() > 0)
            return;

        if (ownHosts())
        {
           #if JUCE_MAC
            manager.addFormat (createOwn (audioUnit));
           #endif
            manager.addFormat (createOwn (vst3));
        }
        else
        {
            juce::addDefaultFormatsToManager (manager);
        }

        manager.addFormat (createOwn (clap));
    }
}

} // namespace elsewhere
