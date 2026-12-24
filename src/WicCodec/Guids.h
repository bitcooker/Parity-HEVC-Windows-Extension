// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <guiddef.h>

// Identities of the codec. Never change them: they are written to the registry.
#define PARITY_HEIF_DECODER_CLSID_TEXT "01A2A678-39F4-7F68-BF75-934BA23ECA9E"
#define PARITY_VENDOR_GUID_TEXT "01A2A678-39FA-7D66-8EDF-A158D3CFD506"

namespace parity::wic
{
    struct __declspec(uuid(PARITY_HEIF_DECODER_CLSID_TEXT)) ParityHeifDecoderId;

    inline constexpr wchar_t kDecoderClsid[] = L"{" PARITY_HEIF_DECODER_CLSID_TEXT "}";
    inline constexpr wchar_t kVendorGuid[] = L"{" PARITY_VENDOR_GUID_TEXT "}";
    inline constexpr wchar_t kDecoderFriendlyName[] = L"Parity HEIF Decoder";
}

#define CLSID_ParityHeifDecoder __uuidof(parity::wic::ParityHeifDecoderId)
