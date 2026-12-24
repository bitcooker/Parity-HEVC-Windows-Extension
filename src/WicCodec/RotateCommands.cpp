// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Registration.h"

#include <array>
#include <string>

#include <wil/resource.h>
#include <wil/result.h>

namespace parity::wic
{
    namespace
    {
        constexpr std::array kExtensions{L".heic", L".heif", L".hif"};

        struct Command
        {
            const wchar_t* verb;
            const wchar_t* label;
            const wchar_t* argument;
        };

        constexpr std::array kCommands{
            Command{L"ParityRotateRight", L"Rotate right (lossless)", L"--right"},
            Command{L"ParityRotateLeft", L"Rotate left (lossless)", L"--left"},
        };

        std::wstring VerbKey(const wchar_t* extension, const wchar_t* verb)
        {
            return std::wstring(L"SOFTWARE\\Classes\\SystemFileAssociations\\") + extension + L"\\shell\\" + verb;
        }

        void SetString(const std::wstring& key, const wchar_t* name, const std::wstring& value)
        {
            THROW_IF_WIN32_ERROR(RegSetKeyValueW(HKEY_LOCAL_MACHINE, key.c_str(), name, REG_SZ, value.c_str(),
                                                 static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))));
        }
    }

    HRESULT RegisterRotateCommands(const std::wstring& moduleFolder) noexcept
    try
    {
        const std::wstring program = moduleFolder + L"ParityRotate.exe";
        for (const wchar_t* extension : kExtensions)
        {
            for (const Command& command : kCommands)
            {
                const std::wstring key = VerbKey(extension, command.verb);
                SetString(key, nullptr, command.label);
                SetString(key + L"\\command", nullptr,
                          L"\"" + program + L"\" " + command.argument + L" \"%1\"");
            }
        }
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterRotateCommands() noexcept
    {
        HRESULT result = S_OK;
        for (const wchar_t* extension : kExtensions)
        {
            for (const Command& command : kCommands)
            {
                const LSTATUS status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, VerbKey(extension, command.verb).c_str());
                if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
                {
                    result = HRESULT_FROM_WIN32(status);
                }
            }
        }
        return result;
    }
}
