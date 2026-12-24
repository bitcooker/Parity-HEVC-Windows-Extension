// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#define PARITY_VERSION_MAJOR 0
#define PARITY_VERSION_MINOR 1
#define PARITY_VERSION_PATCH 0
#define PARITY_VERSION_BUILD 0

#define PARITY_STRINGIZE_(x) #x
#define PARITY_STRINGIZE(x) PARITY_STRINGIZE_(x)

#define PARITY_VERSION_TEXT                                                                                  \
    PARITY_STRINGIZE(PARITY_VERSION_MAJOR) "." PARITY_STRINGIZE(PARITY_VERSION_MINOR) "." PARITY_STRINGIZE( \
        PARITY_VERSION_PATCH) "." PARITY_STRINGIZE(PARITY_VERSION_BUILD)
