// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <windows.h>
#include <shlobj.h>

#include <string>

#include <wil/result.h>
#include <wil/stl.h>
#include <wil/win32_helpers.h>
#include <wrl/module.h>

#include "Common/D3d11HevcDecoder.h"
#include "Common/PhotoViewerRotate.h"
#include "Common/Tracing.h"
#include "ExplorerRotate.h"
#include "HeifDecoder.h"
#include "HostPolicy.h"
#include "Registration.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

using Microsoft::WRL::InProc;
using Microsoft::WRL::Module;
using parity::wic::HeifDecoder;

CoCreatableClass(HeifDecoder);

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void* reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        parity::tracing::Register();
    }
    else if (reason == DLL_PROCESS_DETACH && reserved == nullptr)
    {
        // Unloaded, not process exit: the provider's callback must not outlive the DLL.
        parity::tracing::Unregister();
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object)
{
    if (clsid == __uuidof(HeifDecoder) && parity::wic::DefersToMicrosoftDecoder())
    {
        // WIC then takes the next HEIF decoder, Microsoft's (see HostPolicy.h).
        if (object != nullptr)
        {
            *object = nullptr;
        }
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    if (clsid == parity::CLSID_PhotoViewerRotate)
    {
        return parity::wic::GetExplorerRotateClassObject(iid, object);
    }
    return Module<InProc>::GetModule().GetClassObject(clsid, iid, object);
}

STDAPI DllCanUnloadNow()
{
    if (Module<InProc>::GetModule().GetObjectCount() != 0 || parity::wic::HasExplorerRotateObjects())
    {
        return S_FALSE;
    }
    // Outside the loader lock, unlike DllMain: the GPU device must go before the DLL is unloaded.
    parity::gpu::ReleaseResources();
    return S_OK;
}

STDAPI DllRegisterServer()
try
{
    const auto modulePath = wil::GetModuleFileNameW<std::wstring>(reinterpret_cast<HMODULE>(&__ImageBase));
    RETURN_IF_FAILED(parity::wic::RegisterDecoder(modulePath));
    RETURN_IF_FAILED(parity::wic::RegisterShellHandlers());
    // Versions up to 0.1.0 added "(lossless)" commands; Explorer's own rotate commands now are (see ExplorerRotate.h).
    RETURN_IF_FAILED(parity::wic::UnregisterRotateCommands());
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}
CATCH_RETURN();

STDAPI DllUnregisterServer()
{
    const HRESULT rotate = parity::wic::UnregisterRotateCommands();
    const HRESULT shell = parity::wic::UnregisterShellHandlers();
    const HRESULT decoder = parity::wic::UnregisterDecoder();
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return FAILED(shell) ? shell : FAILED(decoder) ? decoder : rotate;
}
