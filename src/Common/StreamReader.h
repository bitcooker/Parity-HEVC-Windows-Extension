// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <objidl.h>

#include <cstdint>
#include <optional>

#include <libheif/heif.h>
#include <wil/com.h>

namespace parity::heif
{
    // Lets libheif read from an IStream. The stream's position when the reader is created is treated
    // as the start of the file, so pictures embedded in larger streams work.
    class StreamReader final
    {
    public:
        explicit StreamReader(IStream* stream);

        StreamReader(const StreamReader&) = delete;
        StreamReader& operator=(const StreamReader&) = delete;

        [[nodiscard]] static const heif_reader& Callbacks() noexcept;

        [[nodiscard]] int64_t Size() const noexcept
        {
            return size_;
        }

        // Reads up to 'size' bytes from the start of the file without changing libheif's position.
        [[nodiscard]] size_t Peek(void* data, size_t size) noexcept;

        // A hash of the whole file, without changing libheif's position; nothing if it cannot be read.
        [[nodiscard]] std::optional<uint64_t> Hash() noexcept;

        // True when the reader failed because the stream reported an error (not because of bad data).
        [[nodiscard]] bool StreamFailed() const noexcept
        {
            return streamFailed_;
        }

    private:
        static int64_t GetPosition(void* userdata) noexcept;
        static int Read(void* data, size_t size, void* userdata) noexcept;
        static int Seek(int64_t position, void* userdata) noexcept;
        static heif_reader_grow_status WaitForFileSize(int64_t targetSize, void* userdata) noexcept;

        wil::com_ptr<IStream> stream_;
        uint64_t origin_ = 0;
        int64_t size_ = 0;
        int64_t position_ = 0;
        bool streamFailed_ = false;
    };
}
