// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ClapFormat.h"
#include "clap/ClapPlugin.h"

#if JUCE_MAC
 #include "platform/ClapEditorView.h"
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
namespace
{
    namespace fs = std::filesystem;

    fs::path toPath (const juce::String& s)
    {
       #if JUCE_WINDOWS
        return fs::path (s.toWideCharPointer());
       #else
        return fs::path (s.toStdString());
       #endif
    }

    juce::String fromPath (const fs::path& p)
    {
       #if JUCE_WINDOWS
        return juce::String (p.wstring().c_str());
       #else
        return juce::String::fromUTF8 (p.string().c_str());
       #endif
    }

    juce::AudioChannelSet channelSetFor (uint32_t channels)
    {
        return channels == 1 ? juce::AudioChannelSet::mono()
             : channels == 2 ? juce::AudioChannelSet::stereo()
                             : juce::AudioChannelSet::discreteChannels ((int) channels);
    }

    juce::String categoryFor (const clap::PluginInfo& info)
    {
        return info.isInstrument() ? "Instrument" : info.isNoteEffect() ? "Note Effect" : "Effect";
    }

    //==============================================================================
    class ClapInstance;

    /** One of the plug-in's parameters, as the engine sees it (0..1). */
    class ClapParameter final : public juce::HostedAudioProcessorParameter
    {
    public:
        ClapParameter (clap::Plugin& p, size_t i) : plugin (p), index (i) {}

        const clap::Plugin::Param& info() const     { return plugin.getParam (index); }

        float getValue() const override             { return (float) info().toNormalised (plugin.getParamValue (index)); }
        void setValue (float v) override            { plugin.setParamValue (index, info().fromNormalised (v)); }
        float getDefaultValue() const override      { return (float) info().toNormalised (info().defaultValue); }
        juce::String getName (int maxLength) const override     { return juce::String::fromUTF8 (info().name.c_str()).substring (0, maxLength); }
        juce::String getLabel() const override      { return {}; }
        juce::String getParameterID() const override            { return juce::String ((unsigned int) info().id); }
        bool isAutomatable() const override         { return info().isAutomatable(); }
        bool isDiscrete() const override            { return info().isStepped(); }
        bool isBoolean() const override             { return info().isStepped() && info().max - info().min == 1.0; }

        int getNumSteps() const override
        {
            if (info().isStepped())
                return juce::jmax (2, (int) std::round (info().max - info().min) + 1);

            return juce::AudioProcessor::getDefaultNumParameterSteps();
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
        clap::Plugin& plugin;
        const size_t index;
    };

    //==============================================================================
    /** The plug-in's own editor, in a native view inside Elsewhere's plug-in window. */
    class ClapEditor final : public juce::AudioProcessorEditor
    {
    public:
        static std::unique_ptr<ClapEditor> create (juce::AudioProcessor& owner, clap::Plugin& plugin)
        {
            std::unique_ptr<ClapEditor> e (new ClapEditor (owner, plugin));
            return e->attached ? std::move (e) : nullptr;
        }

        std::function<void()> onDelete;

        ~ClapEditor() override
        {
            if (onDelete)
                onDelete();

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

    private:
        ClapEditor (juce::AudioProcessor& owner, clap::Plugin& p) : juce::AudioProcessorEditor (owner), plugin (p)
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
            native = createClapEditorView (size.x, size.y);
            view.setView (native);
            releaseClapEditorView (native);   // the view component holds it now
           #elif JUCE_WINDOWS
            native = createContainerWindow ((int) w, (int) h);
            view.setHWND (native);
           #endif

            addAndMakeVisible (view);
            view.setBounds (getLocalBounds());

            attached = native != nullptr && plugin.editorAttach (native);

            if (attached)
                setResizable (plugin.editorCanResize(), false);
            else
                plugin.editorDestroy();
        }

        juce::Point<int> toLogical (uint32_t w, uint32_t h) const     { return { juce::roundToInt (w / scale), juce::roundToInt (h / scale) }; }
        juce::Point<int> toPhysical (int w, int h) const              { return { juce::roundToInt (w * scale), juce::roundToInt (h * scale) }; }

       #if JUCE_WINDOWS
        static void* createContainerWindow (int w, int h)
        {
            static const wchar_t* className = L"ElsewhereClapEditor";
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

        clap::Plugin& plugin;
        double scale = 1.0;
        bool attached = false, resizingFromPlugin = false;
    };

    //==============================================================================
    class ClapInstance final : public juce::AudioPluginInstance,
                               private clap::Plugin::Listener,
                               private juce::Timer
    {
    public:
        ClapInstance (std::unique_ptr<clap::Plugin> p, const juce::PluginDescription& d)
            : juce::AudioPluginInstance (busesFor (*p)), plugin (std::move (p)), description (d)
        {
            for (size_t i = 0; i < plugin->getNumParams(); ++i)
                addHostedParameter (std::make_unique<ClapParameter> (*plugin, i));

            plugin->setListener (this);
            midiIn.reserve (4096);
            midiOut.reserve (4096);
            startTimer (10);
        }

        ~ClapInstance() override
        {
            stopTimer();
            plugin->setListener (nullptr);
            plugin.reset();
        }

        static BusesProperties busesFor (const clap::Plugin& p)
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

        bool acceptsMidi() const override               { return ! plugin->getNoteInputs().empty(); }
        bool producesMidi() const override              { return ! plugin->getNoteOutputs().empty(); }
        bool isMidiEffect() const override              { return plugin->getInfo().isNoteEffect() && plugin->getAudioOutputs().empty(); }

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

                clap::Plugin::MidiMessage msg;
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
            auto e = ClapEditor::create (*this, *plugin);

            if (e != nullptr)
            {
                editor = e.get();
                e->onDelete = [this, ed = e.get()] { if (editor == ed) editor = nullptr; };
            }

            return e.release();
        }

    private:
        juce::HostedAudioProcessorParameter* parameter (size_t index) const
        {
            return index < (size_t) getParameters().size() ? getHostedParameter ((int) index) : nullptr;
        }

        clap::Plugin::Transport transport()
        {
            clap::Plugin::Transport t;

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

        // clap::Plugin::Listener (message thread)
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

        std::unique_ptr<clap::Plugin> plugin;
        juce::PluginDescription description;
        ClapEditor* editor = nullptr;
        std::vector<clap::Plugin::MidiMessage> midiIn, midiOut;
    };
}

//==============================================================================
void ClapPluginFormat::addTo (juce::AudioPluginFormatManager& manager)
{
    for (auto* f : manager.getFormats())
        if (f->getName() == formatName)
            return;

    clap::markMainThread();
    clap::Plugin::setHostDetails ("Elsewhere", "Fuzz LLC", ELSEWHERE_SOURCE_URL, ELSEWHERE_VERSION);
    manager.addFormat (std::make_unique<ClapPluginFormat>());
}

void ClapPluginFormat::findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results, const juce::String& fileOrIdentifier)
{
    if (! fileMightContainThisPluginType (fileOrIdentifier))
        return;

    std::string error;
    auto bundle = clap::Bundle::open (toPath (fileOrIdentifier), error);

    if (bundle == nullptr)
    {
        juce::Logger::writeToLog ("CLAP: couldn't load " + fileOrIdentifier + ": " + juce::String (error));
        return;
    }

    juce::File file (fileOrIdentifier);

    for (auto& info : bundle->getPlugins())
    {
        auto d = std::make_unique<juce::PluginDescription>();
        d->name = juce::String::fromUTF8 (info.name.c_str());
        d->descriptiveName = info.description.empty() ? d->name : juce::String::fromUTF8 (info.description.c_str());
        d->pluginFormatName = formatName;
        d->category = categoryFor (info);
        d->manufacturerName = juce::String::fromUTF8 (info.vendor.c_str());
        d->version = juce::String::fromUTF8 (info.version.c_str());
        d->fileOrIdentifier = fileOrIdentifier;
        d->lastFileModTime = file.getLastModificationTime();
        d->lastInfoUpdateTime = juce::Time::getCurrentTime();
        d->uniqueId = d->deprecatedUid = clap::idHash (info.id);
        d->isInstrument = info.isInstrument();
        d->hasSharedContainer = bundle->getPlugins().size() > 1;

        // The channel counts come from the plug-in itself
        std::string createError;
        if (auto p = clap::Plugin::create (bundle, info.id, createError))
        {
            d->numInputChannels = (int) p->getMainInputChannels();
            d->numOutputChannels = (int) p->getMainOutputChannels();
        }
        else
        {
            d->numInputChannels = info.isInstrument() ? 0 : 2;
            d->numOutputChannels = 2;
        }

        results.add (d.release());
    }
}

bool ClapPluginFormat::fileMightContainThisPluginType (const juce::String& fileOrIdentifier)
{
    juce::File f (fileOrIdentifier);
    return juce::File::isAbsolutePath (fileOrIdentifier) && clap::looksLikePlugin (toPath (fileOrIdentifier)) && f.exists();
}

juce::String ClapPluginFormat::getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier)
{
    return juce::File (fileOrIdentifier).getFileNameWithoutExtension();
}

bool ClapPluginFormat::pluginNeedsRescanning (const juce::PluginDescription& d)
{
    return juce::File (d.fileOrIdentifier).getLastModificationTime() != d.lastFileModTime;
}

bool ClapPluginFormat::doesPluginStillExist (const juce::PluginDescription& d)
{
    return juce::File (d.fileOrIdentifier).exists();
}

juce::StringArray ClapPluginFormat::searchPathsForPlugins (const juce::FileSearchPath& directories, bool recursive, bool)
{
    std::vector<fs::path> folders;

    for (int i = 0; i < directories.getNumPaths(); ++i)
        folders.push_back (toPath (directories.getRawString (i)));

    juce::StringArray found;

    for (auto& p : clap::findPlugins (folders, recursive))
        found.add (fromPath (p));

    return found;
}

juce::FileSearchPath ClapPluginFormat::getDefaultLocationsToSearch()
{
    juce::FileSearchPath paths;

    for (auto& p : clap::defaultSearchPaths())
        paths.add (juce::File (fromPath (p)));

    return paths;
}

void ClapPluginFormat::createPluginInstance (const juce::PluginDescription& desc, double, int, PluginCreationCallback callback)
{
    auto fail = [&] (const juce::String& why)
    {
        callback (nullptr, "Couldn't load " + desc.name + " (CLAP): " + why);
    };

    std::string error;
    auto bundle = clap::Bundle::open (toPath (desc.fileOrIdentifier), error);

    if (bundle == nullptr)
        return fail (juce::String (error));

    // Which plug-in in the file: by id, then by name (a file can hold many)
    const clap::PluginInfo* match = nullptr;
    auto& plugins = bundle->getPlugins();

    for (auto& p : plugins)
        if (clap::idHash (p.id) == desc.uniqueId)
            match = &p;

    if (match == nullptr)
        for (auto& p : plugins)
            if (juce::String::fromUTF8 (p.name.c_str()) == desc.name)
                match = &p;

    if (match == nullptr && plugins.size() == 1)
        match = &plugins.front();

    if (match == nullptr)
        return fail ("it's no longer in " + juce::File (desc.fileOrIdentifier).getFileName());

    auto plugin = clap::Plugin::create (bundle, match->id, error);

    if (plugin == nullptr)
        return fail (juce::String (error));

    auto d = desc;
    d.numInputChannels = (int) plugin->getMainInputChannels();
    d.numOutputChannels = (int) plugin->getMainOutputChannels();
    callback (std::make_unique<ClapInstance> (std::move (plugin), d), {});
}

} // namespace elsewhere
