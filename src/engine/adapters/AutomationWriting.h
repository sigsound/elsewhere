// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../AutomationTake.h"

#include "../../Common.h"

namespace elsewhere::engine
{
namespace AutomationWriting
{
    /** A control, known by its device's (or modulator's) id and its own, taken hold of (a
        gesture begins), moved (from where it was to where it is now), and let go. What moves
        a control (SongControl, a hosted plug-in's own window) says so. */
    void touched (te::Edit&, uint64_t device, const std::string& control);
    void moved (te::Edit&, uint64_t device, const std::string& control, float before, float now);
    void letGo (te::Edit&, uint64_t device, const std::string& control);
}

//==============================================================================
/**
    Writing automation: while it's on and the song plays, a control that's moved (a knob or
    fader dragged, a mapped controller turned, a hosted plug-in's own window) has its moves
    written into its automation, a pass at a time (heard by its id from what moves it:
    AutomationWriting::touched, moved and letGo) (AutomationRecorder, withTake). A pass
    starts where it's taken hold of and ends where it's let go (a gesture's end, or half a
    second with no change for a control moved without one), or where the song stops or
    loops back; it's written into the song then, as part of whatever step is under way (the
    control's own "Change" step, for one dragged in the app). While a control is held the
    engine plays where it's set rather than its automation.

    The engine writes it when it plays the song (an AutomationWriter, made with the edit and
    gone before it, as a project keeps one); with Tracktion playing it (--tracktion-engine),
    or for an edit with no writer, Tracktion's own writing does, as it always has, until 15h.

    Threads: the message thread.
*/
class AutomationWriter final : private te::AutomatableParameter::Listener,
                               private juce::Timer
{
public:
    explicit AutomationWriter (te::Edit&);
    ~AutomationWriter() override;

    bool isOn() const noexcept                      { return on; }
    void setOn (bool);

    /** Whether a control, known by its device's (or modulator's) id and its own, is held. */
    bool isHeld (uint64_t device, const std::string& control) const;
    void finishAll();
    int getNumPassesWritten() const noexcept        { return passesWritten; }

    /** For tests: where the song is, or nothing when it isn't playing, in place of the
        transport's. */
    std::function<std::optional<double>()> clockForTests;

private:
    /** A control by its device's (or modulator's) id and its own. */
    using Key = std::pair<uint64_t, std::string>;

    struct Control
    {
        te::AutomatableParameter::Ptr param;    // (what hears its moves and keeps its curve, until 15h-6)
        AutomationRecorder recorder;
        float before = 0.0f;                // where it was set before the pass
        bool gesture = false;               // held by a gesture (else let go after a pause)
        double lastChange = 0.0;            // when it last changed, in real time
    };

    te::Edit& edit;
    bool on = false;
    int passesWritten = 0;
    std::map<Key, Control> controls;
    std::vector<te::AutomatableParameter::Ptr> listened;
    std::map<te::AutomatableParameter*, float> known;      // each one's value as last heard

    void listenToAll();
    void stopListening();
    std::optional<double> songTime() const;     // where the song is playing, or nothing
    Control* playingControl (const Key&);
    void hold (const Key&, bool);
    static Key keyOf (const te::AutomatableParameter&);
    void write (Control&);

    // Heard by id (AutomationWriting::touched, moved and letGo)
    friend void AutomationWriting::touched (te::Edit&, uint64_t, const std::string&);
    friend void AutomationWriting::moved (te::Edit&, uint64_t, const std::string&, float, float);
    friend void AutomationWriting::letGo (te::Edit&, uint64_t, const std::string&);
    void touch (const Key&);
    void move (const Key&, float before, float value);
    void letGo (const Key&);

    // Heard from Tracktion's parameters, for a plug-in hosted by Tracktion's own type
    // (--tracktion-hosted-type) alone
    void curveHasChanged (te::AutomatableParameter&) override {}
    void parameterChanged (te::AutomatableParameter&, float) override;
    void parameterChangeGestureBegin (te::AutomatableParameter&) override;
    void parameterChangeGestureEnd (te::AutomatableParameter&) override;
    void timerCallback() override;
};

namespace AutomationWriting
{
    bool isOn (te::Edit&);
    void setOn (te::Edit&, bool);

    /** Whether a control, known by its device's (or modulator's) id and its own, is held
        while automation's written, so it plays where it's set. */
    bool isHeld (te::Edit&, uint64_t device, const std::string& control);

    /** Ends every pass under way now and writes them in (the song stopping does this too). */
    void finishAll (te::Edit&);

    /** How long after a pass ends it glides back to the automation that was there. */
    inline constexpr double glideSeconds = 0.05;

    /** For tests: passes written in since the edit was opened. */
    int getNumPassesWritten (te::Edit&);
}
}
