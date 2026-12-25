// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Registration.h"

#include <mfapi.h>
#include <mfidl.h>

#include <array>
#include <string_view>
#include <vector>

#include <wil/resource.h>
#include <wil/result.h>

#include "Common/PhotoViewerRotate.h"
#include "Guids.h"

namespace parity::mft
{
    namespace
    {
        constexpr wchar_t kClassKey[] = L"SOFTWARE\\Classes\\CLSID\\{8E3A6C19-4D27-4B5E-9F08-2C71D4A6B953}";
        constexpr wchar_t kPreferredKey[] = L"Software\\Classes\\MediaFoundation\\Transforms\\Preferred";
        constexpr wchar_t kSavedKey[] = L"Software\\Parity\\HEVC Extension\\PreferredReplaced";

        constexpr wchar_t kEncoderClassKey[] = L"SOFTWARE\\Classes\\CLSID\\{7779CDE9-0ADE-409E-84D4-3FBE599EFE46}";
        constexpr wchar_t kPreferredEncoderKey[] =
            L"Software\\Classes\\MediaFoundation\\Transforms\\PreferredByOutputType";
        constexpr wchar_t kSavedEncoderKey[] = L"Software\\Parity\\HEVC Extension\\PreferredByOutputTypeReplaced";

        // The subtypes Microsoft's HEIF decoder enumerates decoders for, and its encoder encoders.
        const std::array<GUID, 2> kPreferredSubtypes{MFVideoFormat_HEVC, MFVideoFormat_HVCF};

        std::wstring GuidText(const GUID& guid)
        {
            wchar_t text[40] = {};
            StringFromGUID2(guid, text, ARRAYSIZE(text));
            return text;
        }

        void SetString(HKEY root, const std::wstring& path, const wchar_t* name, const std::wstring& value)
        {
            THROW_IF_WIN32_ERROR(RegSetKeyValueW(root, path.c_str(), name, REG_SZ, value.c_str(),
                                                 static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))));
        }

        std::wstring GetString(HKEY root, const std::wstring& path, const wchar_t* name)
        {
            wchar_t value[MAX_PATH] = {};
            DWORD size = sizeof(value);
            if (RegGetValueW(root, path.c_str(), name, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS)
            {
                return {};
            }
            return value;
        }

        void DeleteValue(HKEY root, const std::wstring& path, const wchar_t* name)
        {
            (void)RegDeleteKeyValueW(root, path.c_str(), name);
        }

        bool IsParityHeif(const std::wstring& server)
        {
            return _wcsicmp(server.c_str() + (server.find_last_of(L'\\') + 1), L"ParityHeif.dll") == 0;
        }

        // Deletes 'path' and its empty parents up to (not including) 'stop'.
        void DeleteIfEmpty(HKEY root, std::wstring path, const std::wstring& stop)
        {
            while (path.size() > stop.size())
            {
                wil::unique_hkey key;
                if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
                {
                    return;
                }
                DWORD subKeys = 0;
                DWORD values = 0;
                if (RegQueryInfoKeyW(key.get(), nullptr, nullptr, nullptr, &subKeys, nullptr, nullptr, &values,
                                     nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS ||
                    subKeys != 0 || values != 0)
                {
                    return;
                }
                key.reset();
                (void)RegDeleteKeyW(root, path.c_str());
                path.resize(path.find_last_of(L'\\'));
            }
        }

        // MFTUnregister leaves the transform's (empty) entry under its category; removes it too.
        void DeleteCategoryEntry(const GUID& category, const GUID& clsid)
        {
            auto bare = [](const GUID& guid) {
                const std::wstring text = GuidText(guid);
                return text.substr(1, text.size() - 2);
            };
            const std::wstring key = L"SOFTWARE\\Classes\\MediaFoundation\\Transforms\\Categories\\" + bare(category) +
                                     L"\\" + bare(clsid);
            (void)RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
        }

        void RegisterClass(const wchar_t* classKey, const wchar_t* name, const std::wstring& modulePath)
        {
            SetString(HKEY_LOCAL_MACHINE, classKey, nullptr, name);
            const std::wstring server = std::wstring(classKey) + L"\\InprocServer32";
            SetString(HKEY_LOCAL_MACHINE, server, nullptr, modulePath);
            SetString(HKEY_LOCAL_MACHINE, server, L"ThreadingModel", L"Both");
        }

        // Makes 'clsid' the user's preferred transform for the HEVC subtypes under 'preferredKey', saving
        // values of other transforms it replaces under 'savedKey'.
        void SetPreferred(const wchar_t* preferredKey, const wchar_t* savedKey, const wchar_t* clsid)
        {
            for (const GUID& subtype : kPreferredSubtypes)
            {
                const std::wstring name = GuidText(subtype);
                const std::wstring previous = GetString(HKEY_CURRENT_USER, preferredKey, name.c_str());
                if (!previous.empty() && _wcsicmp(previous.c_str(), clsid) != 0)
                {
                    SetString(HKEY_CURRENT_USER, savedKey, name.c_str(), previous);
                }
                SetString(HKEY_CURRENT_USER, preferredKey, name.c_str(), clsid);
            }
        }

        // Undoes SetPreferred where the values still name 'clsid'.
        void RestorePreferred(const wchar_t* preferredKey, const wchar_t* savedKey, const wchar_t* clsid)
        {
            for (const GUID& subtype : kPreferredSubtypes)
            {
                const std::wstring name = GuidText(subtype);
                const std::wstring current = GetString(HKEY_CURRENT_USER, preferredKey, name.c_str());
                if (_wcsicmp(current.c_str(), clsid) == 0)
                {
                    const std::wstring saved = GetString(HKEY_CURRENT_USER, savedKey, name.c_str());
                    if (saved.empty())
                    {
                        DeleteValue(HKEY_CURRENT_USER, preferredKey, name.c_str());
                    }
                    else
                    {
                        SetString(HKEY_CURRENT_USER, preferredKey, name.c_str(), saved);
                    }
                }
                DeleteValue(HKEY_CURRENT_USER, savedKey, name.c_str());
            }
            DeleteIfEmpty(HKEY_CURRENT_USER, preferredKey, L"Software\\Classes");
            DeleteIfEmpty(HKEY_CURRENT_USER, savedKey, L"Software");
        }

        // Explorer's rotate commands are Photo Viewer's handler; a user's registration of its class puts
        // ParityHeif.dll in front of it (see WicCodec/ExplorerRotate.h).
        void RegisterExplorerRotate(const std::wstring& moduleFolder)
        {
            const std::wstring dll = moduleFolder + L"ParityHeif.dll";
            const std::wstring server = std::wstring(L"\\CLSID\\") + kPhotoViewerRotateClsid + L"\\InprocServer32";
            if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES ||
                GetString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes" + server, nullptr).empty())
            {
                return;
            }
            const std::wstring userServer = L"Software\\Classes" + server;
            const std::wstring previous = GetString(HKEY_CURRENT_USER, userServer, nullptr);
            if (!previous.empty() && !IsParityHeif(previous))
            {
                return; // another program's
            }
            SetString(HKEY_CURRENT_USER, userServer, nullptr, dll);
            SetString(HKEY_CURRENT_USER, userServer, L"ThreadingModel", L"Apartment");
        }

        // 'classes' is the path of a CLSID key holding per-user registrations.
        void UnregisterExplorerRotate(HKEY root, const std::wstring& classes)
        {
            const std::wstring key = classes + L"\\" + kPhotoViewerRotateClsid;
            const std::wstring server = key + L"\\InprocServer32";
            if (IsParityHeif(GetString(root, server, nullptr)))
            {
                THROW_IF_WIN32_ERROR(RegDeleteTreeW(root, server.c_str()));
                DeleteIfEmpty(root, key, classes);
            }
        }
    }

    HRESULT RegisterDecoder(const std::wstring& modulePath) noexcept
    try
    {
        RegisterClass(kClassKey, kDecoderName, modulePath);

        // MFTRegister, not hand-written keys: Media Foundation leaves out decoders whose registration
        // differs from what it writes (an explicit MFTFlags value of 0, for example).
        MFT_REGISTER_TYPE_INFO inputs[] = {
            {MFMediaType_Video, MFVideoFormat_HEVC},
            {MFMediaType_Video, MFVideoFormat_HEVC_ES},
            {MFMediaType_Video, MFVideoFormat_HVCF},
        };
        MFT_REGISTER_TYPE_INFO outputs[] = {
            {MFMediaType_Video, MFVideoFormat_NV12},
            {MFMediaType_Video, MFVideoFormat_P010},
        };
        RETURN_IF_FAILED(MFTRegister(CLSID_ParityHevcDecoder, MFT_CATEGORY_VIDEO_DECODER,
                                     const_cast<LPWSTR>(kDecoderName), 0, ARRAYSIZE(inputs), inputs,
                                     ARRAYSIZE(outputs), outputs, nullptr));
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterDecoder() noexcept
    try
    {
        const HRESULT unregistered = MFTUnregister(CLSID_ParityHevcDecoder);
        DeleteCategoryEntry(MFT_CATEGORY_VIDEO_DECODER, CLSID_ParityHevcDecoder);
        const LSTATUS deleted = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClassKey);

        RETURN_IF_FAILED_EXPECTED(unregistered == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_OK : unregistered);
        RETURN_IF_WIN32_ERROR(deleted == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : deleted);
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT RegisterEncoder(const std::wstring& modulePath) noexcept
    try
    {
        RegisterClass(kEncoderClassKey, kEncoderName, modulePath);
        MFT_REGISTER_TYPE_INFO inputs[] = {
            {MFMediaType_Video, MFVideoFormat_NV12},
            {MFMediaType_Video, MFVideoFormat_I420},
            {MFMediaType_Video, MFVideoFormat_IYUV},
            {MFMediaType_Video, MFVideoFormat_YV12},
        };
        MFT_REGISTER_TYPE_INFO outputs[] = {
            {MFMediaType_Video, MFVideoFormat_HEVC},
            {MFMediaType_Video, MFVideoFormat_HVCF},
        };
        RETURN_IF_FAILED(MFTRegister(CLSID_ParityHevcEncoder, MFT_CATEGORY_VIDEO_ENCODER,
                                     const_cast<LPWSTR>(kEncoderName), 0, ARRAYSIZE(inputs), inputs,
                                     ARRAYSIZE(outputs), outputs, nullptr));
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterEncoder() noexcept
    try
    {
        const HRESULT unregistered = MFTUnregister(CLSID_ParityHevcEncoder);
        DeleteCategoryEntry(MFT_CATEGORY_VIDEO_ENCODER, CLSID_ParityHevcEncoder);
        const LSTATUS deleted = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kEncoderClassKey);
        RETURN_IF_FAILED_EXPECTED(unregistered == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_OK : unregistered);
        RETURN_IF_WIN32_ERROR(deleted == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : deleted);
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT RegisterUser(const std::wstring& modulePath) noexcept
    try
    {
        SetPreferred(kPreferredKey, kSavedKey, kDecoderClsid);
        SetPreferred(kPreferredEncoderKey, kSavedEncoderKey, kEncoderClsid);
        RegisterExplorerRotate(modulePath.substr(0, modulePath.find_last_of(L'\\') + 1));
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterUser() noexcept
    try
    {
        RestorePreferred(kPreferredKey, kSavedKey, kDecoderClsid);
        RestorePreferred(kPreferredEncoderKey, kSavedEncoderKey, kEncoderClsid);
        UnregisterExplorerRotate(HKEY_CURRENT_USER, L"Software\\Classes\\CLSID");
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterExplorerRotateForAllUsers() noexcept
    try
    {
        // HKEY_USERS holds each signed-in user's HKCU\Software\Classes as <SID>_Classes.
        constexpr std::wstring_view kSuffix = L"_Classes";
        std::vector<std::wstring> users;
        wchar_t name[256] = {};
        for (DWORD index = 0;; ++index)
        {
            DWORD length = ARRAYSIZE(name);
            if (RegEnumKeyExW(HKEY_USERS, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            {
                break;
            }
            const std::wstring_view user(name, length);
            if (user.size() > kSuffix.size() && user.substr(user.size() - kSuffix.size()) == kSuffix)
            {
                users.emplace_back(user);
            }
        }
        for (const std::wstring& user : users)
        {
            UnregisterExplorerRotate(HKEY_USERS, user + L"\\CLSID");
        }
        return S_OK;
    }
    CATCH_RETURN();
}