// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Elsewhere's VST3 host. Plain C++20 on the VST3 SDK's interface headers (libs/vst3, MIT): no JUCE
// or Tracktion types here (see src/host/README.md).

#include "../host/HostFormat.h"

#include <optional>

namespace elsewhere::vst3
{
/** VST3 as a host::Format. */
std::unique_ptr<host::Format> createFormat();

//==============================================================================
/** A VST3 plug-in's state as Elsewhere projects keep it: the component's and the controller's
    state, each base-64 encoded in a small XML document behind an 8-byte header. */
struct State
{
    std::optional<std::vector<uint8_t>> component, controller;
};

std::vector<uint8_t> encodeState (const State&);
std::optional<State> decodeState (const void* data, size_t size);

/** The base-64 variant the state uses ("<byte count>.<characters>"). */
std::string toBase64 (const std::vector<uint8_t>&);
std::optional<std::vector<uint8_t>> fromBase64 (std::string_view);

} // namespace elsewhere::vst3
