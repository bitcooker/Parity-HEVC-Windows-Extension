// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

#include <string>

namespace parity::mft
{
    // Registers the decoder machine-wide: COM class and Media Foundation video decoder (HKLM).
    HRESULT RegisterDecoder(const std::wstring& modulePath) noexcept;

    HRESULT UnregisterDecoder() noexcept;

    // Registers the encoder machine-wide: COM class and Media Foundation video encoder (HKLM).
    HRESULT RegisterEncoder(const std::wstring& modulePath) noexcept;

    HRESULT UnregisterEncoder() noexcept;

    // Makes the decoder and encoder the current user's preferred HEVC decoder and encoder (HKCU), which
    // Microsoft's HEIF decoder and Windows' HEIF encoder need before they use transforms from outside
    // Windows. Values it replaces are saved for UnregisterUser.
    HRESULT RegisterUser() noexcept;

    // Restores the user's previous preferred decoder and encoder where the values still name ours.
    HRESULT UnregisterUser() noexcept;
}
