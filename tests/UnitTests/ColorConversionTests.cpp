// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <array>
#include <cmath>
#include <cstdint>

#include <gtest/gtest.h>

#include "Common/ColorConversion.h"
#include "TestData.h"

namespace
{
    using parity::heif::Chromaticities;
    using parity::heif::ColourConverter;
    using parity::test::PixelNear;
    using parity::test::Rgb;

    constexpr int kSrgbTransfer = 13;
    constexpr int kPqTransfer = 16;
    constexpr int kBt709Primaries = 1;
    constexpr int kDciP3Primaries = 11;
    constexpr int kDisplayP3Primaries = 12;

    constexpr Chromaticities kBt709{0.640, 0.330, 0.300, 0.600, 0.150, 0.060, 0.3127, 0.3290};
    constexpr Chromaticities kDisplayP3{0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290};
    constexpr Chromaticities kDciP3{0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.314, 0.351};

    std::array<uint8_t, 4> Convert(const ColourConverter& converter, Rgb colour)
    {
        std::array<uint8_t, 4> pixel{static_cast<uint8_t>(colour.b), static_cast<uint8_t>(colour.g),
                                     static_cast<uint8_t>(colour.r), 0x7F};
        converter.ConvertBgrx(pixel.data(), 1);
        return pixel;
    }

    TEST(ColourConverter, LeavesSrgbAndUnspecifiedPrimariesAlone)
    {
        EXPECT_FALSE(ColourConverter::ForNclx(kBt709Primaries, kSrgbTransfer, kBt709));
        EXPECT_FALSE(ColourConverter::ForNclx(2, 2, Chromaticities{}));
    }

    TEST(ColourConverter, ToneMapsPqToSrgb)
    {
        constexpr int kBt2020Primaries = 9;
        constexpr Chromaticities kBt2020{0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290};
        const auto converter = ColourConverter::ForNclx(kBt2020Primaries, kPqTransfer, kBt2020);
        ASSERT_TRUE(converter);
        EXPECT_TRUE(converter->IsHdr());

        // Grey at 100 cd/m2 is below the knee: 100 / 203 of SDR white, sRGB-encoded (0.7297).
        const auto pq = [](double nits) { return uint16_t(std::lround(parity::heif::transfer::NitsToPq(nits) * 65535)); };
        std::array<uint16_t, 4> grey{pq(100), pq(100), pq(100), 0xFFFF};
        converter->ConvertRgbx16(grey.data(), 1);
        EXPECT_NEAR(grey[0], 0.7297 * 65535, 200);
        EXPECT_EQ(grey[0], grey[1]);
        EXPECT_EQ(grey[3], 0xFFFF);

        // The source peak becomes SDR white.
        std::array<uint16_t, 4> peak{pq(1000), pq(1000), pq(1000), 0xFFFF};
        converter->ConvertRgbx16(peak.data(), 1);
        EXPECT_EQ(peak[0], 0xFFFF);
    }

    TEST(ToneMapping, LeavesLowLightAndCompressesHighlights)
    {
        using parity::heif::transfer::ToneMap;
        EXPECT_NEAR(ToneMap(10, 1000, 203), 10, 0.01);
        EXPECT_NEAR(ToneMap(1000, 1000, 203), 203, 0.5);
        EXPECT_LT(ToneMap(500, 1000, 203), 203);
        EXPECT_GT(ToneMap(500, 1000, 203), ToneMap(203, 1000, 203));
        EXPECT_NEAR(ToneMap(150, 100, 203), 150, 0.01) << "content within the target range is left alone";
    }

    TEST(ToneMapping, PqAndHlgCurvesMatchTheirReferencePoints)
    {
        using namespace parity::heif::transfer;
        EXPECT_NEAR(PqToNits(NitsToPq(203)), 203, 0.01);
        EXPECT_NEAR(PqToNits(1.0), 10000, 0.5);
        EXPECT_NEAR(NitsToPq(100), 0.5081, 0.0005);
        EXPECT_NEAR(HlgToScene(0.5), 1.0 / 12, 1e-6);
        EXPECT_NEAR(HlgToScene(1.0), 1.0, 1e-4);
    }

    TEST(ColourConverter, RejectsDegenerateChromaticities)
    {
        EXPECT_FALSE(ColourConverter::ForNclx(99, kSrgbTransfer, Chromaticities{}));
    }

    TEST(ColourConverter, ConvertsDisplayP3ToSrgb)
    {
        const auto converter = ColourConverter::ForNclx(kDisplayP3Primaries, kSrgbTransfer, kDisplayP3);
        ASSERT_TRUE(converter);

        // sRGB's primaries expressed in Display P3, and neutral colours.
        auto pixel = Convert(*converter, {234, 51, 35});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {255, 0, 0}, 4));
        pixel = Convert(*converter, {117, 251, 76});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {0, 255, 0}, 4));
        pixel = Convert(*converter, {255, 255, 255});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {255, 255, 255}, 1));
        pixel = Convert(*converter, {128, 128, 128});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {128, 128, 128}, 1));
        EXPECT_EQ(pixel[3], 0x7F);
    }

    TEST(ColourConverter, ClipsColoursOutsideSrgb)
    {
        const auto converter = ColourConverter::ForNclx(kDisplayP3Primaries, kSrgbTransfer, kDisplayP3);
        ASSERT_TRUE(converter);

        const auto pixel = Convert(*converter, {255, 0, 0});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {255, 0, 0}, 0));
    }

    TEST(ColourConverter, AdaptsOtherWhitePointsToD65)
    {
        const auto converter = ColourConverter::ForNclx(kDciP3Primaries, kSrgbTransfer, kDciP3);
        ASSERT_TRUE(converter);

        const auto pixel = Convert(*converter, {255, 255, 255});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {255, 255, 255}, 1));
    }
}
