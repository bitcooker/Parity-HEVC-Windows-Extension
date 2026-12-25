// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <objidl.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

#include "ColorConversion.h"
#include "HeifLibrary.h"
#include "Picture.h"

struct heif_context;
struct heif_decoding_options;
struct heif_error;
struct heif_image_handle;

namespace parity::heif
{
    class HeifPicture;
    class StreamReader;

    // Which HEVC decoder pictures go through.
    enum class HevcDecoder
    {
        // The GPU for pictures of at least kHardwareMinimumPixels, libde265 for smaller ones, where
        // starting the GPU would take longer than decoding.
        Automatic,
        Software,
        // The GPU whenever it can; libde265 for what it cannot decode.
        Hardware,
    };

    inline constexpr uint64_t kHardwareMinimumPixels = 2u << 20;

    // Limits that protect the host process from hostile or oversized files.
    struct Limits
    {
        // 16384 x 16384 pixels; a 48-megapixel phone photo is far below.
        uint64_t maxPixels = 16384ull * 16384ull;
        // Upper bound for libheif's own allocations while parsing and decoding.
        uint64_t maxTotalMemory = 4ull << 30;
        // Larger EXIF or XMP blocks are ignored.
        size_t maxMetadataBytes = 16u << 20;
        // Top-level pictures beyond this number are not offered as frames.
        size_t maxPictures = 64;
    };

    // A HEIF file whose primary picture is HEVC-coded, read from an IStream through libheif. Its
    // pictures are the primary picture followed by the other top-level HEVC pictures. Thread-safe: all
    // access to libheif and the stream is serialised.
    class HeifFile final : public std::enable_shared_from_this<HeifFile>
    {
    public:
        ~HeifFile();

        HeifFile(const HeifFile&) = delete;
        HeifFile& operator=(const HeifFile&) = delete;

        // Opens the file at the stream's current position. Throws Error.
        [[nodiscard]] static std::shared_ptr<HeifFile> Open(IStream* stream, const Limits& limits = {},
                                                            HevcDecoder decoder = HevcDecoder::Automatic);

        // True when the stream holds a HEIF file whose primary picture is HEVC-coded. Never throws;
        // moves the stream position.
        [[nodiscard]] static bool IsHevcHeif(IStream* stream) noexcept;

        [[nodiscard]] size_t PictureCount() const noexcept
        {
            return pictures_.size();
        }

        // The picture at 'index' (0 is the primary picture); it keeps the file alive.
        [[nodiscard]] std::shared_ptr<HeifPicture> PictureAt(size_t index);

        [[nodiscard]] std::shared_ptr<HeifPicture> Primary()
        {
            return PictureAt(0);
        }

    private:
        friend class HeifPicture;

        HeifFile() = default;

        // 'quiet' leaves out the FileOpened event, for probing.
        static std::shared_ptr<HeifFile> OpenFile(IStream* stream, const Limits& limits, HevcDecoder decoder, bool quiet);

        // Throws for a failed libheif call; reports stream failures as ReadFailed rather than bad data.
        void Check(const heif_error& error) const;

        LibraryScope library_;
        std::unique_ptr<StreamReader> reader_;
        heif_context* context_ = nullptr;
        Limits limits_;
        HevcDecoder decoder_ = HevcDecoder::Automatic;
        std::mutex mutex_;
        std::vector<std::unique_ptr<HeifPicture>> pictures_;
        HeifPicture* decoded_ = nullptr; // the picture whose full decode is cached, guarded by mutex_
    };

    // One top-level picture of a HeifFile: its properties, metadata and decoded pixels (cached).
    class HeifPicture final
    {
    public:
        HeifPicture(HeifFile& file, heif_image_handle* handle, bool isGrid);
        ~HeifPicture();

        HeifPicture(const HeifPicture&) = delete;
        HeifPicture& operator=(const HeifPicture&) = delete;

        // Displayed size: after rotation, mirroring and cropping.
        [[nodiscard]] uint32_t Width() const noexcept
        {
            return width_;
        }

        [[nodiscard]] uint32_t Height() const noexcept
        {
            return height_;
        }

        // How Decode delivers pixels: 8-bit for SDR pictures, 16-bit for pictures with more than 8 bits
        // or HDR transfer functions; with alpha when the picture has an alpha plane.
        [[nodiscard]] PixelLayout Layout() const noexcept
        {
            return layout_;
        }

        // The embedded ICC profile, or empty. Empty also for HDR pictures, which are tone-mapped to sRGB.
        [[nodiscard]] std::span<const uint8_t> IccProfile() const noexcept
        {
            return iccProfile_;
        }

        // True when nclx colour information is converted to sRGB (gamut or tone mapping) while decoding.
        [[nodiscard]] bool ConvertsColours() const noexcept
        {
            return nclx_.has_value();
        }

        [[nodiscard]] bool IsHdr() const noexcept
        {
            return hdr_;
        }

        // True when the picture is a grid of separately coded tiles.
        [[nodiscard]] bool IsGrid() const noexcept
        {
            return isGrid_;
        }

        // The EXIF data as a TIFF structure, with the orientation set to 1 because the decoded pixels
        // are upright already. Empty when the picture has none.
        [[nodiscard]] std::span<const uint8_t> Exif() const noexcept
        {
            return exif_;
        }

        // The XMP packet, with tiff:Orientation set to 1. Empty when the picture has none.
        [[nodiscard]] std::span<const uint8_t> Xmp() const noexcept
        {
            return xmp_;
        }

        // Displayed size of the largest embedded thumbnail; 0 x 0 when there is none.
        [[nodiscard]] uint32_t ThumbnailWidth() const noexcept
        {
            return thumbnailWidth_;
        }

        [[nodiscard]] uint32_t ThumbnailHeight() const noexcept
        {
            return thumbnailHeight_;
        }

        // Decodes the picture on first use and returns the cached result, in Layout(). Throws Error.
        [[nodiscard]] std::shared_ptr<const Picture> Decode();

        // Decodes the embedded thumbnail on first use and returns the cached result, in Layout(). Throws
        // Error, also when there is no thumbnail.
        [[nodiscard]] std::shared_ptr<const Picture> DecodeThumbnail();

        // True when Decode has run, so a scaled copy can be made from its result.
        [[nodiscard]] bool IsDecoded();

        // What tells this picture apart from any other: the file's size and hash and the picture's id, the
        // same in every decoder instance. Nothing if the file cannot be read.
        struct Identity
        {
            uint64_t size;
            uint64_t hash;
            uint32_t item;
            bool operator==(const Identity&) const = default;
        };
        [[nodiscard]] std::optional<Identity> ContentIdentity();

        // Decodes the picture straight to width x height: the YCbCr planes are shrunk before the
        // conversion to RGB, which saves most of the conversion's time for thumbnails. Returns nothing
        // for pictures this does not handle (other than 8-bit SDR YCbCr without alpha, uncommon
        // matrices); use Decode and Downscale then. Not cached. Throws Error.
        [[nodiscard]] std::optional<Picture> DecodeDownscaled(uint32_t width, uint32_t height);

    private:
        struct NclxInfo
        {
            int primaries;
            int transfer;
            Chromaticities chromaticities;
            double peak;
        };

        void ReadColourInformation();
        void ReadMetadata(size_t maxBytes);
        void FindThumbnail();
        const ColourConverter* Converter();
        // The libheif decoder id for a picture of this size.
        [[nodiscard]] const char* DecoderId(uint32_t width, uint32_t height) const noexcept;
        Picture DecodeHandle(heif_image_handle* handle, uint32_t width, uint32_t height, PixelLayout layout,
                             int codecThreads);
        // DecodeHandle for 8-bit 4:2:0 without alpha: nothing when the decoded picture is of another kind.
        std::optional<Picture> DecodeAndConvert420(heif_image_handle* handle, uint32_t width, uint32_t height,
                                                   PixelLayout layout, heif_decoding_options& options);

        HeifFile& file_;
        heif_image_handle* handle_;
        heif_image_handle* thumbnail_ = nullptr;
        bool isGrid_;
        uint32_t width_ = 0;
        uint32_t height_ = 0;
        uint32_t thumbnailWidth_ = 0;
        uint32_t thumbnailHeight_ = 0;
        PixelLayout layout_ = PixelLayout::Bgrx8;
        PixelLayout thumbnailLayout_ = PixelLayout::Bgrx8;
        bool hdr_ = false;
        std::vector<uint8_t> iccProfile_;
        std::vector<uint8_t> exif_;
        std::vector<uint8_t> xmp_;
        std::optional<NclxInfo> nclx_;

        // Guarded by the file's mutex.
        std::optional<std::optional<ColourConverter>> converter_;
        std::shared_ptr<const Picture> picture_;
        std::shared_ptr<const Picture> thumbnailPicture_;
    };
}
