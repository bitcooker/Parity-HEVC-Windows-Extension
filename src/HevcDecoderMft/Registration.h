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
    // Windows. Values it replaces are saved for UnregisterUser. It also makes Explorer's rotate commands
    // lossless for HEIF files, through ParityHeif.dll from 'modulePath''s folder.
    HRESULT RegisterUser(const std::wstring& modulePath) noexcept;

    // Restores the user's previous preferred decoder and encoder where the values still name ours, and
    // Explorer's rotate commands.
    HRESULT UnregisterUser() noexcept;

    // Restores Explorer's rotate commands for every signed-in user, so that no one's are left pointing at
    // removed files. Needs elevation.
    HRESULT UnregisterExplorerRotateForAllUsers() noexcept;
}
