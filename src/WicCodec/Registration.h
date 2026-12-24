// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

#include <string>

namespace parity::wic
{
    // Writes the COM and WIC registration of the decoder under HKLM\SOFTWARE\Classes.
    HRESULT RegisterDecoder(const std::wstring& modulePath) noexcept;

    // Removes everything RegisterDecoder wrote. Succeeds when nothing is registered.
    HRESULT UnregisterDecoder() noexcept;

    // Points .heic, .heif and .hif at Windows' photo thumbnail provider and photo property handler,
    // which work through WIC, and marks them as images. Only missing values, and values naming a COM
    // class that is no longer registered, are written; what they replace is saved under
    // HKLM\SOFTWARE\Parity\HEVC Extension.
    HRESULT RegisterShellHandlers() noexcept;

    // Restores what RegisterShellHandlers replaced, where the value is still the one it wrote.
    HRESULT UnregisterShellHandlers() noexcept;

    // Adds "Rotate right/left (lossless)" to the context menu of .heic, .heif and .hif files, running
    // ParityRotate.exe from 'moduleFolder' (ending in a backslash). The keys are the extension's own.
    HRESULT RegisterRotateCommands(const std::wstring& moduleFolder) noexcept;

    HRESULT UnregisterRotateCommands() noexcept;
}
