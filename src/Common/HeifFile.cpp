#include "HeifFile.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <libheif/heif.h>
#include <libheif/heif_items.h>
#include <libheif/heif_metadata.h>

#include "HeifError.h"
#include "Metadata.h"
#include "Parallel.h"
#include "Scaling.h"
#include "StreamReader.h"

namespace parity::heif
{
    namespace
    {
        constexpr uint32_t kDerivedImageReference = heif_fourcc('d', 'i', 'm', 'g');
        constexpr int kMaxDerivationDepth = 4;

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
    }

    HeifFile::~HeifFile()
    {
        if (thumbnail_ != nullptr)
        {
            heif_image_handle_release(thumbnail_);
        }
        if (primary_ != nullptr)
        {
            heif_image_handle_release(primary_);
        }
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

    std::shared_ptr<HeifFile> HeifFile::Open(IStream* stream, const Limits& limits)
    {
        std::shared_ptr<HeifFile> file(new HeifFile());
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
        if (!HevcCheck(file->context_).IsHevc(primaryId, 0))
        {
            throw Error(ErrorKind::NotHevcHeif, "the primary picture is not HEVC-coded");
        }
        file->Check(heif_context_get_primary_image_handle(file->context_, &file->primary_));
        file->primaryIsGrid_ = heif_item_get_item_type(file->context_, primaryId) == heif_item_type_grid;

        const int width = heif_image_handle_get_width(file->primary_);
        const int height = heif_image_handle_get_height(file->primary_);
        if (width <= 0 || height <= 0)
        {
            throw Error(ErrorKind::InvalidData, "invalid picture size");
        }
        if (static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > limits.maxPixels)
        {
            throw Error(ErrorKind::LimitExceeded, "picture too large");
        }
        file->width_ = static_cast<uint32_t>(width);
        file->height_ = static_cast<uint32_t>(height);

        file->ReadColourInformation();
        file->ReadMetadata(limits.maxMetadataBytes);
        file->FindThumbnail();
        return file;
    }

    bool HeifFile::IsHevcHeif(IStream* stream) noexcept
    {
        try
        {
            return Open(stream) != nullptr;
        }
        catch (...)
        {
            return false;
        }
    }

    void HeifFile::ReadColourInformation()
    {
        const size_t iccSize = heif_image_handle_get_raw_color_profile_size(primary_);
        if (iccSize > 0)
        {
            std::vector<uint8_t> profile(iccSize);
            if (heif_image_handle_get_raw_color_profile(primary_, profile.data()).code == heif_error_Ok)
            {
                iccProfile_ = std::move(profile);
                return;
            }
        }

        heif_color_profile_nclx* nclx = nullptr;
        if (heif_image_handle_get_nclx_color_profile(primary_, &nclx).code == heif_error_Ok && nclx != nullptr)
        {
            const Chromaticities primaries{
                nclx->color_primary_red_x,   nclx->color_primary_red_y,  nclx->color_primary_green_x,
                nclx->color_primary_green_y, nclx->color_primary_blue_x, nclx->color_primary_blue_y,
                nclx->color_primary_white_x, nclx->color_primary_white_y,
            };
            gamutConverter_ = GamutConverter::ForNclx(nclx->color_primaries, nclx->transfer_characteristics, primaries);
        }
        heif_nclx_color_profile_free(nclx);
    }

    void HeifFile::ReadMetadata(size_t maxBytes)
    {
        const int count = heif_image_handle_get_number_of_metadata_blocks(primary_, nullptr);
        if (count <= 0)
        {
            return;
        }
        std::vector<heif_item_id> ids(static_cast<size_t>(std::min(count, 64)));
        const int listed = heif_image_handle_get_list_of_metadata_block_IDs(primary_, nullptr, ids.data(),
                                                                           static_cast<int>(ids.size()));
        for (int index = 0; index < listed; ++index)
        {
            const heif_item_id id = ids[static_cast<size_t>(index)];
            const std::string_view type = heif_image_handle_get_metadata_type(primary_, id);
            const char* contentType = heif_image_handle_get_metadata_content_type(primary_, id);
            const bool isExif = type == "Exif";
            const bool isXmp = type == "mime" && contentType != nullptr &&
                               std::string_view(contentType) == "application/rdf+xml";
            if ((isExif && !exif_.empty()) || (isXmp && !xmp_.empty()) || (!isExif && !isXmp))
            {
                continue;
            }
            const size_t size = heif_image_handle_get_metadata_size(primary_, id);
            if (size == 0 || size > maxBytes)
            {
                continue;
            }
            std::vector<uint8_t> data(size);
            if (heif_image_handle_get_metadata(primary_, id, data.data()).code != heif_error_Ok)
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

    void HeifFile::FindThumbnail()
    {
        std::array<heif_item_id, 8> ids{};
        const int count = heif_image_handle_get_list_of_thumbnail_IDs(primary_, ids.data(), static_cast<int>(ids.size()));
        for (int index = 0; index < count; ++index)
        {
            heif_image_handle* handle = nullptr;
            if (heif_image_handle_get_thumbnail(primary_, ids[static_cast<size_t>(index)], &handle).code != heif_error_Ok)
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

    std::shared_ptr<const Picture> HeifFile::Decode()
    {
        const std::lock_guard lock(mutex_);
        if (!picture_)
        {
            // A grid's tiles are decoded in parallel by libheif. A single coded picture (older Samsung
            // phones store 37 megapixels as one) is only parallel inside libde265, about 3.5 times faster.
            picture_ = DecodeHandle(primary_, width_, height_, primaryIsGrid_ ? 1 : DecodingThreads());
        }
        return picture_;
    }

    std::shared_ptr<const Picture> HeifFile::DecodeThumbnail()
    {
        const std::lock_guard lock(mutex_);
        if (thumbnail_ == nullptr)
        {
            throw Error(ErrorKind::Unsupported, "no thumbnail");
        }
        if (!thumbnailPicture_)
        {
            thumbnailPicture_ = DecodeHandle(thumbnail_, thumbnailWidth_, thumbnailHeight_, 1);
        }
        return thumbnailPicture_;
    }

    std::shared_ptr<const Picture> HeifFile::DecodeHandle(heif_image_handle* handle, uint32_t width, uint32_t height,
                                                          int codecThreads)
    {
        const std::unique_ptr<heif_decoding_options, decltype(&heif_decoding_options_free)> options(
            heif_decoding_options_alloc(), &heif_decoding_options_free);
        if (!options)
        {
            throw Error(ErrorKind::OutOfMemory, "heif_decoding_options_alloc failed");
        }
        options->convert_hdr_to_8bit = 1;
        options->num_codec_threads = codecThreads;

        heif_image* decoded = nullptr;
        Check(heif_decode_image(handle, &decoded, heif_colorspace_RGB, heif_chroma_interleaved_RGB, options.get()));
        const std::unique_ptr<heif_image, decltype(&heif_image_release)> image(decoded, &heif_image_release);

        size_t sourceStride = 0;
        const uint8_t* source = heif_image_get_plane_readonly2(image.get(), heif_channel_interleaved, &sourceStride);
        const int decodedWidth = heif_image_get_width(image.get(), heif_channel_interleaved);
        const int decodedHeight = heif_image_get_height(image.get(), heif_channel_interleaved);
        if (source == nullptr || decodedWidth <= 0 || decodedHeight <= 0 || sourceStride < size_t(decodedWidth) * 3)
        {
            throw Error(ErrorKind::InvalidData, "decoding produced no pixels");
        }

        // The size reported before decoding is what WIC callers allocate for. If the decoded picture
        // differs (malformed files), copy the overlap and leave the rest black.
        auto picture = std::make_shared<Picture>();
        picture->width = width;
        picture->height = height;
        picture->stride = size_t(width) * 4;
        picture->pixels.resize(picture->stride * height);

        const uint32_t copyWidth = std::min(width, static_cast<uint32_t>(decodedWidth));
        const uint32_t copyHeight = std::min(height, static_cast<uint32_t>(decodedHeight));
        ForEachRowBand(height, picture->pixels.size(), [&](uint32_t firstRow, uint32_t lastRow) {
            for (uint32_t y = firstRow; y < lastRow; ++y)
            {
                uint8_t* target = picture->pixels.data() + y * picture->stride;
                const uint32_t rowWidth = y < copyHeight ? copyWidth : 0;
                if (rowWidth > 0)
                {
                    const uint8_t* row = source + y * sourceStride;
                    for (uint32_t x = 0; x < rowWidth; ++x)
                    {
                        target[x * 4 + 0] = row[x * 3 + 2];
                        target[x * 4 + 1] = row[x * 3 + 1];
                        target[x * 4 + 2] = row[x * 3 + 0];
                        target[x * 4 + 3] = 0xFF;
                    }
                }
                for (uint32_t x = rowWidth; x < width; ++x)
                {
                    target[x * 4 + 3] = 0xFF;
                }
                if (gamutConverter_)
                {
                    gamutConverter_->ConvertBgrx(target, width);
                }
            }
        });
        return picture;
    }

    bool HeifFile::IsDecoded()
    {
        const std::lock_guard lock(mutex_);
        return picture_ != nullptr;
    }

    std::optional<Picture> HeifFile::DecodeDownscaled(uint32_t width, uint32_t height)
    {
        const std::lock_guard lock(mutex_);
        const std::unique_ptr<heif_decoding_options, decltype(&heif_decoding_options_free)> options(
            heif_decoding_options_alloc(), &heif_decoding_options_free);
        if (!options)
        {
            throw Error(ErrorKind::OutOfMemory, "heif_decoding_options_alloc failed");
        }
        options->num_codec_threads = primaryIsGrid_ ? 1 : DecodingThreads();

        // The coded colour space, with transformations applied.
        heif_image* decoded = nullptr;
        Check(heif_decode_image(primary_, &decoded, heif_colorspace_undefined, heif_chroma_undefined, options.get()));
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
        float kr = 0.299f;
        float kb = 0.114f;
        switch (matrix)
        {
        case 1:
            kr = 0.2126f;
            kb = 0.0722f;
            break;
        case 4:
            kr = 0.30f;
            kb = 0.11f;
            break;
        case 7:
            kr = 0.212f;
            kb = 0.087f;
            break;
        case 9:
        case 10:
            kr = 0.2627f;
            kb = 0.0593f;
            break;
        case 0:  // identity (RGB in YCbCr planes)
        case 8:  // YCgCo
        case 11: // SMPTE ST 2085
        case 12: // chromaticity-derived
        case 13:
        case 14: // ICtCp
            return std::nullopt;
        default:
            break;
        }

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

        Picture picture;
        picture.width = width;
        picture.height = height;
        picture.stride = size_t{width} * 4;
        picture.pixels.resize(picture.stride * height);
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
        if (gamutConverter_)
        {
            gamutConverter_->ConvertBgrx(picture.pixels.data(), size_t{width} * height);
        }
        return picture;
    }
}