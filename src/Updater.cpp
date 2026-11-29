// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Updater.h"

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <softpub.h>
 #include <wintrust.h>
 #pragma comment (lib, "wintrust")

namespace elsewhere::Updater
{
    /** True if Windows trusts the file's code signature (Authenticode), checking revocation too. */
    bool hasValidSignature (const juce::File& f)
    {
        const auto path = f.getFullPathName();

        WINTRUST_FILE_INFO fileInfo {};
        fileInfo.cbStruct = sizeof (fileInfo);
        fileInfo.pcwszFilePath = path.toWideCharPointer();

        WINTRUST_DATA data {};
        data.cbStruct = sizeof (data);
        data.dwUIChoice = WTD_UI_NONE;
        data.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
        data.dwUnionChoice = WTD_CHOICE_FILE;
        data.pFile = &fileInfo;
        data.dwStateAction = WTD_STATEACTION_VERIFY;

        GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
        auto result = WinVerifyTrust (static_cast<HWND> (INVALID_HANDLE_VALUE), &action, &data);

        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust (static_cast<HWND> (INVALID_HANDLE_VALUE), &action, &data);

        return result == ERROR_SUCCESS;
    }
}
#endif
