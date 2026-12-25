// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

namespace parity::wic
{
    // Stand-in for Photo Viewer's rotate handler (Common/PhotoViewerRotate.h), registered per user: Photo
    // Viewer re-encodes a picture at each turn, so HEIF files are rotated losslessly by ParityRotate.exe
    // instead. Everything else is passed to Photo Viewer's handler.
    HRESULT GetExplorerRotateClassObject(REFIID iid, void** object) noexcept;

    // Whether objects handed out by the class object above are still alive.
    bool HasExplorerRotateObjects() noexcept;
}
