#include "HeifFrame.h"

#include <cstring>

#include <wil/result.h>

#include "ErrorHandling.h"

namespace parity::wic
{
    namespace
    {
        constexpr UINT kBytesPerPixel = 4;
        // HEIF carries no resolution; WIC's convention for unknown resolution is 96 DPI.
        constexpr double kDefaultDpi = 96.0;
    }

    HeifFrame::HeifFrame(std::shared_ptr<heif::HeifFile> file) noexcept : file_(std::move(file))
    {
    }

    IFACEMETHODIMP HeifFrame::GetSize(UINT* width, UINT* height)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, width);
        RETURN_HR_IF_NULL(E_INVALIDARG, height);
        *width = file_->Width();
        *height = file_->Height();
        return S_OK;
    }

    IFACEMETHODIMP HeifFrame::GetPixelFormat(WICPixelFormatGUID* pixelFormat)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, pixelFormat);
        *pixelFormat = GUID_WICPixelFormat32bppBGR;
        return S_OK;
    }

    IFACEMETHODIMP HeifFrame::GetResolution(double* dpiX, double* dpiY)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, dpiX);
        RETURN_HR_IF_NULL(E_INVALIDARG, dpiY);
        *dpiX = kDefaultDpi;
        *dpiY = kDefaultDpi;
        return S_OK;
    }

    IFACEMETHODIMP HeifFrame::CopyPalette(IWICPalette* /*palette*/)
    {
        return WINCODEC_ERR_PALETTEUNAVAILABLE;
    }

    IFACEMETHODIMP HeifFrame::CopyPixels(const WICRect* rect, UINT stride, UINT bufferSize, BYTE* buffer)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, buffer);

        const WICRect full{0, 0, static_cast<INT>(file_->Width()), static_cast<INT>(file_->Height())};
        const WICRect area = rect != nullptr ? *rect : full;
        RETURN_HR_IF(E_INVALIDARG, area.X < 0 || area.Y < 0 || area.Width < 0 || area.Height < 0);
        RETURN_HR_IF(E_INVALIDARG, static_cast<int64_t>(area.X) + area.Width > full.Width ||
                                       static_cast<int64_t>(area.Y) + area.Height > full.Height);
        if (area.Width == 0 || area.Height == 0)
        {
            return S_OK;
        }

        const uint64_t rowBytes = static_cast<uint64_t>(area.Width) * kBytesPerPixel;
        RETURN_HR_IF(E_INVALIDARG, stride < rowBytes);
        const uint64_t required = static_cast<uint64_t>(area.Height - 1) * stride + rowBytes;
        RETURN_HR_IF(WINCODEC_ERR_INSUFFICIENTBUFFER, bufferSize < required);

        const auto picture = file_->Decode();
        const uint8_t* source = picture->pixels.data() + static_cast<size_t>(area.Y) * picture->stride +
                                static_cast<size_t>(area.X) * kBytesPerPixel;
        for (INT y = 0; y < area.Height; ++y)
        {
            std::memcpy(buffer + static_cast<size_t>(y) * stride, source + static_cast<size_t>(y) * picture->stride,
                        static_cast<size_t>(rowBytes));
        }
        return S_OK;
    }
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifFrame::GetMetadataQueryReader(IWICMetadataQueryReader** reader)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, reader);
        *reader = nullptr;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    IFACEMETHODIMP HeifFrame::GetColorContexts(UINT count, IWICColorContext** colorContexts, UINT* actualCount)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, actualCount);
        const auto profile = file_->IccProfile();
        *actualCount = profile.empty() ? 0 : 1;
        if (profile.empty() || count == 0)
        {
            return S_OK;
        }
        RETURN_HR_IF(E_INVALIDARG, colorContexts == nullptr || colorContexts[0] == nullptr);
        return colorContexts[0]->InitializeFromMemory(profile.data(), static_cast<UINT>(profile.size()));
    }

    IFACEMETHODIMP HeifFrame::GetThumbnail(IWICBitmapSource** thumbnail)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, thumbnail);
        *thumbnail = nullptr;
        return WINCODEC_ERR_CODECNOTHUMBNAIL;
    }
}
