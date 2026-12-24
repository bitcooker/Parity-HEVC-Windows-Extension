#include "ErrorHandling.h"

#include <wincodec.h>

#include <new>

#include <wil/result.h>

#include "Common/HeifError.h"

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
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_UNEXPECTED;
        }
    }
}
