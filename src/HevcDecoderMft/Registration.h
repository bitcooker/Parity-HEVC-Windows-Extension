#pragma once

#include <windows.h>

#include <string>

namespace parity::mft
{
    // Registers the decoder machine-wide (COM class and Media Foundation decoder, HKLM) and makes it
    // the preferred HEVC decoder of the registering user (HKCU), which Microsoft's HEIF decoder needs
    // before it uses a decoder from outside Windows. Values it replaces are saved for unregistration.
    HRESULT RegisterDecoder(const std::wstring& modulePath) noexcept;

    // Undoes RegisterDecoder, restoring the user's previous preferred decoders where they are still ours.
    HRESULT UnregisterDecoder() noexcept;

    // Registers the encoder machine-wide (COM class and Media Foundation encoder, HKLM) and makes it the
    // registering user's preferred encoder for HEVC output (HKCU), which Windows' HEIF encoder needs.
    HRESULT RegisterEncoder(const std::wstring& modulePath) noexcept;

    HRESULT UnregisterEncoder() noexcept;
}
