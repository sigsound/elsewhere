// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "OwnEngine.h"

namespace elsewhere::engine
{
static std::atomic<bool>& own()
{
   #if ELSEWHERE_OWN_ENGINE
    static std::atomic<bool> o { ! juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--tracktion-engine")
                                  && juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TRACKTION_ENGINE", {}).isEmpty() };
   #else
    static std::atomic<bool> o { false };
   #endif
    return o;
}

bool isOwn()                { return own().load(); }
void setOwn (bool b)        { own() = b; }

juce::String describe()     { return isOwn() ? "Elsewhere" : "Tracktion"; }

} // namespace elsewhere::engine
