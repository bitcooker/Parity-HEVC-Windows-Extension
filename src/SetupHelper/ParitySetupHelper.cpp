// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// ParitySetupHelper: run by the setup bundle as the signed-in user. Installs Microsoft's HEIF Image
// Extension from the Microsoft Store with winget when the user does not have it: Paint and Photos decode
// HEIC through its decoder, and Windows' HEIF encoder (saving HEIC from Photos, Paint and Photo Viewer)
// is part of it.
//
// Exit code 0 when the extension is present afterwards, 1 when it could not be installed; the bundle
// treats both as success, since the WIC decoder works without it. Notes go to %TEMP%\ParitySetupHelper.log.

#include <windows.h>

#include <cstdio>
#include <string>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>

namespace
{
    constexpr wchar_t kFamilyName[] = L"Microsoft.HEIFImageExtension_8wekyb3d8bbwe";
    constexpr wchar_t kStoreId[] = L"9PMMSR1CGPWG";

    void Log(const wchar_t* text)
    {
        wchar_t path[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, path);
        wcscat_s(path, L"ParitySetupHelper.log");
        FILE* file = nullptr;
        if (_wfopen_s(&file, path, L"a, ccs=UTF-8") == 0 && file != nullptr)
        {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            fwprintf(file, L"%04u-%02u-%02u %02u:%02u:%02u %s\n", now.wYear, now.wMonth, now.wDay, now.wHour,
                     now.wMinute, now.wSecond, text);
            fclose(file);
        }
    }

    bool HasExtension()
    {
        try
        {
            winrt::Windows::Management::Deployment::PackageManager manager;
            for (const auto& package : manager.FindPackagesForUser(L"", kFamilyName))
            {
                (void)package;
                return true;
            }
        }
        catch (const winrt::hresult_error& error)
        {
            Log((L"Listing packages failed: " + std::wstring(error.message())).c_str());
        }
        return false;
    }

    // Runs winget and returns its exit code, or -1 when it could not be started.
    long RunWinget()
    {
        wchar_t localAppData[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) == 0)
        {
            return -1;
        }
        const std::wstring winget = std::wstring(localAppData) + L"\\Microsoft\\WindowsApps\\winget.exe";
        std::wstring command = L"\"" + winget + L"\" install --id " + kStoreId +
                               L" --source msstore --accept-package-agreements --accept-source-agreements"
                               L" --silent --disable-interactivity";
        STARTUPINFOW startup{sizeof(startup)};
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                            &startup, &process))
        {
            Log((L"Could not start " + winget).c_str());
            return -1;
        }
        // The Store download can take a while on a slow connection.
        WaitForSingleObject(process.hProcess, 10 * 60 * 1000);
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return static_cast<long>(code);
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    winrt::init_apartment();
    if (HasExtension())
    {
        Log(L"HEIF Image Extension is installed.");
        return 0;
    }
    Log(L"HEIF Image Extension is missing; installing it with winget.");
    const long code = RunWinget();
    wchar_t text[64];
    swprintf_s(text, L"winget exit code %ld", code);
    Log(text);
    if (HasExtension())
    {
        Log(L"HEIF Image Extension is installed.");
        return 0;
    }
    Log(L"HEIF Image Extension could not be installed; install it from the Microsoft Store.");
    return 1;
}
