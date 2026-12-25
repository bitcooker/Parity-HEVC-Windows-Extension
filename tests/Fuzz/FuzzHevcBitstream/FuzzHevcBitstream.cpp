// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// libFuzzer target: the HEVC header parsers, on libheif's decoder input format (length-prefixed NAL
// units): the whole picture for the GPU path, and the sequence headers videos carry. Seeds come from
// DecodeBench --dump-hevc.

#include <cstddef>
#include <cstdint>
#include <span>

#include "Common/HevcBitstream.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    (void)parity::hevc::ParseSequenceInfo(std::span<const uint8_t>(data, size));
    const auto result = parity::hevc::ParsePicture(std::span<const uint8_t>(data, size));
    if (result.picture)
    {
        // What the GPU path relies on.
        const auto& picture = *result.picture;
        if (picture.OutputWidth() == 0 || picture.OutputHeight() == 0 || picture.slices.empty())
        {
            __debugbreak();
        }
        for (const auto& slice : picture.slices)
        {
            if (slice.offset > size || slice.size > size - slice.offset)
            {
                __debugbreak();
            }
        }
        (void)picture.EffectiveScalingLists();
    }
    return 0;
}
