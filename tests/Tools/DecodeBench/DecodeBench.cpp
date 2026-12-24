// Decodes HEIC files with libde265 and with the GPU, checks that both give the same pixels and
// reports the times. Usage: DecodeBench [--repeat N] file.heic ...

#include <windows.h>

#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "Common/D3d11HevcDecoder.h"
#include "Common/HardwarePlugin.h"
#include "Common/HeifError.h"
#include "Common/HeifFile.h"

using Microsoft::WRL::ComPtr;
using namespace parity::heif;

namespace
{
    struct Run
    {
        double firstMs = 0;
        double bestMs = 1e30;
        std::shared_ptr<const Picture> picture;
        HardwareDecodingStatistics statistics;
    };

    Run Measure(const std::wstring& path, HevcDecoder decoder, int repeat)
    {
        Run run;
        const HardwareDecodingStatistics before = GetHardwareDecodingStatistics();
        for (int i = 0; i < repeat; ++i)
        {
            ComPtr<IStream> stream;
            if (FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr,
                                              &stream)))
            {
                throw Error(ErrorKind::ReadFailed, "cannot open file");
            }
            const auto start = std::chrono::steady_clock::now();
            auto picture = HeifFile::Open(stream.Get(), {}, decoder)->Primary()->Decode();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (i == 0)
            {
                run.firstMs = ms;
                run.picture = std::move(picture);
            }
            run.bestMs = std::min(run.bestMs, ms);
        }
        const HardwareDecodingStatistics after = GetHardwareDecodingStatistics();
        run.statistics.gpuPictures = after.gpuPictures - before.gpuPictures;
        run.statistics.fallbackPictures = after.fallbackPictures - before.fallbackPictures;
        return run;
    }

    // Largest difference of one sample, in the picture's own sample size.
    int MaxDifference(const Picture& a, const Picture& b)
    {
        if (a.width != b.width || a.height != b.height || a.layout != b.layout || a.pixels.size() != b.pixels.size())
        {
            return -1;
        }
        int largest = 0;
        if (IsWide(a.layout))
        {
            const size_t count = a.pixels.size() / 2;
            for (size_t i = 0; i < count; ++i)
            {
                uint16_t x = 0;
                uint16_t y = 0;
                std::memcpy(&x, a.pixels.data() + 2 * i, 2);
                std::memcpy(&y, b.pixels.data() + 2 * i, 2);
                largest = std::max(largest, std::abs(int{x} - int{y}));
            }
        }
        else
        {
            for (size_t i = 0; i < a.pixels.size(); ++i)
            {
                largest = std::max(largest, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
            }
        }
        return largest;
    }
}

int wmain(int argc, wchar_t** argv)
{
    int repeat = 3;
    std::vector<std::wstring> files;
    for (int i = 1; i < argc; ++i)
    {
        if (std::wstring(argv[i]) == L"--repeat" && i + 1 < argc)
        {
            repeat = std::max(1, _wtoi(argv[++i]));
        }
        else
        {
            files.emplace_back(argv[i]);
        }
    }
    if (files.empty())
    {
        std::fwprintf(stderr, L"Usage: DecodeBench [--repeat N] file.heic ...\n");
        return 2;
    }
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wprintf(L"GPU HEVC decoding available: %ls\n", parity::gpu::IsHevcDecodingAvailable() ? L"yes" : L"no");

    int failures = 0;
    for (const std::wstring& file : files)
    {
        try
        {
            const Run software = Measure(file, HevcDecoder::Software, repeat);
            const Run hardware = Measure(file, HevcDecoder::Hardware, repeat);
            const int difference = MaxDifference(*software.picture, *hardware.picture);
            const bool same = difference == 0;
            failures += same ? 0 : 1;
            std::wprintf(L"%ls\n  %ux%u  libde265 %.0f ms (first %.0f)  GPU %.0f ms (first %.0f)  "
                         L"GPU pictures %llu, fallbacks %llu  %ls\n",
                         PathFindFileNameW(file.c_str()), software.picture->width, software.picture->height,
                         software.bestMs, software.firstMs, hardware.bestMs, hardware.firstMs,
                         hardware.statistics.gpuPictures / repeat, hardware.statistics.fallbackPictures / repeat,
                         same ? L"identical" : (L"DIFFERENT, max " + std::to_wstring(difference)).c_str());
        }
        catch (const std::exception& error)
        {
            ++failures;
            std::wprintf(L"%ls\n  failed: %hs\n", PathFindFileNameW(file.c_str()), error.what());
        }
    }
    parity::gpu::ReleaseResources();
    return failures == 0 ? 0 : 1;
}
