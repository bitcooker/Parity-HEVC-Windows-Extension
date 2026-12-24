// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Tracing.h"

// Parity.HevcExtension: {397fcabf-59de-5b48-244b-aa2307f3a1b9}
TRACELOGGING_DEFINE_PROVIDER(g_parityProvider, "Parity.HevcExtension",
                             (0x397fcabf, 0x59de, 0x5b48, 0x24, 0x4b, 0xaa, 0x23, 0x07, 0xf3, 0xa1, 0xb9));

namespace parity::tracing
{
    void Register() noexcept
    {
        (void)TraceLoggingRegister(g_parityProvider);
    }

    void Unregister() noexcept
    {
        TraceLoggingUnregister(g_parityProvider);
    }
}
