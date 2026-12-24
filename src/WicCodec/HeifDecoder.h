// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <wincodec.h>
#include <wil/resource.h>
#include <wrl/implements.h>

#include <memory>

#include "Common/HeifFile.h"
#include "Guids.h"

namespace parity::wic
{
    // WIC decoder for HEIF files whose primary picture is HEVC-coded. The primary picture is frame 0;
    // other top-level HEVC pictures follow as further frames.
    class __declspec(uuid(PARITY_HEIF_DECODER_CLSID_TEXT)) HeifDecoder final
        : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                              IWICBitmapDecoder,
                                              Microsoft::WRL::FtmBase>
    {
    public:
        IFACEMETHODIMP QueryCapability(IStream* stream, DWORD* capability) override;
        IFACEMETHODIMP Initialize(IStream* stream, WICDecodeOptions cacheOptions) override;
        IFACEMETHODIMP GetContainerFormat(GUID* containerFormat) override;
        IFACEMETHODIMP GetDecoderInfo(IWICBitmapDecoderInfo** decoderInfo) override;
        IFACEMETHODIMP CopyPalette(IWICPalette* palette) override;
        IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) override;
        IFACEMETHODIMP GetPreview(IWICBitmapSource** preview) override;
        IFACEMETHODIMP GetColorContexts(UINT count, IWICColorContext** colorContexts, UINT* actualCount) override;
        IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) override;
        IFACEMETHODIMP GetFrameCount(UINT* count) override;
        IFACEMETHODIMP GetFrame(UINT index, IWICBitmapFrameDecode** frame) override;

    private:
        std::shared_ptr<heif::HeifFile> File() const;

        mutable wil::srwlock lock_;
        std::shared_ptr<heif::HeifFile> file_;
    };
}
