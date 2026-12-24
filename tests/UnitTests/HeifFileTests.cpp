// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <set>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "Common/HeifError.h"
#include "Common/HeifFile.h"
#include "Common/Scaling.h"
#include "TestData.h"

namespace
{
    using parity::heif::ErrorKind;
    using parity::heif::HeifFile;
    using namespace parity::test;

    // The kind of Error thrown by opening and decoding, or nothing when both succeed.
    std::optional<ErrorKind> OpenAndDecodeError(IStream* stream, const parity::heif::Limits& limits = {})
    {
        try
        {
            (void)HeifFile::Open(stream, limits)->Primary()->Decode();
            return std::nullopt;
        }
        catch (const parity::heif::Error& error)
        {
            return error.Kind();
        }
    }

    class Orientation : public testing::TestWithParam<int>
    {
    };

    TEST_P(Orientation, DecodesUprightAfterHeifTransformations)
    {
        const auto file = HeifFile::Open(TestFileStream(L"orientation-" + std::to_wstring(GetParam()) + L".heic").get())->Primary();

        ASSERT_EQ(file->Width(), 96u);
        ASSERT_EQ(file->Height(), 64u);
        const auto picture = file->Decode();
        ASSERT_EQ(picture->width, 96u);
        ASSERT_EQ(picture->height, 64u);
        ExpectQuadrants(picture->pixels.data(), picture->stride, picture->width, picture->height);
    }

    INSTANTIATE_TEST_SUITE_P(HeifFile, Orientation, testing::Range(1, 9));

    TEST(HeifFile, DecodesDownscaledLikeFullDecodeThenDownscale)
    {
        for (const auto* name : {L"grid.heic", L"odd-size.heic", L"orientation-6.heic", L"orientation-7.heic", L"icc.heic"})
        {
            const auto file = HeifFile::Open(TestFileStream(name).get())->Primary();
            const uint32_t width = file->Width() / 3;
            const uint32_t height = file->Height() / 3;

            const auto reduced = file->DecodeDownscaled(width, height);
            ASSERT_TRUE(reduced) << name;
            const auto reference = parity::heif::Downscale(*file->Decode(), width, height);

            ASSERT_EQ(reduced->width, width);
            ASSERT_EQ(reduced->height, height);
            uint64_t total = 0;
            uint64_t visible = 0;
            for (size_t i = 0; i < reference.pixels.size(); ++i)
            {
                const int difference = std::abs(int(reduced->pixels[i]) - int(reference.pixels[i]));
                total += difference;
                visible += difference > 8;
            }
            // Shrinking before rather than after the colour conversion differs by rounding, and at sharp
            // edges between saturated colours, where 4:2:0 chroma is averaged and clipped differently.
            const double mean = double(total) / reference.pixels.size();
            const double visibleShare = double(visible) / reference.pixels.size();
            EXPECT_LT(mean, 1.5) << name;
            EXPECT_LT(visibleShare, 0.05) << name; // edges are a large share of these small pictures
            ExpectQuadrants(reduced->pixels.data(), reduced->stride, width, height);
        }
    }

    TEST(HeifFile, DecodesGridPictureIncludingPartialEdgeTiles)
    {
        const auto file = HeifFile::Open(TestFileStream(L"grid.heic").get())->Primary();

        ASSERT_EQ(file->Width(), 4000u);
        ASSERT_EQ(file->Height(), 2250u);
        const auto picture = file->Decode();
        ExpectQuadrants(picture->pixels.data(), picture->stride, picture->width, picture->height);
        EXPECT_TRUE(PixelNear(picture->pixels.data(), picture->stride, 0, 0, kRed));
        EXPECT_TRUE(PixelNear(picture->pixels.data(), picture->stride, 3999, 2249, kGrey));
    }

    TEST(HeifFile, DecodesOddSize)
    {
        const auto file = HeifFile::Open(TestFileStream(L"odd-size.heic").get())->Primary();

        ASSERT_EQ(file->Width(), 97u);
        ASSERT_EQ(file->Height(), 65u);
        const auto picture = file->Decode();
        ExpectQuadrants(picture->pixels.data(), picture->stride, picture->width, picture->height);
        EXPECT_TRUE(PixelNear(picture->pixels.data(), picture->stride, 96, 64, kGrey));
    }

    TEST(HeifFile, FillsTheUnusedByteOfEachPixel)
    {
        const auto picture = HeifFile::Open(TestFileStream(L"odd-size.heic").get())->Primary()->Decode();

        for (size_t offset = 3; offset < picture->pixels.size(); offset += 4)
        {
            ASSERT_EQ(picture->pixels[offset], 0xFF) << offset;
        }
    }

    TEST(HeifFile, ExposesEmbeddedIccProfile)
    {
        const auto file = HeifFile::Open(TestFileStream(L"icc.heic").get())->Primary();

        const auto expected = ReadTestFile(L"test-p3.icc");
        ASSERT_FALSE(expected.empty());
        EXPECT_EQ(std::vector<uint8_t>(file->IccProfile().begin(), file->IccProfile().end()), expected);
        EXPECT_FALSE(file->ConvertsColours());
    }

    TEST(HeifFile, SrgbPictureHasNoProfileAndNoConversion)
    {
        const auto file = HeifFile::Open(TestFileStream(L"orientation-1.heic").get())->Primary();

        EXPECT_TRUE(file->IccProfile().empty());
        EXPECT_FALSE(file->ConvertsColours());
    }

    TEST(HeifFile, ReadsFromTheStreamPosition)
    {
        const auto file = HeifFile::Open(StreamOf(ReadTestFile(L"orientation-6.heic"), 1000).get())->Primary();

        EXPECT_EQ(file->Width(), 96u);
        const auto picture = file->Decode();
        ExpectQuadrants(picture->pixels.data(), picture->stride, picture->width, picture->height);
    }

    TEST(HeifFile, CachesTheDecodedPictureAcrossThreads)
    {
        const auto file = HeifFile::Open(TestFileStream(L"grid.heic").get())->Primary();

        std::array<std::shared_ptr<const parity::heif::Picture>, 4> results;
        std::vector<std::thread> threads;
        for (auto& result : results)
        {
            threads.emplace_back([&file, &result] { result = file->Decode(); });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }

        for (const auto& result : results)
        {
            EXPECT_EQ(result, results[0]);
        }
    }

    TEST(HeifFile, RecognisesHevcHeifOnly)
    {
        EXPECT_TRUE(HeifFile::IsHevcHeif(TestFileStream(L"grid.heic").get()));
        EXPECT_TRUE(HeifFile::IsHevcHeif(TestFileStream(L"orientation-1.heic").get()));
        EXPECT_FALSE(HeifFile::IsHevcHeif(TestFileStream(L"not-hevc.avif").get()));
        EXPECT_FALSE(HeifFile::IsHevcHeif(TestFileStream(L"test-p3.icc").get()));
        EXPECT_FALSE(HeifFile::IsHevcHeif(StreamOf({}).get()));
    }

    TEST(HeifFile, RejectsOtherFormats)
    {
        const std::vector<uint8_t> jpeg{0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1};

        EXPECT_EQ(OpenAndDecodeError(TestFileStream(L"not-hevc.avif").get()), ErrorKind::NotHevcHeif);
        EXPECT_EQ(OpenAndDecodeError(StreamOf(jpeg).get()), ErrorKind::NotHevcHeif);
        EXPECT_EQ(OpenAndDecodeError(StreamOf({}).get()), ErrorKind::NotHevcHeif);
    }

    TEST(HeifFile, RejectsFilesTruncatedBeforeThePictureData)
    {
        const auto data = ReadTestFile(L"grid.heic");

        for (const size_t length : {size_t{16}, size_t{200}})
        {
            const auto error = OpenAndDecodeError(StreamOf(std::span(data).first(length)).get());
            EXPECT_TRUE(error == ErrorKind::InvalidData || error == ErrorKind::NotHevcHeif) << length;
        }
    }

    TEST(HeifFile, DecodesWhatIsLeftOfTruncatedPictureData)
    {
        // Like viewers do with truncated JPEGs: libheif's non-strict decoding fills in what is missing.
        const auto data = ReadTestFile(L"grid.heic");

        for (const size_t length : {data.size() / 2, data.size() - 1})
        {
            const auto error = OpenAndDecodeError(StreamOf(std::span(data).first(length)).get());
            EXPECT_TRUE(!error || error == ErrorKind::InvalidData) << length;
        }
    }

    TEST(HeifFile, EnforcesThePixelLimit)
    {
        parity::heif::Limits limits;
        limits.maxPixels = 1'000'000;

        EXPECT_EQ(OpenAndDecodeError(TestFileStream(L"grid.heic").get(), limits), ErrorKind::LimitExceeded);
        EXPECT_EQ(OpenAndDecodeError(TestFileStream(L"orientation-1.heic").get(), limits), std::nullopt);
    }
    using parity::heif::PixelLayout;

    // The picture's pixels as 8-bit BGRX, for colour checks.
    parity::heif::Picture As8Bit(const parity::heif::Picture& picture)
    {
        return parity::heif::ConvertLayout(picture, PixelLayout::Bgrx8);
    }

    TEST(HeifPicture, Delivers10BitPicturesIn16Bits)
    {
        const auto picture = HeifFile::Open(TestFileStream(L"10bit.heic").get())->Primary();

        EXPECT_EQ(picture->Layout(), PixelLayout::Rgbx16);
        EXPECT_FALSE(picture->IsHdr());
        const auto decoded = picture->Decode();
        ASSERT_EQ(decoded->layout, PixelLayout::Rgbx16);
        const auto bgrx = As8Bit(*decoded);
        ExpectQuadrants(bgrx.pixels.data(), bgrx.stride, bgrx.width, bgrx.height);
    }

    TEST(HeifPicture, KeepsMoreThan256LevelsOf10BitGradients)
    {
        const auto decoded = HeifFile::Open(TestFileStream(L"gradient-10bit.heic").get())->Primary()->Decode();

        std::set<uint16_t> levels;
        const auto* row = reinterpret_cast<const uint16_t*>(decoded->pixels.data() + 8 * decoded->stride);
        for (uint32_t x = 0; x < decoded->width; ++x)
        {
            levels.insert(row[x * 4]);
        }
        EXPECT_GT(levels.size(), 900u);
    }

    TEST(HeifPicture, ToneMapsPqToSrgb)
    {
        const auto picture = HeifFile::Open(TestFileStream(L"pq.heic").get())->Primary();

        EXPECT_TRUE(picture->IsHdr());
        EXPECT_EQ(picture->Layout(), PixelLayout::Rgbx16);
        EXPECT_TRUE(picture->IccProfile().empty());
        const auto bgrx = As8Bit(*picture->Decode());
        // 100 cd/m2 grey is 100 / 203 of SDR white; reference white is slightly compressed; the
        // 1000 cd/m2 peak becomes white; sRGB's red keeps its hue.
        EXPECT_TRUE(PixelNear(bgrx.pixels.data(), bgrx.stride, 24, 16, {186, 186, 186}, 6));
        EXPECT_TRUE(PixelNear(bgrx.pixels.data(), bgrx.stride, 72, 16, {229, 229, 229}, 8));
        EXPECT_TRUE(PixelNear(bgrx.pixels.data(), bgrx.stride, 24, 48, {255, 255, 255}, 4));
        EXPECT_TRUE(PixelNear(bgrx.pixels.data(), bgrx.stride, 72, 48, {186, 0, 0}, 10));
    }

    TEST(HeifPicture, ToneMapsHlgLikePq)
    {
        const auto picture = HeifFile::Open(TestFileStream(L"hlg.heic").get())->Primary();

        EXPECT_TRUE(picture->IsHdr());
        const auto bgrx = As8Bit(*picture->Decode());
        // HLG's reference white (signal 0.75) lands where PQ's 203 cd/m2 does.
        EXPECT_TRUE(PixelNear(bgrx.pixels.data(), bgrx.stride, 72, 16, {229, 229, 229}, 8));
        EXPECT_TRUE(PixelNear(bgrx.pixels.data(), bgrx.stride, 24, 48, {255, 255, 255}, 4));
        EXPECT_TRUE(PixelNear(bgrx.pixels.data(), bgrx.stride, 24, 16, {137, 137, 137}, 10));
        const uint8_t* red = bgrx.pixels.data() + 48 * bgrx.stride + 72 * 4;
        EXPECT_GT(red[2], 200);
        EXPECT_LT(red[1], 20);
        EXPECT_LT(red[0], 20);
    }

    TEST(HeifPicture, DeliversAlpha)
    {
        const auto picture = HeifFile::Open(TestFileStream(L"alpha.heic").get())->Primary();

        EXPECT_EQ(picture->Layout(), PixelLayout::Bgra8);
        const auto decoded = picture->Decode();
        ExpectQuadrants(decoded->pixels.data(), decoded->stride, decoded->width, decoded->height);
        const auto alphaAt = [&](uint32_t x, uint32_t y) { return int(decoded->pixels[y * decoded->stride + x * 4 + 3]); };
        EXPECT_EQ(alphaAt(24, 16), 255);
        EXPECT_NEAR(alphaAt(72, 16), 128, 3);
        EXPECT_EQ(alphaAt(24, 48), 255);
        EXPECT_EQ(alphaAt(72, 48), 0);
    }

    TEST(HeifFile, OffersOtherTopLevelPicturesAfterThePrimary)
    {
        const auto file = HeifFile::Open(TestFileStream(L"multi.heic").get());

        ASSERT_EQ(file->PictureCount(), 2u);
        EXPECT_EQ(file->Primary()->Width(), 96u);
        const auto second = file->PictureAt(1);
        ASSERT_EQ(second->Width(), 48u);
        ASSERT_EQ(second->Height(), 32u);
        const auto decoded = second->Decode();
        EXPECT_TRUE(PixelNear(decoded->pixels.data(), decoded->stride, 24, 16, kBlue));
        EXPECT_THROW((void)file->PictureAt(2), parity::heif::Error);
        EXPECT_EQ(HeifFile::Open(TestFileStream(L"orientation-1.heic").get())->PictureCount(), 1u);
    }

    TEST(HeifFile, CachesOneFullDecodePerFile)
    {
        const auto file = HeifFile::Open(TestFileStream(L"multi.heic").get());
        const auto first = file->Primary();
        const auto second = file->PictureAt(1);

        const auto pixels = first->Decode();
        EXPECT_TRUE(first->IsDecoded());
        (void)second->Decode();
        EXPECT_TRUE(second->IsDecoded());
        EXPECT_FALSE(first->IsDecoded());
        EXPECT_EQ(pixels->width, 96u); // pixels already handed out stay valid
    }
}