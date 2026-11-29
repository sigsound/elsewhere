// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HiddenFiles.h"

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#elif JUCE_MAC
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace elsewhere::HiddenFiles
{
    void hide (const juce::File& f)
    {
        if (! f.exists())
            return;

        const auto fullPath = f.getFullPathName();   // (kept: the pointers below point into it)

       #if JUCE_WINDOWS
        auto path = fullPath.toWideCharPointer();
        auto attributes = GetFileAttributesW (path);

        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) == 0)
            SetFileAttributesW (path, attributes | FILE_ATTRIBUTE_HIDDEN);
       #elif JUCE_MAC
        struct stat info;
        auto path = fullPath.toRawUTF8();

        if (stat (path, &info) == 0 && (info.st_flags & UF_HIDDEN) == 0)
            chflags (path, info.st_flags | UF_HIDDEN);
       #endif
    }
}
