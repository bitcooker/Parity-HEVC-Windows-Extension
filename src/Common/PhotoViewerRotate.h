// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

namespace parity
{
    // Windows Photo Viewer's shell handler behind Explorer's "Rotate right" and "Rotate left" (toolbar, menus).
    inline constexpr GUID CLSID_PhotoViewerRotate{
        0xffe2a43c, 0x56b9, 0x4bf5, {0x9a, 0x79, 0xcc, 0x6d, 0x42, 0x85, 0x60, 0x8a}};
    inline constexpr wchar_t kPhotoViewerRotateClsid[] = L"{FFE2A43C-56B9-4bf5-9A79-CC6D4285608A}";
}
