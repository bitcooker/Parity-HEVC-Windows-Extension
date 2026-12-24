#pragma once

#include <wincodec.h>
#include <wincodecsdk.h>
#include <wil/com.h>
#include <wrl/implements.h>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "Common/HeifFile.h"

namespace parity::wic
{
    // Returns the embedded HEIF thumbnail as a bitmap, or WINCODEC_ERR_CODECNOTHUMBNAIL.
    HRESULT CreateThumbnailBitmap(heif::HeifFile& file, IWICBitmapSource** thumbnail) noexcept;

    // The primary picture of a HEIF file as a WIC frame. Free-threaded: the decoded pixels are cached
    // by the shared HeifFile, and the metadata readers and the last scaled picture are guarded here.
    //
    // IWICMetadataBlockReader exposes the EXIF data as an IFD block and the XMP packet as an XMP block,
    // the layout Microsoft's HEIF decoder uses, so WIC's photo metadata policies (System.Photo.*) find
    // them. IWICBitmapSourceTransform scales while decoding, from the embedded thumbnail when it is
    // large enough; Explorer's thumbnails use this.
    class HeifFrame final
        : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                              Microsoft::WRL::ChainInterfaces<IWICBitmapFrameDecode, IWICBitmapSource>,
                                              IWICMetadataBlockReader,
                                              IWICBitmapSourceTransform,
                                              Microsoft::WRL::FtmBase>
    {
    public:
        explicit HeifFrame(std::shared_ptr<heif::HeifFile> file) noexcept;

        // IWICBitmapSource
        IFACEMETHODIMP GetSize(UINT* width, UINT* height) override;
        IFACEMETHODIMP GetPixelFormat(WICPixelFormatGUID* pixelFormat) override;
        IFACEMETHODIMP GetResolution(double* dpiX, double* dpiY) override;
        IFACEMETHODIMP CopyPalette(IWICPalette* palette) override;
        IFACEMETHODIMP CopyPixels(const WICRect* rect, UINT stride, UINT bufferSize, BYTE* buffer) override;

        // IWICBitmapFrameDecode
        IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) override;
        IFACEMETHODIMP GetColorContexts(UINT count, IWICColorContext** colorContexts, UINT* actualCount) override;
        IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) override;

        // IWICMetadataBlockReader
        IFACEMETHODIMP GetContainerFormat(GUID* containerFormat) override;
        IFACEMETHODIMP GetCount(UINT* count) override;
        IFACEMETHODIMP GetReaderByIndex(UINT index, IWICMetadataReader** reader) override;
        IFACEMETHODIMP GetEnumerator(IEnumUnknown** enumerator) override;

        // IWICBitmapSourceTransform
        IFACEMETHODIMP CopyPixels(const WICRect* rect, UINT width, UINT height, WICPixelFormatGUID* pixelFormat,
                                  WICBitmapTransformOptions transform, UINT stride, UINT bufferSize,
                                  BYTE* buffer) override;
        IFACEMETHODIMP GetClosestSize(UINT* width, UINT* height) override;
        IFACEMETHODIMP GetClosestPixelFormat(WICPixelFormatGUID* pixelFormat) override;
        IFACEMETHODIMP DoesSupportTransform(WICBitmapTransformOptions transform, BOOL* supported) override;

    private:
        using Readers = std::vector<wil::com_ptr<IWICMetadataReader>>;

        const Readers& MetadataReaders();
        std::shared_ptr<const heif::Picture> ScaledPicture(UINT width, UINT height);

        std::shared_ptr<heif::HeifFile> file_;

        std::mutex metadataMutex_;
        std::optional<Readers> readers_;

        std::mutex scaledMutex_;
        std::shared_ptr<const heif::Picture> scaled_;
    };
}
