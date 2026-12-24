// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/Metadata.h"

namespace
{
    using parity::heif::NormalizeExifOrientation;
    using parity::heif::NormalizeXmpOrientation;
    using parity::heif::TiffFromExifItem;

    // A TIFF structure with IFD0 holding Make (ASCII) and Orientation (SHORT).
    std::vector<uint8_t> Tiff(bool bigEndian, uint16_t orientation)
    {
        const auto u16 = [bigEndian](uint16_t v) {
            return bigEndian ? std::vector<uint8_t>{uint8_t(v >> 8), uint8_t(v)}
                             : std::vector<uint8_t>{uint8_t(v), uint8_t(v >> 8)};
        };
        const auto u32 = [bigEndian](uint32_t v) {
            return bigEndian ? std::vector<uint8_t>{uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)}
                             : std::vector<uint8_t>{uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
        };
        std::vector<uint8_t> data = bigEndian ? std::vector<uint8_t>{'M', 'M', 0, 42} : std::vector<uint8_t>{'I', 'I', 42, 0};
        const auto append = [&data](const std::vector<uint8_t>& bytes) { data.insert(data.end(), bytes.begin(), bytes.end()); };
        append(u32(8));
        append(u16(2));
        append(u16(0x010F)); // Make, ASCII, 4 bytes inline
        append(u16(2));
        append(u32(4));
        append({'A', 'B', 'C', 0});
        append(u16(0x0112)); // Orientation, SHORT
        append(u16(3));
        append(u32(1));
        append(u16(orientation));
        append(u16(0));
        append(u32(0));
        return data;
    }

    uint16_t OrientationOf(const std::vector<uint8_t>& tiff)
    {
        const size_t value = 8 + 2 + 12 + 8;
        return tiff[0] == 'M' ? uint16_t(tiff[value] << 8 | tiff[value + 1]) : uint16_t(tiff[value] | tiff[value + 1] << 8);
    }

    TEST(Metadata, FindsTiffAfterHeifExifOffset)
    {
        const auto tiff = Tiff(false, 6);
        std::vector<uint8_t> item{0, 0, 0, 6, 'E', 'x', 'i', 'f', 0, 0};
        item.insert(item.end(), tiff.begin(), tiff.end());

        const auto found = TiffFromExifItem(item);

        EXPECT_EQ(std::vector<uint8_t>(found.begin(), found.end()), tiff);
    }

    TEST(Metadata, FindsTiffDespiteWrongOffset)
    {
        const auto tiff = Tiff(true, 6);
        std::vector<uint8_t> item{0, 0, 0, 99, 'E', 'x', 'i', 'f', 0, 0};
        item.insert(item.end(), tiff.begin(), tiff.end());

        EXPECT_EQ(TiffFromExifItem(item).size(), tiff.size());
    }

    TEST(Metadata, RejectsExifItemWithoutTiff)
    {
        const std::vector<uint8_t> item{0, 0, 0, 0, 'n', 'o', 't', ' ', 't', 'i', 'f', 'f'};

        EXPECT_TRUE(TiffFromExifItem(item).empty());
        EXPECT_TRUE(TiffFromExifItem({}).empty());
    }

    TEST(Metadata, SetsExifOrientationToUprightInBothByteOrders)
    {
        for (const bool bigEndian : {false, true})
        {
            auto tiff = Tiff(bigEndian, 6);

            EXPECT_TRUE(NormalizeExifOrientation(tiff));

            EXPECT_EQ(OrientationOf(tiff), 1);
            EXPECT_EQ(tiff[8 + 2 + 8], 'A') << "other tags must be untouched";
        }
    }

    TEST(Metadata, LeavesMalformedExifUnchanged)
    {
        auto pointsOutside = Tiff(false, 6);
        pointsOutside[4] = 0xF0;
        auto truncated = Tiff(false, 6);
        truncated.resize(30);
        const auto originalOutside = pointsOutside;
        const auto originalTruncated = truncated;

        EXPECT_FALSE(NormalizeExifOrientation(pointsOutside));
        EXPECT_FALSE(NormalizeExifOrientation(truncated));

        EXPECT_EQ(pointsOutside, originalOutside);
        EXPECT_EQ(truncated, originalTruncated);
    }

    TEST(Metadata, SetsXmpOrientationToUpright)
    {
        std::string attribute = R"(<rdf:Description tiff:Orientation="6" tiff:Make="Apple"/>)";
        std::string element = "<tiff:Orientation>8</tiff:Orientation>";
        std::string upright = R"(tiff:Orientation="1")";

        EXPECT_TRUE(NormalizeXmpOrientation(attribute));
        EXPECT_TRUE(NormalizeXmpOrientation(element));
        EXPECT_FALSE(NormalizeXmpOrientation(upright));

        EXPECT_EQ(attribute, R"(<rdf:Description tiff:Orientation="1" tiff:Make="Apple"/>)");
        EXPECT_EQ(element, "<tiff:Orientation>1</tiff:Orientation>");
    }
}
