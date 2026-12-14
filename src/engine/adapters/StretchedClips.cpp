// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "StretchedClips.h"
#include "FileInfo.h"
#include "FileReader.h"
#include "FileWriting.h"
#include "OwnEngine.h"
#include "SongFromEdit.h"
#include "SongState.h"
#include "ValueTreeMirror.h"
#include "../StretchPlan.h"

namespace elsewhere::engine
{
namespace
{
    std::atomic<int> planned { 0 }, plannedDifferently { 0 }, filesWritten { 0 };
    juce::CriticalSection differenceLock;
    juce::String firstDifference;

    bool signalsmith (te::TimeStretcher::Mode mode)
    {
        return mode == te::TimeStretcher::signalsmithDefault || mode == te::TimeStretcher::signalsmithCheaper;
    }

    te::TimeStretcher::Mode modeOf (te::AudioClipBase& clip)
    {
        const auto mode = clip.getTimeStretchMode();
        return mode != te::TimeStretcher::disabled && mode != te::TimeStretcher::ara ? mode : te::TimeStretcher::defaultMode;
    }

    /** Where two plans differ, or nothing. */
    juce::String differenceBetween (const std::vector<Stretch::Segment>& ours, const std::vector<Stretch::Segment>& theirs)
    {
        if (ours.size() != theirs.size())
            return juce::String ((int) ours.size()) + " segments, not " + juce::String ((int) theirs.size());

        for (size_t i = 0; i < ours.size(); ++i)
        {
            auto& a = ours[i];
            auto& b = theirs[i];

            if (std::abs (a.startSeconds - b.startSeconds) > 1.0e-9 || std::abs (a.lengthSeconds - b.lengthSeconds) > 1.0e-9
                 || a.startSample != b.startSample || a.lengthSamples != b.lengthSamples
                 || std::abs (a.ratio - b.ratio) > 1.0e-6f || a.semitones != b.semitones
                 || a.fadeIn != b.fadeIn || a.fadeOut != b.fadeOut || a.followedBySilence != b.followedBySilence)
                return "segment " + juce::String ((int) i) + ": " + juce::String (a.startSeconds, 9) + "+" + juce::String (a.lengthSeconds, 9)
                         + " s, samples " + juce::String (a.startSample) + "+" + juce::String (a.lengthSamples) + " at " + juce::String (a.ratio, 6)
                         + ", " + juce::String (a.semitones) + " st, fades " + juce::String ((int) a.fadeIn) + juce::String ((int) a.fadeOut)
                         + juce::String ((int) a.followedBySilence) + "; Tracktion's " + juce::String (b.startSeconds, 9) + "+"
                         + juce::String (b.lengthSeconds, 9) + " s, samples " + juce::String (b.startSample) + "+" + juce::String (b.lengthSamples)
                         + " at " + juce::String (b.ratio, 6) + ", " + juce::String (b.semitones) + " st, fades " + juce::String ((int) b.fadeIn)
                         + juce::String ((int) b.fadeOut) + juce::String ((int) b.followedBySilence);
        }

        return {};
    }
}

std::vector<Stretch::Segment> StretchedClips::tracktionSegmentsOf (const te::AudioClipBase::ProxyRenderingInfo& info)
{
    std::vector<Stretch::Segment> segments;

    if (info.audioSegmentList == nullptr)
        return segments;

    for (auto& s : info.audioSegmentList->getSegments())
    {
        Stretch::Segment seg;
        seg.startSeconds = s.start.inSeconds();
        seg.lengthSeconds = s.length.inSeconds();
        seg.startSample = s.startSample;
        seg.lengthSamples = s.lengthSample;
        seg.ratio = s.getStretchRatio();
        seg.semitones = s.getTranspose();
        seg.fadeIn = s.hasFadeIn();
        seg.fadeOut = s.hasFadeOut();
        seg.followedBySilence = s.isFollowedBySilence();
        segments.push_back (seg);
    }

    return segments;
}

std::optional<Stretch::Job> StretchedClips::planFor (te::AudioClipBase& clip)
{
    const auto mode = modeOf (clip);

    if (! signalsmith (mode) || (clip.getAutoPitch() && clip.getAutoPitchMode() == te::AudioClipBase::chordTrackMono))
        return {};

    auto& edit = clip.edit;
    Stretch::Job job;
    job.cheaper = mode == te::TimeStretcher::signalsmithCheaper;
    job.crossfadeSeconds = static_cast<double> (edit.engine.getPropertyStorage().getProperty (te::SettingID::crossfadeBlock, 12.0 / 1000.0));
    job.lengthSeconds = clip.getEditTimeRange().getLength().inSeconds();

    // Nothing to stretch without a file
    auto anyTake = [&]
    {
        for (auto m : clip.getTakes())
            if (edit.engine.getProjectManager().findSourceFile (m).existsAsFile())
                return true;

        return false;
    };

    if (! (clip.getCurrentSourceFile().existsAsFile() || anyTake()))
        return job;

    // The file it plays (or, for one still to be rendered, the one it's rendered from)
    auto info = FileInfo::of (edit.engine, clip.getAudioFile().getFile());

    if (! info->valid)
        info = FileInfo::of (edit.engine, clip.getOriginalFile());
    auto& li = clip.getLoopInfo();
    const auto pos = clip.getPosition();

    StretchPlan::Clip c;
    c.sampleRate = info->sampleRate;
    c.fileLength = info->lengthInSamples;
    c.inMarker = li.getInMarker();
    c.outMarker = li.getOutMarker();
    c.numBeats = li.getNumBeats();
    c.rootNote = li.getRootNote();

    for (int i = 0; i < li.getNumLoopPoints(); ++i)
        c.beatPoints.push_back (li.getLoopPoint (i).pos);

    c.start = pos.getStart().inSeconds();
    c.length = pos.getLength().inSeconds();
    c.offset = pos.getOffset().inSeconds();
    c.speedRatio = clip.getSpeedRatio();
    c.looping = clip.isLooping();
    c.loopStart = clip.getLoopStart().inSeconds();
    c.loopLength = clip.getLoopLength().inSeconds();
    c.followsTempo = clip.getAutoTempo();
    c.startBeat = clip.getStartBeat().inBeats();
    c.lengthBeats = clip.getLengthInBeats().inBeats();
    c.offsetBeats = clip.getOffsetInBeats().inBeats();
    c.loopStartBeats = clip.getLoopStartBeats().inBeats();
    c.loopLengthBeats = clip.getLoopLengthBeats().inBeats();
    c.followsKey = clip.getAutoPitch();
    c.transpose = clip.getTransposeSemiTones (false);
    c.pitchChange = clip.getPitchChange();
    c.crossfadeSeconds = job.crossfadeSeconds;

    StretchPlan::Keys keys;
    auto& ps = edit.pitchSequence;

    for (int i = 0; i < ps.getNumPitches(); ++i)
        if (auto* p = ps.getPitch (i))
            keys.push_back ({ p->getPosition().getStart().inSeconds(), p->getPitch() });

    job.segments = StretchPlan::segmentsFor (c, songTempoOf (edit), keys);
    return job;
}

bool StretchedClips::jobFor (const te::AudioClipBase::ProxyRenderingInfo& info, Stretch::Job& job)
{
    if (! signalsmith (info.mode))
        return false;

    if (auto plan = std::static_pointer_cast<const Stretch::Job> (info.hostPlan))
    {
        job = *plan;
        return true;
    }

    if (info.audioSegmentList == nullptr)
        return false;

    job = {};
    job.cheaper = info.mode == te::TimeStretcher::signalsmithCheaper;
    job.crossfadeSeconds = info.audioSegmentList->getCrossfadeLength().inSeconds();
    job.lengthSeconds = info.clipTime.getLength().inSeconds();
    job.segments = tracktionSegmentsOf (info);
    return true;
}

int StretchedClips::getNumPlanned()                 { return planned; }
int StretchedClips::getNumFilesWritten()            { return filesWritten; }
int StretchedClips::getNumPlannedDifferently()      { return plannedDifferently; }

juce::String StretchedClips::getFirstDifference()
{
    const juce::ScopedLock sl (differenceLock);
    return firstDifference;
}

std::optional<bool> StretchedClips::write (te::Engine& engine, const te::AudioClipBase::ProxyRenderingInfo* info, const te::AudioFile& source,
                                           const juce::File& destination, juce::ThreadPoolJob* job, std::atomic<float>& progress)
{
    Stretch::Job stretchJob;

    if (! isOwn() || (info != nullptr && ! jobFor (*info, stretchJob)))
        return {};

    auto reader = FileReader::open (engine, source.getFile());

    if (reader == nullptr || (info != nullptr && stretchJob.segments.empty()))
        return false;

    // A WAV at the file's rate, as deep as it (16-bit at least; floating point stays so)
    const auto sourceInfo = FileInfo::of (engine, source.getFile());
    FileWriting::Request request;
    request.format = engine.getAudioFileFormatManager().getWavFormat();
    request.file = destination;
    request.numChannels = reader->getNumChannels();
    request.sampleRate = reader->getSampleRate();
    request.bitDepth = sourceInfo->floatingPoint ? 32 : std::clamp (sourceInfo->bitsPerSample, 16, 32);
    juce::String why;
    auto writer = FileWriting::open (engine, request, why);

    if (writer == nullptr)
        return false;

    auto shouldStop = [job] { return job != nullptr && job->shouldExit(); };
    bool ok;

    if (info != nullptr)
    {
        ok = Stretch::render (*reader, stretchJob,
                              [&] (const float* const* channels, int, int numSamples) { return writer->write (channels, numSamples); },
                              shouldStop, &progress);
    }
    else
    {
        // At its own speed: the file as it is
        const int numChannels = reader->getNumChannels();
        const auto length = reader->getLengthInSamples();
        juce::AudioBuffer<float> buffer (numChannels, 65536);
        std::vector<int> channels ((size_t) numChannels);

        for (int ch = 0; ch < numChannels; ++ch)
            channels[(size_t) ch] = ch;

        ok = true;

        for (int64_t at = 0; ok && at < length;)
        {
            if (shouldStop())
            {
                ok = false;
                break;
            }

            const auto n = (int) std::min ((int64_t) buffer.getNumSamples(), length - at);
            ok = reader->read (channels.data(), buffer.getArrayOfWritePointers(), numChannels, at, n)
                  && writer->write (buffer.getArrayOfReadPointers(), n);
            at += n;
            progress = (float) ((double) at / (double) length);
        }
    }

    ok = writer->close() && ok;

    if (ok)
        ++filesWritten;

    return ok;
}

bool StretchedClips::render (te::Engine& engine, const te::AudioClipBase::ProxyRenderingInfo& info, const te::AudioFile& source,
                             te::AudioFileWriter& writer, juce::ThreadPoolJob* const& job, std::atomic<float>& progress)
{
    Stretch::Job stretchJob;

    if (! jobFor (info, stretchJob) || stretchJob.segments.empty() || ! source.isValid())
        return false;

    auto reader = FileReader::open (engine, source.getFile());

    if (reader == nullptr)
        return false;

    juce::AudioBuffer<float> buffer;

    return Stretch::render (*reader, stretchJob,
                            [&] (const float* const* channels, int numChannels, int numSamples)
                            {
                                buffer.setDataToReferTo (const_cast<float* const*> (channels), numChannels, numSamples);
                                return writer.appendBuffer (buffer, numSamples);
                            },
                            [&job] { return job != nullptr && job->shouldExit(); },
                            &progress);
}

std::optional<te::HashCode> StretchedClips::keyFor (te::AudioClipBase& clip)
{
    if (! isOwn())
        return {};

    Stretch::Job job;

    if (auto info = clip.createProxyRenderingInfo(); info == nullptr || ! jobFor (*info, job))
        return {};

    // And the file it's made from, as it is now: one recorded over is a new file
    const auto source = clip.getAudioFile().getFile();
    auto key = Stretch::keyOf (job);

    for (auto part : { (uint64_t) source.getFullPathName().hashCode64(), (uint64_t) source.getLastModificationTime().toMilliseconds(),
                       (uint64_t) source.getSize() })
        key = (key ^ part) * 1099511628211ull;

    return (te::HashCode) key;
}

ClipFiles::Context StretchedClips::contextOf (te::AudioClipBase& clip, const Node& node)
{
    ClipFiles::Context c;
    const auto file = clip.getOriginalFile();
    c.folder = clip.edit.getTempDirectory (false).getFullPathName().toStdString();
    c.file = file.getFullPathName().toStdString();

    if (file != juce::File())
    {
        c.fileInfo = FileInfo::of (clip.edit.engine, file);
        c.fileModified = file.getLastModificationTime().toMilliseconds();
        c.fileSize = file.getSize();
    }

    c.songPlays = clip.edit.shouldPlay();
    c.songMakesCopies = clip.edit.canRenderProxies();
    c.clipId = std::string (node.get ("id"));

    // (The stretched copy's name: the engine's, for a stretch it plans; Tracktion's still,
    // for one it does)
    if (ClipFiles::playsStretched (node, c) && clip.canUseProxy())
    {
        if (auto key = keyFor (clip))
            c.stretchedKey = (uint64_t) *key;
        else
            c.stretchedKey = (uint64_t) clip.getProxyHash();
    }

    return c;
}

ClipFiles::Played StretchedClips::playedFileOf (te::AudioClipBase& clip, const Node& node)
{
    return ClipFiles::playedFileOf (node, contextOf (clip, node));
}

void StretchedClips::install (te::Engine& engine)
{
    // The engine names a clip's source and its plain copy, from its node
    te::WaveAudioClip::sourceHasher = [] (const te::WaveAudioClip& clip) -> std::optional<te::HashCode>
    {
        if (! isOwn())
            return {};

        auto& c = const_cast<te::WaveAudioClip&> (clip);

        if (auto* node = mirrorOf (c.edit).nodeFor (c.state))
        {
            ClipFiles::Context context;
            const auto file = c.getOriginalFile();
            context.file = file.getFullPathName().toStdString();

            if (file != juce::File())
            {
                context.fileModified = file.getLastModificationTime().toMilliseconds();
                context.fileSize = file.getSize();
            }

            return (te::HashCode) ClipFiles::sourceKeyOf (*node, context);
        }

        return {};
    };

    te::AudioClipBase::proxyHasher = [] (te::AudioClipBase& clip) { return keyFor (clip); };

    // The engine's plan, made as Tracktion makes its own, and checked against it
    te::AudioClipBase::ProxyRenderingInfo::planner = [] (te::AudioClipBase& clip, te::AudioClipBase::ProxyRenderingInfo& info)
    {
        if (! isOwn())
            return;

        if (auto plan = planFor (clip))
        {
            ++planned;

            if (auto why = differenceBetween (plan->segments, tracktionSegmentsOf (info)); why.isNotEmpty())
            {
                ++plannedDifferently;
                const juce::ScopedLock sl (differenceLock);

                if (firstDifference.isEmpty())
                    firstDifference = clip.getName() + ": " + why;
            }

            info.hostPlan = std::make_shared<const Stretch::Job> (std::move (*plan));
        }
    };

    te::AudioClipBase::ProxyRenderingInfo::fileWriter = [e = &engine] (const te::AudioClipBase::ProxyRenderingInfo* info, const te::AudioFile& source,
                                                                        const juce::File& destination, juce::ThreadPoolJob* job, std::atomic<float>& progress)
    {
        return write (*e, info, source, destination, job, progress);
    };

    // A warp render, which Tracktion still writes
    te::AudioClipBase::ProxyRenderingInfo::renderer = [e = &engine] (const te::AudioClipBase::ProxyRenderingInfo& info,
                                                                     const te::AudioFile& source, te::AudioFileWriter& writer,
                                                                     juce::ThreadPoolJob* const& job, std::atomic<float>& progress)
    {
        Stretch::Job unused;

        if (isOwn() && jobFor (info, unused))
            return render (*e, info, source, writer, job, progress);

        return info.renderWithTracktion (*e, source, writer, job, progress);
    };
}

} // namespace elsewhere::engine
