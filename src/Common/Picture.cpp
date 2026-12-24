// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Picture.h"

#include <cstring>
#include <stdexcept>

#include "Parallel.h"

namespace parity::heif
{
    Picture Picture::Allocate(uint32_t width, uint32_t height, PixelLayout layout)
    {
        Picture picture;
        picture.width = width;
        picture.height = height;
        picture.layout = layout;
        picture.stride = size_t{width} * BytesPerPixel(layout);
        picture.pixels.resize(picture.stride * height);
        return picture;
    }

    Picture ConvertLayout(const Picture& source, PixelLayout target)
    {
        if (source.layout == target)
        {
            return source;
        }
        const bool keepsAlpha = HasAlpha(source.layout) && HasAlpha(target);
        if (keepsAlpha && ((source.layout == PixelLayout::Pbgra8 || source.layout == PixelLayout::Prgba16) !=
                           (target == PixelLayout::Pbgra8 || target == PixelLayout::Prgba16)))
        {
            throw std::invalid_argument("ConvertLayout: premultiplication would change");
        }

        Picture result = Picture::Allocate(source.width, source.height, target);
        const bool wideIn = IsWide(source.layout);
        const bool wideOut = IsWide(target);
        ForEachRowBand(source.height, source.pixels.size(), [&](uint32_t first, uint32_t last) {
            for (uint32_t y = first; y < last; ++y)
            {
                const uint8_t* in = source.pixels.data() + size_t{y} * source.stride;
                uint8_t* out = result.pixels.data() + size_t{y} * result.stride;
                for (uint32_t x = 0; x < source.width; ++x)
                {
                    // Read as R, G, B, A in 16 bits.
                    uint16_t rgba[4];
                    if (wideIn)
                    {
                        std::memcpy(rgba, in + size_t{x} * 8, 8);
                    }
                    else
                    {
                        const uint8_t* p = in + size_t{x} * 4;
                        rgba[0] = uint16_t(p[2] * 257);
                        rgba[1] = uint16_t(p[1] * 257);
                        rgba[2] = uint16_t(p[0] * 257);
                        rgba[3] = uint16_t(p[3] * 257);
                    }
                    if (!keepsAlpha)
                    {
                        rgba[3] = 0xFFFF;
                    }
                    if (wideOut)
                    {
                        std::memcpy(out + size_t{x} * 8, rgba, 8);
                    }
                    else
                    {
                        uint8_t* p = out + size_t{x} * 4;
                        p[2] = uint8_t((rgba[0] + 128) / 257);
                        p[1] = uint8_t((rgba[1] + 128) / 257);
                        p[0] = uint8_t((rgba[2] + 128) / 257);
                        p[3] = uint8_t((rgba[3] + 128) / 257);
                    }
                }
            }
        });
        return result;
    }
}
