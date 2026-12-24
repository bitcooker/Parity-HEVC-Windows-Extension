#pragma once

#include <windows.h>

#include <string>

namespace parity::wic
{
    // Writes the COM and WIC registration of the decoder under HKLM\SOFTWARE\Classes.
    HRESULT RegisterDecoder(const std::wstring& modulePath) noexcept;

    // Removes everything RegisterDecoder wrote. Succeeds when nothing is registered.
    HRESULT UnregisterDecoder() noexcept;
}
