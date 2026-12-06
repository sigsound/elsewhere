// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "StretchedClips.h"
#include "FileReader.h"
#include "OwnEngine.h"

namespace elsewhere::engine
{
bool StretchedClips::jobFor (const te::AudioClipBase::ProxyRenderingInfo& info, Stretch::Job& job)
{
    if ((info.mode != te::TimeStretcher::signalsmithDefault && info.mode != te::TimeStretcher::signalsmithCheaper)
         || info.audioSegmentList == nullptr)
        return false;

    job = {};
    job.cheaper = info.mode == te::TimeStretcher::signalsmithCheaper;
    job.crossfadeSeconds = info.audioSegmentList->getCrossfadeLength().inSeconds();
    job.lengthSeconds = info.clipTime.getLength().inSeconds();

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
        job.segments.push_back (seg);
    }

    return true;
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

void StretchedClips::install (te::Engine& engine)
{
    te::AudioClipBase::proxyHasher = [] (te::AudioClipBase& clip) { return keyFor (clip); };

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
