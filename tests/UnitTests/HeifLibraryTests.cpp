// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <gtest/gtest.h>

#include "Common/HeifLibrary.h"

namespace
{
    TEST(HeifLibrary, ReportsLinkedLibheifVersion)
    {
        const auto version = parity::heif::LibraryVersion();

        EXPECT_TRUE(version.starts_with("1.")) << version;
    }

    TEST(HeifLibrary, HasHevcDecoder)
    {
        EXPECT_TRUE(parity::heif::CanDecodeHevc());
    }
}
