// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

// The device's real-time work group as a juce::AudioWorkgroup. Objective-C++ because JUCE builds
// its helper that way (os_workgroup_t is an Objective-C object type there).

#include "DeviceLayer.h"

#include <os/workgroup.h>

namespace juce
{
    // From juce_audio_basics (native/juce_AudioWorkgroup_mac.h)
    AudioWorkgroup makeRealAudioWorkgroup (os_workgroup_t);
}

namespace elsewhere::DeviceLayer
{
juce::AudioWorkgroup workgroupFor (void* osWorkgroup)
{
    if (osWorkgroup != nullptr)
        if (@available (macOS 11.0, *))
            return juce::makeRealAudioWorkgroup ((__bridge os_workgroup_t) osWorkgroup);

    return {};
}
}
