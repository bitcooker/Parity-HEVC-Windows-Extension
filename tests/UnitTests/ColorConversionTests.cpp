#include <array>
#include <cstdint>

#include <gtest/gtest.h>

#include "Common/ColorConversion.h"
#include "TestData.h"

namespace
{
    using parity::heif::Chromaticities;
    using parity::heif::GamutConverter;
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

    std::array<uint8_t, 4> Convert(const GamutConverter& converter, Rgb colour)
    {
        std::array<uint8_t, 4> pixel{static_cast<uint8_t>(colour.b), static_cast<uint8_t>(colour.g),
                                     static_cast<uint8_t>(colour.r), 0x7F};
        converter.ConvertBgrx(pixel.data(), 1);
        return pixel;
    }

    TEST(GamutConverter, LeavesSrgbAndUnspecifiedPrimariesAlone)
    {
        EXPECT_FALSE(GamutConverter::ForNclx(kBt709Primaries, kSrgbTransfer, kBt709));
        EXPECT_FALSE(GamutConverter::ForNclx(2, 2, Chromaticities{}));
    }

    TEST(GamutConverter, LeavesHdrTransferForLater)
    {
        EXPECT_FALSE(GamutConverter::ForNclx(kDisplayP3Primaries, kPqTransfer, kDisplayP3));
    }

    TEST(GamutConverter, RejectsDegenerateChromaticities)
    {
        EXPECT_FALSE(GamutConverter::ForNclx(99, kSrgbTransfer, Chromaticities{}));
    }

    TEST(GamutConverter, ConvertsDisplayP3ToSrgb)
    {
        const auto converter = GamutConverter::ForNclx(kDisplayP3Primaries, kSrgbTransfer, kDisplayP3);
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

    TEST(GamutConverter, ClipsColoursOutsideSrgb)
    {
        const auto converter = GamutConverter::ForNclx(kDisplayP3Primaries, kSrgbTransfer, kDisplayP3);
        ASSERT_TRUE(converter);

        const auto pixel = Convert(*converter, {255, 0, 0});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {255, 0, 0}, 0));
    }

    TEST(GamutConverter, AdaptsOtherWhitePointsToD65)
    {
        const auto converter = GamutConverter::ForNclx(kDciP3Primaries, kSrgbTransfer, kDciP3);
        ASSERT_TRUE(converter);

        const auto pixel = Convert(*converter, {255, 255, 255});
        EXPECT_TRUE(PixelNear(pixel.data(), 4, 0, 0, {255, 255, 255}, 1));
    }
}
