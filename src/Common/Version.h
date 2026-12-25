// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

// The version of every binary: MAJOR.MINOR.PATCH from version.txt and the build number, defined for the
// compiler and the resource compiler by Directory.Build.props. Nothing else may set them.
#if !defined(PARITY_VERSION_MAJOR) || !defined(PARITY_VERSION_MINOR) || !defined(PARITY_VERSION_PATCH) || \
    !defined(PARITY_VERSION_BUILD)
#error The version comes from version.txt through Directory.Build.props; build with MSBuild.
#endif

#define PARITY_STRINGIZE_(x) #x
#define PARITY_STRINGIZE(x) PARITY_STRINGIZE_(x)

#define PARITY_VERSION_TEXT                                                                                  \
    PARITY_STRINGIZE(PARITY_VERSION_MAJOR) "." PARITY_STRINGIZE(PARITY_VERSION_MINOR) "." PARITY_STRINGIZE( \
        PARITY_VERSION_PATCH) "." PARITY_STRINGIZE(PARITY_VERSION_BUILD)
