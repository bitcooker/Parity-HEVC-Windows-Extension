#include "HeifDecoder.h"

#include <wil/com.h>
#include <wil/result.h>

namespace parity::wic
{
    IFACEMETHODIMP HeifDecoder::QueryCapability(IStream* stream, DWORD* capability)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, capability);
        *capability = 0;
        RETURN_HR_IF_NULL(E_INVALIDARG, stream);
        return S_OK;
    }

    IFACEMETHODIMP HeifDecoder::Initialize(IStream* stream, WICDecodeOptions /*cacheOptions*/)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, stream);
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HeifDecoder::GetContainerFormat(GUID* containerFormat)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, containerFormat);
        *containerFormat = GUID_ContainerFormatHeif;
        return S_OK;
    }

    IFACEMETHODIMP HeifDecoder::GetDecoderInfo(IWICBitmapDecoderInfo** decoderInfo)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, decoderInfo);
        *decoderInfo = nullptr;

        const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
        wil::com_ptr<IWICComponentInfo> componentInfo;
        RETURN_IF_FAILED(factory->CreateComponentInfo(CLSID_ParityHeifDecoder, &componentInfo));
        return componentInfo->QueryInterface(decoderInfo);
    }
    CATCH_RETURN();

    IFACEMETHODIMP HeifDecoder::CopyPalette(IWICPalette* palette)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, palette);
        return WINCODEC_ERR_NOTINITIALIZED;
    }

    IFACEMETHODIMP HeifDecoder::GetMetadataQueryReader(IWICMetadataQueryReader** reader)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, reader);
        *reader = nullptr;
        return WINCODEC_ERR_NOTINITIALIZED;
    }

    IFACEMETHODIMP HeifDecoder::GetPreview(IWICBitmapSource** preview)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, preview);
        *preview = nullptr;
        return WINCODEC_ERR_NOTINITIALIZED;
    }

    IFACEMETHODIMP HeifDecoder::GetColorContexts(UINT /*count*/, IWICColorContext** /*colorContexts*/,
                                                 UINT* actualCount)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, actualCount);
        *actualCount = 0;
        return WINCODEC_ERR_NOTINITIALIZED;
    }

    IFACEMETHODIMP HeifDecoder::GetThumbnail(IWICBitmapSource** thumbnail)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, thumbnail);
        *thumbnail = nullptr;
        return WINCODEC_ERR_NOTINITIALIZED;
    }

    IFACEMETHODIMP HeifDecoder::GetFrameCount(UINT* count)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, count);
        *count = 0;
        return WINCODEC_ERR_NOTINITIALIZED;
    }

    IFACEMETHODIMP HeifDecoder::GetFrame(UINT /*index*/, IWICBitmapFrameDecode** frame)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, frame);
        *frame = nullptr;
        return WINCODEC_ERR_NOTINITIALIZED;
    }
}
