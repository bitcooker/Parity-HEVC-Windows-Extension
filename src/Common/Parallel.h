// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace parity::heif
{
    // Runs work(firstRow, lastRow) over bands of rows on up to 8 threads. Small jobs ('bytes' below
    // a few megabytes) stay on the calling thread, where starting threads would cost more than it saves.
    // An exception thrown by any band is re-thrown on the calling thread after all bands have finished;
    // escaping a worker thread would terminate the host process.
    template <typename Work>
    void ForEachRowBand(uint32_t rows, size_t bytes, Work&& work)
    {
        const uint32_t threads =
            bytes < (4u << 20) ? 1u : std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
        const uint32_t band = (rows + threads - 1) / std::max(threads, 1u);
        if (band == 0)
        {
            return;
        }

        std::mutex mutex;
        std::exception_ptr failure;
        const auto run = [&](uint32_t first, uint32_t last) noexcept {
            try
            {
                work(first, last);
            }
            catch (...)
            {
                const std::lock_guard lock(mutex);
                if (!failure)
                {
                    failure = std::current_exception();
                }
            }
        };
        {
            std::vector<std::jthread> workers;
            try
            {
                for (uint32_t first = band; first < rows; first += band)
                {
                    workers.emplace_back(run, first, std::min(first + band, rows));
                }
            }
            catch (...)
            {
                // Could not start a thread: the remaining bands run on this one.
                for (uint32_t first = band * static_cast<uint32_t>(workers.size() + 1); first < rows; first += band)
                {
                    run(first, std::min(first + band, rows));
                }
            }
            run(0u, std::min(band, rows));
        } // the workers join here
        if (failure)
        {
            std::rethrow_exception(failure);
        }
    }
}
