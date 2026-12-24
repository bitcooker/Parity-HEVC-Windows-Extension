#include <windows.h>

#include <string>

#include <wil/result.h>
#include <wil/stl.h>
#include <wil/win32_helpers.h>
#include <wrl/module.h>

#include "Common/Tracing.h"
#include "HevcDecoder.h"
#include "Registration.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

using Microsoft::WRL::InProc;
using Microsoft::WRL::Module;
using parity::mft::HevcDecoder;

CoCreatableClass(HevcDecoder);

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

STDAPI DllRegisterServer()
try
{
    const auto modulePath = wil::GetModuleFileNameW<std::wstring>(reinterpret_cast<HMODULE>(&__ImageBase));
    return parity::mft::RegisterDecoder(modulePath);
}
CATCH_RETURN();

STDAPI DllUnregisterServer()
{
    return parity::mft::UnregisterDecoder();
}
