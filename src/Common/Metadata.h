// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace parity::heif
{
    // The TIFF structure (starting with "II*\0" or "MM\0*") inside a HEIF Exif item, which starts with
    // a 4-byte offset to it and usually an "Exif\0\0" marker. Empty when there is none.
    [[nodiscard]] std::span<const uint8_t> TiffFromExifItem(std::span<const uint8_t> item) noexcept;

    // Sets the Orientation tag (0x0112) of IFD0 to 1 (upright). HEIF transformations are already applied
    // to the decoded pixels, so viewers must not rotate again. Returns true when the tag was changed.
    // Bounds-checked: malformed data is left unchanged.
    bool NormalizeExifOrientation(std::span<uint8_t> tiff) noexcept;

    // Sets tiff:Orientation in an XMP packet to 1, in attribute and element form. Returns true when
    // something was changed.
    bool NormalizeXmpOrientation(std::string& xmp);
}
