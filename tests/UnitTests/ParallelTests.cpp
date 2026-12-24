// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <atomic>
#include <set>
#include <stdexcept>

#include <gtest/gtest.h>

#include "Common/Parallel.h"

namespace
{
    using parity::heif::ForEachRowBand;

    TEST(ForEachRowBand, CoversEveryRowOnce)
    {
        std::vector<std::atomic<int>> visits(1000);

        ForEachRowBand(1000, 64u << 20, [&](uint32_t first, uint32_t last) {
            for (uint32_t row = first; row < last; ++row)
            {
                ++visits[row];
            }
        });

        for (const auto& count : visits)
        {
            EXPECT_EQ(count, 1);
        }
    }

    TEST(ForEachRowBand, RethrowsWorkerExceptionsOnTheCallingThread)
    {
        // Only the last band throws, which runs on a worker thread for large jobs.
        EXPECT_THROW(ForEachRowBand(1000, 64u << 20,
                                    [](uint32_t, uint32_t last) {
                                        if (last == 1000)
                                        {
                                            throw std::bad_alloc();
                                        }
                                    }),
                     std::bad_alloc);
    }
}
