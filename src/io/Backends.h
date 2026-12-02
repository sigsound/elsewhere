// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioIo.h"
#include "MidiIo.h"

// The platform backends, made by AudioBackend::createAll and MidiBackend::create.
namespace elsewhere::io
{
#if defined (__APPLE__)
std::unique_ptr<AudioBackend> createCoreAudioBackend();
std::unique_ptr<MidiBackend> createCoreMidiBackend();
#elif defined (_WIN32)
std::unique_ptr<AudioBackend> createWasapiBackend();
std::unique_ptr<MidiBackend> createWinMidiBackend();
#endif
}
