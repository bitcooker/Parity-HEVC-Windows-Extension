#pragma once

#include <wincodec.h>
#include <wincodecsdk.h>
#include <wrl/implements.h>

#include <memory>

#include "Common/HeifFile.h"

namespace parity::wic
{
    // The primary picture of a HEIF file as a WIC frame. Immutable apart from the decoded pixels,
    // which the shared HeifFile caches, so it is free-threaded without its own lock.
    //
    // IWICMetadataBlockReader lets WIC build the metadata query reader. It has no blocks yet; EXIF and
    // XMP follow in phase 3. Apps such as Paint give up when GetMetadataQueryReader fails, so an empty
    // reader is needed even now.
    class HeifFrame final
        : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                              Microsoft::WRL::ChainInterfaces<IWICBitmapFrameDecode, IWICBitmapSource>,
                                              IWICMetadataBlockReader,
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

    private:
        std::shared_ptr<heif::HeifFile> file_;
    };
}
