// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "HevcBitstream.h"

namespace parity::gpu
{
    // Where the decoded, cropped YCbCr 4:2:0 planes go. 8-bit pictures use one byte per sample;
    // 10-bit pictures two (little-endian, value range 0 to 1023).
    struct PlaneTarget
    {
        uint8_t* y = nullptr;
        size_t yStride = 0;
        uint8_t* cb = nullptr;
        size_t cbStride = 0;
        uint8_t* cr = nullptr;
        size_t crStride = 0;
    };

    // Decodes one picture with Direct3D 11 video decoding (DXVA) on the GPU that uses the least power.
    // 'data' is the libheif decoder input that 'picture' was parsed from. Returns false, with a reason,
    // when the GPU cannot decode it; never throws. Thread-safe.
    [[nodiscard]] bool DecodeHevc(const hevc::PictureInfo& picture, std::span<const uint8_t> data,
                                  const PlaneTarget& target, std::string& reason) noexcept;

    // True when a GPU that can decode HEVC Main is present. Creates the device on first use.
    [[nodiscard]] bool IsHevcDecodingAvailable() noexcept;

    // Releases the device and the cached decoders, for example before the DLL is unloaded. Decodes still
    // running keep their own references and finish normally.
    void ReleaseResources() noexcept;
}
