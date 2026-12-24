// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "ErrorHandling.h"

#include <wincodec.h>

#include <new>

#include <wil/result.h>

#include "Common/HeifError.h"
#include "Common/Tracing.h"

namespace parity::wic
{
    HRESULT ResultFromCaughtException() noexcept
    {
        try
        {
            throw;
        }
        catch (const heif::Error& error)
        {
            TraceLoggingWrite(g_parityProvider, "CallFailed", TraceLoggingString("heif", "Exception"),
                              TraceLoggingInt32(static_cast<int>(error.Kind()), "Kind"),
                              TraceLoggingString(error.what(), "Message"));
            switch (error.Kind())
            {
            case heif::ErrorKind::NotHevcHeif:
                return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
            case heif::ErrorKind::InvalidData:
                return WINCODEC_ERR_BADIMAGE;
            case heif::ErrorKind::Unsupported:
                return WINCODEC_ERR_UNSUPPORTEDOPERATION;
            case heif::ErrorKind::LimitExceeded:
                return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
            case heif::ErrorKind::OutOfMemory:
                return E_OUTOFMEMORY;
            case heif::ErrorKind::ReadFailed:
                return WINCODEC_ERR_STREAMREAD;
            default:
                return E_FAIL;
            }
        }
        catch (const wil::ResultException& error)
        {
            return error.GetErrorCode();
        }
        catch (const std::bad_alloc&)
        {
            TraceLoggingWrite(g_parityProvider, "CallFailed", TraceLoggingString("bad_alloc", "Exception"));
            return E_OUTOFMEMORY;
        }
        catch (const std::exception& error)
        {
            TraceLoggingWrite(g_parityProvider, "CallFailed", TraceLoggingString("std", "Exception"),
                              TraceLoggingString(error.what(), "Message"));
            return E_UNEXPECTED;
        }
        catch (...)
        {
            TraceLoggingWrite(g_parityProvider, "CallFailed", TraceLoggingString("unknown", "Exception"));
            return E_UNEXPECTED;
        }
    }
}
