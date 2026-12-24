// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace parity::heif
{
    // How a Picture stores its pixels. 8-bit layouts use B, G, R, A/X byte order (WIC's 32bppBGR*),
    // 16-bit layouts R, G, B, A/X order of 16-bit values (WIC's 64bppRGB*). X is unused and set to
    // the maximum; P marks premultiplied alpha.
    enum class PixelLayout
    {
        Bgrx8,
        Bgra8,
        Pbgra8,
        Rgbx16,
        Rgba16,
        Prgba16,
    };

    [[nodiscard]] constexpr bool IsWide(PixelLayout layout) noexcept
    {
        return layout == PixelLayout::Rgbx16 || layout == PixelLayout::Rgba16 || layout == PixelLayout::Prgba16;
    }

    [[nodiscard]] constexpr bool HasAlpha(PixelLayout layout) noexcept
    {
        return layout != PixelLayout::Bgrx8 && layout != PixelLayout::Rgbx16;
    }

    [[nodiscard]] constexpr size_t BytesPerPixel(PixelLayout layout) noexcept
    {
        return IsWide(layout) ? 8 : 4;
    }

    // A decoded picture in display orientation.
    struct Picture
    {
        uint32_t width = 0;
        uint32_t height = 0;
        size_t stride = 0;
        PixelLayout layout = PixelLayout::Bgrx8;
        std::vector<uint8_t> pixels;

        [[nodiscard]] static Picture Allocate(uint32_t width, uint32_t height, PixelLayout layout);
    };

    // Converts between layouts: 16-bit to 8-bit with rounding and back, alpha kept, added as opaque or
    // dropped. Premultiplication is not changed, so premultiplied and straight layouts only convert
    // among themselves or to layouts without alpha.
    [[nodiscard]] Picture ConvertLayout(const Picture& source, PixelLayout target);
}
