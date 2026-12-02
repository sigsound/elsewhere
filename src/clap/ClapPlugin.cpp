// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ClapPlugin.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#if ! defined (_WIN32)
 #include <poll.h>
#endif

namespace elsewhere::clap
{
namespace
{
    // The thread running process() (or acting for the audio thread while none is) counts as the
    // audio thread for the plug-in's thread checks
    thread_local int audioThreadDepth = 0;

    struct AudioThreadScope
    {
        AudioThreadScope()  { ++audioThreadDepth; }
        ~AudioThreadScope() { --audioThreadDepth; }
    };

    int64_t nowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds> (steady_clock::now().time_since_epoch()).count();
    }

    // No audio for this long and the main thread may stand in for the audio thread
    constexpr int64_t audioIdleMs = 150;

    struct HostDetails
    {
        std::string name = "Elsewhere", vendor = "Fuzz LLC", url, version = "1";
    };

    HostDetails& hostDetails()
    {
        static HostDetails d;
        return d;
    }

    const char* windowApi()
    {
       #if defined (__APPLE__)
        return CLAP_WINDOW_API_COCOA;
       #elif defined (_WIN32)
        return CLAP_WINDOW_API_WIN32;
       #else
        return CLAP_WINDOW_API_X11;
       #endif
    }
}

//==============================================================================
double Plugin::Param::toNormalised (double plain) const
{
    return max > min ? std::clamp ((plain - min) / (max - min), 0.0, 1.0) : 0.0;
}

double Plugin::Param::fromNormalised (double normalised) const
{
    auto v = min + std::clamp (normalised, 0.0, 1.0) * (max - min);
    return isStepped() ? std::round (v) : v;
}

//==============================================================================
/** The host side of each CLAP extension Elsewhere supports. */
struct HostExtensions
{
    static Plugin* self (const clap_host_t* h)   { return Plugin::from (h); }

    // log
    static void log (const clap_host_t*, clap_log_severity severity, const char* msg)
    {
        if (severity >= CLAP_LOG_WARNING && msg != nullptr)
            std::fprintf (stderr, "CLAP: %s\n", msg);
    }

    // thread-check
    static bool isMain (const clap_host_t*)         { return isMainThread(); }
    static bool isAudio (const clap_host_t*)        { return audioThreadDepth > 0; }

    // params
    static void paramsRescan (const clap_host_t* h, clap_param_rescan_flags flags)   { self (h)->rescanFlags |= flags; }
    static void paramsClear (const clap_host_t*, clap_id, clap_param_clear_flags)    {}
    static void paramsRequestFlush (const clap_host_t* h)                            { self (h)->flushRequested = true; }

    // audio-ports and note-ports: the layout is fixed once the plug-in is in a track
    static bool audioPortsFlagSupported (const clap_host_t*, uint32_t flag)    { return flag == CLAP_AUDIO_PORTS_RESCAN_NAMES; }
    static void audioPortsRescan (const clap_host_t*, uint32_t)                {}
    static uint32_t noteDialects (const clap_host_t*)                          { return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI; }
    static void notePortsRescan (const clap_host_t*, uint32_t)                 {}

    // state, latency, tail
    static void stateMarkDirty (const clap_host_t* h)       { self (h)->stateDirty = true; }
    static void latencyChanged (const clap_host_t* h)       { self (h)->latencyChangedFlag = true; }
    static void tailChanged (const clap_host_t*)            {}

    // gui
    static void guiResizeHintsChanged (const clap_host_t*)  {}

    static bool guiRequestResize (const clap_host_t* h, uint32_t width, uint32_t height)
    {
        auto* p = self (h);

        if (isMainThread())
            return p->listener != nullptr && p->listener->editorResizeRequested (width, height);

        p->pendingResizeW = width;
        p->pendingResizeH = height;
        return true;
    }

    static bool guiRequestShow (const clap_host_t*)         { return false; }
    static bool guiRequestHide (const clap_host_t*)         { return false; }
    static void guiClosed (const clap_host_t* h, bool)      { self (h)->editorClosedFlag = true; }

    // timer-support
    static bool registerTimer (const clap_host_t* h, uint32_t periodMs, clap_id* timerId)
    {
        if (timerId == nullptr)
            return false;

        auto* p = self (h);
        periodMs = std::max<uint32_t> (periodMs, 1);
        auto id = p->nextTimerId++;
        p->timers.push_back ({ id, periodMs, std::chrono::steady_clock::now() + std::chrono::milliseconds (periodMs) });
        *timerId = id;
        return true;
    }

    static bool unregisterTimer (const clap_host_t* h, clap_id timerId)
    {
        auto& timers = self (h)->timers;
        auto it = std::find_if (timers.begin(), timers.end(), [timerId] (auto& t) { return t.id == timerId; });

        if (it == timers.end())
            return false;

        timers.erase (it);
        return true;
    }

    // posix-fd-support
    static bool registerFd (const clap_host_t* h, int fd, clap_posix_fd_flags_t flags)
    {
        auto& fds = self (h)->fds;

        for (auto& f : fds)
            if (f.fd == fd)
                return false;

        fds.push_back ({ fd, flags });
        return true;
    }

    static bool modifyFd (const clap_host_t* h, int fd, clap_posix_fd_flags_t flags)
    {
        for (auto& f : self (h)->fds)
            if (f.fd == fd) { f.flags = flags; return true; }

        return false;
    }

    static bool unregisterFd (const clap_host_t* h, int fd)
    {
        auto& fds = self (h)->fds;
        auto it = std::find_if (fds.begin(), fds.end(), [fd] (auto& f) { return f.fd == fd; });

        if (it == fds.end())
            return false;

        fds.erase (it);
        return true;
    }

    static inline const clap_host_log_t logExt { log };
    static inline const clap_host_thread_check_t threadCheckExt { isMain, isAudio };
    static inline const clap_host_params_t paramsExt { paramsRescan, paramsClear, paramsRequestFlush };
    static inline const clap_host_audio_ports_t audioPortsExt { audioPortsFlagSupported, audioPortsRescan };
    static inline const clap_host_note_ports_t notePortsExt { noteDialects, notePortsRescan };
    static inline const clap_host_state_t stateExt { stateMarkDirty };
    static inline const clap_host_latency_t latencyExt { latencyChanged };
    static inline const clap_host_tail_t tailExt { tailChanged };
    static inline const clap_host_gui_t guiExt { guiResizeHintsChanged, guiRequestResize, guiRequestShow, guiRequestHide, guiClosed };
    static inline const clap_host_timer_support_t timerExt { registerTimer, unregisterTimer };
    static inline const clap_host_posix_fd_support_t fdExt { registerFd, modifyFd, unregisterFd };
};

Plugin* Plugin::from (const clap_host_t* h)
{
    return static_cast<Plugin*> (h->host_data);
}

const void* Plugin::getHostExtension (const clap_host_t*, const char* id)
{
    if (id == nullptr)
        return nullptr;

    auto is = [id] (const char* name) { return std::strcmp (id, name) == 0; };

    if (is (CLAP_EXT_LOG))              return &HostExtensions::logExt;
    if (is (CLAP_EXT_THREAD_CHECK))     return &HostExtensions::threadCheckExt;
    if (is (CLAP_EXT_PARAMS))           return &HostExtensions::paramsExt;
    if (is (CLAP_EXT_AUDIO_PORTS))      return &HostExtensions::audioPortsExt;
    if (is (CLAP_EXT_NOTE_PORTS))       return &HostExtensions::notePortsExt;
    if (is (CLAP_EXT_STATE))            return &HostExtensions::stateExt;
    if (is (CLAP_EXT_LATENCY))          return &HostExtensions::latencyExt;
    if (is (CLAP_EXT_TAIL))             return &HostExtensions::tailExt;
    if (is (CLAP_EXT_GUI))              return &HostExtensions::guiExt;
    if (is (CLAP_EXT_TIMER_SUPPORT))    return &HostExtensions::timerExt;
   #if ! defined (_WIN32)
    if (is (CLAP_EXT_POSIX_FD_SUPPORT)) return &HostExtensions::fdExt;
   #endif
    return nullptr;
}

void Plugin::requestRestart (const clap_host_t* h)     { from (h)->restartRequested = true; }
void Plugin::requestProcess (const clap_host_t*)       {}   // Elsewhere always processes active plug-ins
void Plugin::requestCallback (const clap_host_t* h)    { from (h)->callbackRequested = true; }

void Plugin::setHostDetails (const std::string& name, const std::string& vendor, const std::string& url, const std::string& version)
{
    hostDetails() = { name, vendor, url, version };
}

//==============================================================================
std::unique_ptr<Plugin> Plugin::create (std::shared_ptr<Bundle> bundle, const std::string& pluginId, std::string& error)
{
    if (bundle == nullptr)
    {
        error = "the plug-in file isn't loaded";
        return {};
    }

    auto* pluginInfo = bundle->findPlugin (pluginId);

    if (pluginInfo == nullptr)
    {
        error = "the file no longer contains " + pluginId;
        return {};
    }

    std::unique_ptr<Plugin> p (new Plugin());
    p->bundle = bundle;
    p->info = *pluginInfo;

    auto& details = hostDetails();
    p->host.clap_version = CLAP_VERSION;
    p->host.host_data = p.get();
    p->host.name = details.name.c_str();
    p->host.vendor = details.vendor.c_str();
    p->host.url = details.url.c_str();
    p->host.version = details.version.c_str();
    p->host.get_extension = getHostExtension;
    p->host.request_restart = requestRestart;
    p->host.request_process = requestProcess;
    p->host.request_callback = requestCallback;

    p->inList.ctx = p.get();
    p->inList.size = [] (const clap_input_events_t* l) { return (uint32_t) static_cast<Plugin*> (l->ctx)->inEvents.size(); };
    p->inList.get = [] (const clap_input_events_t* l, uint32_t i) -> const clap_event_header_t*
    {
        auto& events = static_cast<Plugin*> (l->ctx)->inEvents;
        return i < events.size() ? &events[i].header : nullptr;
    };

    p->outList.ctx = p.get();
    p->outList.try_push = [] (const clap_output_events_t* l, const clap_event_header_t* e)
    {
        if (e != nullptr)
            static_cast<Plugin*> (l->ctx)->handleOutputEvent (*e);
        return true;
    };

    auto* factory = bundle->getFactory();
    p->plugin = factory->create_plugin != nullptr ? factory->create_plugin (factory, &p->host, pluginId.c_str()) : nullptr;

    if (p->plugin == nullptr)
    {
        error = "the plug-in couldn't be created";
        return {};
    }

    if (p->plugin->init == nullptr || ! p->plugin->init (p->plugin))
    {
        p->plugin->destroy (p->plugin);
        p->plugin = nullptr;
        error = "the plug-in failed to start";
        return {};
    }

    auto get = [&p] (const char* id) { return p->plugin->get_extension != nullptr ? p->plugin->get_extension (p->plugin, id) : nullptr; };
    p->ext.params     = static_cast<const clap_plugin_params_t*> (get (CLAP_EXT_PARAMS));
    p->ext.audioPorts = static_cast<const clap_plugin_audio_ports_t*> (get (CLAP_EXT_AUDIO_PORTS));
    p->ext.notePorts  = static_cast<const clap_plugin_note_ports_t*> (get (CLAP_EXT_NOTE_PORTS));
    p->ext.state      = static_cast<const clap_plugin_state_t*> (get (CLAP_EXT_STATE));
    p->ext.latency    = static_cast<const clap_plugin_latency_t*> (get (CLAP_EXT_LATENCY));
    p->ext.tail       = static_cast<const clap_plugin_tail_t*> (get (CLAP_EXT_TAIL));
    p->ext.gui        = static_cast<const clap_plugin_gui_t*> (get (CLAP_EXT_GUI));
    p->ext.timers     = static_cast<const clap_plugin_timer_support_t*> (get (CLAP_EXT_TIMER_SUPPORT));
    p->ext.fds        = static_cast<const clap_plugin_posix_fd_support_t*> (get (CLAP_EXT_POSIX_FD_SUPPORT));

    p->queryPorts();
    p->queryParams();
    return p;
}

Plugin::~Plugin()
{
    if (plugin == nullptr)
        return;

    editorDestroy();
    deactivate();
    plugin->destroy (plugin);
    plugin = nullptr;
}

//==============================================================================
void Plugin::queryPorts()
{
    audioInputs.clear();
    audioOutputs.clear();
    noteInputs.clear();
    noteOutputs.clear();

    if (ext.audioPorts != nullptr)
    {
        for (bool isInput : { true, false })
        {
            auto& ports = isInput ? audioInputs : audioOutputs;
            auto count = ext.audioPorts->count (plugin, isInput);

            for (uint32_t i = 0; i < count; ++i)
            {
                clap_audio_port_info_t pi {};

                if (ext.audioPorts->get (plugin, i, isInput, &pi))
                    ports.push_back ({ pi.id, pi.name, pi.channel_count, (pi.flags & CLAP_AUDIO_PORT_IS_MAIN) != 0 });
            }
        }
    }

    if (ext.notePorts != nullptr)
    {
        for (bool isInput : { true, false })
        {
            auto& ports = isInput ? noteInputs : noteOutputs;
            auto count = ext.notePorts->count (plugin, isInput);

            for (uint32_t i = 0; i < count; ++i)
            {
                clap_note_port_info_t pi {};

                if (ext.notePorts->get (plugin, i, isInput, &pi))
                    ports.push_back ({ pi.id, pi.name, pi.supported_dialects, pi.preferred_dialect });
            }
        }
    }

    // Notes go to the first note port: as CLAP note events unless it would rather have MIDI.
    // Everything else (controllers, pitch bend) goes as MIDI where it takes MIDI.
    if (! noteInputs.empty())
    {
        auto& port = noteInputs.front();
        bool takesClap = (port.dialects & CLAP_NOTE_DIALECT_CLAP) != 0;
        bool takesMidi = (port.dialects & (CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI_MPE)) != 0;
        sendMidi = takesMidi;
        sendClapNotes = takesClap && ! (takesMidi && port.preferredDialect != CLAP_NOTE_DIALECT_CLAP);
    }
}

void Plugin::queryParams()
{
    params.clear();
    paramIndexById.clear();

    if (ext.params != nullptr)
    {
        auto count = ext.params->count (plugin);

        for (uint32_t i = 0; i < count; ++i)
        {
            clap_param_info_t pi {};

            if (! ext.params->get_info (plugin, i, &pi) || paramIndexById.count (pi.id) != 0)
                continue;

            Param p;
            p.id = pi.id;
            p.name = pi.name;
            p.module = pi.module;
            p.min = std::isfinite (pi.min_value) ? pi.min_value : 0.0;
            p.max = std::isfinite (pi.max_value) ? pi.max_value : 1.0;
            p.defaultValue = std::clamp (std::isfinite (pi.default_value) ? pi.default_value : p.min, p.min, std::max (p.min, p.max));
            p.flags = pi.flags;
            p.cookie = pi.cookie;
            paramIndexById[p.id] = params.size();
            params.push_back (std::move (p));
        }
    }

    auto n = params.size();
    values = std::make_unique<std::atomic<double>[]> (n);
    pendingValues = std::make_unique<std::atomic<double>[]> (n);
    pendingFlags = std::make_unique<std::atomic<bool>[]> (n);

    for (size_t i = 0; i < n; ++i)
        values[i] = params[i].defaultValue;

    refreshParamValues (false);
}

void Plugin::refreshParamValues (bool notify)
{
    if (ext.params == nullptr)
        return;

    for (size_t i = 0; i < params.size(); ++i)
    {
        double v = 0.0;

        if (ext.params->get_value (plugin, params[i].id, &v) && std::isfinite (v))
        {
            auto old = values[i].exchange (v);

            if (notify && listener != nullptr && (old < v || old > v))
                listener->paramChangedByPlugin (i, v);
        }
    }
}

std::optional<size_t> Plugin::indexOfParam (clap_id id) const
{
    if (auto it = paramIndexById.find (id); it != paramIndexById.end())
        return it->second;

    return std::nullopt;
}

void Plugin::setParamValue (size_t index, double plainValue)
{
    if (index >= params.size() || ! std::isfinite (plainValue))
        return;

    auto& p = params[index];
    plainValue = std::clamp (plainValue, p.min, std::max (p.min, p.max));
    values[index].store (plainValue, std::memory_order_relaxed);
    pendingValues[index].store (plainValue, std::memory_order_relaxed);
    pendingFlags[index].store (true, std::memory_order_release);
    anyPending.store (true, std::memory_order_release);
}

void Plugin::takePendingParams()
{
    if (! anyPending.exchange (false, std::memory_order_acq_rel))
        return;

    for (size_t i = 0; i < params.size(); ++i)
    {
        if (! pendingFlags[i].exchange (false, std::memory_order_acq_rel))
            continue;

        AnyEvent e {};
        e.param.header = { sizeof (clap_event_param_value_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        e.param.param_id = params[i].id;
        e.param.cookie = params[i].cookie;
        e.param.note_id = -1;
        e.param.port_index = -1;
        e.param.channel = -1;
        e.param.key = -1;
        e.param.value = pendingValues[i].load (std::memory_order_relaxed);

        if (! pushEvent (e))
        {
            // Out of room: keep it for the next block
            pendingFlags[i] = true;
            anyPending = true;
        }
    }
}

std::string Plugin::paramValueToText (size_t index, double plainValue) const
{
    if (index >= params.size())
        return {};

    if (ext.params != nullptr && ext.params->value_to_text != nullptr && isMainThread())
    {
        char buffer[256] = {};

        if (ext.params->value_to_text (plugin, params[index].id, plainValue, buffer, sizeof (buffer)))
            return buffer;
    }

    char buffer[64];
    std::snprintf (buffer, sizeof (buffer), params[index].isStepped() ? "%.0f" : "%.3f", plainValue);
    return buffer;
}

std::optional<double> Plugin::paramTextToValue (size_t index, const std::string& text) const
{
    if (index >= params.size())
        return std::nullopt;

    double v = 0.0;

    if (ext.params != nullptr && ext.params->text_to_value != nullptr && isMainThread()
         && ext.params->text_to_value (plugin, params[index].id, text.c_str(), &v) && std::isfinite (v))
        return v;

    char* end = nullptr;
    v = std::strtod (text.c_str(), &end);
    return end != text.c_str() && std::isfinite (v) ? std::optional<double> (v) : std::nullopt;
}

//==============================================================================
bool Plugin::activate (double newSampleRate, uint32_t maxFramesPerBlock)
{
    std::lock_guard<std::mutex> sl (processLock);

    if (active)
    {
        stopProcessingLocked();
        plugin->deactivate (plugin);
        active = false;
    }

    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    maxFrames = std::max<uint32_t> (maxFramesPerBlock, 32);

    auto prepare = [this] (const std::vector<AudioPort>& ports, std::vector<std::vector<float>>& scratch,
                           std::vector<std::vector<float*>>& pointers, std::vector<clap_audio_buffer_t>& buffers)
    {
        scratch.assign (ports.size(), {});
        pointers.assign (ports.size(), {});
        buffers.assign (ports.size(), {});

        for (size_t i = 0; i < ports.size(); ++i)
        {
            scratch[i].assign ((size_t) ports[i].channels * maxFrames, 0.0f);
            pointers[i].resize (ports[i].channels);

            for (uint32_t c = 0; c < ports[i].channels; ++c)
                pointers[i][c] = scratch[i].data() + (size_t) c * maxFrames;

            buffers[i].data32 = pointers[i].data();
            buffers[i].data64 = nullptr;
            buffers[i].channel_count = ports[i].channels;
            buffers[i].latency = 0;
            buffers[i].constant_mask = 0;
        }
    };

    prepare (audioInputs, inputScratch, inputPointers, inputBuffers);
    prepare (audioOutputs, outputScratch, outputPointers, outputBuffers);
    inEvents.clear();
    inEvents.reserve (4096 + params.size());

    if (! plugin->activate (plugin, sampleRate, 1, maxFrames))
        return false;

    active = true;
    steadyTime = 0;
    restartRequested = false;
    return true;
}

void Plugin::deactivate()
{
    std::lock_guard<std::mutex> sl (processLock);

    if (! active)
        return;

    stopProcessingLocked();
    plugin->deactivate (plugin);
    active = false;
}

void Plugin::stopProcessingLocked()
{
    if (! processing)
        return;

    // The audio thread has gone quiet: stand in for it
    AudioThreadScope scope;
    plugin->stop_processing (plugin);
    processing = false;
}

bool Plugin::audioIsIdle() const
{
    return ! active || nowMs() - lastProcessMs.load() > audioIdleMs;
}

void Plugin::restartNow()
{
    std::lock_guard<std::mutex> sl (processLock);

    if (! active)
    {
        restartRequested = false;
        return;
    }

    if (processing)
    {
        if (! audioIsIdle())
            return;     // the audio thread stops processing at its next block; restart after that

        stopProcessingLocked();
    }

    plugin->deactivate (plugin);
    active = false;

    if (plugin->activate (plugin, sampleRate, 1, maxFrames))
    {
        active = true;
        steadyTime = 0;
    }

    restartRequested = false;
    latencyChangedFlag = true;
}

//==============================================================================
bool Plugin::pushEvent (const AnyEvent& e)
{
    if (inEvents.size() >= inEvents.capacity())
        return false;   // never allocate on the audio thread

    inEvents.push_back (e);
    return true;
}

void Plugin::process (const float* const* inputs, uint32_t numInputs, float* const* outputs, uint32_t numOutputs,
                      uint32_t numFrames, const MidiMessage* midiIn, size_t numMidiIn,
                      std::vector<MidiMessage>& midiOut, const Transport& t)
{
    AudioThreadScope scope;

    auto silence = [&]
    {
        for (uint32_t c = 0; c < numOutputs; ++c)
            std::fill (outputs[c], outputs[c] + numFrames, 0.0f);
    };

    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (! sl.owns_lock() || ! active)
    {
        silence();
        return;
    }

    lastProcessMs = nowMs();

    if (restartRequested)
    {
        if (processing)
        {
            plugin->stop_processing (plugin);
            processing = false;
        }

        silence();
        return;
    }

    if (! processing)
    {
        if (! plugin->start_processing (plugin))
        {
            silence();
            return;
        }

        processing = true;
    }

    clap_event_transport_t transport {};
    const clap_event_transport_t* transportPtr = nullptr;

    if (t.valid)
    {
        auto beatTime = [] (double beats) { return (clap_beattime) std::llround (beats * (double) CLAP_BEATTIME_FACTOR); };

        transport.header = { sizeof (clap_event_transport_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
        transport.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_SECONDS_TIMELINE
                            | CLAP_TRANSPORT_HAS_TIME_SIGNATURE
                            | (t.playing ? CLAP_TRANSPORT_IS_PLAYING : 0u)
                            | (t.recording ? CLAP_TRANSPORT_IS_RECORDING : 0u)
                            | (t.looping ? CLAP_TRANSPORT_IS_LOOP_ACTIVE : 0u);
        transport.song_pos_beats = beatTime (t.beats);
        transport.song_pos_seconds = (clap_sectime) std::llround (t.seconds * (double) CLAP_SECTIME_FACTOR);
        transport.tempo = t.bpm;
        transport.tempo_inc = 0.0;
        transport.loop_start_beats = beatTime (t.loopStartBeats);
        transport.loop_end_beats = beatTime (t.loopEndBeats);
        auto secondsPerBeat = t.bpm > 0.0 ? 60.0 / t.bpm : 0.5;
        transport.loop_start_seconds = (clap_sectime) std::llround (t.loopStartBeats * secondsPerBeat * (double) CLAP_SECTIME_FACTOR);
        transport.loop_end_seconds = (clap_sectime) std::llround (t.loopEndBeats * secondsPerBeat * (double) CLAP_SECTIME_FACTOR);
        transport.bar_start = beatTime (t.barStartBeats);
        transport.bar_number = t.barNumber;
        transport.tsig_num = t.timeSigNumerator;
        transport.tsig_denom = t.timeSigDenominator;
        transportPtr = &transport;
    }

    currentMidiOut = &midiOut;
    size_t midiIndex = 0;

    for (uint32_t start = 0; start < numFrames; start += maxFrames)
    {
        auto frames = std::min (maxFrames, numFrames - start);

        // Our own copy of the inputs, so the plug-in can write outputs over the same memory
        for (size_t port = 0; port < audioInputs.size(); ++port)
        {
            for (uint32_t c = 0; c < audioInputs[port].channels; ++c)
            {
                auto* dest = inputPointers[port][c];

                if (port == 0 && c < numInputs)
                    std::copy (inputs[c] + start, inputs[c] + start + frames, dest);
                else
                    std::fill (dest, dest + frames, 0.0f);
            }
        }

        // The main output writes straight into the host's buffer; other ports into our own
        for (size_t port = 0; port < audioOutputs.size(); ++port)
            for (uint32_t c = 0; c < audioOutputs[port].channels; ++c)
                outputPointers[port][c] = (port == 0 && c < numOutputs) ? outputs[c] + start
                                                                         : outputScratch[port].data() + (size_t) c * maxFrames;

        processChunk (start, frames, numOutputs, midiIn, numMidiIn, midiIndex, transportPtr, start == 0, start + frames >= numFrames);
    }

    // Host channels the plug-in has no output for
    for (uint32_t c = getMainOutputChannels(); c < numOutputs; ++c)
        std::fill (outputs[c], outputs[c] + numFrames, 0.0f);

    currentMidiOut = nullptr;
}

void Plugin::processChunk (uint32_t start, uint32_t frames, uint32_t numOutputs,
                           const MidiMessage* midiIn, size_t numMidiIn, size_t& midiIndex,
                           const clap_event_transport_t* transport, bool firstChunk, bool lastChunk)
{
    inEvents.clear();
    currentChunkStart = start;

    if (firstChunk)
        takePendingParams();

    auto end = start + frames;

    // This chunk's MIDI (the last chunk takes any stragglers timed past the block)
    while (midiIndex < numMidiIn && (midiIn[midiIndex].time < end || lastChunk))
    {
        auto& m = midiIn[midiIndex];
        auto time = (uint32_t) std::min<int64_t> (std::max<int64_t> ((int64_t) m.time - start, 0), frames - 1);
        ++midiIndex;

        if (m.size == 0 || noteInputs.empty())
            continue;

        auto status = (uint8_t) (m.bytes[0] & 0xf0);
        auto channel = (int16_t) (m.bytes[0] & 0x0f);
        bool isNote = (status == 0x90 || status == 0x80) && m.size >= 3;

        AnyEvent e {};

        if (isNote && sendClapNotes)
        {
            bool on = status == 0x90 && m.bytes[2] > 0;
            e.note.header = { sizeof (clap_event_note_t), time, CLAP_CORE_EVENT_SPACE_ID,
                              (uint16_t) (on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0 };
            e.note.note_id = -1;
            e.note.port_index = 0;
            e.note.channel = channel;
            e.note.key = (int16_t) (m.bytes[1] & 0x7f);
            e.note.velocity = on ? m.bytes[2] / 127.0 : (status == 0x80 ? m.bytes[2] / 127.0 : 0.0);
        }
        else if (sendMidi)
        {
            e.midi.header = { sizeof (clap_event_midi_t), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0 };
            e.midi.port_index = 0;
            std::copy (m.bytes, m.bytes + 3, e.midi.data);
        }
        else
        {
            continue;
        }

        pushEvent (e);
    }

    clap_process_t proc {};
    proc.steady_time = steadyTime;
    proc.frames_count = frames;
    proc.transport = transport;
    proc.audio_inputs = inputBuffers.data();
    proc.audio_inputs_count = (uint32_t) inputBuffers.size();
    proc.audio_outputs = outputBuffers.data();
    proc.audio_outputs_count = (uint32_t) outputBuffers.size();
    proc.in_events = &inList;
    proc.out_events = &outList;

    for (auto& b : outputBuffers)
        b.constant_mask = 0;

    auto status = plugin->process (plugin, &proc);
    steadyTime += frames;

    if (status == CLAP_PROCESS_ERROR && ! audioOutputs.empty())
        for (uint32_t c = 0; c < std::min (numOutputs, audioOutputs[0].channels); ++c)
            std::fill (outputPointers[0][c], outputPointers[0][c] + frames, 0.0f);
}

void Plugin::handleOutputEvent (const clap_event_header_t& h)
{
    if (h.space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;

    auto addMidi = [this, &h] (uint8_t b0, uint8_t b1, uint8_t b2)
    {
        auto* out = currentMidiOut;

        if (out != nullptr && out->size() < out->capacity())
        {
            MidiMessage m;
            m.time = h.time + currentChunkStart;
            m.size = (b0 & 0xf0) == 0xc0 || (b0 & 0xf0) == 0xd0 ? 2 : 3;
            m.bytes[0] = b0; m.bytes[1] = b1; m.bytes[2] = b2;
            out->push_back (m);
        }
    };

    switch (h.type)
    {
        case CLAP_EVENT_PARAM_VALUE:
        {
            auto& e = reinterpret_cast<const clap_event_param_value_t&> (h);

            if (e.note_id >= 0 || e.key >= 0)
                break;  // per-note changes don't map onto one host parameter

            if (auto index = indexOfParam (e.param_id); index && std::isfinite (e.value))
            {
                values[*index].store (e.value, std::memory_order_relaxed);
                fromPlugin.push ({ ParamEvent::changed, (uint32_t) *index, e.value });
            }
            break;
        }

        case CLAP_EVENT_PARAM_GESTURE_BEGIN:
        case CLAP_EVENT_PARAM_GESTURE_END:
        {
            auto& e = reinterpret_cast<const clap_event_param_gesture_t&> (h);

            if (auto index = indexOfParam (e.param_id))
                fromPlugin.push ({ h.type == CLAP_EVENT_PARAM_GESTURE_BEGIN ? ParamEvent::began : ParamEvent::ended, (uint32_t) *index, 0.0 });
            break;
        }

        case CLAP_EVENT_NOTE_ON:
        case CLAP_EVENT_NOTE_OFF:
        {
            auto& e = reinterpret_cast<const clap_event_note_t&> (h);

            if (e.key < 0 || e.key > 127)
                break;

            auto channel = (uint8_t) (e.channel >= 0 && e.channel < 16 ? e.channel : 0);
            auto velocity = (uint8_t) std::clamp ((int) std::lround (e.velocity * 127.0), 0, 127);

            if (h.type == CLAP_EVENT_NOTE_ON)
                addMidi ((uint8_t) (0x90 | channel), (uint8_t) e.key, (uint8_t) std::max<int> (velocity, 1));
            else
                addMidi ((uint8_t) (0x80 | channel), (uint8_t) e.key, velocity);
            break;
        }

        case CLAP_EVENT_MIDI:
        {
            auto& e = reinterpret_cast<const clap_event_midi_t&> (h);
            addMidi (e.data[0], e.data[1], e.data[2]);
            break;
        }

        default:
            break;
    }
}

void Plugin::reset()
{
    AudioThreadScope scope;
    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (sl.owns_lock() && active && plugin->reset != nullptr)
        plugin->reset (plugin);
}

//==============================================================================
bool Plugin::flushParamsOnMainThread()
{
    if (ext.params == nullptr || ext.params->flush == nullptr)
    {
        anyPending = false;
        flushRequested = false;
        return false;
    }

    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (! sl.owns_lock())
        return false;

    // An active plug-in flushes on the audio thread: with no audio running, stand in for it
    std::optional<AudioThreadScope> scope;
    if (active)
        scope.emplace();

    inEvents.clear();
    currentChunkStart = 0;
    flushRequested = false;
    takePendingParams();
    ext.params->flush (plugin, &inList, &outList);
    inEvents.clear();
    return true;
}

void Plugin::idle()
{
    if (plugin == nullptr)
        return;

    if (callbackRequested.exchange (false) && plugin->on_main_thread != nullptr)
        plugin->on_main_thread (plugin);

    if (restartRequested)
        restartNow();

    if ((anyPending || flushRequested) && audioIsIdle())
        flushParamsOnMainThread();

    // Changes the plug-in made (in its editor, or while processing)
    ParamEvent e;

    while (fromPlugin.pop (e))
    {
        if (listener == nullptr || e.index >= params.size())
            continue;

        switch (e.type)
        {
            case ParamEvent::changed: listener->paramChangedByPlugin (e.index, e.value); break;
            case ParamEvent::began:   listener->paramGestureBegan (e.index); break;
            case ParamEvent::ended: listener->paramGestureEnded (e.index); break;
        }
    }

    if (auto flags = rescanFlags.exchange (0); flags != 0)
    {
        if ((flags & (CLAP_PARAM_RESCAN_INFO | CLAP_PARAM_RESCAN_ALL)) != 0 && ext.params != nullptr)
        {
            // Names and ranges can change; the list itself stays as the host first saw it
            auto count = ext.params->count (plugin);

            for (uint32_t i = 0; i < count; ++i)
            {
                clap_param_info_t pi {};

                if (ext.params->get_info (plugin, i, &pi))
                {
                    if (auto index = indexOfParam (pi.id))
                    {
                        auto& p = params[*index];
                        p.name = pi.name;
                        p.module = pi.module;
                        p.flags = pi.flags;
                        p.cookie = pi.cookie;

                        if (std::isfinite (pi.min_value) && std::isfinite (pi.max_value) && pi.max_value >= pi.min_value)
                        {
                            p.min = pi.min_value;
                            p.max = pi.max_value;
                        }
                    }
                }
            }
        }

        if ((flags & (CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_ALL)) != 0)
            refreshParamValues (true);

        if (listener != nullptr)
            listener->paramInfoChanged();
    }

    if (latencyChangedFlag.exchange (false) && listener != nullptr)
        listener->latencyChanged (getLatency());

    if (stateDirty.exchange (false) && listener != nullptr)
        listener->stateChanged();

    if (auto w = pendingResizeW.exchange (0), h = pendingResizeH.exchange (0); w > 0 && h > 0 && listener != nullptr)
        listener->editorResizeRequested (w, h);

    if (editorClosedFlag.exchange (false) && listener != nullptr)
        listener->editorClosed();

    // Timers. A callback may add or remove timers, so work from a copy of the due ones.
    if (ext.timers != nullptr && ! timers.empty())
    {
        auto now = std::chrono::steady_clock::now();
        std::vector<clap_id> due;

        for (auto& t : timers)
        {
            if (t.due <= now)
            {
                due.push_back (t.id);
                t.due = now + std::chrono::milliseconds (t.periodMs);
            }
        }

        for (auto id : due)
            if (std::any_of (timers.begin(), timers.end(), [id] (auto& t) { return t.id == id; }))
                ext.timers->on_timer (plugin, id);
    }

   #if ! defined (_WIN32)
    if (ext.fds != nullptr && ! fds.empty())
    {
        std::vector<pollfd> polls;

        for (auto& f : fds)
        {
            pollfd p {};
            p.fd = f.fd;
            p.events = (short) (((f.flags & CLAP_POSIX_FD_READ) ? POLLIN : 0) | ((f.flags & CLAP_POSIX_FD_WRITE) ? POLLOUT : 0));
            polls.push_back (p);
        }

        if (poll (polls.data(), (nfds_t) polls.size(), 0) > 0)
        {
            for (auto& p : polls)
            {
                uint32_t flags = ((p.revents & POLLIN) ? CLAP_POSIX_FD_READ : 0u)
                               | ((p.revents & POLLOUT) ? CLAP_POSIX_FD_WRITE : 0u)
                               | ((p.revents & (POLLERR | POLLHUP | POLLNVAL)) ? CLAP_POSIX_FD_ERROR : 0u);

                if (flags != 0 && std::any_of (fds.begin(), fds.end(), [&p] (auto& f) { return f.fd == p.fd; }))
                    ext.fds->on_fd (plugin, p.fd, flags);
            }
        }
    }
   #endif
}

//==============================================================================
bool Plugin::saveState (std::vector<uint8_t>& out)
{
    out.clear();

    if (ext.state == nullptr)
        return false;

    // Host changes still waiting for audio should be in the saved state
    if (anyPending && audioIsIdle())
        flushParamsOnMainThread();

    clap_ostream_t stream {};
    stream.ctx = &out;
    stream.write = [] (const clap_ostream_t* s, const void* buffer, uint64_t size) -> int64_t
    {
        auto* v = static_cast<std::vector<uint8_t>*> (s->ctx);
        auto* bytes = static_cast<const uint8_t*> (buffer);
        v->insert (v->end(), bytes, bytes + size);
        return (int64_t) size;
    };

    return ext.state->save (plugin, &stream);
}

bool Plugin::loadState (const void* data, size_t size)
{
    if (ext.state == nullptr)
        return false;

    struct Reader { const uint8_t* data; size_t size, pos; } reader { static_cast<const uint8_t*> (data), size, 0 };

    clap_istream_t stream {};
    stream.ctx = &reader;
    stream.read = [] (const clap_istream_t* s, void* buffer, uint64_t wanted) -> int64_t
    {
        auto* r = static_cast<Reader*> (s->ctx);
        auto n = (size_t) std::min<uint64_t> (wanted, r->size - r->pos);

        if (n > 0)
            std::memcpy (buffer, r->data + r->pos, n);

        r->pos += n;
        return (int64_t) n;
    };

    auto ok = ext.state->load (plugin, &stream);
    refreshParamValues (true);
    return ok;
}

uint32_t Plugin::getLatency() const
{
    return ext.latency != nullptr && active ? ext.latency->get (plugin) : 0;
}

uint32_t Plugin::getTail() const
{
    return ext.tail != nullptr && active ? ext.tail->get (plugin) : 0;
}

//==============================================================================
bool Plugin::hasEditor() const
{
    return ext.gui != nullptr && ext.gui->is_api_supported (plugin, windowApi(), false);
}

bool Plugin::editorCreate (double scale)
{
    if (editorCreated)
        return true;

    if (! hasEditor() || ! ext.gui->create (plugin, windowApi(), false))
        return false;

    editorCreated = true;
    editorApi = windowApi();

    // Only Windows (and Linux) editors work in physical pixels; Mac ones follow the view's backing scale
    if (scale > 0.0 && std::strcmp (editorApi, CLAP_WINDOW_API_COCOA) != 0)
        ext.gui->set_scale (plugin, scale);

    return true;
}

bool Plugin::editorAttach (void* nativeParent)
{
    if (! editorCreated || nativeParent == nullptr)
        return false;

    clap_window_t window {};
    window.api = editorApi;
   #if defined (__APPLE__) || defined (_WIN32)
    window.ptr = nativeParent;
   #else
    window.x11 = (clap_xwnd) reinterpret_cast<uintptr_t> (nativeParent);
   #endif

    if (! ext.gui->set_parent (plugin, &window))
        return false;

    ext.gui->show (plugin);
    return true;
}

bool Plugin::editorGetSize (uint32_t& width, uint32_t& height) const
{
    return editorCreated && ext.gui->get_size (plugin, &width, &height) && width > 0 && height > 0;
}

bool Plugin::editorCanResize() const
{
    return editorCreated && ext.gui->can_resize (plugin);
}

bool Plugin::editorSetSize (uint32_t& width, uint32_t& height)
{
    if (! editorCanResize())
        return false;

    ext.gui->adjust_size (plugin, &width, &height);
    return ext.gui->set_size (plugin, width, height);
}

void Plugin::editorDestroy()
{
    if (! editorCreated)
        return;

    ext.gui->hide (plugin);
    ext.gui->destroy (plugin);
    editorCreated = false;
}

} // namespace elsewhere::clap
