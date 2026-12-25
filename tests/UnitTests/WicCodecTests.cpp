// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wincodecsdk.h>

#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <wil/com.h>
#include <wil/stl.h>
#include <wil/registry.h>
#include <wil/resource.h>
#include <wil/win32_helpers.h>

#include "Common/HeifRotate.h"
#include "Common/PhotoViewerRotate.h"
#include "TestData.h"
#include "WicCodec/Guids.h"

namespace
{
    using namespace parity::test;
    using DllGetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    using DllFunctionFn = HRESULT(STDAPICALLTYPE*)();

    std::filesystem::path CodecPath()
    {
        const std::filesystem::path exe = wil::GetModuleFileNameW<std::wstring>(nullptr);
        return exe.parent_path() / L"ParityHeif.dll";
    }

    // The codec DLL built next to the test executable, loaded without registration.
    class CodecModule
    {
    public:
        CodecModule() : module_(LoadLibraryExW(CodecPath().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
        {
        }

        bool IsLoaded() const
        {
            return module_.is_valid();
        }

        template <typename Function>
        Function Get(const char* name) const
        {
            return reinterpret_cast<Function>(GetProcAddress(module_.get(), name));
        }

        HRESULT CreateDecoder(IWICBitmapDecoder** decoder) const
        {
            wil::com_ptr<IClassFactory> factory;
            RETURN_IF_FAILED(Get<DllGetClassObjectFn>("DllGetClassObject")(CLSID_ParityHeifDecoder,
                                                                            IID_PPV_ARGS(&factory)));
            return factory->CreateInstance(nullptr, IID_PPV_ARGS(decoder));
        }

    private:
        wil::unique_hmodule module_;
    };

    class WicCodec : public testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_TRUE(codec_.IsLoaded()) << "ParityHeif.dll not found next to the test executable";
        }

        CodecModule codec_;
    };

    TEST_F(WicCodec, ExportsComServerEntryPoints)
    {
        for (const char* name : {"DllGetClassObject", "DllCanUnloadNow", "DllRegisterServer", "DllUnregisterServer"})
        {
            EXPECT_NE(codec_.Get<FARPROC>(name), nullptr) << name;
        }
    }

    TEST_F(WicCodec, CreatesDecoderThroughClassFactory)
    {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));

        GUID container{};
        ASSERT_HRESULT_SUCCEEDED(decoder->GetContainerFormat(&container));
        EXPECT_EQ(container, GUID_ContainerFormatHeif);
        EXPECT_FALSE(decoder.try_query<IWICBitmapFrameDecode>());
    }

    TEST_F(WicCodec, RejectsUnknownClass)
    {
        wil::com_ptr<IClassFactory> factory;

        const HRESULT hr =
            codec_.Get<DllGetClassObjectFn>("DllGetClassObject")(CLSID_WICImagingFactory, IID_PPV_ARGS(&factory));

        EXPECT_EQ(hr, CLASS_E_CLASSNOTAVAILABLE);
    }

    TEST_F(WicCodec, CanUnloadOnlyWithoutLiveObjects)
    {
        const auto canUnloadNow = codec_.Get<DllFunctionFn>("DllCanUnloadNow");
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));
        ASSERT_HRESULT_SUCCEEDED(decoder->Initialize(TestFileStream(L"orientation-1.heic").get(),
                                                     WICDecodeMetadataCacheOnDemand));
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        ASSERT_HRESULT_SUCCEEDED(decoder->GetFrame(0, &frame));
        decoder.reset();

        EXPECT_EQ(canUnloadNow(), S_FALSE);
        frame.reset();
        EXPECT_EQ(canUnloadNow(), S_OK);
    }

    // A decoder initialised with a test picture, and its frame.
    class WicDecoding : public WicCodec
    {
    protected:
        void Open(const std::wstring& name)
        {
            ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder_));
            ASSERT_HRESULT_SUCCEEDED(decoder_->Initialize(TestFileStream(name).get(), WICDecodeMetadataCacheOnDemand));
            ASSERT_HRESULT_SUCCEEDED(decoder_->GetFrame(0, &frame_));
        }

        std::vector<uint8_t> CopyAll(UINT stride = 0)
        {
            UINT width = 0;
            UINT height = 0;
            EXPECT_HRESULT_SUCCEEDED(frame_->GetSize(&width, &height));
            stride = stride != 0 ? stride : width * 4;
            std::vector<uint8_t> pixels(size_t(stride) * height);
            EXPECT_HRESULT_SUCCEEDED(
                frame_->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()));
            return pixels;
        }

        wil::com_ptr<IWICBitmapDecoder> decoder_;
        wil::com_ptr<IWICBitmapFrameDecode> frame_;
    };

    TEST_F(WicDecoding, ReportsOneFrameWithDisplayedSizeAndFormat)
    {
        Open(L"orientation-6.heic");

        UINT count = 0;
        ASSERT_HRESULT_SUCCEEDED(decoder_->GetFrameCount(&count));
        EXPECT_EQ(count, 1u);
        UINT width = 0;
        UINT height = 0;
        ASSERT_HRESULT_SUCCEEDED(frame_->GetSize(&width, &height));
        EXPECT_EQ(width, 96u);
        EXPECT_EQ(height, 64u);
        WICPixelFormatGUID format{};
        ASSERT_HRESULT_SUCCEEDED(frame_->GetPixelFormat(&format));
        EXPECT_EQ(format, GUID_WICPixelFormat32bppBGR);
        double dpiX = 0;
        double dpiY = 0;
        ASSERT_HRESULT_SUCCEEDED(frame_->GetResolution(&dpiX, &dpiY));
        EXPECT_EQ(dpiX, 96.0);
        EXPECT_EQ(dpiY, 96.0);
        EXPECT_TRUE(frame_.try_query<IWICBitmapSource>());
    }

    TEST_F(WicDecoding, CopiesUprightPixels)
    {
        Open(L"orientation-6.heic");

        const auto pixels = CopyAll();

        ExpectQuadrants(pixels.data(), 96 * 4, 96, 64);
    }

    TEST_F(WicDecoding, CopiesRectangleWithPaddedStride)
    {
        Open(L"odd-size.heic");
        const auto full = CopyAll();

        const WICRect rect{40, 30, 50, 20};
        const UINT stride = 50 * 4 + 12;
        std::vector<uint8_t> part(size_t(stride) * 19 + 50 * 4);
        ASSERT_HRESULT_SUCCEEDED(frame_->CopyPixels(&rect, stride, static_cast<UINT>(part.size()), part.data()));

        for (int y = 0; y < rect.Height; ++y)
        {
            const auto* expected = full.data() + size_t(rect.Y + y) * 97 * 4 + size_t(rect.X) * 4;
            ASSERT_EQ(0, std::memcmp(part.data() + size_t(y) * stride, expected, 50 * 4)) << "row " << y;
        }
    }

    TEST_F(WicDecoding, CopyPixelsValidatesArguments)
    {
        Open(L"orientation-1.heic");
        std::vector<uint8_t> buffer(96 * 4 * 64);
        const auto size = static_cast<UINT>(buffer.size());

        const WICRect outside{90, 0, 10, 10};
        EXPECT_EQ(frame_->CopyPixels(&outside, 96 * 4, size, buffer.data()), E_INVALIDARG);
        const WICRect negative{-1, 0, 10, 10};
        EXPECT_EQ(frame_->CopyPixels(&negative, 96 * 4, size, buffer.data()), E_INVALIDARG);
        EXPECT_EQ(frame_->CopyPixels(nullptr, 95 * 4, size, buffer.data()), E_INVALIDARG);
        EXPECT_EQ(frame_->CopyPixels(nullptr, 96 * 4, size - 1, buffer.data()), WINCODEC_ERR_INSUFFICIENTBUFFER);
        EXPECT_EQ(frame_->CopyPixels(nullptr, 96 * 4, size, nullptr), E_INVALIDARG);
        const WICRect empty{10, 10, 0, 0};
        EXPECT_HRESULT_SUCCEEDED(frame_->CopyPixels(&empty, 0, 0, buffer.data()));
    }

    TEST_F(WicDecoding, ReturnsEmbeddedIccProfile)
    {
        Open(L"icc.heic");
        const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
        wil::com_ptr<IWICColorContext> context;
        ASSERT_HRESULT_SUCCEEDED(factory->CreateColorContext(&context));

        UINT count = 0;
        ASSERT_HRESULT_SUCCEEDED(frame_->GetColorContexts(0, nullptr, &count));
        EXPECT_EQ(count, 1u);
        IWICColorContext* contexts[] = {context.get()};
        ASSERT_HRESULT_SUCCEEDED(frame_->GetColorContexts(1, contexts, &count));

        UINT size = 0;
        ASSERT_HRESULT_SUCCEEDED(context->GetProfileBytes(0, nullptr, &size));
        std::vector<uint8_t> profile(size);
        ASSERT_HRESULT_SUCCEEDED(context->GetProfileBytes(size, profile.data(), &size));
        EXPECT_EQ(profile, ReadTestFile(L"test-p3.icc"));
    }

    TEST_F(WicDecoding, ReportsNoColorContextWithoutProfile)
    {
        Open(L"orientation-1.heic");

        UINT count = 7;
        ASSERT_HRESULT_SUCCEEDED(frame_->GetColorContexts(0, nullptr, &count));
        EXPECT_EQ(count, 0u);
    }

    TEST_F(WicDecoding, ExposesExifWithOrientationUpright)
    {
        Open(L"orientation-6.heic");

        const auto blocks = frame_.query<IWICMetadataBlockReader>();
        UINT count = 0;
        ASSERT_HRESULT_SUCCEEDED(blocks->GetCount(&count));
        ASSERT_EQ(count, 1u);
        wil::com_ptr<IWICMetadataReader> block;
        ASSERT_HRESULT_SUCCEEDED(blocks->GetReaderByIndex(0, &block));
        GUID format{};
        ASSERT_HRESULT_SUCCEEDED(block->GetMetadataFormat(&format));
        EXPECT_EQ(format, GUID_MetadataFormatIfd);
        wil::com_ptr<IWICMetadataReader> missing;
        EXPECT_EQ(blocks->GetReaderByIndex(1, &missing), WINCODEC_ERR_VALUEOUTOFRANGE);

        wil::com_ptr<IWICMetadataQueryReader> reader;
        ASSERT_HRESULT_SUCCEEDED(frame_->GetMetadataQueryReader(&reader));
        wil::unique_prop_variant orientation;
        ASSERT_HRESULT_SUCCEEDED(reader->GetMetadataByName(L"/ifd/{ushort=274}", &orientation));
        ASSERT_EQ(orientation.vt, VT_UI2);
        EXPECT_EQ(orientation.uiVal, 1);

        wil::com_ptr<IEnumUnknown> enumerator;
        ASSERT_HRESULT_SUCCEEDED(blocks->GetEnumerator(&enumerator));
        wil::com_ptr<IUnknown> first;
        ULONG fetched = 0;
        EXPECT_EQ(enumerator->Next(1, &first, &fetched), S_OK);
        EXPECT_EQ(enumerator->Next(1, &first, &fetched), S_FALSE);
    }

    TEST_F(WicDecoding, ProvidesEmptyMetadataQueryReaderWithoutMetadata)
    {
        Open(L"odd-size.heic");

        UINT count = 1;
        ASSERT_HRESULT_SUCCEEDED(frame_.query<IWICMetadataBlockReader>()->GetCount(&count));
        EXPECT_EQ(count, 0u);
        wil::com_ptr<IWICMetadataQueryReader> reader;
        ASSERT_HRESULT_SUCCEEDED(frame_->GetMetadataQueryReader(&reader));
        GUID container{};
        ASSERT_HRESULT_SUCCEEDED(reader->GetContainerFormat(&container));
        EXPECT_EQ(container, GUID_ContainerFormatHeif);
    }

    TEST_F(WicDecoding, ScalesWhileDecoding)
    {
        Open(L"grid.heic");
        const auto transform = frame_.query<IWICBitmapSourceTransform>();

        UINT width = 400;
        UINT height = 225;
        ASSERT_HRESULT_SUCCEEDED(transform->GetClosestSize(&width, &height));
        ASSERT_EQ(width, 400u);
        ASSERT_EQ(height, 225u);
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        ASSERT_HRESULT_SUCCEEDED(transform->GetClosestPixelFormat(&format));
        EXPECT_EQ(format, GUID_WICPixelFormat32bppBGR);

        std::vector<uint8_t> pixels(400 * 4 * 225);
        ASSERT_HRESULT_SUCCEEDED(transform->CopyPixels(nullptr, width, height, &format, WICBitmapTransformRotate0,
                                                       400 * 4, static_cast<UINT>(pixels.size()), pixels.data()));
        ExpectQuadrants(pixels.data(), 400 * 4, 400, 225);

        // A band of rows, as callers copy in strips: same pixels as the full scaled copy.
        const WICRect band{0, 100, 400, 20};
        std::vector<uint8_t> strip(400 * 4 * 20);
        ASSERT_HRESULT_SUCCEEDED(transform->CopyPixels(&band, width, height, &format, WICBitmapTransformRotate0,
                                                       400 * 4, static_cast<UINT>(strip.size()), strip.data()));
        EXPECT_EQ(0, std::memcmp(strip.data(), pixels.data() + 100 * 400 * 4, strip.size()));
    }

    // Thumbnails of large pictures are shared between decoder instances, as Explorer asks repeatedly.
    TEST_F(WicDecoding, SharedThumbnailsFollowTheFileContent)
    {
        const auto thumbnail = [this](const std::vector<uint8_t>& file) {
            wil::com_ptr<IWICBitmapDecoder> decoder;
            wil::com_ptr<IWICBitmapFrameDecode> frame;
            std::vector<uint8_t> pixels(400 * 4 * 225);
            EXPECT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));
            EXPECT_HRESULT_SUCCEEDED(decoder->Initialize(StreamOf(file).get(), WICDecodeMetadataCacheOnDemand));
            EXPECT_HRESULT_SUCCEEDED(decoder->GetFrame(0, &frame));
            EXPECT_HRESULT_SUCCEEDED(frame.query<IWICBitmapSourceTransform>()->CopyPixels(
                nullptr, 400, 225, nullptr, WICBitmapTransformRotate0, 400 * 4, static_cast<UINT>(pixels.size()),
                pixels.data()));
            return pixels;
        };
        const std::vector<uint8_t> file = ReadTestFile(L"grid.heic");
        const auto upright = thumbnail(file);
        ExpectQuadrants(upright.data(), 400 * 4, 400, 225);
        EXPECT_EQ(thumbnail(file), upright);

        const auto turned = parity::heif::RotateLossless(file, 2);
        ASSERT_TRUE(turned.error.empty()) << turned.error;
        const auto halfTurned = thumbnail(turned.file);
        EXPECT_TRUE(PixelNear(halfTurned.data(), 400 * 4, 100, 56, kGrey));
    }

    TEST_F(WicDecoding, SourceTransformRejectsWhatItCannotDo)
    {
        Open(L"orientation-1.heic");
        const auto transform = frame_.query<IWICBitmapSourceTransform>();
        std::vector<uint8_t> pixels(96 * 4 * 64);
        const auto size = static_cast<UINT>(pixels.size());

        BOOL supported = TRUE;
        ASSERT_HRESULT_SUCCEEDED(transform->DoesSupportTransform(WICBitmapTransformRotate90, &supported));
        EXPECT_FALSE(supported);
        EXPECT_EQ(transform->CopyPixels(nullptr, 96, 64, nullptr, WICBitmapTransformRotate90, 96 * 4, size, pixels.data()),
                  WINCODEC_ERR_UNSUPPORTEDOPERATION);
        EXPECT_EQ(transform->CopyPixels(nullptr, 97, 64, nullptr, WICBitmapTransformRotate0, 97 * 4, size, pixels.data()),
                  E_INVALIDARG);
        WICPixelFormatGUID rgba = GUID_WICPixelFormat32bppRGBA;
        EXPECT_EQ(transform->CopyPixels(nullptr, 96, 64, &rgba, WICBitmapTransformRotate0, 96 * 4, size, pixels.data()),
                  WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);

        UINT width = 500;
        UINT height = 30;
        ASSERT_HRESULT_SUCCEEDED(transform->GetClosestSize(&width, &height));
        EXPECT_EQ(width, 96u);
        EXPECT_EQ(height, 64u);
    }

    TEST_F(WicDecoding, ReportsMissingThumbnail)
    {
        Open(L"orientation-1.heic");

        wil::com_ptr<IWICBitmapSource> thumbnail;
        EXPECT_EQ(frame_->GetThumbnail(&thumbnail), WINCODEC_ERR_CODECNOTHUMBNAIL);
        EXPECT_EQ(decoder_->GetThumbnail(&thumbnail), WINCODEC_ERR_CODECNOTHUMBNAIL);
    }

    TEST_F(WicDecoding, Delivers10BitPicturesAs64bppRgb)
    {
        Open(L"10bit.heic");

        WICPixelFormatGUID format{};
        ASSERT_HRESULT_SUCCEEDED(frame_->GetPixelFormat(&format));
        EXPECT_EQ(format, GUID_WICPixelFormat64bppRGB);
        std::vector<uint8_t> pixels(96 * 8 * 64);
        ASSERT_HRESULT_SUCCEEDED(frame_->CopyPixels(nullptr, 96 * 8, static_cast<UINT>(pixels.size()), pixels.data()));
        const auto* red = reinterpret_cast<const uint16_t*>(pixels.data() + 16 * 96 * 8 + 24 * 8);
        EXPECT_NEAR(red[0], 0xDC * 257, 600);
        EXPECT_NEAR(red[1], 0x28 * 257, 600);

        // Scaled copies can also be delivered as 32bppBGR, which thumbnail callers ask for.
        const auto transform = frame_.query<IWICBitmapSourceTransform>();
        WICPixelFormatGUID bgr = GUID_WICPixelFormat32bppBGR;
        ASSERT_HRESULT_SUCCEEDED(transform->GetClosestPixelFormat(&bgr));
        EXPECT_EQ(bgr, GUID_WICPixelFormat32bppBGR);
        std::vector<uint8_t> scaled(48 * 4 * 32);
        ASSERT_HRESULT_SUCCEEDED(transform->CopyPixels(nullptr, 48, 32, &bgr, WICBitmapTransformRotate0, 48 * 4,
                                                       static_cast<UINT>(scaled.size()), scaled.data()));
        ExpectQuadrants(scaled.data(), 48 * 4, 48, 32);
        WICPixelFormatGUID rgba = GUID_WICPixelFormat32bppBGRA;
        EXPECT_HRESULT_SUCCEEDED(transform->GetClosestPixelFormat(&rgba));
        EXPECT_EQ(rgba, GUID_WICPixelFormat64bppRGB) << "no alpha to offer";
    }

    TEST_F(WicDecoding, DeliversAlphaAs32bppBgra)
    {
        Open(L"alpha.heic");

        WICPixelFormatGUID format{};
        ASSERT_HRESULT_SUCCEEDED(frame_->GetPixelFormat(&format));
        EXPECT_EQ(format, GUID_WICPixelFormat32bppBGRA);
        const auto pixels = CopyAll();
        EXPECT_EQ(pixels[48 * 96 * 4 + 72 * 4 + 3], 0);
    }

    TEST_F(WicDecoding, OffersFurtherPicturesAsFrames)
    {
        Open(L"multi.heic");

        UINT count = 0;
        ASSERT_HRESULT_SUCCEEDED(decoder_->GetFrameCount(&count));
        EXPECT_EQ(count, 2u);
        wil::com_ptr<IWICBitmapFrameDecode> second;
        ASSERT_HRESULT_SUCCEEDED(decoder_->GetFrame(1, &second));
        UINT width = 0;
        UINT height = 0;
        ASSERT_HRESULT_SUCCEEDED(second->GetSize(&width, &height));
        EXPECT_EQ(width, 48u);
        EXPECT_EQ(height, 32u);
        wil::com_ptr<IWICBitmapFrameDecode> missing;
        EXPECT_EQ(decoder_->GetFrame(2, &missing), WINCODEC_ERR_FRAMEMISSING);
    }
    TEST_F(WicDecoding, RejectsSecondInitializeAndMissingFrames)
    {
        Open(L"orientation-1.heic");

        EXPECT_EQ(decoder_->Initialize(TestFileStream(L"orientation-1.heic").get(), WICDecodeMetadataCacheOnDemand),
                  WINCODEC_ERR_WRONGSTATE);
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        EXPECT_EQ(decoder_->GetFrame(1, &frame), WINCODEC_ERR_FRAMEMISSING);
        wil::com_ptr<IWICBitmapSource> thumbnail;
        EXPECT_EQ(frame_->GetThumbnail(&thumbnail), WINCODEC_ERR_CODECNOTHUMBNAIL);
    }

    TEST_F(WicCodec, UninitializedDecoderHasNoFrames)
    {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));

        UINT frames = 1;
        EXPECT_EQ(decoder->GetFrameCount(&frames), WINCODEC_ERR_NOTINITIALIZED);
        EXPECT_EQ(frames, 0u);
        wil::com_ptr<IWICBitmapFrameDecode> frame;
        EXPECT_EQ(decoder->GetFrame(0, &frame), WINCODEC_ERR_NOTINITIALIZED);
    }

    TEST_F(WicCodec, QueryCapabilityAcceptsHevcHeifAndKeepsStreamPosition)
    {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));

        const auto stream = StreamOf(ReadTestFile(L"grid.heic"), 100);
        DWORD capability = 0;
        ASSERT_HRESULT_SUCCEEDED(decoder->QueryCapability(stream.get(), &capability));
        EXPECT_EQ(capability, DWORD{WICBitmapDecoderCapabilityCanDecodeAllImages |
                                    WICBitmapDecoderCapabilityCanDecodeSomeImages |
                                    WICBitmapDecoderCapabilityCanEnumerateMetadata |
                                    WICBitmapDecoderCapabilityCanDecodeThumbnail});
        ULARGE_INTEGER position{};
        ASSERT_HRESULT_SUCCEEDED(stream->Seek({}, STREAM_SEEK_CUR, &position));
        EXPECT_EQ(position.QuadPart, 100u);
    }

    TEST_F(WicCodec, DeclinesOtherFormats)
    {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));

        DWORD capability = ~0u;
        ASSERT_HRESULT_SUCCEEDED(decoder->QueryCapability(TestFileStream(L"not-hevc.avif").get(), &capability));
        EXPECT_EQ(capability, 0u);
        EXPECT_EQ(decoder->Initialize(TestFileStream(L"not-hevc.avif").get(), WICDecodeMetadataCacheOnDemand),
                  WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
    }

    TEST_F(WicCodec, ReportsCorruptFilesAsBadImage)
    {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));
        auto data = ReadTestFile(L"grid.heic");
        data.resize(200);

        EXPECT_EQ(decoder->Initialize(StreamOf(data).get(), WICDecodeMetadataCacheOnDemand), WINCODEC_ERR_BADIMAGE);
    }

    // The stand-in for Photo Viewer's handler, which Explorer's rotate commands run.
    TEST_F(WicCodec, ExplorerRotateTurnsHeifFilesWithoutReencoding)
    {
        const std::wstring server = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + parity::kPhotoViewerRotateClsid +
                                    L"\\InprocServer32";
        if (RegGetValueW(HKEY_LOCAL_MACHINE, server.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) !=
            ERROR_SUCCESS)
        {
            GTEST_SKIP() << "Windows Photo Viewer's rotate handler is not available";
        }

        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / (L"parity-rotate-" + std::to_wstring(GetCurrentProcessId()) + L".heic");
        std::filesystem::copy_file(TestDataPath(L"orientation-1.heic"), path,
                                   std::filesystem::copy_options::overwrite_existing);
        const auto remove = wil::scope_exit([&path] { std::filesystem::remove(path); });
        const auto size = [this, &path] {
            wil::com_ptr<IStream> stream;
            std::pair<UINT, UINT> result{};
            wil::com_ptr<IWICBitmapDecoder> decoder;
            wil::com_ptr<IWICBitmapFrameDecode> frame;
            if (SUCCEEDED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr,
                                                 &stream)) &&
                SUCCEEDED(codec_.CreateDecoder(&decoder)) &&
                SUCCEEDED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand)) &&
                SUCCEEDED(decoder->GetFrame(0, &frame)))
            {
                (void)frame->GetSize(&result.first, &result.second);
            }
            return result;
        };
        const auto before = size();
        ASSERT_NE(before.first, before.second);

        wil::unique_cotaskmem_ptr<ITEMIDLIST> id;
        ASSERT_HRESULT_SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, wil::out_param(id), 0, nullptr));
        wil::com_ptr<IShellItemArray> items;
        PCIDLIST_ABSOLUTE ids[] = {id.get()};
        ASSERT_HRESULT_SUCCEEDED(SHCreateShellItemArrayFromIDLists(1, ids, &items));
        wil::com_ptr<IDataObject> data;
        ASSERT_HRESULT_SUCCEEDED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)));

        wil::com_ptr<IClassFactory> factory;
        ASSERT_HRESULT_SUCCEEDED(codec_.Get<DllGetClassObjectFn>("DllGetClassObject")(
            parity::CLSID_PhotoViewerRotate, IID_PPV_ARGS(&factory)));
        wil::com_ptr<IShellExtInit> init;
        ASSERT_HRESULT_SUCCEEDED(factory->CreateInstance(nullptr, IID_PPV_ARGS(&init)));
        EXPECT_EQ(codec_.Get<DllFunctionFn>("DllCanUnloadNow")(), S_FALSE);
        ASSERT_HRESULT_SUCCEEDED(init->Initialize(nullptr, data.get(), nullptr));
        const auto menu = init.query<IContextMenu>();
        CMINVOKECOMMANDINFO command{sizeof(command)};
        command.lpVerb = "rotate90";
        ASSERT_HRESULT_SUCCEEDED(menu->InvokeCommand(&command));

        // ParityRotate.exe runs on its own.
        const std::pair<UINT, UINT> turned{before.second, before.first};
        for (int i = 0; i < 100 && size() != turned; ++i)
        {
            Sleep(100);
        }
        EXPECT_EQ(size(), turned);
    }

    // Redirects HKEY_LOCAL_MACHINE to a scratch key under HKEY_CURRENT_USER for the lifetime of the
    // fixture, so registration can be tested without administrator rights or side effects.
    class WicCodecRegistration : public WicCodec
    {
    protected:
        static constexpr wchar_t kOtherDecoder[] = L"{11111111-2222-3333-4444-555555555555}";

        void SetUp() override
        {
            WicCodec::SetUp();
            scratchPath_ = L"Software\\ParityHevcExtensionTests\\" + std::to_wstring(GetCurrentProcessId());
            RegDeleteTreeW(HKEY_CURRENT_USER, scratchPath_.c_str());
            scratch_ = wil::reg::create_unique_key(HKEY_CURRENT_USER, scratchPath_.c_str(),
                                                   wil::reg::key_access::readwrite);
            ASSERT_EQ(RegOverridePredefKey(HKEY_LOCAL_MACHINE, scratch_.get()), ERROR_SUCCESS);
        }

        void TearDown() override
        {
            RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
            scratch_.reset();
            RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ParityHevcExtensionTests");
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\ParityHevcExtensionTests");
        }

        HRESULT Register() const
        {
            return codec_.Get<DllFunctionFn>("DllRegisterServer")();
        }

        HRESULT Unregister() const
        {
            return codec_.Get<DllFunctionFn>("DllUnregisterServer")();
        }

        bool KeyExists(const std::wstring& path) const
        {
            wil::unique_hkey key;
            return RegOpenKeyExW(scratch_.get(), path.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS;
        }

        std::optional<std::wstring> String(const std::wstring& path, const wchar_t* name) const
        {
            return wil::reg::try_get_value_string(scratch_.get(), path.c_str(), name);
        }

        std::optional<DWORD> Dword(const std::wstring& path, const wchar_t* name) const
        {
            return wil::reg::try_get_value_dword(scratch_.get(), path.c_str(), name);
        }

        std::vector<BYTE> Binary(const std::wstring& path, const wchar_t* name) const
        {
            return wil::reg::get_value_binary(scratch_.get(), path.c_str(), name, REG_BINARY);
        }

        static std::wstring DecoderKey()
        {
            return std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + parity::wic::kDecoderClsid;
        }

        static std::wstring CategoryInstances()
        {
            return L"SOFTWARE\\Classes\\CLSID\\{7ED96837-96F0-4812-B211-F13C24117ED3}\\Instance";
        }

        std::wstring scratchPath_;
        wil::unique_hkey scratch_;
    };

    TEST_F(WicCodecRegistration, RegistersComServerAndWicDecoder)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());

        const auto server = DecoderKey() + L"\\InprocServer32";
        EXPECT_EQ(String(server, nullptr), CodecPath().wstring());
        EXPECT_EQ(String(server, L"ThreadingModel"), L"Both");

        EXPECT_EQ(String(DecoderKey(), L"FriendlyName"), parity::wic::kDecoderFriendlyName);
        EXPECT_EQ(String(DecoderKey(), L"ContainerFormat"), L"{E1E62521-6787-405B-A339-500715B5763F}");
        EXPECT_EQ(String(DecoderKey(), L"Vendor"), parity::wic::kVendorGuid);
        EXPECT_EQ(String(DecoderKey(), L"FileExtensions"), L".heic,.heif,.hif");
        EXPECT_TRUE(KeyExists(DecoderKey() + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90E}"));
        EXPECT_TRUE(KeyExists(DecoderKey() + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90F}"));
        EXPECT_TRUE(KeyExists(DecoderKey() + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC916}"));

        const auto instance = CategoryInstances() + L"\\" + parity::wic::kDecoderClsid;
        EXPECT_EQ(String(instance, L"CLSID"), parity::wic::kDecoderClsid);
        EXPECT_EQ(String(instance, L"FriendlyName"), parity::wic::kDecoderFriendlyName);
    }

    TEST_F(WicCodecRegistration, RegistersPatternForEachHeifBrand)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());

        std::vector<std::string> brands;
        for (int index = 0; KeyExists(DecoderKey() + L"\\Patterns\\" + std::to_wstring(index)); ++index)
        {
            const auto pattern = DecoderKey() + L"\\Patterns\\" + std::to_wstring(index);
            EXPECT_EQ(Dword(pattern, L"Position"), 4u);
            EXPECT_EQ(Dword(pattern, L"Length"), 8u);
            EXPECT_EQ(Dword(pattern, L"EndOfStream"), 0u);
            EXPECT_EQ(Binary(pattern, L"Mask"), std::vector<BYTE>(8, 0xFF));

            const auto bytes = Binary(pattern, L"Pattern");
            ASSERT_EQ(bytes.size(), 8u);
            EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 4), "ftyp");
            brands.emplace_back(bytes.begin() + 4, bytes.end());
        }

        const std::vector<std::string> expected{"heic", "heix", "heim", "heis", "hevc",
                                                "hevx", "hevm", "hevs", "mif1", "msf1"};
        EXPECT_EQ(brands, expected);
    }

    TEST_F(WicCodecRegistration, UnregisterRemovesOnlyOwnEntries)
    {
        wil::reg::create_unique_key(scratch_.get(), (CategoryInstances() + L"\\" + kOtherDecoder).c_str());
        ASSERT_HRESULT_SUCCEEDED(Register());

        ASSERT_HRESULT_SUCCEEDED(Unregister());

        EXPECT_FALSE(KeyExists(DecoderKey()));
        EXPECT_FALSE(KeyExists(CategoryInstances() + L"\\" + parity::wic::kDecoderClsid));
        EXPECT_TRUE(KeyExists(CategoryInstances() + L"\\" + kOtherDecoder));
    }

    TEST_F(WicCodecRegistration, UnregisterSucceedsWhenNotRegistered)
    {
        EXPECT_HRESULT_SUCCEEDED(Unregister());
        EXPECT_HRESULT_SUCCEEDED(Unregister());
    }

    TEST_F(WicCodecRegistration, RegisterIsRepeatable)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());
        ASSERT_HRESULT_SUCCEEDED(Register());

        EXPECT_EQ(String(DecoderKey() + L"\\InprocServer32", nullptr), CodecPath().wstring());
    }

    constexpr wchar_t kThumbnailProvider[] = L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}";
    constexpr wchar_t kPropertyHandler[] = L"{a38b883c-1682-497e-97b0-0a3a9e801682}";
    constexpr wchar_t kUninstalledHandler[] = L"{86E29874-F020-44C8-9E45-D360CC872BBC}";

    std::wstring ThumbnailKey(const wchar_t* extension)
    {
        return std::wstring(L"SOFTWARE\\Classes\\SystemFileAssociations\\") + extension +
               L"\\ShellEx\\{e357fccd-a995-4576-b01f-234630154e96}";
    }

    std::wstring PropertyKey(const wchar_t* extension)
    {
        return std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers\\") +
               extension;
    }

    TEST_F(WicCodecRegistration, RegistersWindowsPhotoHandlersWhereNoneExist)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());

        for (const auto* extension : {L".heic", L".heif", L".hif"})
        {
            EXPECT_EQ(String(ThumbnailKey(extension), nullptr), kThumbnailProvider) << extension;
            EXPECT_EQ(String(PropertyKey(extension), nullptr), kPropertyHandler) << extension;
            EXPECT_EQ(String(std::wstring(L"SOFTWARE\\Classes\\") + extension, L"PerceivedType"), L"image");
        }

        ASSERT_HRESULT_SUCCEEDED(Unregister());

        EXPECT_FALSE(KeyExists(ThumbnailKey(L".heic")));
        EXPECT_FALSE(KeyExists(PropertyKey(L".heif")));
        EXPECT_FALSE(KeyExists(L"SOFTWARE\\Classes\\.hif"));
        EXPECT_FALSE(KeyExists(L"SOFTWARE\\Parity"));
    }

    TEST_F(WicCodecRegistration, ReplacesHandlerOfUninstalledProductAndRestoresIt)
    {
        wil::reg::set_value_string(scratch_.get(), PropertyKey(L".heif").c_str(), nullptr, kUninstalledHandler);

        ASSERT_HRESULT_SUCCEEDED(Register());
        ASSERT_HRESULT_SUCCEEDED(Register());
        EXPECT_EQ(String(PropertyKey(L".heif"), nullptr), kPropertyHandler);

        ASSERT_HRESULT_SUCCEEDED(Unregister());
        EXPECT_EQ(String(PropertyKey(L".heif"), nullptr), kUninstalledHandler);
        EXPECT_FALSE(KeyExists(L"SOFTWARE\\Parity"));
    }

    TEST_F(WicCodecRegistration, KeepsWorkingHandlersOfOtherProducts)
    {
        wil::reg::set_value_string(scratch_.get(),
                                   (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kOtherDecoder + L"\\InprocServer32").c_str(),
                                   nullptr, L"C:\\other.dll");
        wil::reg::set_value_string(scratch_.get(), PropertyKey(L".heic").c_str(), nullptr, kOtherDecoder);
        wil::reg::set_value_string(scratch_.get(), L"SOFTWARE\\Classes\\.heic", L"PerceivedType", L"picture");

        ASSERT_HRESULT_SUCCEEDED(Register());
        EXPECT_EQ(String(PropertyKey(L".heic"), nullptr), kOtherDecoder);
        EXPECT_EQ(String(L"SOFTWARE\\Classes\\.heic", L"PerceivedType"), L"picture");

        ASSERT_HRESULT_SUCCEEDED(Unregister());
        EXPECT_EQ(String(PropertyKey(L".heic"), nullptr), kOtherDecoder);
        EXPECT_EQ(String(L"SOFTWARE\\Classes\\.heic", L"PerceivedType"), L"picture");
    }

    TEST_F(WicCodecRegistration, LeavesValuesChangedAfterRegistration)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());
        wil::reg::set_value_string(scratch_.get(), PropertyKey(L".hif").c_str(), nullptr, kOtherDecoder);

        ASSERT_HRESULT_SUCCEEDED(Unregister());

        EXPECT_EQ(String(PropertyKey(L".hif"), nullptr), kOtherDecoder);
    }
}
