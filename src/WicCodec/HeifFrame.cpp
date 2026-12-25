// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HeifFrame.h"

#include <shlwapi.h>

#include <cmath>
#include <cstring>
#include <deque>

#include <wil/result.h>

#include "Common/HeifError.h"
#include "Common/Scaling.h"
#include "ErrorHandling.h"

namespace parity::wic
{
    namespace
    {
        // HEIF carries no resolution; WIC's convention for unknown resolution is 96 DPI.
        constexpr double kDefaultDpi = 96.0;

        // Scaled pictures up to this size are remembered across decoder instances (see ThumbnailCache).
        constexpr uint64_t kMaxSharedPixels = 1024u * 1024u;

        // The last few thumbnails of large pictures decoded in this process. For a changed file, such as a
        // rotated one, Explorer asks several times in a row, each time through a new decoder.
        class ThumbnailCache
        {
        public:
            std::shared_ptr<const heif::Picture> Find(const heif::HeifPicture::Identity& identity, uint32_t width,
                                                      uint32_t height)
            {
                const std::lock_guard lock(mutex_);
                for (const auto& [key, picture] : entries_)
                {
                    if (key == identity && picture->width == width && picture->height == height)
                    {
                        return picture;
                    }
                }
                return nullptr;
            }

            void Add(const heif::HeifPicture::Identity& identity, std::shared_ptr<const heif::Picture> picture)
            {
                const std::lock_guard lock(mutex_);
                entries_.emplace_front(identity, std::move(picture));
                if (entries_.size() > kEntries)
                {
                    entries_.pop_back();
                }
            }

        private:
            static constexpr size_t kEntries = 8;

            std::mutex mutex_;
            std::deque<std::pair<heif::HeifPicture::Identity, std::shared_ptr<const heif::Picture>>> entries_;
        };

        ThumbnailCache& Thumbnails()
        {
            static ThumbnailCache cache;
            return cache;
        }

        // Enumerates a fixed list of objects.
        class UnknownEnumerator final
            : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                                  IEnumUnknown,
                                                  Microsoft::WRL::FtmBase>
        {
        public:
            UnknownEnumerator(std::vector<wil::com_ptr<IUnknown>> items, size_t position) noexcept
                : items_(std::move(items)), position_(position)
            {
            }

            IFACEMETHODIMP Next(ULONG count, IUnknown** elements, ULONG* fetched) override
            {
                RETURN_HR_IF(E_INVALIDARG, count > 0 && elements == nullptr);
                RETURN_HR_IF(E_INVALIDARG, count > 1 && fetched == nullptr);
                ULONG done = 0;
                for (; done < count && position_ < items_.size(); ++done, ++position_)
                {
                    elements[done] = items_[position_].get();
                    elements[done]->AddRef();
                }
                if (fetched != nullptr)
                {
                    *fetched = done;
                }
                return done == count ? S_OK : S_FALSE;
            }

            IFACEMETHODIMP Skip(ULONG count) override
            {
                const size_t remaining = items_.size() - position_;
                position_ += std::min<size_t>(count, remaining);
                return count <= remaining ? S_OK : S_FALSE;
            }

            IFACEMETHODIMP Reset() override
            {
                position_ = 0;
                return S_OK;
            }

            IFACEMETHODIMP Clone(IEnumUnknown** clone) override
            try
            {
                RETURN_HR_IF_NULL(E_INVALIDARG, clone);
                auto result = Microsoft::WRL::Make<UnknownEnumerator>(items_, position_);
                RETURN_IF_NULL_ALLOC(result);
                *clone = result.Detach();
                return S_OK;
            }
            PARITY_CATCH_RETURN();

        private:
            std::vector<wil::com_ptr<IUnknown>> items_;
            size_t position_;
        };

        wil::com_ptr<IStream> MemoryStream(std::span<const uint8_t> data)
        {
            wil::com_ptr<IStream> stream;
            stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
            THROW_IF_NULL_ALLOC(stream);
            return stream;
        }

        // An IFD reader over the EXIF TIFF structure, loaded as WIC's TIFF decoder does: from IFD0,
        // with offsets relative to the start of the TIFF header.
        wil::com_ptr<IWICMetadataReader> CreateExifReader(IWICComponentFactory* factory, std::span<const uint8_t> tiff)
        {
            const bool bigEndian = tiff[0] == 'M';
            const uint32_t ifd = bigEndian ? (uint32_t{tiff[4]} << 24) | (tiff[5] << 16) | (tiff[6] << 8) | tiff[7]
                                           : (uint32_t{tiff[7]} << 24) | (tiff[6] << 16) | (tiff[5] << 8) | tiff[4];
            THROW_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, ifd < 8 || ifd >= tiff.size());

            wil::com_ptr<IWICMetadataReader> reader;
            THROW_IF_FAILED(factory->CreateMetadataReader(GUID_MetadataFormatIfd, nullptr, 0, nullptr, &reader));
            const auto stream = MemoryStream(tiff);
            LARGE_INTEGER offset{};
            offset.QuadPart = ifd;
            THROW_IF_FAILED(stream->Seek(offset, STREAM_SEEK_SET, nullptr));
            THROW_IF_FAILED(reader.query<IWICPersistStream>()->LoadEx(
                stream.get(), nullptr, bigEndian ? WICPersistOptionBigEndian : WICPersistOptionLittleEndian));
            return reader;
        }

        wil::com_ptr<IWICMetadataReader> CreateXmpReader(IWICComponentFactory* factory, std::span<const uint8_t> xmp)
        {
            wil::com_ptr<IWICMetadataReader> reader;
            THROW_IF_FAILED(factory->CreateMetadataReader(GUID_MetadataFormatXMP, nullptr, 0, MemoryStream(xmp).get(),
                                                          &reader));
            return reader;
        }

        // Copies a rectangle of a picture; the arguments have been checked by ValidateCopy.
        HRESULT CopyRectangle(const heif::Picture& picture, const WICRect* rect, UINT stride, UINT bufferSize,
                              BYTE* buffer)
        {
            const size_t bytesPerPixel = heif::BytesPerPixel(picture.layout);
            const WICRect full{0, 0, static_cast<INT>(picture.width), static_cast<INT>(picture.height)};
            const WICRect area = rect != nullptr ? *rect : full;
            const uint8_t* source = picture.pixels.data() + static_cast<size_t>(area.Y) * picture.stride +
                                    static_cast<size_t>(area.X) * bytesPerPixel;
            const size_t rowBytes = static_cast<size_t>(area.Width) * bytesPerPixel;
            for (INT y = 0; y < area.Height; ++y)
            {
                std::memcpy(buffer + static_cast<size_t>(y) * stride, source + static_cast<size_t>(y) * picture.stride,
                            rowBytes);
            }
            (void)bufferSize;
            return S_OK;
        }

        // Validates CopyPixels arguments for a picture of width x height; S_FALSE means nothing to copy.
        HRESULT ValidateCopy(UINT width, UINT height, size_t bytesPerPixel, const WICRect* rect, UINT stride,
                             UINT bufferSize, const BYTE* buffer)
        {
            RETURN_HR_IF_NULL(E_INVALIDARG, buffer);
            const WICRect area = rect != nullptr ? *rect : WICRect{0, 0, static_cast<INT>(width), static_cast<INT>(height)};
            RETURN_HR_IF(E_INVALIDARG, area.X < 0 || area.Y < 0 || area.Width < 0 || area.Height < 0);
            RETURN_HR_IF(E_INVALIDARG, static_cast<int64_t>(area.X) + area.Width > width ||
                                           static_cast<int64_t>(area.Y) + area.Height > height);
            if (area.Width == 0 || area.Height == 0)
            {
                return S_FALSE;
            }
            const uint64_t rowBytes = static_cast<uint64_t>(area.Width) * bytesPerPixel;
            RETURN_HR_IF(E_INVALIDARG, stride < rowBytes);
            const uint64_t required = static_cast<uint64_t>(area.Height - 1) * stride + rowBytes;
            RETURN_HR_IF(WINCODEC_ERR_INSUFFICIENTBUFFER, bufferSize < required);
            return S_OK;
        }
    }

    WICPixelFormatGUID WicPixelFormat(heif::PixelLayout layout) noexcept
    {
        switch (layout)
        {
        case heif::PixelLayout::Bgra8:
            return GUID_WICPixelFormat32bppBGRA;
        case heif::PixelLayout::Pbgra8:
            return GUID_WICPixelFormat32bppPBGRA;
        case heif::PixelLayout::Rgbx16:
            return GUID_WICPixelFormat64bppRGB;
        case heif::PixelLayout::Rgba16:
            return GUID_WICPixelFormat64bppRGBA;
        case heif::PixelLayout::Prgba16:
            return GUID_WICPixelFormat64bppPRGBA;
        default:
            return GUID_WICPixelFormat32bppBGR;
        }
    }

    HRESULT CreateThumbnailBitmap(heif::HeifPicture& source, IWICBitmapSource** thumbnail) noexcept
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, thumbnail);
        *thumbnail = nullptr;
        if (source.ThumbnailWidth() == 0)
        {
            return WINCODEC_ERR_CODECNOTHUMBNAIL;
        }
        const auto picture = source.DecodeThumbnail();
        const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
        wil::com_ptr<IWICBitmap> bitmap;
        RETURN_IF_FAILED(factory->CreateBitmapFromMemory(picture->width, picture->height, WicPixelFormat(picture->layout),
                                                         static_cast<UINT>(picture->stride),
                                                         static_cast<UINT>(picture->pixels.size()),
                                                         const_cast<BYTE*>(picture->pixels.data()), &bitmap));
        *thumbnail = bitmap.detach();
        return S_OK;
    }
    PARITY_CATCH_RETURN();

    HeifFrame::HeifFrame(std::shared_ptr<heif::HeifPicture> picture) noexcept : picture_(std::move(picture))
    {
    }

    IFACEMETHODIMP HeifFrame::GetSize(UINT* width, UINT* height)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, width);
        RETURN_HR_IF_NULL(E_INVALIDARG, height);
        *width = picture_->Width();
        *height = picture_->Height();
        return S_OK;
    }

    IFACEMETHODIMP HeifFrame::GetPixelFormat(WICPixelFormatGUID* pixelFormat)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, pixelFormat);
        *pixelFormat = WicPixelFormat(picture_->Layout());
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
        const HRESULT valid = ValidateCopy(picture_->Width(), picture_->Height(), heif::BytesPerPixel(picture_->Layout()),
                                           rect, stride, bufferSize, buffer);
        if (valid != S_OK)
        {
            return FAILED(valid) ? valid : S_OK;
        }
        return CopyRectangle(*picture_->Decode(), rect, stride, bufferSize, buffer);
    }
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifFrame::GetMetadataQueryReader(IWICMetadataQueryReader** reader)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, reader);
        *reader = nullptr;
        const auto factory = wil::CoCreateInstance<IWICComponentFactory>(CLSID_WICImagingFactory);
        return factory->CreateQueryReaderFromBlockReader(static_cast<IWICMetadataBlockReader*>(this), reader);
    }
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifFrame::GetColorContexts(UINT count, IWICColorContext** colorContexts, UINT* actualCount)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, actualCount);
        const auto profile = picture_->IccProfile();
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
        return CreateThumbnailBitmap(*picture_, thumbnail);
    }

    const HeifFrame::Readers& HeifFrame::MetadataReaders()
    {
        const std::lock_guard lock(metadataMutex_);
        if (!readers_)
        {
            Readers readers;
            const auto factory = wil::CoCreateInstance<IWICComponentFactory>(CLSID_WICImagingFactory);
            // A block WIC cannot parse is left out rather than failing the whole frame.
            if (!picture_->Exif().empty())
            {
                try
                {
                    readers.push_back(CreateExifReader(factory.get(), picture_->Exif()));
                }
                catch (const wil::ResultException&)
                {
                }
            }
            if (!picture_->Xmp().empty())
            {
                try
                {
                    readers.push_back(CreateXmpReader(factory.get(), picture_->Xmp()));
                }
                catch (const wil::ResultException&)
                {
                }
            }
            readers_ = std::move(readers);
        }
        return *readers_;
    }

    IFACEMETHODIMP HeifFrame::GetContainerFormat(GUID* containerFormat)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, containerFormat);
        *containerFormat = GUID_ContainerFormatHeif;
        return S_OK;
    }

    IFACEMETHODIMP HeifFrame::GetCount(UINT* count)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, count);
        *count = static_cast<UINT>(MetadataReaders().size());
        return S_OK;
    }
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifFrame::GetReaderByIndex(UINT index, IWICMetadataReader** reader)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, reader);
        *reader = nullptr;
        const auto& readers = MetadataReaders();
        RETURN_HR_IF(WINCODEC_ERR_VALUEOUTOFRANGE, index >= readers.size());
        readers[index].copy_to(reader);
        return S_OK;
    }
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifFrame::GetEnumerator(IEnumUnknown** enumerator)
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, enumerator);
        *enumerator = nullptr;
        std::vector<wil::com_ptr<IUnknown>> items;
        for (const auto& reader : MetadataReaders())
        {
            items.push_back(reader.query<IUnknown>());
        }
        auto result = Microsoft::WRL::Make<UnknownEnumerator>(std::move(items), 0);
        RETURN_IF_NULL_ALLOC(result);
        *enumerator = result.Detach();
        return S_OK;
    }
    PARITY_CATCH_RETURN();

    std::shared_ptr<const heif::Picture> HeifFrame::ScaledPicture(UINT width, UINT height)
    {
        if (width == picture_->Width() && height == picture_->Height())
        {
            return picture_->Decode();
        }
        {
            const std::lock_guard lock(scaledMutex_);
            if (scaled_ && scaled_->width == width && scaled_->height == height)
            {
                return scaled_;
            }
        }

        std::optional<heif::HeifPicture::Identity> identity;
        if (uint64_t{width} * height <= kMaxSharedPixels &&
            uint64_t{picture_->Width()} * picture_->Height() >= 2 * kMaxSharedPixels && !picture_->IsDecoded())
        {
            identity = picture_->ContentIdentity();
        }
        std::shared_ptr<const heif::Picture> scaled =
            identity ? Thumbnails().Find(*identity, width, height) : nullptr;
        if (!scaled)
        {
            scaled = ScalePicture(width, height);
            if (identity)
            {
                Thumbnails().Add(*identity, scaled);
            }
        }
        const std::lock_guard lock(scaledMutex_);
        scaled_ = scaled;
        return scaled;
    }

    std::shared_ptr<const heif::Picture> HeifFrame::ScalePicture(UINT width, UINT height)
    {
        // Use the embedded thumbnail when it is at least as large as requested and has the same shape;
        // otherwise scale the full picture.
        std::shared_ptr<const heif::Picture> source;
        const uint32_t thumbnailWidth = picture_->ThumbnailWidth();
        const uint32_t thumbnailHeight = picture_->ThumbnailHeight();
        const double aspect = double(picture_->Width()) / picture_->Height();
        if (thumbnailWidth >= width && thumbnailHeight >= height &&
            std::abs(double(thumbnailWidth) / thumbnailHeight - aspect) < aspect * 0.02)
        {
            try
            {
                source = picture_->DecodeThumbnail();
            }
            catch (const std::exception&)
            {
                // A thumbnail that fails to decode is not fatal: the full picture is used.
            }
        }
        if (!source)
        {
            // The full picture is shrunk in YCbCr before converting to RGB unless it is decoded already
            // or the reduction is small.
            if (!picture_->IsDecoded() && width * 2 <= picture_->Width() && height * 2 <= picture_->Height())
            {
                if (auto reduced = picture_->DecodeDownscaled(width, height))
                {
                    return std::make_shared<const heif::Picture>(std::move(*reduced));
                }
            }
            source = picture_->Decode();
        }

        return std::make_shared<const heif::Picture>(heif::Downscale(*source, width, height));
    }

    IFACEMETHODIMP HeifFrame::CopyPixels(const WICRect* rect, UINT width, UINT height, WICPixelFormatGUID* pixelFormat,
                                         WICBitmapTransformOptions transform, UINT stride, UINT bufferSize,
                                         BYTE* buffer)
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, transform != WICBitmapTransformRotate0);
        RETURN_HR_IF(E_INVALIDARG, width == 0 || height == 0 || width > picture_->Width() || height > picture_->Height());
        heif::PixelLayout layout = picture_->Layout();
        if (pixelFormat != nullptr)
        {
            const auto requested = OfferedLayout(*pixelFormat);
            RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, !requested);
            layout = *requested;
        }
        const HRESULT valid = ValidateCopy(width, height, heif::BytesPerPixel(layout), rect, stride, bufferSize, buffer);
        if (valid != S_OK)
        {
            return FAILED(valid) ? valid : S_OK;
        }
        const auto scaled = ScaledPicture(width, height);
        if (scaled->layout == layout)
        {
            return CopyRectangle(*scaled, rect, stride, bufferSize, buffer);
        }
        return CopyRectangle(heif::ConvertLayout(*scaled, layout), rect, stride, bufferSize, buffer);
    }
    PARITY_CATCH_RETURN();

    IFACEMETHODIMP HeifFrame::GetClosestSize(UINT* width, UINT* height)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, width);
        RETURN_HR_IF_NULL(E_INVALIDARG, height);
        // Any size up to the full size can be produced; scaling up is left to the caller.
        if (*width == 0 || *height == 0 || *width > picture_->Width() || *height > picture_->Height())
        {
            *width = picture_->Width();
            *height = picture_->Height();
        }
        return S_OK;
    }

    std::optional<heif::PixelLayout> HeifFrame::OfferedLayout(const WICPixelFormatGUID& format) const noexcept
    {
        // The frame's own layout, and what it converts to without changing premultiplication: 8-bit
        // BGR for any picture, and the other depth with or without alpha.
        const heif::PixelLayout own = picture_->Layout();
        const bool premultiplied = own == heif::PixelLayout::Pbgra8 || own == heif::PixelLayout::Prgba16;
        const bool alpha = heif::HasAlpha(own);
        for (const heif::PixelLayout layout :
             {own, heif::PixelLayout::Bgrx8, heif::PixelLayout::Rgbx16,
              premultiplied ? heif::PixelLayout::Pbgra8 : heif::PixelLayout::Bgra8,
              premultiplied ? heif::PixelLayout::Prgba16 : heif::PixelLayout::Rgba16})
        {
            if (WicPixelFormat(layout) == format && (layout == own || !heif::HasAlpha(layout) || alpha))
            {
                return layout;
            }
        }
        return std::nullopt;
    }

    IFACEMETHODIMP HeifFrame::GetClosestPixelFormat(WICPixelFormatGUID* pixelFormat)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, pixelFormat);
        if (!OfferedLayout(*pixelFormat))
        {
            *pixelFormat = WicPixelFormat(picture_->Layout());
        }
        return S_OK;
    }

    IFACEMETHODIMP HeifFrame::DoesSupportTransform(WICBitmapTransformOptions transform, BOOL* supported)
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, supported);
        *supported = transform == WICBitmapTransformRotate0;
        return S_OK;
    }
}
