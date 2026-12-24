// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <windows.h>

#include <gtest/gtest.h>
#include <wil/com.h>

int main(int argc, char** argv)
{
    const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
