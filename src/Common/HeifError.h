// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <stdexcept>
#include <string>

#include <libheif/heif.h>

namespace parity::heif
{
    enum class ErrorKind
    {
        // Not a HEIF file whose primary picture is HEVC-coded (for example JPEG or AVIF).
        NotHevcHeif,
        // Corrupt, truncated or otherwise invalid data.
        InvalidData,
        // Valid, but uses a feature this decoder does not support.
        Unsupported,
        // A security limit was exceeded, for example the picture size.
        LimitExceeded,
        OutOfMemory,
        // The underlying stream failed.
        ReadFailed,
        Failed,
    };

    class Error : public std::runtime_error
    {
    public:
        Error(ErrorKind kind, const std::string& message) : std::runtime_error(message), kind_(kind)
        {
        }

        [[nodiscard]] ErrorKind Kind() const noexcept
        {
            return kind_;
        }

    private:
        ErrorKind kind_;
    };

    // Throws Error for a failed libheif call.
    void ThrowIfFailed(const heif_error& error);
}
