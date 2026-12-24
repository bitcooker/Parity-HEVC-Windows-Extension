// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HeifError.h"

namespace parity::heif
{
    namespace
    {
        ErrorKind KindOf(const heif_error& error)
        {
            if (error.subcode == heif_suberror_Security_limit_exceeded)
            {
                return ErrorKind::LimitExceeded;
            }
            switch (error.code)
            {
            case heif_error_Unsupported_filetype:
                return ErrorKind::NotHevcHeif;
            case heif_error_Unsupported_feature:
                return ErrorKind::Unsupported;
            case heif_error_Memory_allocation_error:
                return ErrorKind::OutOfMemory;
            case heif_error_Invalid_input:
            case heif_error_Decoder_plugin_error:
            case heif_error_End_of_sequence:
                return ErrorKind::InvalidData;
            default:
                return ErrorKind::Failed;
            }
        }
    }

    void ThrowIfFailed(const heif_error& error)
    {
        if (error.code != heif_error_Ok)
        {
            throw Error(KindOf(error), error.message != nullptr ? error.message : "libheif error");
        }
    }
}
