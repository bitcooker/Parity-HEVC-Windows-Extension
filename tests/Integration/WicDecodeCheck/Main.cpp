// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// WicDecodeCheck: decodes HEIC files three ways and compares the results.
//
//   1. libheif directly: the reference decode.
//   2. ParityHeif.dll from this folder, through its class factory: no registration needed.
//   3. Whatever decoder WIC picks for the file (Parity's, Microsoft's or another one), if any.
//
// Usage: WicDecodeCheck [--png <folder>] [--metadata] [--thumbnail <size>] <file or folder>...
//   --thumbnail N  times an N-pixel thumbnail through WIC's scaler, as Explorer requests them
//   --metadata  dumps metadata as Parity's and Microsoft's HEIF decoders expose it, instead of decoding

#include <windows.h>
#include <dbghelp.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wincodecsdk.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <typeinfo>
#include <vector>

#include <libheif/heif.h>
#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>
#include <wil/stl.h>
#include <wil/win32_helpers.h>

#include "WicCodec/Guids.h"

namespace
{
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;

    struct Bitmap
    {
        UINT width = 0;
        UINT height = 0;
        std::vector<uint8_t> bgrx; // 4 bytes per pixel
        double milliseconds = 0;
        UINT iccProfileSize = 0;
    };

    struct Comparison
    {
        int maxDifference = 0;
        uint64_t differingPixels = 0;
    };

    double MillisecondsSince(Clock::time_point start)
    {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    std::string Narrow(const std::wstring& text)
    {
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string result(static_cast<size_t>(std::max(size, 1)) - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, result.data(), size, nullptr, nullptr);
        return result;
    }

    std::string HResultText(HRESULT hr)
    {
        char text[16];
        sprintf_s(text, "0x%08X", static_cast<unsigned>(hr));
        return text;
    }

    // The reference: libheif's own decode to interleaved RGB, with HEIF transformations applied.
    struct Reference
    {
        Bitmap bitmap;
        bool expectSrgbConversion = false;
        bool highBitDepth = false;
        std::string error;
    };

    Reference DecodeWithLibheif(const fs::path& path)
    {
        Reference result;
        std::ifstream file(path, std::ios::binary);
        const std::vector<char> data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};

        const auto start = Clock::now();
        const std::unique_ptr<heif_context, decltype(&heif_context_free)> context(heif_context_alloc(),
                                                                                  &heif_context_free);
        heif_error error = heif_context_read_from_memory_without_copy(context.get(), data.data(), data.size(), nullptr);
        heif_image_handle* rawHandle = nullptr;
        if (error.code == heif_error_Ok)
        {
            error = heif_context_get_primary_image_handle(context.get(), &rawHandle);
        }
        const std::unique_ptr<heif_image_handle, decltype(&heif_image_handle_release)> handle(
            rawHandle, &heif_image_handle_release);
        heif_image* rawImage = nullptr;
        if (error.code == heif_error_Ok)
        {
            heif_decoding_options* options = heif_decoding_options_alloc();
            options->convert_hdr_to_8bit = 1;
            error = heif_decode_image(handle.get(), &rawImage, heif_colorspace_RGB, heif_chroma_interleaved_RGB,
                                      options);
            heif_decoding_options_free(options);
        }
        const std::unique_ptr<heif_image, decltype(&heif_image_release)> image(rawImage, &heif_image_release);
        if (error.code != heif_error_Ok)
        {
            result.error = error.message;
            return result;
        }

        size_t stride = 0;
        const uint8_t* plane = heif_image_get_plane_readonly2(image.get(), heif_channel_interleaved, &stride);
        result.bitmap.width = static_cast<UINT>(heif_image_get_width(image.get(), heif_channel_interleaved));
        result.bitmap.height = static_cast<UINT>(heif_image_get_height(image.get(), heif_channel_interleaved));
        result.bitmap.bgrx.resize(size_t(result.bitmap.width) * result.bitmap.height * 4);
        for (UINT y = 0; y < result.bitmap.height; ++y)
        {
            for (UINT x = 0; x < result.bitmap.width; ++x)
            {
                const uint8_t* source = plane + y * stride + x * 3;
                uint8_t* target = result.bitmap.bgrx.data() + (size_t(y) * result.bitmap.width + x) * 4;
                target[0] = source[2];
                target[1] = source[1];
                target[2] = source[0];
                target[3] = 0xFF;
            }
        }
        result.bitmap.milliseconds = MillisecondsSince(start);

        // Parity converts nclx-described wide-gamut pictures to sRGB and tone-maps HDR; libheif does not.
        // Parity delivers more than 8 bits in 16, so the 8-bit comparison differs by rounding.
        result.highBitDepth = heif_image_handle_get_luma_bits_per_pixel(handle.get()) > 8;
        heif_color_profile_nclx* nclx = nullptr;
        if (heif_image_handle_get_nclx_color_profile(handle.get(), &nclx).code == heif_error_Ok)
        {
            const bool hdr = nclx->transfer_characteristics == heif_transfer_characteristic_ITU_R_BT_2100_0_PQ ||
                             nclx->transfer_characteristics == heif_transfer_characteristic_ITU_R_BT_2100_0_HLG;
            const bool wideGamut = nclx->color_primaries != heif_color_primaries_ITU_R_BT_709_5 &&
                                   nclx->color_primaries != heif_color_primaries_unspecified;
            result.expectSrgbConversion =
                hdr || (wideGamut && heif_image_handle_get_raw_color_profile_size(handle.get()) == 0);
        }
        heif_nclx_color_profile_free(nclx);
        return result;
    }

    HRESULT CopyFrame(IWICImagingFactory* factory, IWICBitmapSource* source, Bitmap& bitmap)
    {
        wil::com_ptr<IWICFormatConverter> converter;
        RETURN_IF_FAILED(factory->CreateFormatConverter(&converter));
        RETURN_IF_FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr,
                                               0.0, WICBitmapPaletteTypeCustom));
        RETURN_IF_FAILED(converter->GetSize(&bitmap.width, &bitmap.height));
        bitmap.bgrx.resize(size_t(bitmap.width) * bitmap.height * 4);
        return converter->CopyPixels(nullptr, bitmap.width * 4, static_cast<UINT>(bitmap.bgrx.size()),
                                     bitmap.bgrx.data());
    }

    HRESULT DecodeWithParity(IWICImagingFactory* factory, HMODULE codec, const fs::path& path, Bitmap& bitmap)
    {
        const auto getClassObject =
            reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(codec, "DllGetClassObject"));
        RETURN_HR_IF_NULL(E_NOINTERFACE, getClassObject);

        const auto start = Clock::now();
        wil::com_ptr<IClassFactory> classFactory;
        RETURN_IF_FAILED(getClassObject(CLSID_ParityHeifDecoder, IID_PPV_ARGS(&classFactory)));
        wil::com_ptr<IWICBitmapDecoder> decoder;
        RETURN_IF_FAILED(classFactory->CreateInstance(nullptr, IID_PPV_ARGS(&decoder)));
        wil::com_ptr<IStream> stream;
        RETURN_IF_FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr,
                                                &stream));
        RETURN_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
        RETURN_IF_FAILED(CopyFrame(factory, frame.get(), bitmap));
        bitmap.milliseconds = MillisecondsSince(start);
        return S_OK;
    }

    HRESULT DecodeWithWic(IWICImagingFactory* factory, const fs::path& path, Bitmap& bitmap, std::wstring& decoderName)
    {
        const auto start = Clock::now();
        wil::com_ptr<IWICBitmapDecoder> decoder;
        RETURN_IF_FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                            WICDecodeMetadataCacheOnDemand, &decoder));
        wil::com_ptr<IWICBitmapDecoderInfo> info;
        if (SUCCEEDED(decoder->GetDecoderInfo(&info)))
        {
            UINT length = 0;
            info->GetFriendlyName(0, nullptr, &length);
            decoderName.resize(length);
            info->GetFriendlyName(length, decoderName.data(), &length);
            decoderName.resize(wcslen(decoderName.c_str()));
        }
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
        RETURN_IF_FAILED(CopyFrame(factory, frame.get(), bitmap));
        bitmap.milliseconds = MillisecondsSince(start);

        UINT contexts = 0;
        if (SUCCEEDED(frame->GetColorContexts(0, nullptr, &contexts)) && contexts > 0)
        {
            std::vector<wil::com_ptr<IWICColorContext>> owned(contexts);
            std::vector<IWICColorContext*> raw(contexts);
            for (UINT i = 0; i < contexts; ++i)
            {
                RETURN_IF_FAILED(factory->CreateColorContext(&owned[i]));
                raw[i] = owned[i].get();
            }
            RETURN_IF_FAILED(frame->GetColorContexts(contexts, raw.data(), &contexts));
            UINT size = 0;
            if (SUCCEEDED(owned[0]->GetProfileBytes(0, nullptr, &size)))
            {
                bitmap.iccProfileSize = size;
            }
        }
        return S_OK;
    }

    std::optional<Comparison> Compare(const Bitmap& a, const Bitmap& b)
    {
        if (a.width != b.width || a.height != b.height)
        {
            return std::nullopt;
        }
        Comparison result;
        for (size_t i = 0; i < a.bgrx.size(); i += 4)
        {
            int pixelDifference = 0;
            for (size_t c = 0; c < 3; ++c)
            {
                pixelDifference = std::max(pixelDifference, std::abs(int(a.bgrx[i + c]) - int(b.bgrx[i + c])));
            }
            result.maxDifference = std::max(result.maxDifference, pixelDifference);
            result.differingPixels += pixelDifference != 0;
        }
        return result;
    }

    HRESULT SavePng(IWICImagingFactory* factory, const Bitmap& bitmap, const fs::path& path)
    {
        wil::com_ptr<IWICStream> stream;
        RETURN_IF_FAILED(factory->CreateStream(&stream));
        RETURN_IF_FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
        wil::com_ptr<IWICBitmapEncoder> encoder;
        RETURN_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
        RETURN_IF_FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
        wil::com_ptr<IWICBitmapFrameEncode> frame;
        RETURN_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
        RETURN_IF_FAILED(frame->Initialize(nullptr));
        RETURN_IF_FAILED(frame->SetSize(bitmap.width, bitmap.height));
        // WriteSource converts to a format the encoder supports; PNG has no 32bppBGR.
        wil::com_ptr<IWICBitmap> source;
        RETURN_IF_FAILED(factory->CreateBitmapFromMemory(bitmap.width, bitmap.height, GUID_WICPixelFormat32bppBGR,
                                                         bitmap.width * 4, static_cast<UINT>(bitmap.bgrx.size()),
                                                         const_cast<BYTE*>(bitmap.bgrx.data()), &source));
        RETURN_IF_FAILED(frame->WriteSource(source.get(), nullptr));
        RETURN_IF_FAILED(frame->Commit());
        return encoder->Commit();
    }

    bool IsHeifFile(const fs::path& path)
    {
        std::wstring extension = path.extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
        return extension == L".heic" || extension == L".heif" || extension == L".hif";
    }

    std::string GuidText(const GUID& guid)
    {
        wchar_t text[40];
        StringFromGUID2(guid, text, 40);
        return Narrow(text);
    }

    std::string ValueText(const PROPVARIANT& value)
    {
        char text[160];
        switch (value.vt)
        {
        case VT_LPSTR:
            return std::string("\"") + value.pszVal + "\"";
        case VT_LPWSTR:
            return "\"" + Narrow(value.pwszVal) + "\"";
        case VT_UI1:
        case VT_UI2:
        case VT_UI4:
            sprintf_s(text, "%lu", value.vt == VT_UI1 ? value.bVal : value.vt == VT_UI2 ? value.uiVal : value.ulVal);
            return text;
        case VT_I2:
        case VT_I4:
            sprintf_s(text, "%ld", value.vt == VT_I2 ? value.iVal : value.lVal);
            return text;
        case VT_UI8:
            sprintf_s(text, "%lu/%lu (ui8)", value.uhVal.LowPart, value.uhVal.HighPart);
            return text;
        case VT_I8:
            sprintf_s(text, "%ld/%ld (i8)", value.hVal.LowPart, value.hVal.HighPart);
            return text;
        case VT_FILETIME:
        {
            SYSTEMTIME time{};
            FileTimeToSystemTime(&value.filetime, &time);
            sprintf_s(text, "%04u-%02u-%02u %02u:%02u:%02u (filetime)", time.wYear, time.wMonth, time.wDay,
                      time.wHour, time.wMinute, time.wSecond);
            return text;
        }
        case VT_BLOB:
            sprintf_s(text, "blob %lu bytes", value.blob.cbSize);
            return text;
        case VT_UNKNOWN:
            return "(nested reader)";
        default:
            if (value.vt & VT_VECTOR)
            {
                sprintf_s(text, "vector vt=0x%X count=%lu", value.vt, value.caul.cElems);
                return text;
            }
            sprintf_s(text, "vt=0x%X", value.vt);
            return text;
        }
    }

    void DumpQueryReader(IWICMetadataQueryReader* reader, const std::wstring& prefix, int depth, int& lines)
    {
        wil::com_ptr<IEnumString> names;
        if (FAILED(reader->GetEnumerator(&names)))
        {
            return;
        }
        wil::unique_cotaskmem_string name;
        while (lines < 80 && names->Next(1, &name, nullptr) == S_OK)
        {
            wil::unique_prop_variant value;
            const HRESULT hr = reader->GetMetadataByName(name.get(), &value);
            const std::wstring path = prefix + name.get();
            std::printf("      %s = %s\n", Narrow(path).c_str(),
                        SUCCEEDED(hr) ? ValueText(value).c_str() : HResultText(hr).c_str());
            ++lines;
            if (SUCCEEDED(hr) && value.vt == VT_UNKNOWN && depth < 4)
            {
                if (auto nested = wil::try_com_query<IWICMetadataQueryReader>(value.punkVal))
                {
                    DumpQueryReader(nested.get(), path, depth + 1, lines);
                }
            }
        }
    }

    // Prints the metadata blocks, the query tree and the photo properties Explorer reads.
    // Microsoft's query reader crashes, so for it only the blocks are listed.
    void DumpMetadata(IWICBitmapFrameDecode* frame, const char* label, bool queries)
    {
        std::printf("  %s metadata\n", label);
        if (queries)
        {
            wil::com_ptr<IWICBitmapSource> thumbnail;
            UINT width = 0;
            UINT height = 0;
            if (SUCCEEDED(frame->GetThumbnail(&thumbnail)) && SUCCEEDED(thumbnail->GetSize(&width, &height)))
            {
                std::printf("    thumbnail: %ux%u\n", width, height);
            }
            else
            {
                std::printf("    thumbnail: none\n");
            }
        }
        if (const auto blocks = wil::try_com_query<IWICMetadataBlockReader>(frame))
        {
            GUID container{};
            UINT count = 0;
            blocks->GetContainerFormat(&container);
            blocks->GetCount(&count);
            std::printf("    blocks: %u, container %s\n", count, GuidText(container).c_str());
            for (UINT i = 0; i < count; ++i)
            {
                wil::com_ptr<IWICMetadataReader> block;
                GUID format{};
                if (SUCCEEDED(blocks->GetReaderByIndex(i, &block)) && SUCCEEDED(block->GetMetadataFormat(&format)))
                {
                    std::printf("    block %u: format %s\n", i, GuidText(format).c_str());
                }
            }
        }
        if (!queries)
        {
            return;
        }
        wil::com_ptr<IWICMetadataQueryReader> reader;
        const HRESULT hr = frame->GetMetadataQueryReader(&reader);
        if (FAILED(hr))
        {
            std::printf("    no query reader: %s\n", HResultText(hr).c_str());
            return;
        }
        std::printf("    query tree:\n");
        int lines = 0;
        DumpQueryReader(reader.get(), L"", 0, lines);
        std::printf("    photo properties:\n");
        for (const wchar_t* property :
             {L"System.Photo.DateTaken", L"System.Photo.CameraManufacturer", L"System.Photo.CameraModel",
              L"System.Photo.Orientation", L"System.Photo.FNumber", L"System.Photo.ExposureTime",
              L"System.Photo.ISOSpeed", L"System.GPS.Latitude", L"System.GPS.Longitude", L"System.Image.HorizontalSize",
              L"System.Title", L"System.Rating"})
        {
            wil::unique_prop_variant value;
            const HRESULT result = reader->GetMetadataByName(property, &value);
            std::printf("      %s = %s\n", Narrow(property).c_str(),
                        SUCCEEDED(result) ? ValueText(value).c_str() : HResultText(result).c_str());
        }
    }

    HRESULT OpenFrame(IWICBitmapDecoder* decoder, const fs::path& path, wil::com_ptr<IWICBitmapFrameDecode>& frame)
    {
        wil::com_ptr<IStream> stream;
        RETURN_IF_FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr,
                                                &stream));
        RETURN_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
        return decoder->GetFrame(0, &frame);
    }

    // Dumps the metadata as Parity's decoder and as Microsoft's HEIF decoder expose it. Microsoft's
    // decoder opens files and reads metadata even where it cannot decode pixels.
    void CompareMetadata(HMODULE codec, const fs::path& path)
    {
        constexpr GUID kMicrosoftHeifDecoder{0xE9A4A80A, 0x44FE, 0x4DE4, {0x89, 0x71, 0x71, 0x50, 0xB1, 0x0A, 0x51, 0x99}};
        const auto getClassObject =
            reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(codec, "DllGetClassObject"));
        wil::com_ptr<IClassFactory> classFactory;
        wil::com_ptr<IWICBitmapDecoder> parity;
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        if (SUCCEEDED(getClassObject(CLSID_ParityHeifDecoder, IID_PPV_ARGS(&classFactory))) &&
            SUCCEEDED(classFactory->CreateInstance(nullptr, IID_PPV_ARGS(&parity))) &&
            SUCCEEDED(OpenFrame(parity.get(), path, frame)))
        {
            DumpMetadata(frame.get(), "Parity", true);
        }

        wil::com_ptr<IWICBitmapDecoder> microsoft;
        wil::com_ptr<IWICBitmapFrameDecode> microsoftFrame;
        const HRESULT hr = CoCreateInstance(kMicrosoftHeifDecoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&microsoft));
        if (SUCCEEDED(hr) && SUCCEEDED(OpenFrame(microsoft.get(), path, microsoftFrame)))
        {
            // Microsoft's reader crashes while enumerating its /heifProps block (also without Parity's
            // decoder in the process), so only its block formats are shown, and the objects are leaked.
            DumpMetadata(microsoftFrame.get(), "Microsoft HEIF decoder", false);
            (void)microsoftFrame.detach();
            (void)microsoft.detach();
        }
        else
        {
            std::printf("  Microsoft HEIF decoder unavailable: %s\n", HResultText(hr).c_str());
        }
    }

    // Times a thumbnail of the given size (longest side) through WIC's scaler on Parity's frame, the
    // way Explorer requests thumbnails; the scaler uses IWICBitmapSourceTransform when available.
    bool TimeThumbnail(IWICImagingFactory* factory, HMODULE codec, const fs::path& path, UINT size,
                       const std::optional<fs::path>& pngFolder)
    {
        const auto getClassObject =
            reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(codec, "DllGetClassObject"));
        const auto start = Clock::now();
        wil::com_ptr<IClassFactory> classFactory;
        wil::com_ptr<IWICBitmapDecoder> decoder;
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        UINT width = 0;
        UINT height = 0;
        HRESULT hr = getClassObject(CLSID_ParityHeifDecoder, IID_PPV_ARGS(&classFactory));
        if (SUCCEEDED(hr)) hr = classFactory->CreateInstance(nullptr, IID_PPV_ARGS(&decoder));
        if (SUCCEEDED(hr)) hr = OpenFrame(decoder.get(), path, frame);
        if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
        if (FAILED(hr))
        {
            std::printf("  thumbnail failed: %s\n", HResultText(hr).c_str());
            return false;
        }
        const double scale = double(size) / std::max(width, height);
        const UINT targetWidth = std::max(1u, UINT(width * scale + 0.5));
        const UINT targetHeight = std::max(1u, UINT(height * scale + 0.5));
        wil::com_ptr<IWICBitmapScaler> scaler;
        wil::com_ptr<IWICFormatConverter> converter;
        std::vector<uint8_t> pixels(size_t(targetWidth) * targetHeight * 4);
        hr = factory->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(hr)) hr = scaler->Initialize(frame.get(), targetWidth, targetHeight, WICBitmapInterpolationModeFant);
        // 10-bit and HDR pictures scale in 64-bit formats.
        if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr))
            hr = converter->Initialize(scaler.get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(hr)) hr = converter->CopyPixels(nullptr, targetWidth * 4, UINT(pixels.size()), pixels.data());
        std::printf("  thumbnail %ux%u in %.0f ms%s\n", targetWidth, targetHeight, MillisecondsSince(start),
                    SUCCEEDED(hr) ? "" : (" FAILED " + HResultText(hr)).c_str());
        if (SUCCEEDED(hr) && pngFolder)
        {
            const Bitmap bitmap{targetWidth, targetHeight, std::move(pixels)};
            SavePng(factory, bitmap, *pngFolder / (path.stem().wstring() + L"-thumbnail.png"));
        }
        return SUCCEEDED(hr);
    }

    // Checks one file; returns false when Parity's decode fails or differs from the reference.
    bool Check(IWICImagingFactory* factory, HMODULE codec, const fs::path& path, const std::optional<fs::path>& pngFolder,
               bool metadata, UINT thumbnailSize)
    {
        std::printf("%s\n", Narrow(path.wstring()).c_str());
        if (thumbnailSize > 0)
        {
            return TimeThumbnail(factory, codec, path, thumbnailSize, pngFolder);
        }
        if (metadata)
        {
            CompareMetadata(codec, path);
            return true;
        }

        const Reference reference = DecodeWithLibheif(path);
        if (!reference.error.empty())
        {
            std::printf("  libheif   failed: %s\n", reference.error.c_str());
        }
        else
        {
            std::printf("  libheif   %ux%u in %.0f ms\n", reference.bitmap.width, reference.bitmap.height,
                        reference.bitmap.milliseconds);
        }

        bool ok = true;
        Bitmap parity;
        const HRESULT parityResult = DecodeWithParity(factory, codec, path, parity);
        if (FAILED(parityResult))
        {
            std::printf("  Parity    failed: %s\n", HResultText(parityResult).c_str());
            // Failing is right only when the reference fails too.
            ok = !reference.error.empty();
        }
        else
        {
            std::printf("  Parity    %ux%u in %.0f ms", parity.width, parity.height, parity.milliseconds);
            if (reference.error.empty())
            {
                const auto comparison = Compare(parity, reference.bitmap);
                if (!comparison)
                {
                    std::printf(", SIZE DIFFERS from libheif\n");
                    ok = false;
                }
                else if (comparison->maxDifference == 0)
                {
                    std::printf(", identical to libheif\n");
                }
                else if (reference.expectSrgbConversion)
                {
                    std::printf(", converted to sRGB (max difference %d)\n", comparison->maxDifference);
                }
                else if (reference.highBitDepth && comparison->maxDifference <= 2)
                {
                    std::printf(", matches libheif within 8-bit rounding\n");
                }
                else
                {
                    std::printf(", DIFFERS from libheif: %llu pixels, max difference %d\n",
                                static_cast<unsigned long long>(comparison->differingPixels),
                                comparison->maxDifference);
                    ok = false;
                }
            }
            else
            {
                std::printf("\n");
            }

            if (pngFolder)
            {
                const fs::path png = *pngFolder / (path.stem().wstring() + L".png");
                const HRESULT saved = SavePng(factory, parity, png);
                std::printf("  saved     %s%s\n", Narrow(png.wstring()).c_str(),
                            SUCCEEDED(saved) ? "" : (" FAILED " + HResultText(saved)).c_str());
            }
        }

        Bitmap wic;
        std::wstring decoderName;
        const HRESULT wicResult = DecodeWithWic(factory, path, wic, decoderName);
        const std::string name = decoderName.empty() ? "no decoder" : Narrow(decoderName);
        if (FAILED(wicResult))
        {
            std::printf("  WIC       %s: failed %s\n", name.c_str(), HResultText(wicResult).c_str());
        }
        else
        {
            const auto comparison = SUCCEEDED(parityResult) ? Compare(wic, parity) : std::nullopt;
            std::printf("  WIC       %s: %ux%u in %.0f ms%s", name.c_str(), wic.width, wic.height, wic.milliseconds,
                        comparison && comparison->maxDifference == 0 ? ", identical to Parity" : "");
            if (wic.iccProfileSize > 0)
            {
                std::printf(", ICC profile %u bytes", wic.iccProfileSize);
            }
            std::printf("\n");
        }
        return ok;
    }

    // Prints why the process is about to end and where, so that crashes in low-memory and fuzzing runs
    // can be traced without a debugger.
    void PrintStack()
    {
        void* frames[48];
        const USHORT count = CaptureStackBackTrace(1, ARRAYSIZE(frames), frames, nullptr);
        const HANDLE process = GetCurrentProcess();
        const bool symbols = SymInitialize(process, nullptr, TRUE) != FALSE;
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256];
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
        for (USHORT i = 0; i < count; ++i)
        {
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 255;
            DWORD64 displacement = 0;
            HMODULE module = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCWSTR>(frames[i]), &module);
            wchar_t moduleName[MAX_PATH] = L"?";
            GetModuleFileNameW(module, moduleName, MAX_PATH);
            if (symbols && SymFromAddr(process, reinterpret_cast<DWORD64>(frames[i]), &displacement, symbol))
            {
                std::fprintf(stderr, "  %ls!%s+0x%llx\n", PathFindFileNameW(moduleName), symbol->Name, displacement);
            }
            else
            {
                std::fprintf(stderr, "  %ls!%p\n", PathFindFileNameW(moduleName), frames[i]);
            }
        }
    }

    [[noreturn]] void OnTerminate()
    {
        std::fprintf(stderr, "\nstd::terminate called");
        try
        {
            if (const auto exception = std::current_exception())
            {
                std::rethrow_exception(exception);
            }
        }
        catch (const std::exception& error)
        {
            std::fprintf(stderr, ": %s: %s", typeid(error).name(), error.what());
        }
        catch (...)
        {
            std::fprintf(stderr, ": unknown exception");
        }
        std::fprintf(stderr, "\n");
        PrintStack();
        std::fflush(stderr);
        std::abort();
    }
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::set_terminate(OnTerminate);
    std::optional<fs::path> pngFolder;
    bool metadata = false;
    UINT thumbnailSize = 0;
    std::vector<fs::path> files;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring argument = argv[i];
        if (argument == L"--png" && i + 1 < argc)
        {
            pngFolder = argv[++i];
            fs::create_directories(*pngFolder);
        }
        else if (argument == L"--metadata")
        {
            metadata = true;
        }
        else if (argument == L"--thumbnail" && i + 1 < argc)
        {
            thumbnailSize = static_cast<UINT>(_wtoi(argv[++i]));
        }
        else if (fs::is_directory(argument))
        {
            for (const auto& entry : fs::recursive_directory_iterator(argument))
            {
                if (entry.is_regular_file() && IsHeifFile(entry.path()))
                {
                    files.push_back(entry.path());
                }
            }
        }
        else
        {
            files.emplace_back(argument);
        }
    }
    if (files.empty())
    {
        std::printf("Usage: WicDecodeCheck [--png <folder>] [--metadata] [--thumbnail <size>] <file or folder>...\n");
        return 2;
    }

    const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
    const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    const fs::path exe = wil::GetModuleFileNameW<std::wstring>(nullptr);
    const wil::unique_hmodule codec(LoadLibraryExW((exe.parent_path() / L"ParityHeif.dll").c_str(), nullptr,
                                                   LOAD_LIBRARY_SEARCH_DEFAULT_DIRS));
    if (!codec)
    {
        std::printf("ParityHeif.dll not found next to WicDecodeCheck.exe\n");
        return 2;
    }
    heif_init(nullptr);

    int failures = 0;
    for (const auto& file : files)
    {
        try
        {
            failures += Check(factory.get(), codec.get(), file, pngFolder, metadata, thumbnailSize) ? 0 : 1;
        }
        catch (const std::bad_alloc&)
        {
            // This program's own buffers, under tests/Integration/Test-LowMemory.ps1.
            std::printf("  out of memory in WicDecodeCheck\n");
            ++failures;
        }
    }
    std::printf("\nChecked %zu file(s), %d failed.\n", files.size(), failures);

    heif_deinit();
    return failures == 0 ? 0 : 1;
}
