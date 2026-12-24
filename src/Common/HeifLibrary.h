// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <string>

namespace parity::heif
{
    // Keeps libheif initialised for its lifetime. libheif counts initialisations, so scopes may nest.
    class LibraryScope final
    {
    public:
        LibraryScope();
        ~LibraryScope();

        LibraryScope(const LibraryScope&) = delete;
        LibraryScope& operator=(const LibraryScope&) = delete;
    };

    // Version of the statically linked libheif, for example "1.23.5".
    [[nodiscard]] std::string LibraryVersion();

    // True when libheif was built with an HEVC decoder (libde265).
    [[nodiscard]] bool CanDecodeHevc();
}
