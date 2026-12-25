// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <cstdint>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "Common/D3d11HevcDecoder.h"
#include "Common/HardwarePlugin.h"
#include "Common/HeifError.h"
#include "Common/HeifFile.h"
#include "Common/HevcBitstream.h"
#include "TestData.h"

namespace
{
    using parity::heif::GetHardwareDecodingStatistics;
    using parity::heif::HardwareDecodingStatistics;
    using parity::heif::HeifFile;
    using parity::heif::HevcDecoder;
    using parity::heif::Picture;
    using namespace parity::test;

    std::shared_ptr<const Picture> DecodeWith(const std::wstring& name, HevcDecoder decoder)
    {
        return HeifFile::Open(TestFileStream(name).get(), {}, decoder)->Primary()->Decode();
    }

    HardwareDecodingStatistics Since(const HardwareDecodingStatistics& before)
    {
        const HardwareDecodingStatistics now = GetHardwareDecodingStatistics();
        return {now.gpuPictures - before.gpuPictures, now.fallbackPictures - before.fallbackPictures};
    }

    std::vector<uint8_t> Nal(std::vector<uint8_t> payload)
    {
        const auto size = static_cast<uint32_t>(payload.size());
        std::vector<uint8_t> out{uint8_t(size >> 24), uint8_t(size >> 16), uint8_t(size >> 8), uint8_t(size)};
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    }

    TEST(HevcBitstream, RejectsWhatTheGpuPathDoesNotHandle)
    {
        EXPECT_FALSE(parity::hevc::ParsePicture({}).picture);
        const std::vector<uint8_t> truncatedLength{0, 0, 0};
        EXPECT_EQ(parity::hevc::ParsePicture(truncatedLength).unsupported, "truncated NAL length");
        const std::vector<uint8_t> overlong{0, 0, 0, 9, 0x26, 0x01};
        EXPECT_EQ(parity::hevc::ParsePicture(overlong).unsupported, "invalid NAL length");
        // A trailing (non-intra) picture: nal_unit_type 1.
        EXPECT_EQ(parity::hevc::ParsePicture(Nal({0x02, 0x01, 0x80})).unsupported, "not an intra (IRAP) picture");
        // An IDR slice whose PPS was never sent.
        EXPECT_EQ(parity::hevc::ParsePicture(Nal({0x26, 0x01, 0xA0})).unsupported, "missing PPS");
        // A NAL unit of the second layer.
        EXPECT_EQ(parity::hevc::ParsePicture(Nal({0x26, 0x09, 0x80})).unsupported, "multi-layer bitstream");
    }

    // Samsung labels its photos with the range extensions profile (4) though they use none of them: the
    // parser reads the whole SPS, here past HRD parameters, to find that out.
    TEST(HevcBitstream, RangeExtensionsProfileWithoutExtensionsIsMainOnly)
    {
        std::vector<uint8_t> stream = ReadTestFile(L"hrd.hevc");
        size_t sps = 0;
        for (size_t i = 0; i + 8 < stream.size() && sps == 0; ++i)
        {
            if (stream[i] == 0 && stream[i + 1] == 0 && stream[i + 2] == 1 && stream[i + 3] == 0x42)
            {
                sps = i + 3;
            }
        }
        ASSERT_NE(sps, 0u);
        ASSERT_EQ(stream[sps + 3], 0x01) << "profile_idc";
        stream[sps + 3] = 0x04;
        stream[sps + 4] = 0x08; // profile compatibility flag 4 only

        const auto info = parity::hevc::ParseSequenceInfo(stream);
        ASSERT_TRUE(info);
        EXPECT_FALSE(info->usesExtensions);
        EXPECT_EQ(info->width, 64u);
    }

    TEST(HevcBitstream, DefaultScalingListsFollowTheStandard)
    {
        const auto lists = parity::hevc::ScalingLists::Default();
        EXPECT_EQ(lists.size4x4[0][15], 16);
        EXPECT_EQ(lists.size8x8[0][63], 115); // intra
        EXPECT_EQ(lists.size8x8[3][63], 91);  // inter
        EXPECT_EQ(lists.size32x32[1][63], 91);
        EXPECT_EQ(lists.dc16x16[2], 16);
    }

    class HardwareDecoding : public testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!parity::gpu::IsHevcDecodingAvailable())
            {
                GTEST_SKIP() << "no GPU with HEVC decoding";
            }
        }
    };

    // The GPU must give exactly libde265's samples; the colour conversion after it is shared.
    TEST_F(HardwareDecoding, MatchesSoftwareExactly)
    {
        for (const wchar_t* name : {L"orientation-1.heic", L"orientation-6.heic", L"odd-size.heic", L"grid.heic",
                                    L"icc.heic", L"10bit.heic", L"pq.heic", L"hlg.heic", L"multi.heic"})
        {
            SCOPED_TRACE(testing::Message() << name);
            const auto software = DecodeWith(name, HevcDecoder::Software);
            const HardwareDecodingStatistics before = GetHardwareDecodingStatistics();
            const auto hardware = DecodeWith(name, HevcDecoder::Hardware);
            const HardwareDecodingStatistics used = Since(before);
            EXPECT_GT(used.gpuPictures, 0u);
            EXPECT_EQ(used.fallbackPictures, 0u);
            ASSERT_EQ(hardware->width, software->width);
            ASSERT_EQ(hardware->height, software->height);
            EXPECT_TRUE(hardware->pixels == software->pixels);
        }
    }

    TEST_F(HardwareDecoding, FallsBackToSoftwareForWhatTheGpuCannotDecode)
    {
        // 4:4:4, and an alpha plane in 4:0:0.
        for (const wchar_t* name : {L"gradient-10bit.heic", L"alpha.heic"})
        {
            SCOPED_TRACE(testing::Message() << name);
            const auto software = DecodeWith(name, HevcDecoder::Software);
            const HardwareDecodingStatistics before = GetHardwareDecodingStatistics();
            const auto hardware = DecodeWith(name, HevcDecoder::Hardware);
            EXPECT_GT(Since(before).fallbackPictures, 0u);
            EXPECT_TRUE(hardware->pixels == software->pixels);
        }
    }

    TEST_F(HardwareDecoding, AutomaticLeavesSmallPicturesToSoftware)
    {
        const HardwareDecodingStatistics before = GetHardwareDecodingStatistics();
        (void)DecodeWith(L"orientation-1.heic", HevcDecoder::Automatic);
        const HardwareDecodingStatistics used = Since(before);
        EXPECT_EQ(used.gpuPictures + used.fallbackPictures, 0u);

        // grid.heic has 4000 x 2250 pixels, above the threshold.
        (void)DecodeWith(L"grid.heic", HevcDecoder::Automatic);
        EXPECT_GT(Since(before).gpuPictures, 0u);
    }

    TEST_F(HardwareDecoding, DecodesConcurrently)
    {
        const auto expected = DecodeWith(L"grid.heic", HevcDecoder::Software);
        std::vector<std::thread> threads;
        std::vector<int> same(6, 0);
        for (size_t i = 0; i < same.size(); ++i)
        {
            threads.emplace_back([&, i] {
                same[i] = DecodeWith(L"grid.heic", HevcDecoder::Hardware)->pixels == expected->pixels ? 1 : 0;
            });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }
        for (const int result : same)
        {
            EXPECT_EQ(result, 1);
        }
    }

    // Damaged files must fail cleanly or decode to something; the GPU must never take the process down.
    TEST_F(HardwareDecoding, SurvivesDamagedFiles)
    {
        std::mt19937 random(20261224);
        for (const wchar_t* name : {L"orientation-1.heic", L"10bit.heic", L"grid.heic"})
        {
            const std::vector<uint8_t> original = ReadTestFile(name);
            const int rounds = std::wstring(name) == L"grid.heic" ? 15 : 60;
            for (int round = 0; round < rounds; ++round)
            {
                std::vector<uint8_t> damaged = original;
                std::uniform_int_distribution<size_t> position(damaged.size() / 3, damaged.size() - 1);
                std::uniform_int_distribution<int> count(1, 6);
                for (int i = count(random); i > 0; --i)
                {
                    damaged[position(random)] ^= static_cast<uint8_t>(1u << (random() % 8));
                }
                try
                {
                    (void)HeifFile::Open(StreamOf(damaged).get(), {}, HevcDecoder::Hardware)->Primary()->Decode();
                }
                catch (const parity::heif::Error&)
                {
                }
            }
        }
        // The GPU still works afterwards.
        EXPECT_TRUE(DecodeWith(L"10bit.heic", HevcDecoder::Hardware)->pixels ==
                    DecodeWith(L"10bit.heic", HevcDecoder::Software)->pixels);
    }
}
