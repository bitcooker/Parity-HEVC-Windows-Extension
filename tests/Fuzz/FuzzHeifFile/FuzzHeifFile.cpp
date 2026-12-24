// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// libFuzzer target: any input as a HEIF file, through everything the WIC decoder does with it.
// Software decoding only: the GPU path's parser has its own target, and hostile slice data must not
// reset the GPU while fuzzing.

#include <windows.h>

#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>

#include "Common/HeifError.h"
#include "Common/HeifFile.h"
#include "Common/Scaling.h"

using Microsoft::WRL::ComPtr;
using namespace parity::heif;

namespace
{
    template <typename Action>
    void Try(Action&& action)
    {
        try
        {
            action();
        }
        catch (const Error&)
        {
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(data, static_cast<UINT>(size)));
    if (!stream)
    {
        return 0;
    }
    // Smaller than the shipping limits, so that a run is not dominated by huge allocations.
    Limits limits;
    limits.maxPixels = 4096u * 4096u;
    limits.maxTotalMemory = 1ull << 30;
    limits.maxPictures = 4;
    try
    {
        const auto file = HeifFile::Open(stream.Get(), limits, HevcDecoder::Software);
        for (size_t i = 0; i < file->PictureCount(); ++i)
        {
            const auto picture = file->PictureAt(i);
            const uint32_t width = picture->Width();
            const uint32_t height = picture->Height();
            (void)picture->IccProfile();
            (void)picture->Exif();
            (void)picture->Xmp();
            Try([&] { (void)picture->DecodeThumbnail(); });
            // Full decodes of large pictures (the real-photo seeds) would slow fuzzing to a crawl; their
            // structure, metadata and thumbnails are still exercised.
            if (uint64_t{width} * height > 1024u * 1024u)
            {
                continue;
            }
            Try([&] { (void)picture->DecodeDownscaled(std::max(1u, width / 3), std::max(1u, height / 3)); });
            Try([&] {
                const auto decoded = picture->Decode();
                (void)Downscale(*decoded, std::max(1u, width / 5), std::max(1u, height / 5));
            });
        }
    }
    catch (const Error&)
    {
    }
    catch (const std::bad_alloc&)
    {
    }
    return 0;
}
