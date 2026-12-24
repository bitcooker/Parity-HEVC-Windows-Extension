// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

namespace parity::wic
{
    // True when this process should read HEIC through Microsoft's HEIF decoder instead of ours: the host
    // program is listed and Microsoft's HEIF decoder is installed. Microsoft's HEIF encoder copies
    // metadata only from Microsoft's own decoder (through a private interface), so Photos, which edits
    // and saves HEIC, lost the EXIF data of every photo it rotated or edited while reading through ours.
    //
    // The list is the REG_MULTI_SZ value MicrosoftDecoderApps under HKCU, else HKLM,
    // "Software\Parity\HEVC Extension" (program file names; an empty list turns this off), and
    // Photos.exe when neither has it. Decided once per process.
    [[nodiscard]] bool DefersToMicrosoftDecoder() noexcept;
}
