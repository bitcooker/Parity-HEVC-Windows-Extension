// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>
#include <shlwapi.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <wil/com.h>
#include <wil/stl.h>
#include <wil/win32_helpers.h>

// Test pictures from tests/data, made by tools/New-TestImages.ps1 and copied next to the test executable.
// Every picture shows four quadrants: red top left, green top right, blue bottom left, grey bottom right.
namespace parity::test
{
    struct Rgb
    {
        int r, g, b;
    };

    inline constexpr Rgb kRed{0xDC, 0x28, 0x28};
    inline constexpr Rgb kGreen{0x28, 0xC8, 0x3C};
    inline constexpr Rgb kBlue{0x28, 0x3C, 0xDC};
    inline constexpr Rgb kGrey{0xF0, 0xF0, 0xF0};

    inline std::filesystem::path TestDataPath(const std::wstring& name)
    {
        const std::filesystem::path exe = wil::GetModuleFileNameW<std::wstring>(nullptr);
        return exe.parent_path() / L"testdata" / name;
    }

    inline std::vector<uint8_t> ReadTestFile(const std::wstring& name)
    {
        std::ifstream file(TestDataPath(name), std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    // A memory stream holding 'prefix' junk bytes followed by 'data', positioned at the data.
    inline wil::com_ptr<IStream> StreamOf(std::span<const uint8_t> data, size_t prefix = 0)
    {
        std::vector<uint8_t> bytes(prefix, 0xAB);
        bytes.insert(bytes.end(), data.begin(), data.end());
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(prefix);
        stream->Seek(position, STREAM_SEEK_SET, nullptr);
        return stream;
    }

    inline wil::com_ptr<IStream> TestFileStream(const std::wstring& name)
    {
        return StreamOf(ReadTestFile(name));
    }

    // Checks one pixel of a 4-byte-per-pixel B, G, R, X buffer.
    inline testing::AssertionResult PixelNear(const uint8_t* pixels, size_t stride, uint32_t x, uint32_t y,
                                              Rgb expected, int tolerance = 12)
    {
        const uint8_t* p = pixels + y * stride + x * 4;
        const Rgb actual{p[2], p[1], p[0]};
        if (std::abs(actual.r - expected.r) <= tolerance && std::abs(actual.g - expected.g) <= tolerance &&
            std::abs(actual.b - expected.b) <= tolerance)
        {
            return testing::AssertionSuccess();
        }
        return testing::AssertionFailure() << "pixel (" << x << ", " << y << ") is RGB(" << actual.r << ", "
                                           << actual.g << ", " << actual.b << "), expected RGB(" << expected.r
                                           << ", " << expected.g << ", " << expected.b << ")";
    }

    // Checks the centres of the four quadrants.
    inline void ExpectQuadrants(const uint8_t* pixels, size_t stride, uint32_t width, uint32_t height)
    {
        EXPECT_TRUE(PixelNear(pixels, stride, width / 4, height / 4, kRed));
        EXPECT_TRUE(PixelNear(pixels, stride, width * 3 / 4, height / 4, kGreen));
        EXPECT_TRUE(PixelNear(pixels, stride, width / 4, height * 3 / 4, kBlue));
        EXPECT_TRUE(PixelNear(pixels, stride, width * 3 / 4, height * 3 / 4, kGrey));
    }
}
