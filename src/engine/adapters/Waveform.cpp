// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Waveform.h"
#include "FileReader.h"
#include "OwnEngine.h"
#include "OpenSong.h"
#include "FileInfo.h"

namespace elsewhere::engine
{
namespace
{
    /** The file as it is now: a change to it is a new file. */
    std::string keyOf (const juce::File& file)
    {
        return (file.getFullPathName() + "|" + juce::String (file.getLastModificationTime().toMilliseconds())
                  + "|" + juce::String (file.getSize())).toStdString();
    }

    constexpr int whileMaking = 200, whileShowing = 1000, keepReaderFor = 3000;
}

Summaries& fileSummaries()
{
    static Summaries summaries;
    return summaries;
}

std::shared_ptr<const Summary> summaryOf (te::Engine& engine, const juce::File& file)
{
    if (! file.existsAsFile())
        return {};

    return fileSummaries().get (keyOf (file), [&engine, file]() -> std::shared_ptr<AudioReader>
    {
        return FileReader::open (engine, file);
    });
}

//==============================================================================
std::unique_ptr<Waveform> waveformOf (OpenSong& song, uint64_t clip, juce::Component& toRepaint)
{
    if (auto* wc = dynamic_cast<te::WaveAudioClip*> (song.tracktionClip (clip)))
        return std::make_unique<Waveform> (wc->edit.engine, wc->getPlaybackFile(), toRepaint, &wc->edit);

    return {};
}

std::unique_ptr<Waveform> waveformOfFile (OpenSong& song, const juce::File& file, juce::Component& toRepaint)
{
    auto& edit = song.tracktionEdit();
    return std::make_unique<Waveform> (edit.engine, te::AudioFile (edit.engine, file), toRepaint, &edit);
}

bool showsClipAtSongSpeed (OpenSong& song, uint64_t clip)
{
    auto* ac = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip));
    return ac != nullptr && (ac->usesTimeStretchedProxy() || ac->isLooping());
}

juce::File originalFileOf (OpenSong& song, uint64_t clip)
{
    if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
        return c->getOriginalFile();

    return {};
}

std::unique_ptr<Waveform> originalWaveformOf (OpenSong& song, uint64_t clip, juce::Component& toRepaint)
{
    if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
        return std::make_unique<Waveform> (c->edit.engine, te::AudioFile (c->edit.engine, c->getOriginalFile()), toRepaint, &c->edit);

    return {};
}

double originalFileSeconds (OpenSong& song, uint64_t clip)
{
    if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
        return te::AudioFile (c->edit.engine, c->getOriginalFile()).getLength();

    return 0.0;
}

double originalFileSampleRate (OpenSong& song, uint64_t clip)
{
    if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
        if (auto info = FileInfo::of (c->edit.engine, c->getOriginalFile()))
            return info->sampleRate;

    return 0.0;
}

void followClipFile (Waveform& w, OpenSong& song, uint64_t clip)
{
    if (auto* wc = dynamic_cast<te::WaveAudioClip*> (song.tracktionClip (clip)))
        w.setNewFile (wc->getPlaybackFile());
}

Waveform::Waveform (te::Engine& e, const te::AudioFile& f, juce::Component& toRepaint, te::Edit* edit)
    : engine (e), component (toRepaint), file (f)
{
    if (! isOwn())
    {
        tracktion = std::make_unique<te::SmartThumbnail> (engine, file, component, edit);
        return;
    }

    refresh();
}

Waveform::~Waveform()
{
    if (tracktion == nullptr)
    {
        summary.reset();
        fileSummaries().forgetUnused();
    }
}

void Waveform::setNewFile (const te::AudioFile& newFile)
{
    if (tracktion != nullptr)
    {
        tracktion->setNewFile (newFile);
        return;
    }

    if (file != newFile)
    {
        file = newFile;
        refresh();
    }
}

void Waveform::refresh()
{
    generatingProxy = engine.getAudioFileManager().proxyGenerator.isProxyBeingGenerated (file);
    const auto f = file.getFile();

    if (generatingProxy || ! f.existsAsFile())
    {
        summary.reset();
        key.clear();
    }
    else
    {
        key = keyOf (f);
        summary = summaryOf (engine, f);
    }

    reader.reset();
    columns.invalidate();
    lastProgress = -1.0;
    component.repaint();
    startTimer (whileMaking);
}

void Waveform::timerCallback()
{
    const auto generatingNow = engine.getAudioFileManager().proxyGenerator.isProxyBeingGenerated (file);

    if (generatingNow != generatingProxy)
    {
        refresh();
        return;
    }

    if (generatingNow)
    {
        if (const auto progress = (double) getProxyProgress(); progress != lastProgress)
        {
            lastProgress = progress;
            component.repaint();
        }

        return;
    }

    // Not there yet, or changed since
    if (const auto f = file.getFile(); f.existsAsFile() ? keyOf (f) != key : summary != nullptr)
    {
        refresh();
        return;
    }

    if (summary != nullptr && ! summary->isDone())
    {
        if (const auto progress = summary->getProportionDone(); progress != lastProgress)
        {
            lastProgress = progress;
            component.repaint();
        }

        return;
    }

    if (getTimerInterval() != whileShowing)
    {
        component.repaint();
        startTimer (whileShowing);
    }

    if (reader != nullptr && juce::Time::getMillisecondCounter() > readerLastUsed + keepReaderFor)
        reader.reset();
}

//==============================================================================
bool Waveform::isGeneratingProxy() const noexcept
{
    return tracktion != nullptr ? tracktion->isGeneratingProxy() : generatingProxy;
}

float Waveform::getProxyProgress() const noexcept
{
    if (tracktion != nullptr)
        return tracktion->getProxyProgress();

    return generatingProxy ? engine.getAudioFileManager().proxyGenerator.getProportionComplete (file) : 0.0f;
}

AudioReader* Waveform::readerFor (int width, te::TimeRange time)
{
    // Only zoomed in closer than the summary's points
    if (width <= 0 || time.getLength().inSeconds() / width * summary->getSampleRate() > Summary::samplesPerPoint)
        return nullptr;

    if (reader == nullptr)
        reader = FileReader::open (engine, file.getFile());

    readerLastUsed = juce::Time::getMillisecondCounter();
    return reader.get();
}

void Waveform::drawChannel (juce::Graphics& g, juce::Rectangle<int> area, double from, double to, int channel, float verticalZoom)
{
    drawChannel (g, area, { te::TimePosition::fromSeconds (from), te::TimePosition::fromSeconds (to) }, channel, verticalZoom);
}

void Waveform::drawChannel (juce::Graphics& g, juce::Rectangle<int> area, te::TimeRange time, int channel, float verticalZoom)
{
    if (tracktion != nullptr)
    {
        tracktion->drawChannel (g, area, time, channel, verticalZoom);
        return;
    }

    if (summary == nullptr
         || ! columns.refill (*summary, readerFor (area.getWidth(), time), area.getWidth(),
                              time.getStart().inSeconds(), time.getEnd().inSeconds())
         || ! juce::isPositiveAndBelow (channel, columns.getNumChannels()))
        return;

    const auto clip = g.getClipBounds().getIntersection (area.withWidth (juce::jmin (columns.getWidth(), area.getWidth())));

    if (clip.isEmpty())
        return;

    // A column of pixels at a time, from just over its highest to just under its lowest
    const auto topY = (float) area.getY();
    const auto bottomY = (float) area.getBottom();
    const auto midY = (topY + bottomY) * 0.5f;
    const auto vscale = verticalZoom * (bottomY - topY) / 256.0f;
    const auto* level = columns.get (channel) + (clip.getX() - area.getX());

    juce::RectangleList<float> waveform;
    waveform.ensureStorageAllocated (clip.getWidth());
    auto x = (float) clip.getX();

    for (int w = clip.getWidth(); --w >= 0;)
    {
        if (level->showsAnything())
        {
            const auto top = juce::jmax (midY - level->high * vscale - 0.3f, topY);
            const auto bottom = juce::jmin (midY - level->low * vscale + 0.3f, bottomY);
            waveform.addWithoutMerging ({ x, top, 1.0f, bottom - top });
        }

        x += 1.0f;
        ++level;
    }

    g.fillRectList (waveform);
}

void Waveform::drawChannels (juce::Graphics& g, juce::Rectangle<int> area, double from, double to, float verticalZoom)
{
    drawChannels (g, area, { te::TimePosition::fromSeconds (from), te::TimePosition::fromSeconds (to) }, verticalZoom);
}

void Waveform::drawChannels (juce::Graphics& g, juce::Rectangle<int> area, te::TimeRange time, float verticalZoom)
{
    if (tracktion != nullptr)
    {
        tracktion->drawChannels (g, area, time, verticalZoom);
        return;
    }

    const auto num = getNumChannels();

    for (int i = 0; i < num; ++i)
    {
        const auto y1 = (i * area.getHeight()) / num;
        const auto y2 = ((i + 1) * area.getHeight()) / num;
        drawChannel (g, { area.getX(), area.getY() + y1, area.getWidth(), y2 - y1 }, time, i, verticalZoom);
    }
}

//==============================================================================
int Waveform::getNumChannels() const noexcept
{
    if (tracktion != nullptr)
        return tracktion->getNumChannels();

    return summary != nullptr ? summary->getNumChannels() : 0;
}

double Waveform::getTotalLength() const noexcept
{
    if (tracktion != nullptr)
        return tracktion->getTotalLength();

    return summary != nullptr ? summary->getLengthInSeconds() : 0.0;
}

bool Waveform::isFullyLoaded() const noexcept
{
    if (tracktion != nullptr)
        return tracktion->isFullyLoaded();

    return summary != nullptr && summary->isDone();
}

double Waveform::getProportionComplete() const noexcept
{
    if (tracktion != nullptr)
        return tracktion->getProportionComplete();

    return summary != nullptr ? summary->getProportionDone() : 0.0;
}

void Waveform::getApproximateMinMax (double startSeconds, double endSeconds, int channel, float& lowest, float& highest) const noexcept
{
    if (tracktion != nullptr)
    {
        tracktion->getApproximateMinMax (startSeconds, endSeconds, channel, lowest, highest);
        return;
    }

    lowest = highest = 0.0f;

    if (summary != nullptr)
        summary->approximateRange (startSeconds, endSeconds, channel, lowest, highest);
}

float Waveform::getApproximatePeak() const noexcept
{
    if (tracktion != nullptr)
        return tracktion->getApproximatePeak();

    return summary != nullptr ? summary->getApproximatePeak() : 0.0f;
}
}
