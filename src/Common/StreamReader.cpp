// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "StreamReader.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <new>

#include "HeifError.h"

namespace parity::heif
{
    StreamReader::StreamReader(IStream* stream) : stream_(stream)
    {
        if (stream_ == nullptr)
        {
            throw Error(ErrorKind::ReadFailed, "no stream");
        }

        ULARGE_INTEGER position{};
        if (FAILED(stream_->Seek({}, STREAM_SEEK_CUR, &position)))
        {
            throw Error(ErrorKind::ReadFailed, "stream cannot seek");
        }
        origin_ = position.QuadPart;

        STATSTG stat{};
        uint64_t total = 0;
        if (SUCCEEDED(stream_->Stat(&stat, STATFLAG_NONAME)))
        {
            total = stat.cbSize.QuadPart;
        }
        else
        {
            ULARGE_INTEGER end{};
            LARGE_INTEGER origin{};
            origin.QuadPart = static_cast<LONGLONG>(origin_);
            if (FAILED(stream_->Seek({}, STREAM_SEEK_END, &end)) ||
                FAILED(stream_->Seek(origin, STREAM_SEEK_SET, nullptr)))
            {
                throw Error(ErrorKind::ReadFailed, "stream size unknown");
            }
            total = end.QuadPart;
        }

        const uint64_t size = total > origin_ ? total - origin_ : 0;
        size_ = static_cast<int64_t>(std::min<uint64_t>(size, std::numeric_limits<int64_t>::max()));
    }

    const heif_reader& StreamReader::Callbacks() noexcept
    {
        static const heif_reader callbacks = [] {
            heif_reader reader{};
            reader.reader_api_version = 1;
            reader.get_position = &StreamReader::GetPosition;
            reader.read = &StreamReader::Read;
            reader.seek = &StreamReader::Seek;
            reader.wait_for_file_size = &StreamReader::WaitForFileSize;
            return reader;
        }();
        return callbacks;
    }

    int64_t StreamReader::GetPosition(void* userdata) noexcept
    {
        return static_cast<StreamReader*>(userdata)->position_;
    }

    int StreamReader::Read(void* data, size_t size, void* userdata) noexcept
    {
        auto& self = *static_cast<StreamReader*>(userdata);
        if (size > static_cast<uint64_t>(self.size_ - self.position_))
        {
            return -1;
        }

        // Always seek first: the stream is shared with the caller, which may move its position
        // between libheif's calls.
        LARGE_INTEGER offset{};
        offset.QuadPart = static_cast<LONGLONG>(self.origin_ + static_cast<uint64_t>(self.position_));
        if (FAILED(self.stream_->Seek(offset, STREAM_SEEK_SET, nullptr)))
        {
            self.streamFailed_ = true;
            return -1;
        }

        auto* bytes = static_cast<BYTE*>(data);
        size_t remaining = size;
        while (remaining > 0)
        {
            const ULONG chunk = static_cast<ULONG>(std::min<size_t>(remaining, 1u << 30));
            ULONG read = 0;
            const HRESULT hr = self.stream_->Read(bytes, chunk, &read);
            if (FAILED(hr))
            {
                self.streamFailed_ = true;
                return -1;
            }
            if (read == 0)
            {
                return -1;
            }
            bytes += read;
            remaining -= read;
            self.position_ += read;
        }
        return 0;
    }

    size_t StreamReader::Peek(void* data, size_t size) noexcept
    {
        const int64_t saved = position_;
        position_ = 0;
        const size_t count = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(size), size_));
        const bool ok = Read(data, count, this) == 0;
        position_ = saved;
        return ok ? count : 0;
    }

    std::optional<uint64_t> StreamReader::Hash() noexcept
    {
        const std::unique_ptr<uint64_t[]> chunk(new (std::nothrow) uint64_t[(1u << 20) / sizeof(uint64_t)]);
        if (!chunk)
        {
            return std::nullopt;
        }
        const int64_t saved = position_;
        position_ = 0;
        uint64_t hash = 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(size_);
        bool ok = true;
        while (ok && position_ < size_)
        {
            const auto count = static_cast<size_t>(std::min<int64_t>(1 << 20, size_ - position_));
            const size_t words = (count + sizeof(uint64_t) - 1) / sizeof(uint64_t);
            chunk[words - 1] = 0; // the padding of a last, partial word
            ok = Read(chunk.get(), count, this) == 0;
            for (size_t i = 0; ok && i < words; ++i)
            {
                hash = (hash ^ chunk[i]) * 0xFF51AFD7ED558CCDull;
                hash ^= hash >> 33;
            }
        }
        position_ = saved;
        return ok ? std::optional<uint64_t>(hash) : std::nullopt;
    }

    int StreamReader::Seek(int64_t position, void* userdata) noexcept
    {
        auto& self = *static_cast<StreamReader*>(userdata);
        if (position < 0 || position > self.size_)
        {
            return -1;
        }
        self.position_ = position;
        return 0;
    }

    heif_reader_grow_status StreamReader::WaitForFileSize(int64_t targetSize, void* userdata) noexcept
    {
        const auto& self = *static_cast<StreamReader*>(userdata);
        return targetSize <= self.size_ ? heif_reader_grow_status_size_reached
                                        : heif_reader_grow_status_size_beyond_eof;
    }
}
