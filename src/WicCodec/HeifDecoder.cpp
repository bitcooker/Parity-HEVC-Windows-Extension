#include "HeifDecoder.h"

#include <wil/com.h>
#include <wil/result.h>

#include "ErrorHandling.h"
#include "HeifFrame.h"

namespace parity::wic
{
    std::shared_ptr<heif::HeifFile> HeifDecoder::File() const
    {
        const auto lock = lock_.lock_shared();
        return file_;
    }

    IFACEMETHODIMP HeifDecoder::QueryCapability(IStream* stream, DWORD* capability)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, capability);
        *capability = 0;
        RETURN_HR_IF_NULL(E_INVALIDARG, stream);

        // QueryCapability must leave the stream where it was.
        ULARGE_INTEGER position{};
        RETURN_IF_FAILED(stream->Seek({}, STREAM_SEEK_CUR, &position));
        const bool supported = heif::HeifFile::IsHevcHeif(stream);
        LARGE_INTEGER restore{};
        restore.QuadPart = static_cast<LONGLONG>(position.QuadPart);
        RETURN_IF_FAILED(stream->Seek(restore, STREAM_SEEK_SET, nullptr));

        if (supported)
        {
            // WIC ranks competing decoders by these flags. Microsoft's HEIF decoder, which cannot
            // decode without the HEVC Video Extensions, reports metadata and thumbnail support too;
            // without them WIC prefers it over this decoder. Both are implemented in phase 3;
            // until then GetThumbnail and GetMetadataQueryReader report that they are unavailable,
            // and callers fall back to the full picture.
            *capability = WICBitmapDecoderCapabilityCanDecodeAllImages | WICBitmapDecoderCapabilityCanDecodeSomeImages |
                          WICBitmapDecoderCapabilityCanEnumerateMetadata | WICBitmapDecoderCapabilityCanDecodeThumbnail;
        }
        return S_OK;
    }
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifDecoder::Initialize(IStream* stream, WICDecodeOptions /*cacheOptions*/)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, stream);
        const auto lock = lock_.lock_exclusive();
        RETURN_HR_IF(WINCODEC_ERR_WRONGSTATE, file_ != nullptr);
        file_ = heif::HeifFile::Open(stream);
        return S_OK;
    }
    PARITY_CATCH_RETURN();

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
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifDecoder::CopyPalette(IWICPalette* /*palette*/)
    {
        return WINCODEC_ERR_PALETTEUNAVAILABLE;
    }

    IFACEMETHODIMP HeifDecoder::GetMetadataQueryReader(IWICMetadataQueryReader** reader)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, reader);
        *reader = nullptr;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    IFACEMETHODIMP HeifDecoder::GetPreview(IWICBitmapSource** preview)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, preview);
        *preview = nullptr;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    IFACEMETHODIMP HeifDecoder::GetColorContexts(UINT /*count*/, IWICColorContext** /*colorContexts*/,
                                                 UINT* actualCount)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, actualCount);
        *actualCount = 0;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    IFACEMETHODIMP HeifDecoder::GetThumbnail(IWICBitmapSource** thumbnail)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, thumbnail);
        *thumbnail = nullptr;
        return WINCODEC_ERR_CODECNOTHUMBNAIL;
    }

    IFACEMETHODIMP HeifDecoder::GetFrameCount(UINT* count)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, count);
        *count = 0;
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, File() == nullptr);
        *count = 1;
        return S_OK;
    }

    IFACEMETHODIMP HeifDecoder::GetFrame(UINT index, IWICBitmapFrameDecode** frame)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, frame);
        *frame = nullptr;
        auto file = File();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, file == nullptr);
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);

        auto result = Microsoft::WRL::Make<HeifFrame>(std::move(file));
        RETURN_IF_NULL_ALLOC(result);
        *frame = result.Detach();
        return S_OK;
    }
    PARITY_CATCH_RETURN();
}
