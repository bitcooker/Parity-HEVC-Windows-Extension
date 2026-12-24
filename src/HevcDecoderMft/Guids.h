// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <guiddef.h>

namespace parity::mft
{
    // CLSID of the Media Foundation HEVC decoder (ParityHevc.dll).
    // {8E3A6C19-4D27-4B5E-9F08-2C71D4A6B953}
    inline constexpr CLSID CLSID_ParityHevcDecoder = {
        0x8e3a6c19, 0x4d27, 0x4b5e, {0x9f, 0x08, 0x2c, 0x71, 0xd4, 0xa6, 0xb9, 0x53}};
    inline constexpr wchar_t kDecoderClsid[] = L"{8E3A6C19-4D27-4B5E-9F08-2C71D4A6B953}";
    inline constexpr wchar_t kDecoderName[] = L"Parity HEVC Video Decoder";

    // CLSID of the Media Foundation HEVC encoder (ParityHevc.dll).
    // {7779CDE9-0ADE-409E-84D4-3FBE599EFE46}
    inline constexpr CLSID CLSID_ParityHevcEncoder = {
        0x7779cde9, 0x0ade, 0x409e, {0x84, 0xd4, 0x3f, 0xbe, 0x59, 0x9e, 0xfe, 0x46}};
    inline constexpr wchar_t kEncoderClsid[] = L"{7779CDE9-0ADE-409E-84D4-3FBE599EFE46}";
    inline constexpr wchar_t kEncoderName[] = L"Parity HEVC Video Encoder";

    // 'HVCF': the subtype Microsoft's HEIF decoder also asks for, besides MFVideoFormat_HEVC.
    // {46435648-0000-0010-8000-00AA00389B71}
    inline constexpr GUID MFVideoFormat_HVCF = {
        0x46435648, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
}
