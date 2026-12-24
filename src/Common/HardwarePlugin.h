// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <cstddef>
#include <cstdint>

struct heif_decoder_plugin;

namespace parity::heif
{
    // libheif decoder ids, for heif_decoding_options::decoder_id.
    inline constexpr const char* kHardwareDecoderId = "parity-d3d11";
    inline constexpr const char* kSoftwareDecoderId = "libde265";

    // A libheif HEVC decoder plugin that decodes on the GPU (Direct3D 11) and hands every picture the
    // GPU cannot decode, for any reason, to libheif's libde265 plugin. It has a higher priority than
    // libde265, so libheif uses it unless a decoder id says otherwise.
    [[nodiscard]] const heif_decoder_plugin* HardwareDecoderPlugin() noexcept;

    struct HardwareDecodingStatistics
    {
        uint64_t gpuPictures = 0;      // coded pictures (grid tiles count one each) decoded on the GPU
        uint64_t fallbackPictures = 0; // pictures the plugin passed on to libde265
    };

    // Process-wide counts, for tests and diagnostics.
    [[nodiscard]] HardwareDecodingStatistics GetHardwareDecodingStatistics() noexcept;

    // Calls 'observer' with the data of every coded picture the plugin receives, before decoding; for
    // collecting fuzzing seeds (DecodeBench --dump-hevc). Not thread-safe to change while decoding.
    using DecoderInputObserver = void (*)(const uint8_t* data, size_t size);
    void SetDecoderInputObserver(DecoderInputObserver observer) noexcept;
}
