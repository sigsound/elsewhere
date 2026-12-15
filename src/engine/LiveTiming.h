// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Transport.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>

namespace elsewhere::engine
{
/**
    A playing song's timing from block to block: which of the device's samples each block is
    (sped up or slowed down a touch to follow another clock, or played faster or slower
    whole), and what the main thread has asked of the play head since the last block (play,
    jump now, jump when the song reaches a time, roll into the loop), done as the block
    starts. The play head is the song's Transport.

    Main thread: postPlay(), postPosition(), postRollInToLoop(), setSpeedCompensation(),
    setTempoAdjustment(). Audio thread: blockStarted(), nextBlock(), applyPending(),
    resync(). Either may ask what's pending.
*/
class LiveTiming
{
public:
    explicit LiveTiming (Transport& t) noexcept : transport (t) {}

    //==============================================================================
    /** Plays from the next block. */
    void postPlay() noexcept                    { playPending.store (true, std::memory_order_release); }
    bool isPlayPending() const noexcept         { return playPending.load (std::memory_order_acquire); }

    /** Jumps to a time (seconds) as the next block starts, or once the song reaches
        whenToJump; a jump due as the loop goes round is dropped. */
    void postPosition (double seconds, std::optional<double> whenToJump) noexcept
    {
        pendingPosition.store (seconds, std::memory_order_release);

        if (whenToJump)
        {
            pendingJumpTime.store (*whenToJump, std::memory_order_release);
            jumpTimeValid.store (true, std::memory_order_release);
        }
        else
        {
            jumpTimeValid.store (false, std::memory_order_release);
        }

        pendingRollIn.store (false, std::memory_order_release);
        positionPending = true;
    }

    /** Starts from a time before the loop and rolls into it, as the next block starts. */
    void postRollInToLoop (double seconds) noexcept
    {
        pendingPosition.store (seconds, std::memory_order_release);
        pendingRollIn.store (true, std::memory_order_release);
        positionPending = true;
    }

    /** Where it's about to jump to, if it is. */
    std::optional<double> getPendingPosition() const noexcept
    {
        if (! positionPending.load (std::memory_order_relaxed))
            return {};

        return pendingPosition.load (std::memory_order_relaxed);
    }

    /** Plays each block a touch faster or slower (± up to 10 percent), to follow another clock. */
    void setSpeedCompensation (double plusOrMinusPercent) noexcept      { speedCompensation = std::clamp (plusOrMinusPercent, -10.0, 10.0); }

    /** Plays the song faster or slower (± up to half). */
    void setTempoAdjustment (double plusOrMinusProportion) noexcept     { scale = 1.0 + std::clamp (plusOrMinusProportion, -0.5, 0.5); }

    //==============================================================================
    /** A new block from the device (before nextBlock()). */
    void blockStarted()
    {
        if (playPending.exchange (false, std::memory_order_acquire))
            transport.play();
    }

    /** The device's next block: moves the reference on and says how many samples to play
        for it and the ratio the song's played at. */
    struct Block
    {
        SampleRange reference;
        int numSamples = 0;
        double speedRatio = 1.0;
    };

    Block nextBlock (int numSamples)
    {
        const double compensation = speedCompensation.load (std::memory_order_relaxed);
        const double ratio = scale.load (std::memory_order_relaxed);

        if (compensation != 0.0)
            numSamples = (int) std::nearbyint (numSamples * (1.0 + compensation * 0.01));   // halves to even

        double duration = (double) numSamples;

        if (ratio != 1.0)
            duration *= ratio;

        streamStart = streamEnd;
        streamEnd = streamStart + duration;
        const auto reference = currentReference();
        transport.setReferenceSampleRange (reference);
        return { reference, numSamples, ratio };
    }

    /** Lines the reference up with another clock's, keeping the song where it is. */
    void resync (SampleRange reference, double sampleRate)
    {
        const auto seconds = (double) transport.getPosition() / sampleRate;
        streamStart = (double) reference.start;
        streamEnd = (double) reference.end;
        transport.setReferenceSampleRange (currentReference());
        transport.setPosition (toSample (seconds, sampleRate));
    }

    /** Does the jump asked for, if it's due (audio thread, after nextBlock()). */
    void applyPending (double sampleRate)
    {
        if (! positionPending.load (std::memory_order_acquire))
            return;

        bool jump = true;

        if (jumpTimeValid)
        {
            const auto at = transport.getPosition();
            const double from = (double) at / sampleRate;
            const double to = (double) (at + currentReference().length()) / sampleRate;
            const auto inBlock = [&] (double t) { return from <= t && t < to; };
            const double when = pendingJumpTime.load (std::memory_order_acquire);

            // The loop going round in this block drops the jump
            if (transport.isLooping() && inBlock ((double) transport.getLoopRange().end / sampleRate))
            {
                jumpTimeValid = false;
                pendingJumpTime = 0.0;
                pendingPosition = 0.0;
                positionPending = false;
                jump = false;
            }

            if (inBlock (when))
            {
                jumpTimeValid = false;
                pendingJumpTime = 0.0;
            }
            else
            {
                jump = false;
            }
        }

        if (jump && positionPending.exchange (false))
        {
            const auto sample = toSample (pendingPosition.load (std::memory_order_acquire), sampleRate);

            if (pendingRollIn.load (std::memory_order_acquire))
                transport.setRollInToLoop (sample);
            else
                transport.setPosition (sample);
        }
    }

    /** The device's samples the current block is. */
    SampleRange currentReference() const noexcept
    {
        return { (int64_t) std::llround (streamStart), (int64_t) std::llround (streamEnd) };
    }

    /** Seconds to a sample, rounded as songs have always been placed. */
    static int64_t toSample (double seconds, double sampleRate) noexcept
    {
        return static_cast<int64_t> ((seconds * sampleRate) + 0.5);
    }

private:
    Transport& transport;
    double streamStart = 0.0, streamEnd = 0.0;
    std::atomic<double> pendingPosition { 0.0 }, pendingJumpTime { 0.0 };
    std::atomic<bool> positionPending { false }, pendingRollIn { false }, jumpTimeValid { false }, playPending { false };
    std::atomic<double> speedCompensation { 0.0 }, scale { 1.0 };
};

} // namespace elsewhere::engine
