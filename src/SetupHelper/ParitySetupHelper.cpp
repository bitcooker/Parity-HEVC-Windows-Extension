// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// ParitySetupHelper: run by the setup bundle as the signed-in user. Installs Microsoft's HEIF Image
// Extension from the Microsoft Store with winget when the user does not have it: Paint and Photos decode
// HEIC through its decoder, and Windows' HEIF encoder (saving HEIC from Photos, Paint and Photo Viewer)
// is part of it.
//
// Exit code 0 when the extension is present afterwards, 1 when it could not be installed; the bundle
// treats both as success, since the WIC decoder works without it. Notes go to %TEMP%\ParitySetupHelper.log.
//
// The MSI also runs it as "ParitySetupHelper --move-aside <folder>", before Windows Installer looks for
// files in use, so that setup never asks to close programs (see MoveAside).

#include <windows.h>

#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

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
            return manager.FindPackagesForUser(L"", kFamilyName).First().HasCurrent();
        }
        catch (const winrt::hresult_error& error)
        {
            Log((L"Listing packages failed: " + std::wstring(error.message())).c_str());
        }
        return false;
    }

    std::vector<std::wstring> Files(const std::wstring& pattern)
    {
        std::vector<std::wstring> files;
        const std::wstring folder = pattern.substr(0, pattern.find_last_of(L'\\') + 1);
        WIN32_FIND_DATAW found{};
        const HANDLE search = FindFirstFileW(pattern.c_str(), &found);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                files.push_back(folder + found.cFileName);
            } while (FindNextFileW(search, &found));
            FindClose(search);
        }
        return files;
    }

    // A loaded DLL or running program cannot be opened for writing.
    bool IsLoaded(const std::wstring& file)
    {
        const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                          OPEN_EXISTING, 0, nullptr);
        if (handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(handle);
            return false;
        }
        return GetLastError() == ERROR_SHARING_VIOLATION || GetLastError() == ERROR_USER_MAPPED_FILE;
    }

    // Renames every loaded DLL and program in 'folder' aside, which Windows allows, and puts a copy back
    // under its name. Running programs keep the renamed file, so Windows Installer replaces or removes the
    // copy without asking to close them; the copy keeps the installation working if setup stops early.
    // The renamed files are deleted by a later run, or at the next restart. They must not be named *.old:
    // versions up to 0.1.0.45 remove those while uninstalling, and would find them in use.
    int MoveAside(const std::wstring& folder)
    {
        // *.old: left by tools/Install.ps1.
        for (const wchar_t* pattern : {L"\\*.replaced", L"\\*.old"})
        {
            for (const auto& old : Files(folder + pattern))
            {
                DeleteFileW(old.c_str());
            }
        }
        int failures = 0;
        bool moved = false;
        for (const wchar_t* pattern : {L"\\*.dll", L"\\*.exe"})
        {
            for (const auto& file : Files(folder + pattern))
            {
                if (!IsLoaded(file))
                {
                    continue;
                }
                const std::wstring aside = file + L"." + std::to_wstring(GetTickCount64()) + L".replaced";
                if (!MoveFileExW(file.c_str(), aside.c_str(), 0))
                {
                    Log((L"Could not move " + file).c_str());
                    ++failures;
                    continue;
                }
                if (!CopyFileW(aside.c_str(), file.c_str(), TRUE))
                {
                    Log((L"Could not copy back " + file).c_str());
                    MoveFileExW(aside.c_str(), file.c_str(), 0);
                    ++failures;
                    continue;
                }
                Log((L"Moved aside " + file).c_str());
                MoveFileExW(aside.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                moved = true;
            }
        }
        if (moved)
        {
            // Removed at the restart only if the uninstallation left it empty.
            MoveFileExW(folder.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        }
        return failures == 0 ? 0 : 1;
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
    int count = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (arguments != nullptr && count == 3 && wcscmp(arguments[1], L"--move-aside") == 0)
    {
        return MoveAside(arguments[2]);
    }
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
