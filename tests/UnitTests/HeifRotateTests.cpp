// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include "Common/HeifError.h"
#include "Common/HeifFile.h"
#include "Common/HeifRotate.h"
#include "TestData.h"

namespace
{
    using parity::heif::HeifFile;
    using parity::heif::Picture;
    using parity::heif::RotateLossless;
    using namespace parity::test;

    Picture Decode(const std::vector<uint8_t>& file)
    {
        return *HeifFile::Open(StreamOf(file).get(), {}, parity::heif::HevcDecoder::Software)->Primary()->Decode();
    }

    // The reference: turns a picture a quarter clockwise.
    Picture TurnClockwise(const Picture& source)
    {
        Picture result = Picture::Allocate(source.height, source.width, source.layout);
        const size_t bytes = parity::heif::BytesPerPixel(source.layout);
        for (uint32_t y = 0; y < source.height; ++y)
        {
            for (uint32_t x = 0; x < source.width; ++x)
            {
                // (x, y) goes to (height - 1 - y, x).
                std::memcpy(result.pixels.data() + size_t{x} * result.stride + (source.height - 1 - y) * bytes,
                            source.pixels.data() + size_t{y} * source.stride + x * bytes, bytes);
            }
        }
        return result;
    }

    // Where the 'meta' box ends, from the top-level boxes.
    size_t MetaEnd(const std::vector<uint8_t>& file)
    {
        size_t position = 0;
        while (position + 8 <= file.size())
        {
            const uint32_t size = (uint32_t{file[position]} << 24) | (uint32_t{file[position + 1]} << 16) |
                                  (uint32_t{file[position + 2]} << 8) | file[position + 3];
            if (std::memcmp(file.data() + position + 4, "meta", 4) == 0)
            {
                return position + size;
            }
            if (size < 8)
            {
                break;
            }
            position += size;
        }
        return 0;
    }

    std::vector<uint8_t> Rotated(const std::vector<uint8_t>& file, int turns)
    {
        auto result = RotateLossless(file, turns);
        EXPECT_TRUE(result.error.empty()) << result.error;
        return std::move(result.file);
    }

    class LosslessRotation : public testing::TestWithParam<const wchar_t*>
    {
    };

    TEST_P(LosslessRotation, TurnsThePictureAndKeepsTheCodedData)
    {
        const std::vector<uint8_t> original = ReadTestFile(GetParam());
        const Picture before = Decode(original);
        const std::vector<uint8_t> turned = Rotated(original, 1);
        ASSERT_FALSE(turned.empty());

        const Picture after = Decode(turned);
        const Picture expected = TurnClockwise(before);
        ASSERT_EQ(after.width, expected.width);
        ASSERT_EQ(after.height, expected.height);
        if (std::wstring(GetParam()) == L"odd-size.heic")
        {
            // Cropped at odd positions in 4:2:0: libheif turns the YCbCr planes, so colour edges get
            // their chroma from other samples than when the RGB result is turned. The quadrants must be
            // right and nearly everything identical.
            size_t different = 0;
            for (size_t i = 0; i < after.pixels.size(); ++i)
            {
                different += std::abs(int{after.pixels[i]} - int{expected.pixels[i]}) > 8 ? 1 : 0;
            }
            EXPECT_LT(different, after.pixels.size() / 20);
            EXPECT_TRUE(PixelNear(after.pixels.data(), after.stride, after.width / 4, after.height / 4, kBlue));
            EXPECT_TRUE(PixelNear(after.pixels.data(), after.stride, after.width * 3 / 4, after.height / 4, kRed));
            EXPECT_TRUE(PixelNear(after.pixels.data(), after.stride, after.width / 4, after.height * 3 / 4, kGrey));
            EXPECT_TRUE(PixelNear(after.pixels.data(), after.stride, after.width * 3 / 4, after.height * 3 / 4, kGreen));
        }
        else
        {
            EXPECT_TRUE(after.pixels == expected.pixels);
        }

        // Everything behind 'meta' (the coded pictures) is byte-identical.
        const size_t tail = original.size() - MetaEnd(original);
        ASSERT_GT(tail, 0u);
        EXPECT_TRUE(std::equal(original.end() - tail, original.end(), turned.end() - tail));
    }

    TEST_P(LosslessRotation, ReturnsToTheOriginal)
    {
        const std::vector<uint8_t> original = ReadTestFile(GetParam());
        const Picture before = Decode(original);
        std::vector<uint8_t> file = original;
        for (int i = 0; i < 4; ++i)
        {
            file = Rotated(file, 1);
            ASSERT_FALSE(file.empty());
        }
        EXPECT_TRUE(Decode(file).pixels == before.pixels);
        EXPECT_TRUE(Decode(Rotated(Rotated(original, 1), -1)).pixels == before.pixels);
        // Repeated turns reuse properties instead of piling them up.
        EXPECT_LE(file.size(), original.size() + 48);
    }

    INSTANTIATE_TEST_SUITE_P(Files, LosslessRotation,
                             testing::Values(L"orientation-1.heic", L"orientation-2.heic", L"orientation-3.heic",
                                             L"orientation-4.heic", L"orientation-5.heic", L"orientation-6.heic",
                                             L"orientation-7.heic", L"orientation-8.heic", L"grid.heic",
                                             L"odd-size.heic", L"alpha.heic", L"10bit.heic", L"multi.heic"));

    TEST(LosslessRotation, RefusesWhatItCannotUpdateSafely)
    {
        EXPECT_FALSE(RotateLossless({}, 1).error.empty());
        const std::vector<uint8_t> junk(100, 0x55);
        EXPECT_FALSE(RotateLossless(junk, 1).error.empty());
        std::vector<uint8_t> truncated = ReadTestFile(L"orientation-1.heic");
        truncated.resize(MetaEnd(truncated) - 10);
        EXPECT_FALSE(RotateLossless(truncated, 1).error.empty());
    }

    // 'ipma' indexes properties with at most 15 bits, so a new 'irot' would get no valid index.
    TEST(LosslessRotation, RefusesTooManyProperties)
    {
        std::vector<uint8_t> file = ReadTestFile(L"orientation-1.heic");
        auto find = [&](const char* type) {
            const auto it = std::search(file.begin(), file.end(), type, type + 4);
            return static_cast<size_t>(it - file.begin()) - 4;
        };
        auto grow = [&](size_t box, uint32_t by) {
            uint32_t size = (uint32_t{file[box]} << 24) | (uint32_t{file[box + 1]} << 16) |
                            (uint32_t{file[box + 2]} << 8) | file[box + 3];
            size += by;
            for (int i = 0; i < 4; ++i)
            {
                file[box + i] = static_cast<uint8_t>(size >> (24 - 8 * i));
            }
        };
        constexpr uint32_t count = 0xFFFF; // also enough to wrap a 16-bit index
        const size_t ipco = find("ipco");
        const uint32_t ipcoSize = (uint32_t{file[ipco + 2]} << 8) | file[ipco + 3];
        std::vector<uint8_t> padding;
        for (uint32_t i = 0; i < count; ++i)
        {
            padding.insert(padding.end(), {0, 0, 0, 8, 'f', 'r', 'e', 'e'});
        }
        file.insert(file.begin() + static_cast<ptrdiff_t>(ipco + ipcoSize), padding.begin(), padding.end());
        for (const char* type : {"meta", "iprp", "ipco"})
        {
            grow(find(type), count * 8);
        }
        EXPECT_FALSE(RotateLossless(file, 1).error.empty());
    }
}
