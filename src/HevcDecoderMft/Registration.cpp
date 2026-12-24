#include "Registration.h"

#include <mfapi.h>
#include <mfidl.h>

#include <array>

#include <wil/resource.h>
#include <wil/result.h>

#include "Guids.h"

namespace parity::mft
{
    namespace
    {
        constexpr wchar_t kClassKey[] = L"SOFTWARE\\Classes\\CLSID\\{8E3A6C19-4D27-4B5E-9F08-2C71D4A6B953}";
        constexpr wchar_t kPreferredKey[] = L"Software\\Classes\\MediaFoundation\\Transforms\\Preferred";
        constexpr wchar_t kSavedKey[] = L"Software\\Parity\\HEVC Extension\\PreferredReplaced";

        // The subtypes Microsoft's HEIF decoder enumerates decoders for.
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
            wchar_t value[256] = {};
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
    }

    HRESULT RegisterDecoder(const std::wstring& modulePath) noexcept
    try
    {
        SetString(HKEY_LOCAL_MACHINE, kClassKey, nullptr, kDecoderName);
        const std::wstring server = std::wstring(kClassKey) + L"\\InprocServer32";
        SetString(HKEY_LOCAL_MACHINE, server, nullptr, modulePath);
        SetString(HKEY_LOCAL_MACHINE, server, L"ThreadingModel", L"Both");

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

        for (const GUID& subtype : kPreferredSubtypes)
        {
            const std::wstring name = GuidText(subtype);
            const std::wstring previous = GetString(HKEY_CURRENT_USER, kPreferredKey, name.c_str());
            if (!previous.empty() && _wcsicmp(previous.c_str(), kDecoderClsid) != 0)
            {
                SetString(HKEY_CURRENT_USER, kSavedKey, name.c_str(), previous);
            }
            SetString(HKEY_CURRENT_USER, kPreferredKey, name.c_str(), kDecoderClsid);
        }
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterDecoder() noexcept
    try
    {
        const HRESULT unregistered = MFTUnregister(CLSID_ParityHevcDecoder);
        const LSTATUS deleted = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClassKey);

        for (const GUID& subtype : kPreferredSubtypes)
        {
            const std::wstring name = GuidText(subtype);
            const std::wstring current = GetString(HKEY_CURRENT_USER, kPreferredKey, name.c_str());
            if (_wcsicmp(current.c_str(), kDecoderClsid) == 0)
            {
                const std::wstring saved = GetString(HKEY_CURRENT_USER, kSavedKey, name.c_str());
                if (saved.empty())
                {
                    DeleteValue(HKEY_CURRENT_USER, kPreferredKey, name.c_str());
                }
                else
                {
                    SetString(HKEY_CURRENT_USER, kPreferredKey, name.c_str(), saved);
                }
            }
            DeleteValue(HKEY_CURRENT_USER, kSavedKey, name.c_str());
        }
        DeleteIfEmpty(HKEY_CURRENT_USER, kPreferredKey, L"Software\\Classes");
        DeleteIfEmpty(HKEY_CURRENT_USER, kSavedKey, L"Software");

        RETURN_IF_FAILED_EXPECTED(unregistered == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_OK : unregistered);
        RETURN_IF_WIN32_ERROR(deleted == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : deleted);
        return S_OK;
    }
    CATCH_RETURN();
}
