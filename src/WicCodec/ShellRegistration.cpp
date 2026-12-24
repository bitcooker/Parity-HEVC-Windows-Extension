// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Registration.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <wil/registry.h>
#include <wil/resource.h>
#include <wil/result.h>

namespace parity::wic
{
    namespace
    {
        constexpr wchar_t kPhotoThumbnailProvider[] = L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}";
        constexpr wchar_t kPhotoPropertyHandler[] = L"{a38b883c-1682-497e-97b0-0a3a9e801682}";
        constexpr wchar_t kThumbnailHandlerInterface[] = L"{e357fccd-a995-4576-b01f-234630154e96}";
        constexpr wchar_t kStateKey[] = L"SOFTWARE\\Parity\\HEVC Extension\\Replaced";
        constexpr wchar_t kProductKey[] = L"SOFTWARE\\Parity\\HEVC Extension";
        constexpr wchar_t kCompanyKey[] = L"SOFTWARE\\Parity";
        constexpr std::array kExtensions{L".heic", L".heif", L".hif"};

        // A registry value the extension wants. A value that points to a COM class which is no longer
        // registered (an uninstalled product's handler) counts as missing.
        struct ShellEntry
        {
            std::wstring key;
            std::wstring name; // empty: the default value
            std::wstring data;
            bool isClsid;
        };

        std::vector<ShellEntry> ShellEntries()
        {
            std::vector<ShellEntry> entries;
            for (const auto* extension : kExtensions)
            {
                const std::wstring ext = extension;
                entries.push_back({L"SOFTWARE\\Classes\\SystemFileAssociations\\" + ext + L"\\ShellEx\\" +
                                       kThumbnailHandlerInterface,
                                   L"", kPhotoThumbnailProvider, true});
                entries.push_back({L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers\\" + ext,
                                   L"", kPhotoPropertyHandler, true});
                entries.push_back({L"SOFTWARE\\Classes\\" + ext, L"PerceivedType", L"image", false});
            }
            return entries;
        }

        const wchar_t* ValueName(const std::wstring& name)
        {
            return name.empty() ? nullptr : name.c_str();
        }

        bool KeyExists(const std::wstring& path)
        {
            wil::unique_hkey key;
            return RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS;
        }

        std::optional<std::wstring> ReadString(const std::wstring& key, const std::wstring& name)
        {
            return wil::reg::try_get_value_string(HKEY_LOCAL_MACHINE, key.c_str(), ValueName(name));
        }

        bool IsRegisteredClass(const std::wstring& clsid)
        {
            return KeyExists(L"SOFTWARE\\Classes\\CLSID\\" + clsid + L"\\InprocServer32");
        }

        bool KeyIsEmpty(const std::wstring& path)
        {
            wil::unique_hkey key;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
            {
                return false;
            }
            DWORD subKeys = 0;
            DWORD values = 0;
            THROW_IF_WIN32_ERROR(RegQueryInfoKeyW(key.get(), nullptr, nullptr, nullptr, &subKeys, nullptr, nullptr,
                                                  &values, nullptr, nullptr, nullptr, nullptr));
            return subKeys == 0 && values == 0;
        }

        void DeleteKeyIfEmpty(const std::wstring& path)
        {
            if (KeyIsEmpty(path))
            {
                THROW_IF_WIN32_ERROR(RegDeleteKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), KEY_WOW64_64KEY, 0));
            }
        }

        std::vector<std::wstring> SubKeyNames(const std::wstring& path)
        {
            std::vector<std::wstring> names;
            wil::unique_hkey key;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
            {
                return names;
            }
            for (const auto& name : wil::make_range(wil::reg::key_iterator{key.get()}, wil::reg::key_iterator{}))
            {
                names.push_back(name.name);
            }
            return names;
        }
    }

    HRESULT RegisterShellHandlers() noexcept
    try
    {
        // Records of what was replaced, so that unregistering can restore it. A value that is ours
        // already was recorded by an earlier registration.
        size_t next = SubKeyNames(kStateKey).size();
        for (const auto& entry : ShellEntries())
        {
            const auto current = ReadString(entry.key, entry.name);
            if (current && _wcsicmp(current->c_str(), entry.data.c_str()) == 0)
            {
                continue;
            }
            if (current && !(entry.isClsid && !IsRegisteredClass(*current)))
            {
                continue; // another working handler: leave it alone
            }

            const auto record = wil::reg::create_unique_key(
                HKEY_LOCAL_MACHINE, (std::wstring(kStateKey) + L"\\" + std::to_wstring(next++)).c_str(),
                wil::reg::key_access::readwrite);
            wil::reg::set_value_string(record.get(), L"Key", entry.key.c_str());
            wil::reg::set_value_string(record.get(), L"Value", entry.name.c_str());
            wil::reg::set_value_string(record.get(), L"Written", entry.data.c_str());
            wil::reg::set_value_dword(record.get(), L"KeyCreated", KeyExists(entry.key) ? 0 : 1);
            if (current)
            {
                wil::reg::set_value_string(record.get(), L"Previous", current->c_str());
            }

            const auto key = wil::reg::create_unique_key(HKEY_LOCAL_MACHINE, entry.key.c_str(),
                                                         wil::reg::key_access::readwrite);
            wil::reg::set_value_string(key.get(), ValueName(entry.name), entry.data.c_str());
        }
        return S_OK;
    }
    CATCH_RETURN();

    HRESULT UnregisterShellHandlers() noexcept
    try
    {
        for (const auto& name : SubKeyNames(kStateKey))
        {
            const auto record = wil::reg::open_unique_key(HKEY_LOCAL_MACHINE,
                                                          (std::wstring(kStateKey) + L"\\" + name).c_str());
            const auto key = wil::reg::try_get_value_string(record.get(), L"Key");
            const auto value = wil::reg::try_get_value_string(record.get(), L"Value");
            const auto written = wil::reg::try_get_value_string(record.get(), L"Written");
            const auto previous = wil::reg::try_get_value_string(record.get(), L"Previous");
            const bool keyCreated = wil::reg::try_get_value_dword(record.get(), L"KeyCreated").value_or(0) != 0;
            if (!key || !value || !written)
            {
                continue;
            }

            // Restore only what is still ours; a value changed since by someone else stays.
            const auto current = ReadString(*key, *value);
            if (current && _wcsicmp(current->c_str(), written->c_str()) == 0)
            {
                const auto target = wil::reg::open_unique_key(HKEY_LOCAL_MACHINE, key->c_str(),
                                                              wil::reg::key_access::readwrite);
                if (previous)
                {
                    wil::reg::set_value_string(target.get(), ValueName(*value), previous->c_str());
                }
                else
                {
                    THROW_IF_WIN32_ERROR(RegDeleteValueW(target.get(), ValueName(*value)));
                }
            }
            if (keyCreated)
            {
                DeleteKeyIfEmpty(*key);
            }
        }

        const LSTATUS status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kStateKey);
        THROW_HR_IF(HRESULT_FROM_WIN32(status), status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND);
        if (KeyExists(kStateKey) == false)
        {
            RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kStateKey, KEY_WOW64_64KEY, 0);
        }
        DeleteKeyIfEmpty(kProductKey);
        DeleteKeyIfEmpty(kCompanyKey);
        return S_OK;
    }
    CATCH_RETURN();
}
