// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Registration.h"

#include <array>
#include <string>

namespace parity::wic
{
    HRESULT UnregisterRotateCommands() noexcept
    {
        HRESULT result = S_OK;
        for (const wchar_t* extension : {L".heic", L".heif", L".hif"})
        {
            for (const wchar_t* verb : {L"ParityRotateRight", L"ParityRotateLeft"})
            {
                const std::wstring key =
                    std::wstring(L"SOFTWARE\\Classes\\SystemFileAssociations\\") + extension + L"\\shell\\" + verb;
                const LSTATUS status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
                if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
                {
                    result = HRESULT_FROM_WIN32(status);
                }
            }
        }
        return result;
    }
}
