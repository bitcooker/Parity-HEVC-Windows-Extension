// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// ParityRotate.exe: rotates HEIF files losslessly, for Explorer's rotate commands (WicCodec/ExplorerRotate.h).
// Usage: ParityRotate.exe --right|--left|--half file...

#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <string>
#include <utility>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

#include "Common/HeifError.h"
#include "Common/HeifFile.h"
#include "Common/HeifRotate.h"

namespace
{
    constexpr wchar_t kTitle[] = L"Parity HEVC Extension";
    // Larger files are not read into memory.
    constexpr ULONGLONG kMaxFileSize = 1ull << 30;

    std::wstring Widen(const std::string& text)
    {
        return std::wstring(text.begin(), text.end());
    }

    std::wstring SystemMessage(DWORD error)
    {
        wil::unique_hlocal_string message;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, error, 0, reinterpret_cast<LPWSTR>(&message), 0, nullptr);
        std::wstring text = message ? message.get() : L"error " + std::to_wstring(error);
        while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r'))
        {
            text.pop_back();
        }
        return text;
    }

    std::vector<uint8_t> ReadAll(const std::wstring& path)
    {
        const wil::unique_hfile file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                                 FILE_ATTRIBUTE_NORMAL, nullptr));
        THROW_LAST_ERROR_IF(!file);
        LARGE_INTEGER size{};
        THROW_IF_WIN32_BOOL_FALSE(GetFileSizeEx(file.get(), &size));
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), static_cast<ULONGLONG>(size.QuadPart) > kMaxFileSize);
        std::vector<uint8_t> data(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        THROW_IF_WIN32_BOOL_FALSE(ReadFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &read, nullptr));
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_READ_FAULT), read != data.size());
        return data;
    }

    // The primary picture's displayed size, through the decoder's own parsing.
    std::pair<uint32_t, uint32_t> DisplayedSize(const std::vector<uint8_t>& data)
    {
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
        THROW_IF_NULL_ALLOC(stream);
        const auto picture = parity::heif::HeifFile::Open(stream.get())->Primary();
        return {picture->Width(), picture->Height()};
    }

    // Rotates one file; returns an error message, or nothing.
    std::wstring RotateFile(const std::wstring& path, int quarterTurnsClockwise)
    {
        std::vector<uint8_t> original;
        try
        {
            original = ReadAll(path);
        }
        catch (const wil::ResultException& error)
        {
            return L"cannot read the file: " + SystemMessage(HRESULT_CODE(error.GetErrorCode()));
        }

        const auto result = parity::heif::RotateLossless(original, quarterTurnsClockwise);
        if (!result.error.empty())
        {
            return L"cannot be rotated losslessly: " + Widen(result.error) + L".";
        }

        // The new file must open, with the size turned.
        try
        {
            const auto before = DisplayedSize(original);
            const auto after = DisplayedSize(result.file);
            const bool turned = (quarterTurnsClockwise % 2) != 0;
            if (after != (turned ? std::make_pair(before.second, before.first) : before))
            {
                return L"the rotated file did not check out; the original is unchanged.";
            }
        }
        catch (const std::exception&)
        {
            return L"the rotated file did not check out; the original is unchanged.";
        }

        // Write a complete file next to the original, then replace the original with it.
        const std::wstring folder = path.substr(0, path.find_last_of(L"\\/") + 1);
        const std::wstring temporary = folder + L"~" + PathFindFileNameW(path.c_str()) + L".parity-rotate";
        {
            wil::unique_hfile file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                               FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY, nullptr));
            if (!file)
            {
                return L"cannot write next to the file: " + SystemMessage(GetLastError());
            }
            DWORD written = 0;
            const bool ok = WriteFile(file.get(), result.file.data(), static_cast<DWORD>(result.file.size()), &written,
                                      nullptr) &&
                            written == result.file.size() && FlushFileBuffers(file.get());
            if (!ok)
            {
                const DWORD error = GetLastError();
                file.reset();
                DeleteFileW(temporary.c_str());
                return L"cannot write next to the file: " + SystemMessage(error);
            }
        }
        // ReplaceFileW keeps the original's creation time, attributes and permissions. With a backup
        // name, every failure leaves the original either in place or under that name.
        const std::wstring backup = folder + L"~" + PathFindFileNameW(path.c_str()) + L".parity-backup";
        DeleteFileW(backup.c_str());
        if (!ReplaceFileW(path.c_str(), temporary.c_str(), backup.c_str(), REPLACEFILE_WRITE_THROUGH, nullptr,
                          nullptr))
        {
            const DWORD error = GetLastError();
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
                GetFileAttributesW(backup.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                // The original was moved to the backup but the new file was not moved in.
                if (MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH))
                {
                    DeleteFileW(backup.c_str());
                    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, path.c_str(), nullptr);
                    return {};
                }
                if (MoveFileExW(backup.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH))
                {
                    DeleteFileW(temporary.c_str());
                    return L"cannot replace the file: " + SystemMessage(error);
                }
                return L"cannot replace the file: " + SystemMessage(error) + L" The original is " + backup +
                       L" and the rotated file is " + temporary + L".";
            }
            DeleteFileW(temporary.c_str());
            return L"cannot replace the file: " + SystemMessage(error);
        }
        DeleteFileW(backup.c_str());
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, path.c_str(), nullptr);
        return {};
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int count = 0;
    const wil::unique_hlocal_ptr<LPWSTR> arguments(CommandLineToArgvW(GetCommandLineW(), &count));
    int turns = 0;
    std::vector<std::wstring> files;
    for (int i = 1; arguments && i < count; ++i)
    {
        const std::wstring argument = arguments.get()[i];
        if (argument == L"--right")
        {
            turns = 1;
        }
        else if (argument == L"--left")
        {
            turns = -1;
        }
        else if (argument == L"--half")
        {
            turns = 2;
        }
        else
        {
            files.push_back(argument);
        }
    }
    if (turns == 0 || files.empty())
    {
        MessageBoxW(nullptr, L"Usage: ParityRotate.exe --right|--left|--half file...", kTitle, MB_ICONINFORMATION);
        return 2;
    }

    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring errors;
    {
        // Rapid clicks start several instances; they take turns.
        const wil::unique_mutex_nothrow mutex(CreateMutexW(nullptr, FALSE, L"Local\\ParityHevcRotate"));
        const auto lock = mutex ? mutex.acquire() : wil::mutex_release_scope_exit{};
        for (const std::wstring& file : files)
        {
            const std::wstring error = RotateFile(file, turns);
            if (!error.empty())
            {
                errors += PathFindFileNameW(file.c_str()) + std::wstring(L": ") + error + L"\n";
            }
        }
    }
    if (!errors.empty())
    {
        MessageBoxW(nullptr, errors.c_str(), kTitle, MB_ICONWARNING);
        return 1;
    }
    return 0;
}
