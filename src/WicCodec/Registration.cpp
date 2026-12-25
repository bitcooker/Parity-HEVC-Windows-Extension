// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Registration.h"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>

#include <wincodec.h>
#include <wil/resource.h>
#include <wil/result.h>

#include "Guids.h"
#include "Common/Version.h"

namespace parity::wic
{
    namespace
    {
        constexpr wchar_t kClassesRoot[] = L"SOFTWARE\\Classes\\CLSID\\";
        constexpr wchar_t kDecoderCategory[] = L"{7ED96837-96F0-4812-B211-F13C24117ED3}";
        constexpr wchar_t kContainerFormatHeif[] = L"{E1E62521-6787-405B-A339-500715B5763F}";
        // Pixel formats the decoder produces (see HeifFrame).
        constexpr std::array kPixelFormats{
            L"{6FDDC324-4E03-4BFE-B185-3D77768DC90E}", // GUID_WICPixelFormat32bppBGR
            L"{6FDDC324-4E03-4BFE-B185-3D77768DC90F}", // GUID_WICPixelFormat32bppBGRA
            L"{6FDDC324-4E03-4BFE-B185-3D77768DC910}", // GUID_WICPixelFormat32bppPBGRA
            L"{A1182111-186D-4D42-BC6A-9C8303A8DFF9}", // GUID_WICPixelFormat64bppRGB
            L"{6FDDC324-4E03-4BFE-B185-3D77768DC916}", // GUID_WICPixelFormat64bppRGBA
            L"{6FDDC324-4E03-4BFE-B185-3D77768DC917}", // GUID_WICPixelFormat64bppPRGBA
        };

        // Major brands of HEIF files with HEVC pictures (ISO/IEC 23008-12). Each becomes a pattern that
        // matches "ftyp" followed by the brand at offset 4 of the file.
        constexpr std::array<std::string_view, 10> kBrands{
            "heic", "heix", "heim", "heis", "hevc", "hevx", "hevm", "hevs", "mif1", "msf1",
        };

        std::wstring DecoderKeyPath()
        {
            return std::wstring(kClassesRoot) + kDecoderClsid;
        }

        std::wstring CategoryInstanceKeyPath()
        {
            return std::wstring(kClassesRoot) + kDecoderCategory + L"\\Instance\\" + kDecoderClsid;
        }

        wil::unique_hkey CreateKey(HKEY parent, const std::wstring& subKey)
        {
            wil::unique_hkey key;
            THROW_IF_WIN32_ERROR(RegCreateKeyExW(parent, subKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                                 KEY_WRITE, nullptr, &key, nullptr));
            return key;
        }

        void SetString(HKEY key, const wchar_t* name, std::wstring_view value)
        {
            const std::wstring text(value);
            const auto bytes = static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t));
            THROW_IF_WIN32_ERROR(
                RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(text.c_str()), bytes));
        }

        void SetDword(HKEY key, const wchar_t* name, DWORD value)
        {
            THROW_IF_WIN32_ERROR(
                RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value)));
        }

        void SetBinary(HKEY key, const wchar_t* name, std::span<const BYTE> value)
        {
            THROW_IF_WIN32_ERROR(
                RegSetValueExW(key, name, 0, REG_BINARY, value.data(), static_cast<DWORD>(value.size())));
        }

        void DeleteTree(const std::wstring& subKey)
        {
            const LSTATUS status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, subKey.c_str());
            if (status != ERROR_FILE_NOT_FOUND)
            {
                THROW_IF_WIN32_ERROR(status);
            }
        }

        void WriteDecoderKey(const std::wstring& modulePath)
        {
            const auto decoder = CreateKey(HKEY_LOCAL_MACHINE, DecoderKeyPath());
            SetString(decoder.get(), nullptr, kDecoderFriendlyName);
            SetString(decoder.get(), L"FriendlyName", kDecoderFriendlyName);
            SetString(decoder.get(), L"Author", L"Parity");
            SetString(decoder.get(), L"Vendor", kVendorGuid);
            SetString(decoder.get(), L"Version", L"" PARITY_VERSION_TEXT);
            SetString(decoder.get(), L"SpecVersion", L"1.0.0.0");
            SetString(decoder.get(), L"ColorManagementVersion", L"1.0.0.0");
            SetString(decoder.get(), L"ContainerFormat", kContainerFormatHeif);
            SetString(decoder.get(), L"MimeTypes", L"image/heic,image/heif");
            SetString(decoder.get(), L"FileExtensions", L".heic,.heif,.hif");
            SetDword(decoder.get(), L"SupportAnimation", 0);
            SetDword(decoder.get(), L"SupportChromakey", 0);
            SetDword(decoder.get(), L"SupportLossless", 0);
            SetDword(decoder.get(), L"SupportMultiframe", 1);

            const auto server = CreateKey(decoder.get(), L"InprocServer32");
            SetString(server.get(), nullptr, modulePath);
            SetString(server.get(), L"ThreadingModel", L"Both");

            for (const auto* format : kPixelFormats)
            {
                CreateKey(decoder.get(), std::wstring(L"Formats\\") + format);
            }

            constexpr std::array<BYTE, 8> mask{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
            for (size_t index = 0; index < kBrands.size(); ++index)
            {
                std::array<BYTE, 8> pattern{'f', 't', 'y', 'p'};
                std::copy(kBrands[index].begin(), kBrands[index].end(), pattern.begin() + 4);

                const auto patternKey = CreateKey(decoder.get(), L"Patterns\\" + std::to_wstring(index));
                SetDword(patternKey.get(), L"Position", 4);
                SetDword(patternKey.get(), L"Length", static_cast<DWORD>(pattern.size()));
                SetBinary(patternKey.get(), L"Pattern", pattern);
                SetBinary(patternKey.get(), L"Mask", mask);
                SetDword(patternKey.get(), L"EndOfStream", 0);
            }
        }

        void WriteCategoryInstance()
        {
            const auto instance = CreateKey(HKEY_LOCAL_MACHINE, CategoryInstanceKeyPath());
            SetString(instance.get(), L"CLSID", kDecoderClsid);
            SetString(instance.get(), L"FriendlyName", kDecoderFriendlyName);
        }
    }

    HRESULT RegisterDecoder(const std::wstring& modulePath) noexcept
    try
    {
        RETURN_HR_IF(E_INVALIDARG, modulePath.empty());
        try
        {
            DeleteTree(DecoderKeyPath());
            WriteDecoderKey(modulePath);
            WriteCategoryInstance();
        }
        catch (...)
        {
            UnregisterDecoder();
            throw;
        }
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterDecoder() noexcept
    try
    {
        DeleteTree(CategoryInstanceKeyPath());
        DeleteTree(DecoderKeyPath());
        return S_OK;
    }
    CATCH_RETURN();
}
