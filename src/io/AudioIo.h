// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

/**
    Elsewhere's audio and MIDI device layer. Plain C++20 and the operating system's own APIs:
    CoreAudio and CoreMIDI on a Mac, WASAPI and Windows MIDI on Windows. No framework types
    cross these headers, so the engine and interface sit on top through thin adapters
    (src/io/adapters).
*/
namespace elsewhere::io
{
//==============================================================================
/** An audio interface (or the computer's own speakers and microphone) as the system lists it. */
struct AudioDeviceInfo
{
    /** Stable across launches and reconnections: CoreAudio's device UID, WASAPI's endpoint ID. */
    std::string id;
    std::string name;

    std::vector<std::string> inputChannelNames, outputChannelNames;

    /** What the device can run at. Buffer sizes are the ones worth offering (powers of two and
        common sizes within the device's range). */
    std::vector<double> sampleRates;
    std::vector<int> bufferSizes;

    double currentSampleRate = 0;
    int currentBufferSize = 0;

    bool isDefaultInput = false, isDefaultOutput = false;

    /** Some audio drivers don't let you choose a buffer size (WASAPI shared mode): this says so. */
    bool fixedBufferSize = false;

    int numInputs() const noexcept      { return (int) inputChannelNames.size(); }
    int numOutputs() const noexcept     { return (int) outputChannelNames.size(); }
};

//==============================================================================
/** How to open a stream. Input and output can be different devices (or either can be left
    empty, for output-only or input-only); one device for both runs in lockstep. */
struct AudioStreamConfig
{
    std::string inputDeviceId, outputDeviceId;

    /** 0 keeps the device's current rate / its default buffer size. */
    double sampleRate = 0;
    int bufferSize = 0;

    /** Which channels to open, by index. Empty opens all of them. */
    std::vector<bool> inputChannels, outputChannels;
};

/** What a stream is actually running at, once open. */
struct AudioStreamInfo
{
    double sampleRate = 0;
    int bufferSize = 0;

    /** Of the open channels, in order: which device channel each one is. */
    std::vector<int> inputChannels, outputChannels;

    /** Total latency, device and driver, in samples. */
    int inputLatency = 0, outputLatency = 0;

    int numInputs() const noexcept      { return (int) inputChannels.size(); }
    int numOutputs() const noexcept     { return (int) outputChannels.size(); }
};

/** Passed with each buffer. */
struct AudioTime
{
    /** HostTime (nanoseconds) when the first sample of this buffer was captured at the input
        and when it will be heard at the output, when the system reports them (0 if not). */
    std::uint64_t inputHostTime = 0, outputHostTime = 0;

    /** Samples since the stream started. */
    std::uint64_t samplePosition = 0;
};

//==============================================================================
/** Receives a stream's audio. */
class AudioCallback
{
public:
    virtual ~AudioCallback() = default;

    /** Called before the first buffer (and again after a restart), not on the audio thread. */
    virtual void audioStarting (const AudioStreamInfo&) = 0;

    /** The real-time callback. Non-interleaved float channels, one per open channel, in the
        order AudioStreamInfo lists them. Fill every output; never block or allocate. */
    virtual void audioProcess (const float* const* inputs, int numInputs,
                               float* const* outputs, int numOutputs,
                               int numFrames, const AudioTime&) = 0;

    /** After the last buffer. */
    virtual void audioStopped() = 0;
};

//==============================================================================
/** An open device (or input/output pair). */
class AudioStream
{
public:
    virtual ~AudioStream() = default;

    /** Starts calling `callback`. False (with lastError) if the device couldn't start. */
    virtual bool start (AudioCallback* callback) = 0;
    virtual void stop() = 0;
    virtual bool isRunning() const = 0;

    virtual const AudioStreamInfo& info() const = 0;
    virtual const std::string& lastError() const = 0;

    /** Buffers the device dropped or the callback was late for. */
    virtual int xruns() const = 0;

    /** The OS's real-time work group for this device's I/O thread (os_workgroup_t on a Mac), so
        other audio threads can join it. Null where there isn't one. */
    virtual void* osWorkgroup() const { return nullptr; }

    /** Called (on any thread) when the device itself changes under the stream: it's unplugged,
        or another app changes its rate or channels. The owner should reopen it. */
    std::function<void()> onDeviceChanged;
};

//==============================================================================
/** One of the system's audio APIs. */
class AudioBackend
{
public:
    virtual ~AudioBackend() = default;

    /** The backends this platform has, best first: CoreAudio on a Mac, WASAPI on Windows. */
    static std::vector<std::unique_ptr<AudioBackend>> createAll();

    /** "CoreAudio", "Windows Audio" ... */
    virtual std::string name() const = 0;

    /** Lists the devices now. Can take a little while: call it off the audio thread. */
    virtual std::vector<AudioDeviceInfo> devices() = 0;

    /** Opens a stream (stopped). On failure returns null and says why in `error`. */
    virtual std::unique_ptr<AudioStream> open (const AudioStreamConfig&, std::string& error) = 0;

    /** Called (on any thread) when devices come and go or the system default changes. */
    std::function<void()> onDevicesChanged;
};

//==============================================================================
/** Runs two streams as one: the input device's audio reaches the output device's callback
    through a lock-free FIFO, a buffer late. For an input and output that are separate devices
    (a Mac's built-in mic and speakers). Both run at the same rate. */
std::unique_ptr<AudioStream> makeDuplexStream (std::unique_ptr<AudioStream> input,
                                               std::unique_ptr<AudioStream> output);

/** Buffer sizes worth offering within [minSize, maxSize]. */
std::vector<int> standardBufferSizes (int minSize, int maxSize);

/** Sample rates worth offering that fall within the given ranges. */
std::vector<double> standardSampleRates (const std::vector<std::pair<double, double>>& ranges);

} // namespace elsewhere::io
