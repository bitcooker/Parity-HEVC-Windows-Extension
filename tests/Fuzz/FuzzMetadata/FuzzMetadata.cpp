// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// libFuzzer target: EXIF and XMP orientation rewriting. The first byte chooses which.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "Common/Metadata.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size == 0)
    {
        return 0;
    }
    const std::span<const uint8_t> input(data + 1, size - 1);
    if ((data[0] & 1) == 0)
    {
        const std::span<const uint8_t> tiff = parity::heif::TiffFromExifItem(input);
        std::vector<uint8_t> copy(tiff.begin(), tiff.end());
        (void)parity::heif::NormalizeExifOrientation(copy);
    }
    else
    {
        std::string xmp(input.begin(), input.end());
        (void)parity::heif::NormalizeXmpOrientation(xmp);
    }
    return 0;
}
