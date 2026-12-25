// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HeifFile.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <libheif/heif.h>
#include <libheif/heif_items.h>
#include <libheif/heif_metadata.h>
#include <libheif/heif_aux_images.h>

#include "HardwarePlugin.h"
#include "HeifError.h"
#include "Metadata.h"
#include "Parallel.h"
#include "Scaling.h"
#include "StreamReader.h"
#include "Tracing.h"

namespace parity::heif
{
    namespace
    {
        constexpr uint32_t kDerivedImageReference = heif_fourcc('d', 'i', 'm', 'g');
        constexpr int kMaxDerivationDepth = 4;

        double MillisecondsSince(std::chrono::steady_clock::time_point start)
        {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }

        template <typename T>
        T MinLimit(T current, T requested)
        {
            // 0 disables a libheif limit.
            return current == 0 ? requested : std::min(current, requested);
        }

        // Decides whether an item is HEVC-coded, or derived (grid, identity, overlay) only from HEVC
        // items. Each item is examined once, so hostile files with many duplicate or cyclic references
        // cannot make the walk explode; the total work is also capped.
        class HevcCheck
        {
        public:
            explicit HevcCheck(const heif_context* context) : context_(context)
            {
            }

            bool IsHevc(heif_item_id id, int depth)
            {
                if (const auto known = results_.find(id); known != results_.end())
                {
                    return known->second;
                }
                // Provisionally false: a reference back to an item being examined is not HEVC.
                results_[id] = false;
                if (results_.size() > kMaxItems)
                {
                    return false;
                }
                const bool result = Examine(id, depth);
                results_[id] = result;
                return result;
            }

        private:
            static constexpr size_t kMaxItems = 4096;

            bool Examine(heif_item_id id, int depth)
            {
                const uint32_t type = heif_item_get_item_type(context_, id);
                if (type == heif_item_type_hvc1)
                {
                    return true;
                }
                const bool derived = type == heif_item_type_grid || type == heif_fourcc('i', 'd', 'e', 'n') ||
                                     type == heif_fourcc('i', 'o', 'v', 'l');
                if (!derived || depth >= kMaxDerivationDepth)
                {
                    return false;
                }

                for (int index = 0; index < 64; ++index)
                {
                    uint32_t referenceType = 0;
                    heif_item_id* targets = nullptr;
                    const size_t count = heif_context_get_item_references(context_, id, index, &referenceType, &targets);
                    if (count == 0)
                    {
                        heif_release_item_references(context_, &targets);
                        return false;
                    }
                    bool result = false;
                    if (referenceType == kDerivedImageReference)
                    {
                        result = std::all_of(targets, targets + count,
                                             [&](heif_item_id target) { return IsHevc(target, depth + 1); });
                    }
                    heif_release_item_references(context_, &targets);
                    if (referenceType == kDerivedImageReference)
                    {
                        return result;
                    }
                }
                return false;
            }

            const heif_context* context_;
            std::unordered_map<heif_item_id, bool> results_;
        };

        int DecodingThreads()
        {
            return static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
        }

        struct LumaWeights
        {
            float kr;
            float kb;
        };

        // The YCbCr matrix of H.273 code 'matrix' as libheif applies it (unspecified and unknown ones as
        // BT.601), or nothing for matrices of other kinds (identity, YCgCo, ICtCp, chromaticity-derived).
        std::optional<LumaWeights> MatrixWeights(int matrix)
        {
            switch (matrix)
            {
            case 1:
                return LumaWeights{0.2126f, 0.0722f};
            case 4:
                return LumaWeights{0.30f, 0.11f};
            case 7:
                return LumaWeights{0.212f, 0.087f};
            case 9:
            case 10:
                return LumaWeights{0.2627f, 0.0593f};
            case 0:
            case 8:
            case 11:
            case 12:
            case 13:
            case 14:
                return std::nullopt;
            default:
                return LumaWeights{0.299f, 0.114f};
            }
        }

        // Planes of an 8-bit 4:2:0 picture.
        struct Planes420
        {
            const uint8_t* y;
            const uint8_t* cb;
            const uint8_t* cr;
            size_t yStride;
            size_t cbStride;
            size_t crStride;
        };

        // Converts rows [first, last) to BGRX exactly as libheif converts to interleaved RGB (nearest
        // chroma; integer arithmetic for full range, floating point for limited range).
        void ConvertRows420(const Planes420& planes, uint32_t width, LumaWeights weights, bool fullRange,
                            uint8_t* target, size_t stride, uint32_t first, uint32_t last)
        {
            const float kr = weights.kr;
            const float kb = weights.kb;
            const float rCr = 2 * (-kr + 1);
            const float gCb = 2 * kb * (-kb + 1) / (kb + kr - 1);
            const float gCr = 2 * kr * (-kr + 1) / (kb + kr - 1);
            const float bCb = 2 * (-kb + 1);
            const int rCrFixed = static_cast<int>(std::lround(256 * rCr));
            const int gCbFixed = static_cast<int>(std::lround(256 * gCb));
            const int gCrFixed = static_cast<int>(std::lround(256 * gCr));
            const int bCbFixed = static_cast<int>(std::lround(256 * bCb));
            const auto clip = [](int value) { return static_cast<uint8_t>(std::clamp(value, 0, 255)); };
            const auto round = [](float value) {
                return static_cast<uint8_t>(std::clamp(static_cast<int>(value + 0.5f), 0, 255));
            };
            for (uint32_t row = first; row < last; ++row)
            {
                const uint8_t* y = planes.y + planes.yStride * row;
                const uint8_t* cb = planes.cb + planes.cbStride * (row / 2);
                const uint8_t* cr = planes.cr + planes.crStride * (row / 2);
                uint8_t* out = target + stride * row;
                if (fullRange)
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        const int u = cb[x / 2] - 128;
                        const int v = cr[x / 2] - 128;
                        const int luma = y[x];
                        out[4 * x + 0] = clip(luma + ((bCbFixed * u + 128) >> 8));
                        out[4 * x + 1] = clip(luma + ((gCbFixed * u + gCrFixed * v + 128) >> 8));
                        out[4 * x + 2] = clip(luma + ((rCrFixed * v + 128) >> 8));
                        out[4 * x + 3] = 0xFF;
                    }
                }
                else
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        const float luma = (static_cast<float>(y[x]) - 16.0f) * 1.1689f;
                        const float u = static_cast<float>(cb[x / 2] - 128) * 1.1429f;
                        const float v = static_cast<float>(cr[x / 2] - 128) * 1.1429f;
                        out[4 * x + 0] = round(luma + bCb * u);
                        out[4 * x + 1] = round(luma + gCb * u + gCr * v);
                        out[4 * x + 2] = round(luma + rCr * v);
                        out[4 * x + 3] = 0xFF;
                    }
                }
            }
        }
    }

    namespace
    {
        // How a picture with these properties is delivered.
        PixelLayout LayoutFor(const heif_image_handle* handle, bool hdr)
        {
            const bool alpha = heif_image_handle_has_alpha_channel(handle) != 0;
            const bool premultiplied = alpha && heif_image_handle_is_premultiplied_alpha(handle) != 0;
            const bool wide = hdr || heif_image_handle_get_luma_bits_per_pixel(handle) > 8;
            if (wide)
            {
                return alpha ? (premultiplied ? PixelLayout::Prgba16 : PixelLayout::Rgba16) : PixelLayout::Rgbx16;
            }
            return alpha ? (premultiplied ? PixelLayout::Pbgra8 : PixelLayout::Bgra8) : PixelLayout::Bgrx8;
        }

        // Scales a 'bits'-bit sample to 16 bits, so that the maximum maps to 65535.
        uint16_t ScaleTo16(uint32_t value, int bits)
        {
            if (bits >= 16)
            {
                return static_cast<uint16_t>(value);
            }
            const uint32_t maximum = (1u << bits) - 1;
            return static_cast<uint16_t>((std::min(value, maximum) * 65535u + maximum / 2) / maximum);
        }
    }

    HeifFile::~HeifFile()
    {
        pictures_.clear();
        if (context_ != nullptr)
        {
            heif_context_free(context_);
        }
    }

    void HeifFile::Check(const heif_error& error) const
    {
        if (error.code != heif_error_Ok && reader_ && reader_->StreamFailed())
        {
            throw Error(ErrorKind::ReadFailed, "reading the stream failed");
        }
        ThrowIfFailed(error);
    }

    std::shared_ptr<HeifFile> HeifFile::Open(IStream* stream, const Limits& limits, HevcDecoder decoder)
    {
        return OpenFile(stream, limits, decoder, false);
    }

    std::shared_ptr<HeifFile> HeifFile::OpenFile(IStream* stream, const Limits& limits, HevcDecoder decoder, bool quiet)
    {
        std::shared_ptr<HeifFile> file(new HeifFile());
        file->limits_ = limits;
        file->decoder_ = decoder;
        file->reader_ = std::make_unique<StreamReader>(stream);

        std::array<uint8_t, 512> prefix{};
        const size_t prefixSize = file->reader_->Peek(prefix.data(), prefix.size());
        if (file->reader_->StreamFailed())
        {
            throw Error(ErrorKind::ReadFailed, "reading the stream failed");
        }
        if (prefixSize < 12 || heif_check_filetype(prefix.data(), static_cast<int>(prefixSize)) == heif_filetype_no)
        {
            throw Error(ErrorKind::NotHevcHeif, "not a HEIF file");
        }

        file->context_ = heif_context_alloc();
        if (file->context_ == nullptr)
        {
            throw Error(ErrorKind::OutOfMemory, "heif_context_alloc failed");
        }
        heif_security_limits* securityLimits = heif_context_get_security_limits(file->context_);
        securityLimits->max_image_size_pixels = MinLimit(securityLimits->max_image_size_pixels, limits.maxPixels);
        securityLimits->max_total_memory = MinLimit(securityLimits->max_total_memory, limits.maxTotalMemory);
        heif_context_set_max_decoding_threads(file->context_, DecodingThreads());

        file->Check(heif_context_read_from_reader(file->context_, &StreamReader::Callbacks(), file->reader_.get(),
                                                  nullptr));

        heif_item_id primaryId = 0;
        file->Check(heif_context_get_primary_image_ID(file->context_, &primaryId));
        HevcCheck hevc(file->context_);
        if (!hevc.IsHevc(primaryId, 0))
        {
            throw Error(ErrorKind::NotHevcHeif, "the primary picture is not HEVC-coded");
        }

        // The primary picture first, then the other top-level HEVC pictures in file order.
        std::vector<heif_item_id> ids{primaryId};
        const int count = heif_context_get_number_of_top_level_images(file->context_);
        if (count > 1)
        {
            std::vector<heif_item_id> topLevel(static_cast<size_t>(count));
            const int listed = heif_context_get_list_of_top_level_image_IDs(file->context_, topLevel.data(), count);
            for (int index = 0; index < listed && ids.size() < limits.maxPictures; ++index)
            {
                const heif_item_id id = topLevel[static_cast<size_t>(index)];
                if (id != primaryId && hevc.IsHevc(id, 0))
                {
                    ids.push_back(id);
                }
            }
        }

        for (const heif_item_id id : ids)
        {
            const bool primary = id == primaryId;
            heif_image_handle* handle = nullptr;
            const heif_error error = heif_context_get_image_handle(file->context_, id, &handle);
            if (error.code != heif_error_Ok)
            {
                if (primary)
                {
                    file->Check(error);
                }
                continue;
            }
            std::unique_ptr<heif_image_handle, decltype(&heif_image_handle_release)> owned(
                handle, &heif_image_handle_release);
            const int width = heif_image_handle_get_width(handle);
            const int height = heif_image_handle_get_height(handle);
            const bool validSize = width > 0 && height > 0;
            const bool tooLarge = static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > limits.maxPixels;
            if (primary && !validSize)
            {
                throw Error(ErrorKind::InvalidData, "invalid picture size");
            }
            if (primary && tooLarge)
            {
                throw Error(ErrorKind::LimitExceeded, "picture too large");
            }
            if (!validSize || tooLarge)
            {
                continue;
            }
            const bool isGrid = heif_item_get_item_type(file->context_, id) == heif_item_type_grid;
            auto picture = std::make_unique<HeifPicture>(*file, handle, isGrid);
            (void)owned.release(); // the HeifPicture owns the handle now
            file->pictures_.push_back(std::move(picture));
        }
        if (file->pictures_.empty())
        {
            throw Error(ErrorKind::InvalidData, "no primary picture");
        }
        const HeifPicture& primary = *file->pictures_.front();
        if (!quiet)
        {
            TraceLoggingWrite(g_parityProvider, "FileOpened", TraceLoggingUInt64(file->pictures_.size(), "Pictures"),
                          TraceLoggingUInt32(primary.Width(), "Width"), TraceLoggingUInt32(primary.Height(), "Height"),
                          TraceLoggingBool(primary.IsGrid(), "Grid"),
                          TraceLoggingUInt32(static_cast<uint32_t>(primary.Layout()), "Layout"),
                          TraceLoggingBool(primary.IsHdr(), "Hdr"), TraceLoggingBool(!primary.IccProfile().empty(), "Icc"),
                          TraceLoggingBool(!primary.Exif().empty(), "Exif"),
                          TraceLoggingBool(primary.ThumbnailWidth() > 0, "Thumbnail"));
        }
        return file;
    }

    bool HeifFile::IsHevcHeif(IStream* stream) noexcept
    {
        try
        {
            return OpenFile(stream, {}, HevcDecoder::Automatic, true) != nullptr;
        }
        catch (...)
        {
            return false;
        }
    }

    std::shared_ptr<HeifPicture> HeifFile::PictureAt(size_t index)
    {
        if (index >= pictures_.size())
        {
            throw Error(ErrorKind::Failed, "no such picture");
        }
        return std::shared_ptr<HeifPicture>(shared_from_this(), pictures_[index].get());
    }

    HeifPicture::HeifPicture(HeifFile& file, heif_image_handle* handle, bool isGrid)
        : file_(file), handle_(handle), isGrid_(isGrid)
    {
        width_ = static_cast<uint32_t>(heif_image_handle_get_width(handle));
        height_ = static_cast<uint32_t>(heif_image_handle_get_height(handle));
        ReadColourInformation();
        layout_ = LayoutFor(handle_, hdr_);
        ReadMetadata(file.limits_.maxMetadataBytes);
        FindThumbnail();
        if (thumbnail_ != nullptr)
        {
            thumbnailLayout_ = LayoutFor(thumbnail_, hdr_);
            const auto premultiplied = [](PixelLayout layout) {
                return layout == PixelLayout::Pbgra8 || layout == PixelLayout::Prgba16;
            };
            // ConvertLayout cannot change premultiplication, so such a thumbnail is not used.
            if (HasAlpha(thumbnailLayout_) && HasAlpha(layout_) &&
                premultiplied(thumbnailLayout_) != premultiplied(layout_))
            {
                heif_image_handle_release(thumbnail_);
                thumbnail_ = nullptr;
                thumbnailWidth_ = 0;
                thumbnailHeight_ = 0;
            }
        }
    }

    HeifPicture::~HeifPicture()
    {
        if (thumbnail_ != nullptr)
        {
            heif_image_handle_release(thumbnail_);
        }
        heif_image_handle_release(handle_);
    }

    void HeifPicture::ReadColourInformation()
    {
        const size_t iccSize = heif_image_handle_get_raw_color_profile_size(handle_);
        if (iccSize > 0)
        {
            std::vector<uint8_t> profile(iccSize);
            if (heif_image_handle_get_raw_color_profile(handle_, profile.data()).code == heif_error_Ok)
            {
                iccProfile_ = std::move(profile);
            }
        }

        heif_color_profile_nclx* nclx = nullptr;
        if (heif_image_handle_get_nclx_color_profile(handle_, &nclx).code == heif_error_Ok && nclx != nullptr)
        {
            const Chromaticities chromaticities{
                nclx->color_primary_red_x,   nclx->color_primary_red_y,  nclx->color_primary_green_x,
                nclx->color_primary_green_y, nclx->color_primary_blue_x, nclx->color_primary_blue_y,
                nclx->color_primary_white_x, nclx->color_primary_white_y,
            };
            const int primaries = nclx->color_primaries;
            const int transfer = nclx->transfer_characteristics;
            const bool hdr = transfer == 16 || transfer == 18;
            // An ICC profile describes the pixels better than nclx, except for HDR, which is tone-mapped.
            if ((hdr || iccProfile_.empty()) && ColourConverter::IsNeeded(primaries, transfer, chromaticities))
            {
                double peak = ColourConverter::kDefaultPeak;
                heif_content_light_level lightLevel{};
                if (heif_image_handle_get_content_light_level(handle_, &lightLevel) &&
                    lightLevel.max_content_light_level > 0)
                {
                    peak = std::max<double>(lightLevel.max_content_light_level, ColourConverter::kReferenceWhite);
                }
                nclx_ = NclxInfo{primaries, transfer, chromaticities, peak};
                hdr_ = hdr;
                if (hdr)
                {
                    iccProfile_.clear();
                }
            }
        }
        heif_nclx_color_profile_free(nclx);
    }

    void HeifPicture::ReadMetadata(size_t maxBytes)
    {
        const int count = heif_image_handle_get_number_of_metadata_blocks(handle_, nullptr);
        if (count <= 0)
        {
            return;
        }
        std::vector<heif_item_id> ids(static_cast<size_t>(std::min(count, 64)));
        const int listed = heif_image_handle_get_list_of_metadata_block_IDs(handle_, nullptr, ids.data(),
                                                                           static_cast<int>(ids.size()));
        for (int index = 0; index < listed; ++index)
        {
            const heif_item_id id = ids[static_cast<size_t>(index)];
            const std::string_view type = heif_image_handle_get_metadata_type(handle_, id);
            const char* contentType = heif_image_handle_get_metadata_content_type(handle_, id);
            const bool isExif = type == "Exif";
            const bool isXmp = type == "mime" && contentType != nullptr &&
                               std::string_view(contentType) == "application/rdf+xml";
            if ((isExif && !exif_.empty()) || (isXmp && !xmp_.empty()) || (!isExif && !isXmp))
            {
                continue;
            }
            const size_t size = heif_image_handle_get_metadata_size(handle_, id);
            if (size == 0 || size > maxBytes)
            {
                continue;
            }
            std::vector<uint8_t> data(size);
            if (heif_image_handle_get_metadata(handle_, id, data.data()).code != heif_error_Ok)
            {
                continue;
            }
            if (isExif)
            {
                const auto tiff = TiffFromExifItem(data);
                exif_.assign(tiff.begin(), tiff.end());
                NormalizeExifOrientation(exif_);
            }
            else
            {
                std::string text(data.begin(), data.end());
                NormalizeXmpOrientation(text);
                xmp_.assign(text.begin(), text.end());
            }
        }
    }

    void HeifPicture::FindThumbnail()
    {
        std::array<heif_item_id, 8> ids{};
        const int count = heif_image_handle_get_list_of_thumbnail_IDs(handle_, ids.data(), static_cast<int>(ids.size()));
        for (int index = 0; index < count; ++index)
        {
            heif_image_handle* handle = nullptr;
            if (heif_image_handle_get_thumbnail(handle_, ids[static_cast<size_t>(index)], &handle).code != heif_error_Ok)
            {
                continue;
            }
            const int width = heif_image_handle_get_width(handle);
            const int height = heif_image_handle_get_height(handle);
            if (width > 0 && height > 0 && width <= static_cast<int>(width_) && height <= static_cast<int>(height_) &&
                static_cast<uint32_t>(width) * static_cast<uint32_t>(height) > thumbnailWidth_ * thumbnailHeight_)
            {
                if (thumbnail_ != nullptr)
                {
                    heif_image_handle_release(thumbnail_);
                }
                thumbnail_ = handle;
                thumbnailWidth_ = static_cast<uint32_t>(width);
                thumbnailHeight_ = static_cast<uint32_t>(height);
            }
            else
            {
                heif_image_handle_release(handle);
            }
        }
    }

    const ColourConverter* HeifPicture::Converter()
    {
        if (!converter_)
        {
            converter_ = nclx_ ? ColourConverter::ForNclx(nclx_->primaries, nclx_->transfer, nclx_->chromaticities,
                                                          nclx_->peak)
                               : std::nullopt;
        }
        return converter_->has_value() ? &**converter_ : nullptr;
    }

    std::shared_ptr<const Picture> HeifPicture::Decode()
    {
        const std::lock_guard lock(file_.mutex_);
        if (!picture_)
        {
            // Only one full decode per file stays cached, so a file with many frames cannot pile up memory.
            if (file_.decoded_ != nullptr && file_.decoded_ != this)
            {
                file_.decoded_->picture_.reset();
            }
            file_.decoded_ = this;
            // A grid's tiles are decoded in parallel by libheif. A single coded picture (older Samsung
            // phones store 37 megapixels as one) is only parallel inside libde265, about 3.5 times faster.
            picture_ = std::make_shared<const Picture>(
                DecodeHandle(handle_, width_, height_, layout_, isGrid_ ? 1 : DecodingThreads()));
        }
        return picture_;
    }

    std::shared_ptr<const Picture> HeifPicture::DecodeThumbnail()
    {
        const std::lock_guard lock(file_.mutex_);
        if (thumbnail_ == nullptr)
        {
            throw Error(ErrorKind::Unsupported, "no thumbnail");
        }
        if (!thumbnailPicture_)
        {
            Picture thumbnail = DecodeHandle(thumbnail_, thumbnailWidth_, thumbnailHeight_, thumbnailLayout_, 1);
            if (thumbnail.layout != layout_)
            {
                thumbnail = ConvertLayout(thumbnail, layout_);
            }
            thumbnailPicture_ = std::make_shared<const Picture>(std::move(thumbnail));
        }
        return thumbnailPicture_;
    }

    bool HeifPicture::IsDecoded()
    {
        const std::lock_guard lock(file_.mutex_);
        return picture_ != nullptr;
    }

    std::optional<HeifPicture::Identity> HeifPicture::ContentIdentity()
    {
        const std::lock_guard lock(file_.mutex_);
        const auto hash = file_.reader_->Hash();
        if (!hash)
        {
            return std::nullopt;
        }
        return Identity{static_cast<uint64_t>(file_.reader_->Size()), *hash, heif_image_handle_get_item_id(handle_)};
    }

    const char* HeifPicture::DecoderId(uint32_t width, uint32_t height) const noexcept
    {
        switch (file_.decoder_)
        {
        case HevcDecoder::Software:
            return kSoftwareDecoderId;
        case HevcDecoder::Hardware:
            return kHardwareDecoderId;
        default:
            return uint64_t{width} * height >= kHardwareMinimumPixels ? kHardwareDecoderId : kSoftwareDecoderId;
        }
    }

    Picture HeifPicture::DecodeHandle(heif_image_handle* handle, uint32_t width, uint32_t height, PixelLayout layout,
                                      int codecThreads)
    {
        const auto start = std::chrono::steady_clock::now();
        const std::unique_ptr<heif_decoding_options, decltype(&heif_decoding_options_free)> options(
            heif_decoding_options_alloc(), &heif_decoding_options_free);
        if (!options)
        {
            throw Error(ErrorKind::OutOfMemory, "heif_decoding_options_alloc failed");
        }
        const bool wide = IsWide(layout);
        const bool alpha = HasAlpha(layout);
        options->convert_hdr_to_8bit = wide ? 0 : 1;
        options->num_codec_threads = codecThreads;
        options->decoder_id = DecoderId(width, height);
        // 8-bit 4:2:0 without alpha, what phones take, is converted to RGB here, on all cores.
        heif_colorspace colorspace = heif_colorspace_undefined;
        heif_chroma coded = heif_chroma_undefined;
        if (!wide && !alpha && heif_image_handle_get_luma_bits_per_pixel(handle) == 8 &&
            heif_image_handle_get_preferred_decoding_colorspace(handle, &colorspace, &coded).code == heif_error_Ok &&
            colorspace == heif_colorspace_YCbCr && coded == heif_chroma_420)
        {
            if (auto picture = DecodeAndConvert420(handle, width, height, layout, *options))
            {
                TraceLoggingWrite(g_parityProvider, "PictureDecoded",
                                  TraceLoggingString(handle == thumbnail_ ? "thumbnail" : "full", "Kind"),
                                  TraceLoggingUInt32(width, "Width"), TraceLoggingUInt32(height, "Height"),
                                  TraceLoggingUInt32(static_cast<uint32_t>(layout), "Layout"),
                                  TraceLoggingString(options->decoder_id, "Decoder"),
                                  TraceLoggingFloat64(MillisecondsSince(start), "Milliseconds"));
                return std::move(*picture);
            }
        }
        const heif_chroma chroma = wide ? (alpha ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RRGGBB_LE)
                                        : (alpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB);

        heif_image* decoded = nullptr;
        file_.Check(heif_decode_image(handle, &decoded, heif_colorspace_RGB, chroma, options.get()));
        const std::unique_ptr<heif_image, decltype(&heif_image_release)> image(decoded, &heif_image_release);

        size_t sourceStride = 0;
        const uint8_t* source = heif_image_get_plane_readonly2(image.get(), heif_channel_interleaved, &sourceStride);
        const int decodedWidth = heif_image_get_width(image.get(), heif_channel_interleaved);
        const int decodedHeight = heif_image_get_height(image.get(), heif_channel_interleaved);
        const int bits = heif_image_get_bits_per_pixel_range(image.get(), heif_channel_interleaved);
        const size_t channels = alpha ? 4 : 3;
        const size_t sourcePixelBytes = channels * (wide ? 2 : 1);
        if (source == nullptr || decodedWidth <= 0 || decodedHeight <= 0 || bits < 1 || bits > 16 ||
            sourceStride < size_t(decodedWidth) * sourcePixelBytes)
        {
            throw Error(ErrorKind::InvalidData, "decoding produced no pixels");
        }

        // The size reported before decoding is what WIC callers allocate for. If the decoded picture
        // differs (malformed files), copy the overlap and leave the rest opaque black.
        Picture picture = Picture::Allocate(width, height, layout);
        const uint32_t copyWidth = std::min(width, static_cast<uint32_t>(decodedWidth));
        const uint32_t copyHeight = std::min(height, static_cast<uint32_t>(decodedHeight));
        const ColourConverter* converter = Converter();
        ForEachRowBand(height, picture.pixels.size(), [&](uint32_t firstRow, uint32_t lastRow) {
            for (uint32_t y = firstRow; y < lastRow; ++y)
            {
                uint8_t* target = picture.pixels.data() + y * picture.stride;
                const uint32_t rowWidth = y < copyHeight ? copyWidth : 0;
                const uint8_t* row = rowWidth > 0 ? source + y * sourceStride : nullptr;
                if (wide)
                {
                    auto* out = reinterpret_cast<uint16_t*>(target);
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        uint16_t* pixel = out + size_t{x} * 4;
                        if (x < rowWidth)
                        {
                            for (size_t c = 0; c < channels; ++c)
                            {
                                uint16_t sample = 0;
                                std::memcpy(&sample, row + (size_t{x} * channels + c) * 2, 2);
                                pixel[c] = ScaleTo16(sample, bits);
                            }
                            if (!alpha)
                            {
                                pixel[3] = 0xFFFF;
                            }
                        }
                        else
                        {
                            pixel[3] = 0xFFFF;
                        }
                    }
                    if (converter != nullptr)
                    {
                        converter->ConvertRgbx16(out, width);
                    }
                }
                else
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        uint8_t* pixel = target + size_t{x} * 4;
                        if (x < rowWidth)
                        {
                            const uint8_t* in = row + size_t{x} * channels;
                            pixel[0] = in[2];
                            pixel[1] = in[1];
                            pixel[2] = in[0];
                            pixel[3] = alpha ? in[3] : 0xFF;
                        }
                        else
                        {
                            pixel[3] = 0xFF;
                        }
                    }
                    if (converter != nullptr)
                    {
                        converter->ConvertBgrx(target, width);
                    }
                }
            }
        });
        TraceLoggingWrite(g_parityProvider, "PictureDecoded",
                          TraceLoggingString(handle == thumbnail_ ? "thumbnail" : "full", "Kind"),
                          TraceLoggingUInt32(width, "Width"), TraceLoggingUInt32(height, "Height"),
                          TraceLoggingUInt32(static_cast<uint32_t>(layout), "Layout"),
                          TraceLoggingString(options->decoder_id, "Decoder"),
                          TraceLoggingFloat64(MillisecondsSince(start), "Milliseconds"));
        return picture;
    }

    std::optional<Picture> HeifPicture::DecodeAndConvert420(heif_image_handle* handle, uint32_t width,
                                                            uint32_t height, PixelLayout layout,
                                                            heif_decoding_options& options)
    {
        options.output_image_nclx_profile_passthrough = 1; // the coded samples
        heif_image* decoded = nullptr;
        file_.Check(heif_decode_image(handle, &decoded, heif_colorspace_undefined, heif_chroma_undefined, &options));
        options.output_image_nclx_profile_passthrough = 0;
        const std::unique_ptr<heif_image, decltype(&heif_image_release)> image(decoded, &heif_image_release);

        heif_color_profile_nclx* nclx = nullptr;
        if (heif_image_get_colorspace(image.get()) != heif_colorspace_YCbCr ||
            heif_image_get_chroma_format(image.get()) != heif_chroma_420 ||
            heif_image_get_nclx_color_profile(image.get(), &nclx).code != heif_error_Ok || nclx == nullptr)
        {
            return std::nullopt;
        }
        const auto weights = MatrixWeights(nclx->matrix_coefficients);
        const bool fullRange = nclx->full_range_flag != 0;
        heif_nclx_color_profile_free(nclx);
        Planes420 planes{};
        planes.y = heif_image_get_plane_readonly2(image.get(), heif_channel_Y, &planes.yStride);
        planes.cb = heif_image_get_plane_readonly2(image.get(), heif_channel_Cb, &planes.cbStride);
        planes.cr = heif_image_get_plane_readonly2(image.get(), heif_channel_Cr, &planes.crStride);
        const int lumaWidth = heif_image_get_width(image.get(), heif_channel_Y);
        const int lumaHeight = heif_image_get_height(image.get(), heif_channel_Y);
        const int chromaWidth = heif_image_get_width(image.get(), heif_channel_Cb);
        const int chromaHeight = heif_image_get_height(image.get(), heif_channel_Cb);
        if (!weights || planes.y == nullptr || planes.cb == nullptr || planes.cr == nullptr ||
            heif_image_get_bits_per_pixel_range(image.get(), heif_channel_Y) != 8 ||
            heif_image_get_bits_per_pixel_range(image.get(), heif_channel_Cb) != 8 || lumaWidth <= 0 ||
            lumaHeight <= 0 || chromaWidth < (lumaWidth + 1) / 2 || chromaHeight < (lumaHeight + 1) / 2 ||
            heif_image_get_width(image.get(), heif_channel_Cr) != chromaWidth ||
            heif_image_get_height(image.get(), heif_channel_Cr) != chromaHeight)
        {
            return std::nullopt;
        }

        // A decoded picture of another size than reported (malformed files) is copied where they overlap,
        // the rest left opaque black, as in DecodeHandle.
        Picture picture = Picture::Allocate(width, height, layout);
        const uint32_t copyWidth = std::min(width, static_cast<uint32_t>(lumaWidth));
        const uint32_t copyHeight = std::min(height, static_cast<uint32_t>(lumaHeight));
        const ColourConverter* converter = Converter();
        ForEachRowBand(height, picture.pixels.size(), [&](uint32_t first, uint32_t last) {
            ConvertRows420(planes, copyWidth, *weights, fullRange, picture.pixels.data(), picture.stride,
                           std::min(first, copyHeight), std::min(last, copyHeight));
            for (uint32_t y = first; y < last; ++y)
            {
                uint8_t* target = picture.pixels.data() + picture.stride * y;
                for (uint32_t x = y < copyHeight ? copyWidth : 0; x < width; ++x)
                {
                    target[4 * size_t{x} + 3] = 0xFF;
                }
                if (converter != nullptr)
                {
                    converter->ConvertBgrx(target, width);
                }
            }
        });
        return picture;
    }

    std::optional<Picture> HeifPicture::DecodeDownscaled(uint32_t width, uint32_t height)
    {
        const auto start = std::chrono::steady_clock::now();
        if (layout_ != PixelLayout::Bgrx8 || hdr_)
        {
            return std::nullopt;
        }
        const std::lock_guard lock(file_.mutex_);
        const std::unique_ptr<heif_decoding_options, decltype(&heif_decoding_options_free)> options(
            heif_decoding_options_alloc(), &heif_decoding_options_free);
        if (!options)
        {
            throw Error(ErrorKind::OutOfMemory, "heif_decoding_options_alloc failed");
        }
        options->num_codec_threads = isGrid_ ? 1 : DecodingThreads();
        options->decoder_id = DecoderId(width_, height_);
        // Keep the coded samples: libheif would otherwise convert them to sRGB's BT.601, through RGB, which
        // doubles the decoding time of BT.709 pictures.
        options->output_image_nclx_profile_passthrough = 1;

        // The coded colour space, with transformations applied.
        heif_image* decoded = nullptr;
        file_.Check(heif_decode_image(handle_, &decoded, heif_colorspace_undefined, heif_chroma_undefined, options.get()));
        const std::unique_ptr<heif_image, decltype(&heif_image_release)> image(decoded, &heif_image_release);

        const heif_chroma chroma = heif_image_get_chroma_format(image.get());
        if (heif_image_get_colorspace(image.get()) != heif_colorspace_YCbCr ||
            (chroma != heif_chroma_420 && chroma != heif_chroma_422 && chroma != heif_chroma_444))
        {
            return std::nullopt;
        }
        for (const heif_channel channel : {heif_channel_Y, heif_channel_Cb, heif_channel_Cr})
        {
            if (heif_image_get_bits_per_pixel_range(image.get(), channel) != 8)
            {
                return std::nullopt;
            }
        }
        const int lumaWidth = heif_image_get_width(image.get(), heif_channel_Y);
        const int lumaHeight = heif_image_get_height(image.get(), heif_channel_Y);
        if (lumaWidth != static_cast<int>(width_) || lumaHeight != static_cast<int>(height_) || width > width_ ||
            height > height_ || width == 0 || height == 0)
        {
            return std::nullopt;
        }

        // Matrix coefficients as libheif's own YCbCr-to-RGB conversion uses them: unspecified and
        // unknown matrices are BT.601.
        int matrix = heif_matrix_coefficients_unspecified;
        bool fullRange = true;
        heif_color_profile_nclx* nclx = nullptr;
        if (heif_image_get_nclx_color_profile(image.get(), &nclx).code == heif_error_Ok && nclx != nullptr)
        {
            matrix = nclx->matrix_coefficients;
            fullRange = nclx->full_range_flag != 0;
        }
        heif_nclx_color_profile_free(nclx);
        const auto weights = MatrixWeights(matrix);
        if (!weights)
        {
            return std::nullopt;
        }
        const float kr = weights->kr;
        const float kb = weights->kb;

        // Shrink all three planes to the target size; chroma planes are smaller for 4:2:0 and 4:2:2.
        std::array<std::vector<uint8_t>, 3> planes;
        const std::array channels{heif_channel_Y, heif_channel_Cb, heif_channel_Cr};
        for (size_t index = 0; index < planes.size(); ++index)
        {
            size_t stride = 0;
            const uint8_t* plane = heif_image_get_plane_readonly2(image.get(), channels[index], &stride);
            const int planeWidth = heif_image_get_width(image.get(), channels[index]);
            const int planeHeight = heif_image_get_height(image.get(), channels[index]);
            if (plane == nullptr || planeWidth <= 0 || planeHeight <= 0 || stride < static_cast<size_t>(planeWidth))
            {
                throw Error(ErrorKind::InvalidData, "decoding produced no pixels");
            }
            planes[index].resize(size_t{width} * height);
            DownscalePlane(plane, stride, static_cast<uint32_t>(planeWidth), static_cast<uint32_t>(planeHeight),
                           planes[index].data(), width, height);
        }

        const float yScale = fullRange ? 1.0f : 255.0f / 219.0f;
        const float cScale = fullRange ? 1.0f : 255.0f / 224.0f;
        const float yOffset = fullRange ? 0.0f : 16.0f;
        const float rCr = 2 * (1 - kr);
        const float bCb = 2 * (1 - kb);
        const float gCb = 2 * kb * (1 - kb) / (kb + kr - 1);
        const float gCr = 2 * kr * (1 - kr) / (kb + kr - 1);
        const auto clip = [](float value) {
            return static_cast<uint8_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
        };

        Picture picture = Picture::Allocate(width, height, PixelLayout::Bgrx8);
        for (size_t i = 0; i < size_t{width} * height; ++i)
        {
            const float y = (planes[0][i] - yOffset) * yScale;
            const float cb = (planes[1][i] - 128.0f) * cScale;
            const float cr = (planes[2][i] - 128.0f) * cScale;
            uint8_t* out = picture.pixels.data() + i * 4;
            out[0] = clip(y + bCb * cb);
            out[1] = clip(y + gCb * cb + gCr * cr);
            out[2] = clip(y + rCr * cr);
            out[3] = 0xFF;
        }
        if (const ColourConverter* converter = Converter())
        {
            converter->ConvertBgrx(picture.pixels.data(), size_t{width} * height);
        }
        TraceLoggingWrite(g_parityProvider, "PictureDecoded", TraceLoggingString("downscaled", "Kind"),
                          TraceLoggingUInt32(width, "Width"), TraceLoggingUInt32(height, "Height"),
                          TraceLoggingUInt32(static_cast<uint32_t>(PixelLayout::Bgrx8), "Layout"),
                          TraceLoggingString(options->decoder_id, "Decoder"),
                          TraceLoggingFloat64(MillisecondsSince(start), "Milliseconds"));
        return picture;
    }
}