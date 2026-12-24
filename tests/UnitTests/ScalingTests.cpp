// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <cstdint>
#include <stdexcept>

#include <gtest/gtest.h>

#include "Common/HeifFile.h"
#include "Common/Scaling.h"
#include "TestData.h"

namespace
{
    using parity::heif::Downscale;
    using parity::heif::Picture;

    Picture Filled(uint32_t width, uint32_t height)
    {
        Picture picture;
        picture.width = width;
        picture.height = height;
        picture.stride = size_t{width} * 4;
        picture.pixels.assign(picture.stride * height, 0xFF);
        return picture;
    }

    void SetPixel(Picture& picture, uint32_t x, uint32_t y, uint8_t b, uint8_t g, uint8_t r)
    {
        uint8_t* p = picture.pixels.data() + y * picture.stride + x * 4;
        p[0] = b;
        p[1] = g;
        p[2] = r;
    }

    TEST(Downscale, AveragesTheCoveredPixels)
    {
        auto source = Filled(4, 2);
        SetPixel(source, 0, 0, 0, 0, 0);
        SetPixel(source, 1, 0, 100, 100, 100);
        SetPixel(source, 0, 1, 200, 200, 200);
        SetPixel(source, 1, 1, 100, 100, 100);

        const auto target = Downscale(source, 2, 1);

        ASSERT_EQ(target.width, 2u);
        ASSERT_EQ(target.height, 1u);
        EXPECT_TRUE(parity::test::PixelNear(target.pixels.data(), target.stride, 0, 0, {100, 100, 100}, 0));
        EXPECT_TRUE(parity::test::PixelNear(target.pixels.data(), target.stride, 1, 0, {255, 255, 255}, 0));
        EXPECT_EQ(target.pixels[3], 0xFF);
    }

    TEST(Downscale, HandlesExtremeRatios)
    {
        const auto source = Filled(3000, 2000);

        const auto target = Downscale(source, 1, 1);

        EXPECT_TRUE(parity::test::PixelNear(target.pixels.data(), target.stride, 0, 0, {255, 255, 255}, 0));
    }

    TEST(Downscale, RejectsInvalidSizes)
    {
        const auto source = Filled(8, 8);

        EXPECT_THROW((void)Downscale(source, 0, 4), std::invalid_argument);
        EXPECT_THROW((void)Downscale(source, 9, 4), std::invalid_argument);
    }
}
