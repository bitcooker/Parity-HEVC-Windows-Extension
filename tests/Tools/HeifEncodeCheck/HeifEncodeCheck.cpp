// HeifEncodeCheck: saves pictures as HEIC through Windows' HEIF encoder, the way Photos, Paint and Photo
// Viewer do, then decodes the result with libheif and compares it with the source.
//
//   HeifEncodeCheck [--hook ParityHevc.dll] [--quality 0..1] [--out folder] picture...
//
// --hook hands Windows' HEIF encoder the HEVC encoder of the given ParityHevc.dll instead of the
// installed ones, without installing anything: it registers the class for the current user for the
// duration of the run and answers the encoder's MFTEnumEx query itself.

#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "Common/HeifFile.h"
#include "Common/Picture.h"

using Microsoft::WRL::ComPtr;

namespace
{
    // {7779CDE9-0ADE-409E-84D4-3FBE599EFE46}, ParityHevc.dll's encoder.
    constexpr CLSID kEncoderClsid = {0x7779cde9, 0x0ade, 0x409e, {0x84, 0xd4, 0x3f, 0xbe, 0x59, 0x9e, 0xfe, 0x46}};
    constexpr wchar_t kEncoderClassKey[] = L"Software\\Classes\\CLSID\\{7779CDE9-0ADE-409E-84D4-3FBE599EFE46}";

    std::string GuidText(const GUID& guid)
    {
        char text[40];
        snprintf(text, sizeof(text), "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", guid.Data1, guid.Data2,
                 guid.Data3, guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4],
                 guid.Data4[5], guid.Data4[6], guid.Data4[7]);
        return text;
    }

    void Check(HRESULT hr, const char* what)
    {
        if (FAILED(hr))
        {
            char text[128];
            snprintf(text, sizeof(text), "%s failed with 0x%08lX", what, static_cast<unsigned long>(hr));
            throw std::runtime_error(text);
        }
    }

    // 'HVCF', the other subtype Windows' HEIF encoder asks for.
    constexpr GUID kHvcf = {0x46435648, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

    using EnumEx = HRESULT(WINAPI*)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*,
                                    IMFActivate***, UINT32*);
    uint8_t* g_target = nullptr;
    uint8_t g_original[12] = {};
    uint8_t g_jump[12] = {};

    void Patch(const uint8_t* bytes)
    {
        DWORD old = 0;
        VirtualProtect(g_target, 12, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy(g_target, bytes, 12);
        VirtualProtect(g_target, 12, old, &old);
        FlushInstructionCache(GetCurrentProcess(), g_target, 12);
    }

    HRESULT WINAPI HookedEnumEx(GUID category, UINT32 flags, const MFT_REGISTER_TYPE_INFO* input,
                                const MFT_REGISTER_TYPE_INFO* output, IMFActivate*** activates, UINT32* count)
    {
        const bool hevcEncoder = category == MFT_CATEGORY_VIDEO_ENCODER && output != nullptr &&
                                 (output->guidSubtype == MFVideoFormat_HEVC || output->guidSubtype == kHvcf);
        if (!hevcEncoder)
        {
            // Everything else, such as WIC looking for packaged codecs, goes to the real MFTEnumEx.
            Patch(g_original);
            const HRESULT result =
                reinterpret_cast<EnumEx>(g_target)(category, flags, input, output, activates, count);
            Patch(g_jump);
            return result;
        }
        printf("  hooked MFTEnumEx(video encoder, flags 0x%X, out %s)\n", flags,
               GuidText(output->guidSubtype).c_str());
        *activates = nullptr;
        *count = 0;
        ComPtr<IMFActivate> activate;
        const HRESULT hr = MFCreateTransformActivate(&activate);
        if (FAILED(hr))
        {
            return hr;
        }
        activate->SetGUID(MFT_TRANSFORM_CLSID_Attribute, kEncoderClsid);
        activate->SetString(MFT_FRIENDLY_NAME_Attribute, L"Parity HEVC Video Encoder (hooked)");
        // What the real MFTEnumEx puts on its results, from the registration.
        const MFT_REGISTER_TYPE_INFO inputs[] = {{MFMediaType_Video, MFVideoFormat_NV12},
                                                 {MFMediaType_Video, MFVideoFormat_I420},
                                                 {MFMediaType_Video, MFVideoFormat_IYUV},
                                                 {MFMediaType_Video, MFVideoFormat_YV12}};
        const MFT_REGISTER_TYPE_INFO outputs[] = {{MFMediaType_Video, MFVideoFormat_HEVC}, {MFMediaType_Video, kHvcf}};
        activate->SetBlob(MFT_INPUT_TYPES_Attributes, reinterpret_cast<const UINT8*>(inputs), sizeof(inputs));
        activate->SetBlob(MFT_OUTPUT_TYPES_Attributes, reinterpret_cast<const UINT8*>(outputs), sizeof(outputs));
        activate->SetUINT32(MF_TRANSFORM_FLAGS_Attribute, MFT_ENUM_FLAG_SYNCMFT);
        activate->SetGUID(MF_TRANSFORM_CATEGORY_Attribute, MFT_CATEGORY_VIDEO_ENCODER);
        auto* array = static_cast<IMFActivate**>(CoTaskMemAlloc(sizeof(IMFActivate*)));
        if (array == nullptr)
        {
            return E_OUTOFMEMORY;
        }
        array[0] = activate.Detach();
        *activates = array;
        *count = 1;
        return S_OK;
    }

    // Points mfplat's MFTEnumEx at HookedEnumEx and registers the encoder class for the current user.
    void InstallHook(const std::wstring& dll)
    {
        const std::wstring server = std::wstring(kEncoderClassKey) + L"\\InprocServer32";
        Check(HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER, server.c_str(), nullptr, REG_SZ, dll.c_str(),
                                                 static_cast<DWORD>((dll.size() + 1) * sizeof(wchar_t)))),
              "registering the encoder class");
        Check(HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER, server.c_str(), L"ThreadingModel", REG_SZ,
                                                 L"Both", sizeof(L"Both"))),
              "registering the encoder class");

        g_target = reinterpret_cast<uint8_t*>(GetProcAddress(LoadLibraryW(L"mfplat.dll"), "MFTEnumEx"));
        if (g_target == nullptr)
        {
            throw std::runtime_error("MFTEnumEx not found");
        }
        std::memcpy(g_original, g_target, sizeof(g_original));
        g_jump[0] = 0x48; // mov rax, HookedEnumEx; jmp rax
        g_jump[1] = 0xB8;
        const auto address = reinterpret_cast<uint64_t>(&HookedEnumEx);
        std::memcpy(g_jump + 2, &address, 8);
        g_jump[10] = 0xFF;
        g_jump[11] = 0xE0;
        Patch(g_jump);
    }

    struct Bitmap
    {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> bgra;
    };

    Bitmap DecodeWithWic(IWICImagingFactory* factory, const std::wstring& path)
    {
        ComPtr<IWICBitmapDecoder> decoder;
        Check(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                 &decoder),
              "opening the source");
        ComPtr<IWICBitmapFrameDecode> frame;
        Check(decoder->GetFrame(0, &frame), "reading the source");
        ComPtr<IWICFormatConverter> converter;
        Check(factory->CreateFormatConverter(&converter), "CreateFormatConverter");
        Check(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom),
              "converting the source");
        Bitmap result;
        Check(converter->GetSize(&result.width, &result.height), "GetSize");
        result.bgra.resize(size_t{result.width} * result.height * 4);
        Check(converter->CopyPixels(nullptr, result.width * 4, static_cast<UINT>(result.bgra.size()),
                                    result.bgra.data()),
              "decoding the source");
        return result;
    }

    // Writes 'source' as HEIC to 'path' through WIC's HEIF encoder; returns the time it took.
    double EncodeWithWic(IWICImagingFactory* factory, const Bitmap& source, const std::wstring& path, float quality)
    {
        ComPtr<IWICBitmap> bitmap;
        Check(factory->CreateBitmapFromMemory(source.width, source.height, GUID_WICPixelFormat32bppBGRA,
                                              source.width * 4, static_cast<UINT>(source.bgra.size()),
                                              const_cast<BYTE*>(source.bgra.data()), &bitmap),
              "CreateBitmapFromMemory");
        ComPtr<IStream> stream;
        Check(SHCreateStreamOnFileEx(path.c_str(), STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE,
                                     FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream),
              "creating the output file");
        const auto start = std::chrono::steady_clock::now();
        ComPtr<IWICBitmapEncoder> encoder;
        Check(factory->CreateEncoder(GUID_ContainerFormatHeif, nullptr, &encoder), "CreateEncoder(HEIF)");
        Check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "IWICBitmapEncoder::Initialize");
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> options;
        Check(encoder->CreateNewFrame(&frame, &options), "CreateNewFrame");
        if (quality >= 0)
        {
            PROPBAG2 name = {};
            name.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_R4;
            value.fltVal = quality;
            Check(options->Write(1, &name, &value), "setting ImageQuality");
        }
        Check(frame->Initialize(options.Get()), "IWICBitmapFrameEncode::Initialize");
        Check(frame->SetSize(source.width, source.height), "SetSize");
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        Check(frame->SetPixelFormat(&format), "SetPixelFormat");
        Check(frame->WriteSource(bitmap.Get(), nullptr), "WriteSource");
        Check(frame->Commit(), "frame Commit");
        Check(encoder->Commit(), "encoder Commit");
        const auto end = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(end - start).count();
    }

    // PSNR over B, G and R.
    double Psnr(const Bitmap& a, const parity::heif::Picture& b)
    {
        double sum = 0;
        for (uint32_t y = 0; y < a.height; ++y)
        {
            const uint8_t* rowA = a.bgra.data() + size_t{y} * a.width * 4;
            const uint8_t* rowB = b.pixels.data() + y * b.stride;
            for (uint32_t x = 0; x < a.width * 4; ++x)
            {
                if (x % 4 == 3)
                {
                    continue;
                }
                const double difference = static_cast<double>(rowA[x]) - static_cast<double>(rowB[x]);
                sum += difference * difference;
            }
        }
        const double mse = sum / (static_cast<double>(a.width) * a.height * 3);
        return mse == 0 ? 99.0 : 10 * std::log10(255.0 * 255.0 / mse);
    }
}

int wmain(int argc, wchar_t** argv)
{
    std::wstring hook;
    std::wstring outFolder;
    float quality = -1;
    std::vector<std::wstring> files;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring argument = argv[i];
        if (argument == L"--hook" && i + 1 < argc)
        {
            hook = std::filesystem::absolute(argv[++i]).wstring();
        }
        else if (argument == L"--quality" && i + 1 < argc)
        {
            quality = std::stof(argv[++i]);
        }
        else if (argument == L"--out" && i + 1 < argc)
        {
            outFolder = argv[++i];
        }
        else
        {
            files.push_back(argument);
        }
    }
    if (files.empty())
    {
        fprintf(stderr,
                "usage: HeifEncodeCheck [--hook ParityHevc.dll] [--quality 0..1] [--out folder] picture...\n");
        return 2;
    }
    if (outFolder.empty())
    {
        outFolder = (std::filesystem::temp_directory_path() / L"HeifEncodeCheck").wstring();
    }
    std::filesystem::create_directories(outFolder);

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);
    int failures = 0;
    try
    {
        if (!hook.empty())
        {
            InstallHook(hook);
        }
        ComPtr<IWICImagingFactory> factory;
        Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
              "creating the WIC factory");
        for (const std::wstring& file : files)
        {
            printf("%ls\n", file.c_str());
            try
            {
                const Bitmap source = DecodeWithWic(factory.Get(), file);
                const std::wstring output =
                    (std::filesystem::path(outFolder) / std::filesystem::path(file).stem()).wstring() + L".heic";
                const double milliseconds = EncodeWithWic(factory.Get(), source, output, quality);
                const auto size = std::filesystem::file_size(output);
                printf("  saved %ux%u in %.0f ms, %llu bytes (%.2f bits per pixel)\n", source.width, source.height,
                       milliseconds, static_cast<unsigned long long>(size),
                       size * 8.0 / (static_cast<double>(source.width) * source.height));
                if (size == 0)
                {
                    throw std::runtime_error("the encoder wrote an empty file");
                }

                ComPtr<IStream> stream;
                Check(SHCreateStreamOnFileEx(output.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr,
                                             &stream),
                      "opening the output");
                auto heif = parity::heif::HeifFile::Open(stream.Get(), {}, parity::heif::HevcDecoder::Software);
                const auto decoded =
                    parity::heif::ConvertLayout(*heif->Primary()->Decode(), parity::heif::PixelLayout::Bgra8);
                if (decoded.width != source.width || decoded.height != source.height)
                {
                    throw std::runtime_error("libheif decodes a different size");
                }
                printf("  libheif decodes it, PSNR %.2f dB\n", Psnr(source, decoded));
                double bias[3] = {};
                double absolute[3] = {};
                for (uint32_t y = 0; y < source.height; ++y)
                {
                    for (uint32_t x = 0; x < source.width; ++x)
                    {
                        for (int k = 0; k < 3; ++k)
                        {
                            const double d = static_cast<double>(decoded.pixels[y * decoded.stride + x * 4 + k]) -
                                             source.bgra[(size_t{y} * source.width + x) * 4 + k];
                            bias[k] += d;
                            absolute[k] += std::abs(d);
                        }
                    }
                }
                const double n = static_cast<double>(source.width) * source.height;
                printf("  mean error B %.2f G %.2f R %.2f, mean absolute B %.2f G %.2f R %.2f\n", bias[0] / n,
                       bias[1] / n, bias[2] / n, absolute[0] / n, absolute[1] / n, absolute[2] / n);
            }
            catch (const std::exception& error)
            {
                printf("  FAILED: %s\n", error.what());
                ++failures;
            }
        }
    }
    catch (const std::exception& error)
    {
        printf("FAILED: %s\n", error.what());
        ++failures;
    }
    if (!hook.empty())
    {
        RegDeleteTreeW(HKEY_CURRENT_USER, kEncoderClassKey);
    }
    return failures == 0 ? 0 : 1;
}
