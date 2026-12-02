// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiIo.h"
#include "Backends.h"

namespace elsewhere::io
{
std::unique_ptr<MidiBackend> MidiBackend::create()
{
   #if defined (__APPLE__)
    return createCoreMidiBackend();
   #elif defined (_WIN32)
    return createWinMidiBackend();
   #else
    return {};
   #endif
}

std::unique_ptr<MidiInputPort> MidiBackend::createVirtualInput (const std::string&, MidiReceiver, std::string& error)
{
    error = "This system can't publish MIDI ports";
    return {};
}

std::unique_ptr<MidiOutputPort> MidiBackend::createVirtualOutput (const std::string&, std::string& error)
{
    error = "This system can't publish MIDI ports";
    return {};
}

} // namespace elsewhere::io
