// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <windows.h>

#include <string>

#include <wil/result.h>
#include <wil/stl.h>
#include <wil/win32_helpers.h>
#include <wrl/module.h>

#include "Common/Tracing.h"
#include "HevcDecoder.h"
#include "HevcEncoder.h"
#include "Registration.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

using Microsoft::WRL::InProc;
using Microsoft::WRL::Module;
using parity::mft::HevcDecoder;
using parity::mft::HevcEncoder;

CoCreatableClass(HevcDecoder);
CoCreatableClass(HevcEncoder);

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void* reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        parity::tracing::Register();
    }
    else if (reason == DLL_PROCESS_DETACH && reserved == nullptr)
    {
        parity::tracing::Unregister();
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object)
{
    return Module<InProc>::GetModule().GetClassObject(clsid, iid, object);
}

STDAPI DllCanUnloadNow()
{
    return Module<InProc>::GetModule().GetObjectCount() == 0 ? S_OK : S_FALSE;
}

// Machine-wide (HKLM) and the registering user's (HKCU) parts together, for regsvr32 and tools/Install.ps1.
STDAPI DllRegisterServer()
try
{
    const auto modulePath = wil::GetModuleFileNameW<std::wstring>(reinterpret_cast<HMODULE>(&__ImageBase));
    RETURN_IF_FAILED(parity::mft::RegisterDecoder(modulePath));
    RETURN_IF_FAILED(parity::mft::RegisterEncoder(modulePath));
    return parity::mft::RegisterUser(modulePath);
}
CATCH_RETURN();

STDAPI DllUnregisterServer()
{
    const HRESULT user = parity::mft::UnregisterUser();
    const HRESULT others = parity::mft::UnregisterExplorerRotateForAllUsers();
    const HRESULT encoder = parity::mft::UnregisterEncoder();
    const HRESULT decoder = parity::mft::UnregisterDecoder();
    return FAILED(decoder) ? decoder : FAILED(encoder) ? encoder : FAILED(user) ? user : others;
}

// One part at a time, for the installer: "regsvr32 /n /i:machine" registers the decoder and encoder
// machine-wide (run elevated, also as LocalSystem), "regsvr32 /n /i:user" makes them the current user's
// preferred HEVC decoder and encoder and makes the user's rotate commands lossless (run per user, by Active
// Setup at sign-in); /u undoes either.
STDAPI DllInstall(BOOL install, PCWSTR commandLine)
try
{
    const std::wstring part = commandLine != nullptr ? commandLine : L"";
    const auto modulePath = wil::GetModuleFileNameW<std::wstring>(reinterpret_cast<HMODULE>(&__ImageBase));
    if (_wcsicmp(part.c_str(), L"user") == 0)
    {
        return install ? parity::mft::RegisterUser(modulePath) : parity::mft::UnregisterUser();
    }
    RETURN_HR_IF(E_INVALIDARG, _wcsicmp(part.c_str(), L"machine") != 0);
    if (!install)
    {
        const HRESULT rotate = parity::mft::UnregisterExplorerRotateForAllUsers();
        const HRESULT encoder = parity::mft::UnregisterEncoder();
        const HRESULT decoder = parity::mft::UnregisterDecoder();
        return FAILED(decoder) ? decoder : FAILED(encoder) ? encoder : rotate;
    }
    RETURN_IF_FAILED(parity::mft::RegisterDecoder(modulePath));
    return parity::mft::RegisterEncoder(modulePath);
}
CATCH_RETURN();
