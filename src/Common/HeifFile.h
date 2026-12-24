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

struct heif_context;
struct heif_error;
struct heif_image_handle;

namespace parity::heif
{
    class StreamReader;

    // Limits that protect the host process from hostile or oversized files.
    struct Limits
    {
        // 16384 x 16384 pixels; a 48-megapixel phone photo is far below.
        uint64_t maxPixels = 16384ull * 16384ull;
        // Upper bound for libheif's own allocations while parsing and decoding.
        uint64_t maxTotalMemory = 4ull << 30;
        // Larger EXIF or XMP blocks are ignored.
        size_t maxMetadataBytes = 16u << 20;
    };

    // A decoded picture in display orientation: 4 bytes per pixel in B, G, R, X order (X = 0xFF).
    struct Picture
    {
        uint32_t width = 0;
        uint32_t height = 0;
        size_t stride = 0;
        std::vector<uint8_t> pixels;
    };

    // A HEIF file whose primary picture is HEVC-coded, read from an IStream through libheif.
    // Thread-safe: all access to libheif and the stream is serialised.
    class HeifFile final
    {
    public:
        ~HeifFile();

        HeifFile(const HeifFile&) = delete;
        HeifFile& operator=(const HeifFile&) = delete;

        // Opens the file at the stream's current position. Throws Error.
        [[nodiscard]] static std::shared_ptr<HeifFile> Open(IStream* stream, const Limits& limits = {});

        // True when the stream holds a HEIF file whose primary picture is HEVC-coded. Never throws;
        // moves the stream position.
        [[nodiscard]] static bool IsHevcHeif(IStream* stream) noexcept;

        // Displayed size: after rotation, mirroring and cropping.
        [[nodiscard]] uint32_t Width() const noexcept
        {
            return width_;
        }

        [[nodiscard]] uint32_t Height() const noexcept
        {
            return height_;
        }

        // The embedded ICC profile, or empty.
        [[nodiscard]] std::span<const uint8_t> IccProfile() const noexcept
        {
            return iccProfile_;
        }

        // True when nclx colour information is converted to sRGB while decoding.
        [[nodiscard]] bool ConvertsToSrgb() const noexcept
        {
            return gamutConverter_.has_value();
        }

        // The EXIF data as a TIFF structure, with the orientation set to 1 because the decoded pixels
        // are upright already. Empty when the file has none.
        [[nodiscard]] std::span<const uint8_t> Exif() const noexcept
        {
            return exif_;
        }

        // The XMP packet, with tiff:Orientation set to 1. Empty when the file has none.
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

        // Decodes the primary picture on first use and returns the cached result. Throws Error.
        [[nodiscard]] std::shared_ptr<const Picture> Decode();

        // Decodes the embedded thumbnail on first use and returns the cached result. Throws Error,
        // also when there is no thumbnail.
        [[nodiscard]] std::shared_ptr<const Picture> DecodeThumbnail();

        // True when Decode has run, so a scaled copy can be made from its result.
        [[nodiscard]] bool IsDecoded();

        // Decodes the primary picture straight to width x height: the YCbCr planes are shrunk before
        // the conversion to RGB, which saves most of the conversion's time for thumbnails. Returns
        // nothing for pictures this does not handle (not 8-bit YCbCr, uncommon matrices); use Decode
        // and Downscale then. Not cached. Throws Error.
        [[nodiscard]] std::optional<Picture> DecodeDownscaled(uint32_t width, uint32_t height);

    private:
        HeifFile() = default;

        void ReadColourInformation();
        void ReadMetadata(size_t maxBytes);
        void FindThumbnail();
        std::shared_ptr<const Picture> DecodeHandle(heif_image_handle* handle, uint32_t width, uint32_t height,
                                                    int codecThreads);
        // Throws for a failed libheif call; reports stream failures as ReadFailed rather than bad data.
        void Check(const heif_error& error) const;

        LibraryScope library_;
        std::unique_ptr<StreamReader> reader_;
        heif_context* context_ = nullptr;
        heif_image_handle* primary_ = nullptr;
        heif_image_handle* thumbnail_ = nullptr;
        bool primaryIsGrid_ = false;
        uint32_t width_ = 0;
        uint32_t height_ = 0;
        uint32_t thumbnailWidth_ = 0;
        uint32_t thumbnailHeight_ = 0;
        std::vector<uint8_t> iccProfile_;
        std::vector<uint8_t> exif_;
        std::vector<uint8_t> xmp_;
        std::optional<GamutConverter> gamutConverter_;

        std::mutex mutex_;
        std::shared_ptr<const Picture> picture_;
        std::shared_ptr<const Picture> thumbnailPicture_;
    };
}
