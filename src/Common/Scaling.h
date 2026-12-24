// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstdint>

#include "Picture.h"

namespace parity::heif
{
    // Shrinks a picture to width x height, keeping its layout, by averaging the source pixels each target pixel covers
    // (a box filter), which avoids the aliasing of point sampling. Requires 0 < width <= source width
    // and 0 < height <= source height.
    [[nodiscard]] Picture Downscale(const Picture& source, uint32_t width, uint32_t height);

    // The same box filter for one 8-bit plane. The target may be larger than the source in either
    // direction (chroma planes of 4:2:0 pictures are scaled to luma size), then samples repeat.
    void DownscalePlane(const uint8_t* source, size_t sourceStride, uint32_t sourceWidth, uint32_t sourceHeight,
                        uint8_t* target, uint32_t targetWidth, uint32_t targetHeight);
}
