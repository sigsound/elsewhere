// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Elsewhere's Audio Unit host (macOS): plain C++ and Objective-C++ on Apple's AudioToolbox, with
// no JUCE or Tracktion types (see src/host/README.md).

#include "../host/HostFormat.h"

namespace elsewhere::au
{
/** Audio Units as a host::Format. Identifiers are "AudioUnit:<kind>/<type>,<subtype>,<maker>". */
std::unique_ptr<host::Format> createFormat();
}
