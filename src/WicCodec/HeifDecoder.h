#pragma once

#include <wincodec.h>
#include <wrl/implements.h>

#include "Guids.h"

namespace parity::wic
{
    // WIC decoder for HEIF files with HEVC coding. Phase 1 skeleton: it reports that it cannot decode
    // anything, so WIC passes files on to other decoders.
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
    };
}
