// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "Metadata.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>

namespace parity::heif
{
    namespace
    {
        constexpr uint16_t kOrientationTag = 0x0112;
        constexpr uint16_t kShortType = 3;

        bool IsTiffHeader(std::span<const uint8_t> data) noexcept
        {
            return data.size() >= 8 && ((data[0] == 'I' && data[1] == 'I' && data[2] == 42 && data[3] == 0) ||
                                        (data[0] == 'M' && data[1] == 'M' && data[2] == 0 && data[3] == 42));
        }

        class Tiff
        {
        public:
            explicit Tiff(std::span<uint8_t> data) noexcept : data_(data), bigEndian_(data[0] == 'M')
            {
            }

            std::optional<uint32_t> Read16(size_t offset) const noexcept
            {
                if (offset > data_.size() || data_.size() - offset < 2)
                {
                    return std::nullopt;
                }
                return bigEndian_ ? (data_[offset] << 8) | data_[offset + 1]
                                  : data_[offset] | (data_[offset + 1] << 8);
            }

            std::optional<uint32_t> Read32(size_t offset) const noexcept
            {
                const auto high = Read16(bigEndian_ ? offset : offset + 2);
                const auto low = Read16(bigEndian_ ? offset + 2 : offset);
                if (!high || !low)
                {
                    return std::nullopt;
                }
                return (*high << 16) | *low;
            }

            void Write16(size_t offset, uint16_t value) noexcept
            {
                data_[offset] = static_cast<uint8_t>(bigEndian_ ? value >> 8 : value & 0xFF);
                data_[offset + 1] = static_cast<uint8_t>(bigEndian_ ? value & 0xFF : value >> 8);
            }

        private:
            std::span<uint8_t> data_;
            bool bigEndian_;
        };
    }

    std::span<const uint8_t> TiffFromExifItem(std::span<const uint8_t> item) noexcept
    {
        if (item.size() >= 4)
        {
            const uint64_t offset = (uint64_t{item[0]} << 24) | (item[1] << 16) | (item[2] << 8) | item[3];
            if (offset < item.size() - 4 && IsTiffHeader(item.subspan(4 + static_cast<size_t>(offset))))
            {
                return item.subspan(4 + static_cast<size_t>(offset));
            }
        }

        // Some writers get the offset wrong; look for the marker near the start instead.
        constexpr std::array<uint8_t, 6> marker{'E', 'x', 'i', 'f', 0, 0};
        const auto head = item.first(std::min<size_t>(item.size(), 64));
        const auto found = std::search(head.begin(), head.end(), marker.begin(), marker.end());
        if (found != head.end())
        {
            const auto tiff = item.subspan(static_cast<size_t>(found - head.begin()) + marker.size());
            if (IsTiffHeader(tiff))
            {
                return tiff;
            }
        }
        return IsTiffHeader(item) ? item : std::span<const uint8_t>{};
    }

    bool NormalizeExifOrientation(std::span<uint8_t> tiffData) noexcept
    {
        if (!IsTiffHeader(tiffData))
        {
            return false;
        }
        Tiff tiff(tiffData);
        const auto ifd = tiff.Read32(4);
        const auto count = ifd ? tiff.Read16(*ifd) : std::nullopt;
        if (!count)
        {
            return false;
        }
        for (uint32_t index = 0; index < *count; ++index)
        {
            const size_t entry = size_t{*ifd} + 2 + size_t{index} * 12;
            const auto tag = tiff.Read16(entry);
            const auto type = tiff.Read16(entry + 2);
            const auto values = tiff.Read32(entry + 4);
            const auto value = tiff.Read16(entry + 8);
            if (!tag || !type || !values || !value)
            {
                return false;
            }
            if (*tag == kOrientationTag)
            {
                if (*type != kShortType || *values != 1 || *value == 1)
                {
                    return false;
                }
                tiff.Write16(entry + 8, 1);
                return true;
            }
        }
        return false;
    }

    bool NormalizeXmpOrientation(std::string& xmp)
    {
        bool changed = false;
        // Attribute form: tiff:Orientation="6"; element form: <tiff:Orientation>6</tiff:Orientation>.
        for (const std::string_view prefix : {"tiff:Orientation=\"", "tiff:Orientation='", "<tiff:Orientation>"})
        {
            for (size_t position = xmp.find(prefix); position != std::string::npos;
                 position = xmp.find(prefix, position + 1))
            {
                const size_t digit = position + prefix.size();
                if (digit < xmp.size() && xmp[digit] >= '2' && xmp[digit] <= '8' &&
                    (digit + 1 == xmp.size() || xmp[digit + 1] < '0' || xmp[digit + 1] > '9'))
                {
                    xmp[digit] = '1';
                    changed = true;
                }
            }
        }
        return changed;
    }
}
