#pragma once

#include <windows.h>

namespace parity::wic
{
    // Translates the exception being handled into an HRESULT. Call only from a catch block.
    HRESULT ResultFromCaughtException() noexcept;
}

// Ends a function-try-block of a COM method: no exception may cross the COM boundary.
#define PARITY_CATCH_RETURN()                                                                                         \
    catch (...)                                                                                                       \
    {                                                                                                                 \
        return parity::wic::ResultFromCaughtException();                                                              \
    }
