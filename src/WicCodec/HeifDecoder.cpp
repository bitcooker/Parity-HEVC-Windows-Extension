// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HeifDecoder.h"

#include <wil/com.h>
#include <wil/result.h>

#include "ErrorHandling.h"
#include "HeifFrame.h"

namespace parity::wic
{
    namespace
    {
        // HKLM\SOFTWARE\Parity\HEVC Extension, value HardwareDecoding (DWORD): 0 turns GPU decoding
        // off. Read for every file, so a change applies without restarting programs.
        heif::HevcDecoder ConfiguredHevcDecoder() noexcept
        {
            DWORD value = 1;
            DWORD size = sizeof(value);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Parity\\HEVC Extension", L"HardwareDecoding",
                             RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
                value == 0)
            {
                return heif::HevcDecoder::Software;
            }
            return heif::HevcDecoder::Automatic;
        }
    }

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
            // without them WIC prefers it over this decoder. GetThumbnail returns the embedded HEIF
            // thumbnail when there is one, and WINCODEC_ERR_CODECNOTHUMBNAIL otherwise.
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
        file_ = heif::HeifFile::Open(stream, {}, ConfiguredHevcDecoder());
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
        const auto file = File();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, file == nullptr);
        return CreateThumbnailBitmap(*file->Primary(), thumbnail);
    }

    IFACEMETHODIMP HeifDecoder::GetFrameCount(UINT* count)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, count);
        *count = 0;
        const auto file = File();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, file == nullptr);
        *count = static_cast<UINT>(file->PictureCount());
        return S_OK;
    }

    IFACEMETHODIMP HeifDecoder::GetFrame(UINT index, IWICBitmapFrameDecode** frame)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, frame);
        *frame = nullptr;
        auto file = File();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, file == nullptr);
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index >= file->PictureCount());

        auto result = Microsoft::WRL::Make<HeifFrame>(file->PictureAt(index));
        RETURN_IF_NULL_ALLOC(result);
        *frame = result.Detach();
        return S_OK;
    }
    PARITY_CATCH_RETURN();
}
