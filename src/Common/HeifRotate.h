// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace parity::heif
{
    struct RotationResult
    {
        std::vector<uint8_t> file; // the rotated file; empty when 'error' is set
        std::string error;         // why the file was refused
    };

    // Rotates a HEIF file losslessly by rewriting the transformation properties (irot, imir) of the
    // primary picture, its thumbnails and their auxiliary pictures (alpha, depth). The coded picture
    // data is copied unchanged; item locations behind the 'meta' box move by its change in size.
    // 'quarterTurnsClockwise' may be negative. Files whose layout cannot be updated safely are refused.
    // Never throws for bad data.
    [[nodiscard]] RotationResult RotateLossless(std::span<const uint8_t> file, int quarterTurnsClockwise);
}
