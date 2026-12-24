// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HostPolicy.h"

#include <windows.h>

#include <wincodec.h>
#include <wrl/client.h>

#include <optional>
#include <string>
#include <vector>

#include <wil/resource.h>

#include "Common/Tracing.h"

namespace parity::wic
{
    namespace
    {
        // {E9A4A80A-44FE-4DE4-8971-7150B10A5199}, the decoder of Microsoft's HEIF Image Extension.
        constexpr CLSID kMicrosoftHeifDecoder = {
            0xe9a4a80a, 0x44fe, 0x4de4, {0x89, 0x71, 0x71, 0x50, 0xb1, 0x0a, 0x51, 0x99}};

        // The configured program names, or nothing when neither hive has the value.
        std::optional<std::vector<std::wstring>> ConfiguredApps()
        {
            constexpr wchar_t kKey[] = L"Software\\Parity\\HEVC Extension";
            for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE})
            {
                DWORD size = 0;
                if (RegGetValueW(root, kKey, L"MicrosoftDecoderApps", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) !=
                    ERROR_SUCCESS)
                {
                    continue;
                }
                std::vector<wchar_t> text(size / sizeof(wchar_t) + 2, L'\0');
                if (RegGetValueW(root, kKey, L"MicrosoftDecoderApps", RRF_RT_REG_MULTI_SZ, nullptr, text.data(),
                                 &size) != ERROR_SUCCESS)
                {
                    continue;
                }
                std::vector<std::wstring> apps;
                for (const wchar_t* item = text.data(); *item != L'\0'; item += wcslen(item) + 1)
                {
                    apps.emplace_back(item);
                }
                return apps;
            }
            return std::nullopt;
        }

        bool IsMicrosoftDecoderInstalled()
        {
            Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
            Microsoft::WRL::ComPtr<IWICComponentInfo> info;
            return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                              IID_PPV_ARGS(&factory))) &&
                   SUCCEEDED(factory->CreateComponentInfo(kMicrosoftHeifDecoder, &info));
        }

        bool Decide()
        {
            wchar_t path[MAX_PATH] = {};
            if (GetModuleFileNameW(nullptr, path, MAX_PATH) == 0)
            {
                return false;
            }
            const wchar_t* host = wcsrchr(path, L'\\') != nullptr ? wcsrchr(path, L'\\') + 1 : path;
            const auto apps = ConfiguredApps().value_or(std::vector<std::wstring>{L"Photos.exe"});
            bool listed = false;
            for (const std::wstring& app : apps)
            {
                listed = listed || _wcsicmp(app.c_str(), host) == 0;
            }
            // Without Microsoft's decoder the program would have no HEIC decoder at all.
            const bool defer = listed && IsMicrosoftDecoderInstalled();
            if (listed)
            {
                TraceLoggingWrite(g_parityProvider, "DecoderDeferredToMicrosoft", TraceLoggingWideString(host, "Host"),
                                  TraceLoggingBool(defer, "Deferred"));
            }
            return defer;
        }
    }

    bool DefersToMicrosoftDecoder() noexcept
    try
    {
        static const bool defer = Decide();
        return defer;
    }
    catch (...)
    {
        return false;
    }
}
