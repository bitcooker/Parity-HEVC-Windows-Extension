// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

#include <TraceLoggingProvider.h>

// ETW provider "Parity.HevcExtension" {397fcabf-59de-5b48-244b-aa2307f3a1b9} (the GUID is derived from
// the name, so tools find it by name too). Events carry sizes, timings, decoders and error reasons, never
// file names or picture contents. Capture from an elevated prompt with tools/Trace.ps1, or:
//   logman start parity -p {397fcabf-59de-5b48-244b-aa2307f3a1b9} -o parity.etl -ets
//   logman stop parity -ets
TRACELOGGING_DECLARE_PROVIDER(g_parityProvider);

namespace parity::tracing
{
    // The DLL registers the provider when it loads and unregisters it before it unloads. Events written
    // while it is not registered are dropped, which is what unit tests and tools see.
    void Register() noexcept;
    void Unregister() noexcept;
}
