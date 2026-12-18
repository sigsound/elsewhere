// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Meters.h"

#include "InputSettings.h"
#include <map>
#include <mutex>

namespace elsewhere::engine::Meters
{
namespace
{
    using Key = std::pair<const void*, uint64_t>;

    std::map<Key, std::weak_ptr<LevelMeter>>& all()
    {
        static std::map<Key, std::weak_ptr<LevelMeter>> m;
        return m;
    }

    std::shared_ptr<LevelMeter> meterFor (const Key& key)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        auto& m = all();

        // Let go of those nothing holds any more
        for (auto it = m.begin(); it != m.end();)
            it = it->second.expired() ? m.erase (it) : std::next (it);

        if (auto existing = m[key].lock())
            return existing;

        auto made = std::make_shared<LevelMeter>();
        m[key] = made;
        return made;
    }

    /** A track's level meter device, played by the engine: its meter fed with each block,
        and the loudest note played when it shows notes. The audio goes through untouched. */
    struct MeterProcessor final : Processor
    {
        MeterProcessor (te::Plugin::Ptr p, std::shared_ptr<LevelMeter> m)
            : plugin (std::move (p)), meter (std::move (m)),
              levelMeter (dynamic_cast<te::LevelMeterPlugin*> (plugin.get()))
        {
        }

        void process (ProcessContext& ctx) override
        {
            if (ctx.audio)
                meter->addBlock (ctx.audio.channels, ctx.audio.numChannels, ctx.numSamples);

            if (ctx.midi != nullptr)
            {
                meter->setShowsNotes (levelMeter != nullptr && levelMeter->showMidiActivity.get());
                float loudest = 0.0f;

                for (auto m : *ctx.midi)
                    if (m.isNoteOn())
                        loudest = std::max (loudest, m.byte (2) * (1.0f / 127.0f));

                meter->addNoteLevel (loudest);
            }
        }

        te::Plugin::Ptr plugin;
        std::shared_ptr<LevelMeter> meter;
        te::LevelMeterPlugin* levelMeter;
    };
}

std::shared_ptr<LevelMeter> of (te::Plugin& levelMeter)
{
    return meterFor ({ &levelMeter.edit, levelMeter.itemID.getRawID() });
}

std::shared_ptr<LevelMeter> masterOf (te::Edit& edit)
{
    return meterFor ({ &edit, 0 });
}

std::shared_ptr<Processor> processorFor (te::Plugin& levelMeter)
{
    return std::make_shared<MeterProcessor> (te::Plugin::Ptr (&levelMeter), of (levelMeter));
}

//==============================================================================
Tap::Tap (te::Edit& edit, uint64_t levelMeter) : reader (meterFor ({ &edit, levelMeter }))
{
    // (Tracktion's own measurer too, for when it plays the song)
    if (levelMeter != 0)
        if (auto* lm = dynamic_cast<te::LevelMeterPlugin*> (te::findPluginForID (edit, te::EditItemID::fromRawID (levelMeter)).get()))
        {
            measurer = &lm->measurer;
            lm->measurer.addClient (client);
        }
}

Tap::Tap (te::Plugin& p) : Tap (p.edit, p.itemID.getRawID()) {}

Tap::~Tap()
{
    if (auto* m = measurer.get())
        m->removeClient (client);
}

float Tap::takeLevel (int channel)
{
    const auto ours = reader.takeLevel (channel);
    const auto theirs = measurer.get() != nullptr ? client.getAndClearAudioLevel (channel).dB : LevelMeter::silence;
    return std::max (ours, theirs);
}

int Tap::getNumChannels() const
{
    return std::max (reader.getMeter() != nullptr ? reader.getMeter()->getNumChannels() : 0, client.getNumChannelsUsed());
}

//==============================================================================
namespace
{
    /** An input's meter, and what it needs to read the input. */
    struct InputMeter
    {
        te::WaveInputDevice* device = nullptr;
        LiveInputs::Input input;
        std::shared_ptr<inputs::Store::Entry> settings;
        std::weak_ptr<LevelMeter> meter;
        std::atomic<bool> held { false };
        std::atomic<float> triggerDb { -100.0f };
        std::vector<std::vector<float>> channels;
        std::vector<float*> pointers;
        std::vector<float> scratch;

        void makeRoom (int numSamples)
        {
            for (auto& c : channels)
                c.resize ((size_t) numSamples);

            scratch.resize ((size_t) numSamples);
            pointers.clear();

            for (auto& c : channels)
                pointers.push_back (c.data());
        }
    };

    std::mutex inputMetersLock;     // the list: changed on the message thread; the audio thread only tries it
    std::vector<std::unique_ptr<InputMeter>> inputMeters;
    std::atomic<int64_t> inputBlocksMetered { 0 };

    constexpr int roomFor = 4096;
}

std::shared_ptr<LevelMeter> inputOf (te::WaveInputDevice& device)
{
    JUCE_ASSERT_MESSAGE_THREAD
    const std::lock_guard sl (inputMetersLock);

    // Meters nothing holds any more go
    inputMeters.erase (std::remove_if (inputMeters.begin(), inputMeters.end(),
                                       [] (auto& m) { return m->meter.expired(); }), inputMeters.end());

    for (auto& m : inputMeters)
        if (m->device == &device)
            if (auto existing = m->meter.lock())
                return existing;

    auto meter = std::make_shared<LevelMeter>();
    auto m = std::make_unique<InputMeter>();
    m->device = &device;
    m->input.deviceChannels = deviceChannelsOf (device);
    m->settings = inputSettingsEntryOf (device);
    m->meter = meter;
    m->channels.resize (std::max<size_t> (1, m->input.deviceChannels.size()));
    m->makeRoom (roomFor);
    inputMeters.push_back (std::move (m));
    return meter;
}

void holdInputMeter (te::WaveInputDevice& device, float triggerDb)
{
    JUCE_ASSERT_MESSAGE_THREAD
    const std::lock_guard sl (inputMetersLock);

    for (auto& m : inputMeters)
    {
        if (m->device == &device)
        {
            m->triggerDb.store (triggerDb, std::memory_order_relaxed);
            m->held.store (true, std::memory_order_release);
        }
    }
}

void feedInputs (const LiveInputs& in)
{
    std::unique_lock sl (inputMetersLock, std::try_to_lock);

    if (! sl.owns_lock() || inputMeters.empty())
        return;

    const int n = std::min (in.getBlockSamples(), roomFor);

    if (n <= 0)
        return;

    for (auto& m : inputMeters)
    {
        auto meter = m->meter.lock();

        if (meter == nullptr)
            continue;

        for (auto& c : m->channels)
            std::fill (c.begin(), c.begin() + n, 0.0f);

        m->input.gainDb.store (m->settings->gainDb.load (std::memory_order_relaxed), std::memory_order_relaxed);
        in.addInto (m->input, m->pointers.data(), (int) m->pointers.size(), n, m->scratch.data());

        // Held until something louder than the trigger comes in
        if (m->held.load (std::memory_order_acquire))
        {
            const float trigger = m->triggerDb.load (std::memory_order_relaxed);
            float peak = 0.0f;

            for (auto* c : m->pointers)
                for (int i = 0; i < n; ++i)
                    peak = std::max (peak, std::abs (c[i]));

            if (trigger <= -50.0f || juce::Decibels::gainToDecibels (peak, -100.0f) > trigger)
                m->held.store (false, std::memory_order_release);
            else
                continue;
        }

        meter->addBlock (m->pointers.data(), (int) m->pointers.size(), n);
    }

    inputBlocksMetered.fetch_add (1, std::memory_order_relaxed);
}

int64_t getNumInputBlocksMetered()  { return inputBlocksMetered.load(); }

InputTap::InputTap (te::WaveInputDevice& device) : reader (inputOf (device)), measurer (&device.levelMeasurer)
{
    device.levelMeasurer.addClient (client);
}

InputTap::~InputTap()
{
    if (auto* m = measurer.get())
        m->removeClient (client);
}

float InputTap::takeLevel (int channel)
{
    const auto ours = reader.takeLevel (channel);
    const auto theirs = measurer.get() != nullptr ? client.getAndClearAudioLevel (channel).dB : LevelMeter::silence;
    return std::max (ours, theirs);
}
}
